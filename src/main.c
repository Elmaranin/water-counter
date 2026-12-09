#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <hal/nrf_power.h>
#include "screen.h"
#include "meter.h"
#include "power_mode.h"
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/mipi_dbi.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_string_conv.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>

#define PANEL DT_NODELABEL(panel)
#define WIDTH DT_PROP(PANEL, width)
#define HEIGHT DT_PROP(PANEL, height)
#define ROW_BYTES DIV_ROUND_UP(WIDTH, 8)
#define UF2_BOOTLOADER_MAGIC 0x57

static const struct device *const bus = DEVICE_DT_GET(DT_BUS(PANEL));
static const struct mipi_dbi_config spi =
	MIPI_DBI_CONFIG_DT(PANEL, SPI_OP_MODE_MASTER | SPI_WORD_SET(8), 0);
static const struct gpio_dt_spec busy = GPIO_DT_SPEC_GET(PANEL, busy_gpios);
static const struct gpio_dt_spec error_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

static struct gpio_callback busy_callback;
static K_SEM_DEFINE(busy_changed, 0, 1);
static screen_plane plane;
#define FRAME_INTERVAL_MS 35000
#define FRAME_VISIBLE_MS 15000

struct panel_command {
	uint8_t reg;
	uint8_t size;
	uint8_t data[4];
};

/* This sequence matches the GDEY0213Z98 in the water-counter project. */
static const struct panel_command setup[] = {
	{0x01, 3, {HEIGHT - 1, 0, 0}},          /* Driver output control */
	{0x11, 1, {0x03}},                     /* Increment X, then Y */
	{0x44, 2, {0, ROW_BYTES - 1}},         /* RAM X range, in bytes */
	{0x45, 4, {0, 0, HEIGHT - 1, 0}},      /* RAM Y range, in lines */
	{0x3c, 1, {0x05}},                     /* Border waveform */
	{0x18, 1, {0x80}},                     /* Internal temperature sensor */
	{0x21, 2, {0x80, 0x80}},               /* Black and red plane polarity */
};

static void clear_battery_error_led(struct k_work *work)
{
	if (!power_usb_present() && gpio_is_ready_dt(&error_led)) {
		gpio_pin_set_dt(&error_led, 0);
	}
}

static K_WORK_DELAYABLE_DEFINE(error_led_off_work, clear_battery_error_led);

void schedule_display_error_led_off(void)
{
	k_work_reschedule(&error_led_off_work, K_SECONDS(5));
}

static int write_reg(uint8_t reg, const uint8_t *data, size_t size)
{
	return mipi_dbi_command_write(bus, &spi, reg, data, size);
}

static void busy_edge(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	k_sem_give(&busy_changed);
}

static int init_busy_pin(void)
{
	if (!gpio_is_ready_dt(&busy)) {
		return -ENODEV;
	}
	int err = gpio_pin_configure_dt(&busy, GPIO_INPUT);
	if (!err) {
		gpio_init_callback(&busy_callback, busy_edge, BIT(busy.pin));
		err = gpio_add_callback(busy.port, &busy_callback);
	}
	if (!err) {
		err = gpio_pin_interrupt_configure_dt(&busy, GPIO_INT_EDGE_BOTH);
	}
	return err;
}

static int wait_busy(int level, int timeout_ms)
{
	int64_t deadline = k_uptime_get() + timeout_ms;

	for (;;) {
		int value = gpio_pin_get_dt(&busy);

		if (value < 0) {
			return value;
		}
		if (value == level) {
			return 0;
		}
		if (k_uptime_get() >= deadline) {
			printk("Timed out waiting for BUSY=%d\n", level);
			return -ETIMEDOUT;
		}
		k_sem_take(&busy_changed, K_TIMEOUT_ABS_MS(deadline));
	}
}

