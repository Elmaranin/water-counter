#include <errno.h>
#include <hal/nrf_power.h>
#include <zephyr/arch/arm/misc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_uart.h>
#include <zephyr/usb/usbd.h>
#include "meter.h"
#include "power_mode.h"

static bool debug_boot;
static struct usbd_context *console_usb;
static bool console_enabled;
static const struct gpio_dt_spec charge_pin =
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), charge_status_gpios);
static struct gpio_callback charge_callback;
static bool charge_callback_ready;
static bool charge_input_enabled;
static atomic_t charge_status = ATOMIC_INIT(-ENODATA);

bool power_usb_present(void)
{
	return nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
}

bool power_booted_on_usb(void)
{
	return debug_boot;
}

int power_charge_status(void)
{
	return atomic_get(&charge_status);
}

static void sample_charge_pin(struct k_work *work)
{
	int state = -ENODATA;
	if (charge_input_enabled && power_usb_present()) {
		state = gpio_pin_get_dt(&charge_pin);
	}
	if (atomic_set(&charge_status, state) != state) {
		display_request();
	}
}

static K_WORK_DELAYABLE_DEFINE(charge_work, sample_charge_pin);

static void charge_edge(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	k_work_reschedule(&charge_work, K_MSEC(250));
}

static void monitor_charge_pin(bool usb)
{
	if (!charge_callback_ready || usb == charge_input_enabled) {
		return;
	}
	int err;
	if (usb) {
		err = gpio_pin_configure_dt(&charge_pin, GPIO_INPUT);
		if (!err) {
			err = gpio_pin_interrupt_configure_dt(&charge_pin, GPIO_INT_EDGE_BOTH);
		}
	} else {
		err = gpio_pin_interrupt_configure_dt(&charge_pin, GPIO_INT_DISABLE);
		if (!err) {
			err = gpio_pin_configure(charge_pin.port, charge_pin.pin, GPIO_DISCONNECTED);
		}
	}
	if (err) {
		printk("Charge input configuration failed (%d)\n", err);
		return;
	}
	charge_input_enabled = usb;
	if (usb) {
		k_busy_wait(20);
	}
	sample_charge_pin(NULL);
}

static int select_boot_mode(void)
{
	debug_boot = power_usb_present();
	return 0;
}

SYS_INIT(select_boot_mode, PRE_KERNEL_1, 0);

bool z_arm_on_enter_cpu_idle(void)
{
	return !debug_boot;
}

static void update_console(struct k_work *work)
{
	bool usb = power_usb_present();
	bool enable = debug_boot && usb;
	monitor_charge_pin(usb);

	if (enable != console_enabled) {
		int err = enable ? usbd_enable(console_usb) : usbd_disable(console_usb);
		if (!err) {
			console_enabled = enable;
		} else {
			printk("USB console update failed (%d)\n", err);
		}
	}
}

static K_WORK_DEFINE(console_work, update_console);

static void usb_event(struct usbd_context *ctx, const struct usbd_msg *msg)
{
	if (msg->type == USBD_MSG_VBUS_REMOVED) {
		schedule_display_error_led_off();
	}
	if (msg->type == USBD_MSG_VBUS_READY || msg->type == USBD_MSG_VBUS_REMOVED) {
		k_work_submit(&console_work);
		display_request();
	}
}

int power_monitor_start(void)
{
	if (gpio_is_ready_dt(&charge_pin) &&
	    !gpio_pin_configure(charge_pin.port, charge_pin.pin, GPIO_DISCONNECTED)) {
		gpio_init_callback(&charge_callback, charge_edge, BIT(charge_pin.pin));
		charge_callback_ready = gpio_add_callback(charge_pin.port, &charge_callback) == 0;
	}
	STRUCT_SECTION_FOREACH(usbd_context, ctx) {
		console_usb = ctx;
		int err = usbd_msg_register_cb(ctx, usb_event);
		if (err) {
			return err;
		}
		k_work_submit(&console_work);
		return debug_boot ? shell_start(shell_backend_uart_get_ptr()) : 0;
	}
	return -ENODEV;
}

static int cmd_power(const struct shell *shell, size_t argc, char **argv)
{
	shell_print(shell, "Boot mode: %s, USB power: %s, CPU idle sleep: %s",
		    debug_boot ? "debug" : "production", power_usb_present() ? "present" : "absent",
		    debug_boot ? "disabled" : "enabled");
	int state = power_charge_status();
	if (!power_usb_present() || state < 0) {
		shell_print(shell, "Charge indication: unavailable");
	} else {
		shell_print(shell, "Charge indication: %s", state ? "charging" : "inactive");
	}
	int mv = battery_millivolts();
	if (mv > 0) {
		shell_print(shell, "Last battery sample: %d mV", mv);
	}
	return 0;
}

SHELL_CMD_ARG_REGISTER(power, NULL, "Show the boot mode, USB power, charge signal and voltage.", cmd_power, 1, 0);
