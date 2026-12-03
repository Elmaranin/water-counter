#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/mipi_dbi.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#define PANEL DT_NODELABEL(panel)
#define WIDTH DT_PROP(PANEL, width)
#define HEIGHT DT_PROP(PANEL, height)
#define ROW_BYTES DIV_ROUND_UP(WIDTH, 8)

static const struct device *const bus = DEVICE_DT_GET(DT_BUS(PANEL));
static const struct mipi_dbi_config spi =
	MIPI_DBI_CONFIG_DT(PANEL, SPI_OP_MODE_MASTER | SPI_WORD_SET(8), 0);
static const struct gpio_dt_spec busy = GPIO_DT_SPEC_GET(PANEL, busy_gpios);
static const struct gpio_dt_spec error_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static uint8_t plane[HEIGHT][ROW_BYTES];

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

static int write_reg(uint8_t reg, const uint8_t *data, size_t size)
{
	return mipi_dbi_command_write(bus, &spi, reg, data, size);
}

static int wait_busy(int level, int timeout_ms)
{
	int64_t deadline = k_uptime_get() + timeout_ms;

	do {
		int value = gpio_pin_get_dt(&busy);

		if (value < 0) {
			return value;
		}
		if (value == level) {
			return 0;
		}
		k_msleep(10);
	} while (k_uptime_get() < deadline);

	printk("Timed out waiting for BUSY=%d\n", level);
	return -ETIMEDOUT;
}

static int write_band(uint8_t ram_command, size_t first_row, size_t end_row)
{
	static const uint8_t origin[2] = {0, 0};

	memset(plane, 0xff, sizeof(plane));
	for (size_t y = first_row; y < end_row; y++) {
		memset(&plane[y][2], 0, ROW_BYTES - 4);
	}

	int err = write_reg(0x4e, origin, 1);

	if (err == 0) {
		err = write_reg(0x4f, origin, 2);
	}
	if (err == 0) {
		err = write_reg(ram_command, &plane[0][0], sizeof(plane));
	}
	return err;
}

static int draw_test(void)
{
	if (!device_is_ready(bus) || !gpio_is_ready_dt(&busy)) {
		return -ENODEV;
	}

	int err = gpio_pin_configure_dt(&busy, GPIO_INPUT);

	if (err != 0) {
		return err;
	}
	k_msleep(20);
	err = mipi_dbi_reset(bus, 2);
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
		err = write_band(0x24, HEIGHT / 8, 3 * HEIGHT / 8);
	}
	if (err == 0) {
		err = write_band(0x26, 5 * HEIGHT / 8, 7 * HEIGHT / 8);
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

int main(void)
{
	int err = draw_test();

	if (err != 0) {
		printk("E-paper test failed (%d)\n", err);
		if (gpio_is_ready_dt(&error_led)) {
			gpio_pin_configure_dt(&error_led, GPIO_OUTPUT_ACTIVE);
		}
		return err;
	}
	printk("E-paper refresh complete\n");
	return 0;
}
