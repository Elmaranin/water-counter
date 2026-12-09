#include <time.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include "meter.h"

#define USER DT_PATH(zephyr_user)
static const struct adc_dt_spec adc = ADC_DT_SPEC_GET(USER);
static const struct gpio_dt_spec enable = GPIO_DT_SPEC_GET(USER, battery_enable_gpios);
static atomic_t voltage;
static struct k_spinlock time_lock;
static int64_t sync_at;
static uint32_t local_seconds;
static bool synced;

int battery_sample(void)
{
	int16_t raw;
	struct adc_sequence seq = {.buffer = &raw, .buffer_size = sizeof(raw)};
	int result = -1;
	if (gpio_is_ready_dt(&enable) && adc_is_ready_dt(&adc) &&
	    !gpio_pin_configure_dt(&enable, GPIO_OUTPUT_ACTIVE) && !adc_channel_setup_dt(&adc) &&
	    !adc_sequence_init_dt(&adc, &seq)) {
		k_msleep(10);
		if (!adc_read_dt(&adc, &seq)) {
			int32_t mv = raw;
			if (!adc_raw_to_millivolts_dt(&adc, &mv)) {
				mv = DIV_ROUND_CLOSEST(mv * 1510, 510);
				if (mv >= 2000 && mv <= 4400) {
					result = mv;
				}
			}
		}
	}
	atomic_set(&voltage, result);
	return result;
}

int battery_millivolts(void)
{
	return atomic_get(&voltage);
}

int battery_percent(int mv)
{
	static const int32_t curve[] = DT_PROP(USER, battery_ocv_microvolt);
	BUILD_ASSERT(ARRAY_SIZE(curve) == 11);
	if (mv <= 0) {
		return -1;
	}
	int uv = mv * 1000;
	if (uv <= curve[0]) {
		return 0;
	}
	for (int i = 1; i < ARRAY_SIZE(curve); i++) {
		if (uv <= curve[i]) {
			return (i - 1) * 10 + DIV_ROUND_CLOSEST((uv - curve[i - 1]) * 10,
							       curve[i] - curve[i - 1]);
		}
	}
	return 100;
}

void clock_sync_local(uint32_t seconds)
{
	k_spinlock_key_t key = k_spin_lock(&time_lock);
	bool first = !synced;
	sync_at = k_uptime_get();
	local_seconds = seconds;
	synced = true;
	k_spin_unlock(&time_lock, key);
	if (first) {
		display_request();
	}
}

void clock_text(char *text, size_t size)
{
	k_spinlock_key_t key = k_spin_lock(&time_lock);
	bool valid = synced;
	int64_t age = k_uptime_get() - sync_at;
	time_t seconds = 946684800LL + local_seconds + age / 1000;
	k_spin_unlock(&time_lock, key);
	struct tm date;
	if (valid && gmtime_r(&seconds, &date)) {
		snprintk(text, size, "%04d/%02d/%02d %02d:%02d%s", date.tm_year + 1900,
			 date.tm_mon + 1, date.tm_mday, date.tm_hour, date.tm_min,
			 age > 7200000 ? "*" : "");
	} else {
		snprintk(text, size, "no time");
	}
}