static int write_plane(uint8_t ram_command)
{
	static const uint8_t origin[2] = {0, 0};

	int err = write_reg(0x4e, origin, 1);

	if (err == 0) {
		err = write_reg(0x4f, origin, 2);
	}
	if (err == 0) {
		err = write_reg(ram_command, &plane[0][0], sizeof(plane));
	}
	return err;
}

struct display_preview {
	bool active;
	enum session_phase phase;
	uint32_t litres[METER_COUNT];
	uint32_t session[METER_COUNT];
	unsigned int battery_percent;
};

static void read_frame(struct screen_frame *frame, const struct display_preview *preview)
{
	clock_text(frame->clock, sizeof(frame->clock));
	frame->booted_on_usb = power_booted_on_usb();
	frame->usb_power = power_usb_present();
	frame->charging = power_charge_status() > 0;
	frame->millivolts = battery_sample();
	frame->percent = preview->active ? (int)preview->battery_percent : battery_percent(frame->millivolts);
	frame->status = preview->active ? "Preview" : radio_status();
	if (preview->active) {
		frame->phase = preview->phase;
		for (int i = 0; i < METER_COUNT; i++) {
			frame->session_cl[i] = 100ULL * preview->session[i];
			frame->total[i] = preview->litres[i];
		}
		return;
	}

	struct meter_state snap;
	if (meter_snapshot(&snap)) {
		frame->phase = SESSION_UNAVAILABLE;
		return;
	}
	if (snap.session_active) {
		frame->phase = SESSION_CURRENT;
	} else if (snap.has_last_session) {
		frame->phase = SESSION_COMPLETE;
	} else {
		frame->phase = SESSION_EMPTY;
	}
	for (int i = 0; i < METER_COUNT; i++) {
		frame->session_cl[i] = frame->phase == SESSION_CURRENT ? snap.active_cl[i] : snap.last_cl[i];
		frame->total[i] = snap.dial[i].calibration_id ? meter_litres(&snap.dial[i]) : UINT64_MAX;
	}
}

static int draw_screen(const struct screen_frame *frame)
{
	if (!device_is_ready(bus)) {
		return -ENODEV;
	}

	k_msleep(20);
	int err = mipi_dbi_reset(bus, 2);
	if (err != 0) {
		return err;
	}
	k_msleep(20);
	err = wait_busy(0, 2000);
	if (err == 0) {
		err = write_reg(0x12, NULL, 0);
	}
	if (err != 0) {
		return err;
	}
	k_msleep(10);
	err = wait_busy(0, 2000);
	for (size_t i = 0; err == 0 && i < ARRAY_SIZE(setup); i++) {
		err = write_reg(setup[i].reg, setup[i].data, setup[i].size);
	}
	if (err == 0) {
		screen_render(plane, frame, COLD);
		err = write_plane(0x24);
	}
	if (err == 0) {
		screen_render(plane, frame, HOT);
		err = write_plane(0x26);
	}
	if (err == 0) {
		err = write_reg(0x22, (const uint8_t[]){0xf7}, 1);
	}
	if (err == 0) {
		err = write_reg(0x20, NULL, 0);
	}
	if (err == 0) {
		err = wait_busy(1, 1000);
	}
	if (err == 0) {
		err = wait_busy(0, 45000);
	}
	if (err == 0) {
		err = write_reg(0x10, (const uint8_t[]){0x01}, 1);
	}
	return err;
}

static int cmd_dfu(const struct shell *shell, size_t argc, char **argv)
{
	ARG_UNUSED(shell);
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	nrf_power_gpregret_set(NRF_POWER, 0, UF2_BOOTLOADER_MAGIC);
	sys_reboot(SYS_REBOOT_WARM);
	return 0;
}

SHELL_CMD_ARG_REGISTER(dfu, NULL, "Restart in the UF2 bootloader.", cmd_dfu, 1, 0);

static K_SEM_DEFINE(refresh_requested, 0, 1);

void display_request(void)
{
	k_sem_give(&refresh_requested);
}

