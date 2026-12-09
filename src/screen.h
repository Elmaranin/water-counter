#ifndef WATER_SCREEN_H
#define WATER_SCREEN_H

#include "meter.h"
#include <zephyr/devicetree.h>

#define SCREEN_WIDTH DT_PROP(DT_NODELABEL(panel), height)
#define SCREEN_HEIGHT DT_PROP(DT_NODELABEL(panel), width)
typedef uint8_t screen_plane[SCREEN_WIDTH][(SCREEN_HEIGHT + 7) / 8];

enum session_phase { SESSION_EMPTY, SESSION_CURRENT, SESSION_COMPLETE, SESSION_UNAVAILABLE };

struct screen_frame {
	char clock[20];
	bool booted_on_usb;
	bool usb_power;
	bool charging;
	int millivolts;
	int percent;
	const char *status;
	enum session_phase phase;
	uint64_t session_cl[METER_COUNT];
	uint64_t total[METER_COUNT];
};

void screen_render(screen_plane plane, const struct screen_frame *frame, enum meter_channel ink);

#endif
