#ifndef WATER_POWER_MODE_H
#define WATER_POWER_MODE_H

#include <stdbool.h>

bool power_usb_present(void);
bool power_booted_on_usb(void);
int power_charge_status(void);
int power_monitor_start(void);

#endif