static K_MUTEX_DEFINE(display_lock);
static struct display_preview selected_preview;

static int cmd_display(const struct shell *shell, size_t argc, char **argv)
{
	struct display_preview preview = {0};
	if (argc >= 2 && argc <= 8 && !strcmp(argv[1], "preview")) {
		preview = (struct display_preview){
			.active = true, .phase = SESSION_COMPLETE, .litres = {123456, 45670}, .session = {20, 10}, .battery_percent = 75,
		};
		for (size_t i = 2; i < argc && i < 4; ++i) {
			if (meter_parse_reading(argv[i], &preview.litres[i - 2])) {
				shell_error(shell, "Enter water readings in m3 with up to three decimal places.");
				return -EINVAL;
			}
		}
		int err = 0;
		if (argc >= 5) {
			preview.battery_percent = shell_strtoul(argv[4], 10, &err);
			if (err || preview.battery_percent > 100) {
				shell_error(shell, "Enter a whole battery percentage from 0 to 100.");
				return -EINVAL;
			}
		}
		for (size_t i = 5; i < MIN(argc, 7); ++i) {
			preview.session[i - 5] = shell_strtoul(argv[i], 10, &err);
		}
		if (err || preview.session[COLD] > UINT32_MAX - preview.session[HOT]) {
			shell_error(shell, "Enter whole session litres with a total of up to 4294967295.");
			return -EINVAL;
		}
		if (argc == 8) {
			if (!strcmp(argv[7], "current")) {
				preview.phase = SESSION_CURRENT;
			} else if (strcmp(argv[7], "complete")) {
				shell_error(shell, "Choose current or complete for the session.");
				return -EINVAL;
			}
		}
	} else if (argc != 1 && !(argc == 2 && !strcmp(argv[1], "refresh"))) {
		shell_error(shell, "Use display refresh or display preview [cold_m3 hot_m3 battery_pct cold_L hot_L [current|complete]].");
		return -EINVAL;
	}

	k_mutex_lock(&display_lock, K_FOREVER);
	selected_preview = preview;
	display_request();
	k_mutex_unlock(&display_lock);
	shell_print(shell, "%s refresh queued.", preview.active ? "Preview" : "Live");
	return 0;
}

SHELL_CMD_ARG_REGISTER(display, NULL,
	"display refresh | display preview [cold_m3 hot_m3 battery_pct cold_L hot_L [current|complete]]",
	cmd_display, 1, 7);

int main(void)
{
	int power_err = power_monitor_start();
	if (power_err) {
		printk("Power monitor startup failed (%d)\n", power_err);
	}
	radio_start();
	int busy_err = init_busy_pin();
	display_request();
	int64_t next_frame = 0;
	for (;;) {
		k_sem_take(&refresh_requested, K_FOREVER);
		int64_t delay = next_frame - k_uptime_get();
		if (delay > 0) {
			k_msleep(delay);
		}
		k_sem_take(&refresh_requested, K_NO_WAIT);
		k_mutex_lock(&display_lock, K_FOREVER);
		struct display_preview preview = selected_preview;
		k_mutex_unlock(&display_lock);

		int64_t started = k_uptime_get();
		struct screen_frame frame = {0};
		read_frame(&frame, &preview);
		radio_changed();
		int err = busy_err ? busy_err : draw_screen(&frame);
		next_frame = MAX(started + FRAME_INTERVAL_MS, k_uptime_get() + FRAME_VISIBLE_MS);
		if (gpio_is_ready_dt(&error_led)) {
			gpio_pin_configure_dt(&error_led, err ? GPIO_OUTPUT_ACTIVE : GPIO_OUTPUT_INACTIVE);
			if (err && !power_usb_present()) {
				schedule_display_error_led_off();
			}
		}
		if (err) {
			printk("E-paper refresh failed (%d)\n", err);
		} else {
			printk("E-paper refresh complete\n");
		}
	}
}
