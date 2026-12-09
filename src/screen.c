#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include "screen_font.h"
#include "screen.h"

static void fill_rect(screen_plane plane, int x, int y, int width, int height)
{
	for (int col = x; col < x + width; col++) {
		for (int row = y; row < y + height; row++) {
			int bit = SCREEN_HEIGHT - 1 - row;
			plane[col][bit / 8] &= ~BIT(7 - bit % 8);
		}
	}
}

static int text_width(const char *text, int scale)
{
	return (6 * (int)strlen(text) - 1) * scale;
}

static void text_at(screen_plane plane, int x, int y, const char *text, int scale)
{
	for (; *text; text++, x += 6 * scale) {
		unsigned char ch = *text;
		const uint8_t *glyph;
		if (ch == (uint8_t)SUPERSCRIPT_THREE[0]) {
			glyph = superscript_three;
		} else if (ch >= ' ' && ch <= 'z') {
			glyph = screen_font[ch - ' '];
		} else {
			continue;
		}
		for (int row = 0; row < 8; row++) {
			for (int col = 0; col < 5; col++) {
				if (glyph[col] & BIT(row)) {
					fill_rect(plane, x + col * scale, y + row * scale, scale, scale);
				}
			}
		}
	}
}

static void column_text(screen_plane plane, int center, int mid_y, const char *text, int max_scale)
{
	int scale = MIN(max_scale, (SCREEN_WIDTH / 2 - 6) / text_width(text, 1));
	text_at(plane, center - text_width(text, scale) / 2, mid_y - (7 * scale) / 2, text, scale);
}

static void draw_header(screen_plane plane, const struct screen_frame *frame)
{
	char volts[12] = "-- V", percent[8] = "--%";
	const char *source = volts;
	if (frame->usb_power) {
		source = frame->charging ? "CHG USB" : "USB";
	} else if (frame->millivolts > 0) {
		int cv = DIV_ROUND_CLOSEST(frame->millivolts, 10);
		snprintk(volts, sizeof(volts), "%d.%02d V", cv / 100, cv % 100);
	}
	text_at(plane, 4, 7, frame->clock, 1);
	text_at(plane, 185 - text_width(source, 1), 7, source, 1);
	if (frame->percent >= 0) {
		snprintk(percent, sizeof(percent), "%d%%", frame->percent);
	}
	text_at(plane, SCREEN_WIDTH - 4 - text_width(percent, 1), 7, percent, 1);
}

static void draw_battery_icon(screen_plane plane, int percent)
{
	const int x = 191, y = 4;
	fill_rect(plane, x, y, 24, 1);
	fill_rect(plane, x, y + 10, 24, 1);
	fill_rect(plane, x, y + 1, 1, 9);
	fill_rect(plane, x + 23, y + 1, 1, 9);
	fill_rect(plane, x + 24, y + 3, 2, 5);
	if (percent >= 0) {
		int filled = DIV_ROUND_CLOSEST(percent * 16, 100);
		for (int column = 0; column < filled; column++) {
			fill_rect(plane, x + 2 + column + column / 4, y + 2, 1, 7);
		}
	} else {
		text_at(plane, x + 9, y + 2, "?", 1);
	}
}

void screen_render(screen_plane plane, const struct screen_frame *frame, enum meter_channel ink)
{
	static const char *const titles[] = {
		[SESSION_EMPTY] = "No session yet", [SESSION_CURRENT] = "Current session",
		[SESSION_COMPLETE] = "Session complete", [SESSION_UNAVAILABLE] = "Storage error",
	};
	memset(plane, 0xff, sizeof(screen_plane));
	bool low_battery = frame->percent >= 0 && frame->percent < 20;
	if (ink == (low_battery ? HOT : COLD)) {
		draw_battery_icon(plane, frame->percent);
	}
	if (ink == COLD) {
		draw_header(plane, frame);
		fill_rect(plane, 4, 18, SCREEN_WIDTH - 8, 1);
		text_at(plane, 4, 22, titles[frame->phase], 2);
		text_at(plane, SCREEN_WIDTH - 4 - text_width(frame->status, 1), 27, frame->status, 1);
		fill_rect(plane, SCREEN_WIDTH / 2, 42, 1, 45);
		fill_rect(plane, 4, 92, SCREEN_WIDTH - 8, 1);
	} else if (frame->booted_on_usb) {
		text_at(plane, 116, 7, "dev", 1);
	}

	int center = ink == COLD ? SCREEN_WIDTH / 4 : 3 * SCREEN_WIDTH / 4;
	column_text(plane, center, 45, ink == COLD ? "Cold (L)" : "Hot (L)", 1);
	char amount[24] = "--";
	if (frame->phase == SESSION_CURRENT || frame->phase == SESSION_COMPLETE) {
		meter_format_session_litres(amount, sizeof(amount), frame->session_cl[ink]);
	}
	column_text(plane, center, 70, amount, 5);
	column_text(plane, center, 99, ink == COLD ? "Cold total" : "Hot total", 1);

	if (frame->phase == SESSION_UNAVAILABLE) {
		strcpy(amount, "unavailable");
	} else if (frame->total[ink] == UINT64_MAX) {
		strcpy(amount, "set reading");
	} else {
		uint64_t litres = frame->total[ink];
		snprintk(amount, sizeof(amount), "%llu.%03u m" SUPERSCRIPT_THREE,
			 (unsigned long long)(litres / 1000), (unsigned int)(litres % 1000));
	}
	column_text(plane, center, 112, amount, 2);
}
