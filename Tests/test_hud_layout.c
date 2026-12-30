/* Host tests for FlySight/hud_layout.c — pure geometry, no HAL needed. */
#include <stdio.h>
#include <string.h>
#include "hud_layout.h"

static int g_checks = 0, g_fail = 0;
#define CHECK(cond) do { \
	g_checks++; \
	if (!(cond)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #cond); } \
} while (0)

int main(void)
{
	FS_HudLayout_t l;
	int16_t x, y;

	/* 1. The built-in layout is the one approved on hardware: status line on
	 *    top, HSpd and VSpd sharing a row, then GR and barometric Alt. */
	FS_HudLayout_Default(&l);
	CHECK(l.count == 6);
	CHECK(l.shift_x == 0 && l.shift_y == 0);
	CHECK(l.el[0].field == FS_HUD_FIELD_INFO);
	CHECK(l.el[0].x == 296 && l.el[0].y == 232 && l.el[0].font == 0);
	/* The clock (v0.0.46) right after the status line, at the very same spot:
	 * 100 draws on the ground, 106 in flight, never both. */
	CHECK(l.el[1].field == FS_HUD_FIELD_FLT_TIME);
	CHECK(l.el[1].x == 296 && l.el[1].y == 232 && l.el[1].font == 0);
	CHECK(l.el[1].units == FS_HUD_UNITS_METRIC && l.el[1].decimals == 0);
	CHECK(l.el[1].show_units == 0);
	CHECK(l.el[2].field == FS_HUD_FIELD_HSPEED);
	CHECK(l.el[2].x == 268 && l.el[2].y == 208 && l.el[2].font == 3);
	CHECK(l.el[3].field == FS_HUD_FIELD_VSPEED);
	CHECK(l.el[3].x == 134 && l.el[3].y == 208 && l.el[3].font == 3);
	CHECK(l.el[4].field == FS_HUD_FIELD_GLIDE);
	CHECK(l.el[4].x == 250 && l.el[4].y == 147 && l.el[4].decimals == 2);
	CHECK(l.el[5].field == FS_HUD_FIELD_BARO_ALT);
	CHECK(l.el[5].x == 250 && l.el[5].y == 73 && l.el[5].decimals == 0);
	/* Exactly one of the two top-strip elements is drawn in each state. */
	CHECK(FS_HudLayout_FieldVisible(l.el[0].field, 0) == 1);
	CHECK(FS_HudLayout_FieldVisible(l.el[1].field, 0) == 0);
	CHECK(FS_HudLayout_FieldVisible(l.el[0].field, 1) == 0);
	CHECK(FS_HudLayout_FieldVisible(l.el[1].field, 1) == 1);
	/* The built-in layout already has its clock: the fallback adds nothing. */
	CHECK(FS_HudLayout_EnsureFlightTime(&l) == 0);
	CHECK(l.count == 6);

	/* 1b. Unit suffixes are OFF in the built-in layout, every element —
	 *     the positions above were approved on hardware with bare numbers, so
	 *     an untouched device must not suddenly grow "km/h" into its neighbour. */
	for (uint8_t i = 0; i < l.count; i++) {
		CHECK(l.el[i].show_units == 0);
		CHECK(l.el[i].color == FS_HUD_COLOR_DEFAULT);
	}

	/* 2. With no offset, an element draws exactly where it says. */
	CHECK(FS_HudLayout_Place(&l, 2, &x, &y) == 1);
	CHECK(x == 268 && y == 208);

	/* 3. The offset is in VIEWER terms and X is mirrored on the panel, so
	 *    "move right" must DECREASE the panel X. Y is not flipped. */
	l.shift_x = 20;
	l.shift_y = 10;
	CHECK(FS_HudLayout_Place(&l, 2, &x, &y) == 1);
	CHECK(x == 248 && y == 218);

	l.shift_x = -20;
	l.shift_y = -10;
	CHECK(FS_HudLayout_Place(&l, 2, &x, &y) == 1);
	CHECK(x == 288 && y == 198);

	/* 4. A large offset can never produce a coordinate off the panel. */
	FS_HudLayout_Default(&l);
	l.shift_x = FS_HUD_MAX_SHIFT;
	l.shift_y = FS_HUD_MAX_SHIFT;
	for (uint8_t i = 0; i < l.count; i++)
	{
		CHECK(FS_HudLayout_Place(&l, i, &x, &y) == 1);
		CHECK(x >= 0 && x < FS_HUD_PANEL_W);
		CHECK(y >= 0 && y < FS_HUD_PANEL_H);
	}
	l.shift_x = -FS_HUD_MAX_SHIFT;
	l.shift_y = -FS_HUD_MAX_SHIFT;
	for (uint8_t i = 0; i < l.count; i++)
	{
		CHECK(FS_HudLayout_Place(&l, i, &x, &y) == 1);
		CHECK(x >= 0 && x < FS_HUD_PANEL_W);
		CHECK(y >= 0 && y < FS_HUD_PANEL_H);
	}

	/* 5. An empty slot draws nothing, and so does an index past the end. */
	FS_HudLayout_Default(&l);
	l.el[2].field = FS_HUD_FIELD_NONE;
	CHECK(FS_HudLayout_Place(&l, 2, &x, &y) == 0);
	CHECK(FS_HudLayout_Place(&l, l.count, &x, &y) == 0);
	CHECK(FS_HudLayout_Place(&l, FS_HUD_MAX_ELEMENTS, &x, &y) == 0);

	/* 6. Clamping folds a hand-edited file into range instead of trusting it. */
	FS_HudLayout_Default(&l);
	l.el[0].x = 5000;
	l.el[0].y = -40;
	l.el[0].font = 99;
	l.el[0].decimals = 9;
	l.el[1].decimals = -3;
	l.el[1].units = 77;
	l.el[1].show_units = 200;
	l.el[2].show_units = 1;
	l.shift_x = 9000;
	l.shift_y = -9000;
	l.count = FS_HUD_MAX_ELEMENTS + 3;
	FS_HudLayout_Clamp(&l);
	CHECK(l.count == FS_HUD_MAX_ELEMENTS);
	CHECK(l.el[0].x == FS_HUD_PANEL_W - 1);
	CHECK(l.el[0].y == 0);
	CHECK(l.el[0].font == FS_HUD_MAX_FONT);
	CHECK(l.el[0].decimals == 3);
	CHECK(l.el[1].decimals == 0);
	CHECK(l.el[1].units == FS_HUD_UNITS_METRIC);
	/* show_units is a flag: any non-zero becomes 1, and a real 1 survives. */
	CHECK(l.el[1].show_units == 1);
	CHECK(l.el[2].show_units == 1);
	CHECK(l.el[0].show_units == 0);
	CHECK(l.shift_x == FS_HUD_MAX_SHIFT);
	CHECK(l.shift_y == -FS_HUD_MAX_SHIFT);

	/* 7. DefaultSlot seeds a config element that names a field but no
	 *    coordinates: slot N inherits row N's position and font. */
	/* Seeded with an element that already asks for suffixes, because that is
	 * exactly the situation in config.c: config.al_layout.el[] is reused from
	 * one FS_Config_Read to the next, so every branch of DefaultSlot must write
	 * show_units rather than let a previous file's 1 leak into a new element. */
	FS_HudElement_t el;
	memset(&el, 0xFF, sizeof(el));
	FS_HudLayout_DefaultSlot(0, FS_HUD_FIELD_HEADING, &el);
	CHECK(el.field == FS_HUD_FIELD_HEADING);
	CHECK(el.x == 268 && el.y == 208 && el.font == 3);
	CHECK(el.show_units == 0);
	CHECK(el.color == FS_HUD_COLOR_DEFAULT);   /* same reuse, same rule */
	el.show_units = 1;
	FS_HudLayout_DefaultSlot(3, FS_HUD_FIELD_GPS_ALT, &el);
	CHECK(el.field == FS_HUD_FIELD_GPS_ALT);
	CHECK(el.x == 250 && el.y == 73 && el.font == 4);
	CHECK(el.show_units == 0);

	/* The status line keeps its own small-font defaults wherever it lands. */
	el.show_units = 1;
	el.color = 0xC3;
	FS_HudLayout_DefaultSlot(2, FS_HUD_FIELD_INFO, &el);
	CHECK(el.x == 296 && el.y == 232 && el.font == 0);
	CHECK(el.color == FS_HUD_COLOR_DEFAULT);
	CHECK(el.show_units == 0);

	/* Past the built-in rows there is no default position to inherit. */
	el.show_units = 1;
	el.color = 0xC3;
	FS_HudLayout_DefaultSlot(FS_HUD_DEFAULT_SLOTS, FS_HUD_FIELD_DIVE, &el);
	CHECK(el.color == FS_HUD_COLOR_DEFAULT);
	CHECK(el.field == FS_HUD_FIELD_DIVE);
	CHECK(el.x == 0 && el.y == 0);
	CHECK(el.show_units == 0);

	/* 8. Only barometric altitude and the status family survive without a fix. */
	CHECK(FS_HudLayout_FieldNeedsFix(FS_HUD_FIELD_BARO_ALT) == 0);
	CHECK(FS_HudLayout_FieldNeedsFix(FS_HUD_FIELD_INFO) == 0);
	CHECK(FS_HudLayout_FieldNeedsFix(FS_HUD_FIELD_NONE) == 0);
	CHECK(FS_HudLayout_FieldNeedsFix(FS_HUD_FIELD_HSPEED) == 1);
	CHECK(FS_HudLayout_FieldNeedsFix(FS_HUD_FIELD_GPS_ALT) == 1);

	/* 9. The status line taken apart (v0.0.18), plus the takeoff clock added in
	 *    v0.0.38: 101..106 are status fields, and none of them waits for a fix —
	 *    the satellite count in particular is the reading a wearer wants BEFORE
	 *    the fix arrives, so it must never be treated as GPS-derived and blanked
	 *    to "----", and the clock runs off iTOW rather than off a position. */
	for (uint8_t f = FS_HUD_FIELD_INFO; f <= FS_HUD_FIELD_STATUS_MAX; f++)
	{
		CHECK(FS_HudLayout_FieldIsStatus(f) == 1);
		CHECK(FS_HudLayout_FieldNeedsFix(f) == 0);
	}
	CHECK(FS_HUD_FIELD_STATUS_MAX == 106);
	CHECK(FS_HudLayout_FieldIsStatus(FS_HUD_FIELD_FLT_TIME) == 1);
	/* Nothing outside 100..106 joins the family by accident — 14 is the
	 * barometric altitude, an ordinary element that happens to need no fix. */
	CHECK(FS_HudLayout_FieldIsStatus(99) == 0);
	CHECK(FS_HudLayout_FieldIsStatus(107) == 0);
	CHECK(FS_HudLayout_FieldIsStatus(FS_HUD_FIELD_BARO_ALT) == 0);
	CHECK(FS_HudLayout_FieldIsStatus(FS_HUD_FIELD_NONE) == 0);

	/* 9a. THE TOP LINE SWAPS AT TAKEOFF.
	 *
	 *     v0.0.40 shipped this as two conditions in the renderer: "a status
	 *     field blanks in flight" and "the clock blanks on the ground". The
	 *     clock IS a status field, so the pair cancelled and 106 was drawn in
	 *     NEITHER state — no clock, and no Designated Lane indicator, which is
	 *     drawn in its place. Nothing failed, because the renderer pulls in the
	 *     HAL and no host test can link it.
	 *
	 *     So the decision moved into the pure module, and this is the truth
	 *     table it owes: each of the two elements visible in exactly one state,
	 *     every ordinary field visible in both. Break either half and this
	 *     fails on the host, before a competitor finds it in the air. */
	CHECK(FS_HudLayout_FieldVisible(FS_HUD_FIELD_FLT_TIME, 1) == 1);
	CHECK(FS_HudLayout_FieldVisible(FS_HUD_FIELD_FLT_TIME, 0) == 0);
	for (uint8_t f = FS_HUD_FIELD_INFO; f < FS_HUD_FIELD_FLT_TIME; f++)
	{
		CHECK(FS_HudLayout_FieldVisible(f, 0) == 1);
		CHECK(FS_HudLayout_FieldVisible(f, 1) == 0);
	}
	/* An ordinary reading does not care whether the aircraft has left: the
	 * swap is the top strip's business and nothing else's. */
	CHECK(FS_HudLayout_FieldVisible(FS_HUD_FIELD_BARO_ALT, 0) == 1);
	CHECK(FS_HudLayout_FieldVisible(FS_HUD_FIELD_BARO_ALT, 1) == 1);
	CHECK(FS_HudLayout_FieldVisible(FS_HUD_FIELD_NAV_ARROW, 0) == 1);
	CHECK(FS_HudLayout_FieldVisible(FS_HUD_FIELD_NAV_ARROW, 1) == 1);

	/* 9b. Each piece lands on the status line's own small-font defaults, not on
	 *     the 64 px defaults of whatever data slot it happens to occupy — a
	 *     battery percentage at 64 px would fill the panel. */
	for (uint8_t f = FS_HUD_FIELD_AL_BATT; f <= FS_HUD_FIELD_STATUS_MAX; f++)
	{
		memset(&el, 0xFF, sizeof(el));
		FS_HudLayout_DefaultSlot(0, f, &el);
		CHECK(el.field == f);
		CHECK(el.x == 296 && el.y == 232 && el.font == 0);
		CHECK(el.show_units == 0);
		CHECK(el.units == FS_HUD_UNITS_METRIC && el.decimals == 0);
	}

	/* 10. AL_Units became a set of names, not a two-valued flag. Out of range
	 *     means METRIC, not the nearest end of the range: clamping 42 up to
	 *     `mi` would put a distance unit on a speed. These are the same
	 *     semantics config.c applies to the raw value before it ever reaches
	 *     the struct (the AL_Units branch of FS_Config_Read). */
	CHECK(FS_HUD_UNITS_MAX == 9);
	FS_HudLayout_Default(&l);
	for (uint8_t u = 0; u <= FS_HUD_UNITS_MAX; u++)
	{
		l.el[1].units = u;
		FS_HudLayout_ClampElement(&l.el[1]);
		CHECK(l.el[1].units == u);          /* every named unit survives */
	}
	l.el[1].units = FS_HUD_UNITS_MAX + 1;
	FS_HudLayout_ClampElement(&l.el[1]);
	CHECK(l.el[1].units == FS_HUD_UNITS_METRIC);
	l.el[1].units = 255;
	FS_HudLayout_ClampElement(&l.el[1]);
	CHECK(l.el[1].units == FS_HUD_UNITS_METRIC);

	/* 11. Backwards compatibility, the whole point of the release: a card that
	 *     exists in the field today has no AL_Units above 1, and the built-in
	 *     layout it falls back to must be untouched — save for the clock added
	 *     in v0.0.46, which is hidden on the ground. */
	FS_HudLayout_Default(&l);
	CHECK(l.count == 6);
	for (uint8_t i = 0; i < l.count; i++)
	{
		CHECK(l.el[i].units == FS_HUD_UNITS_METRIC);
		CHECK(l.el[i].show_units == 0);
		CHECK(l.el[i].color == FS_HUD_COLOR_DEFAULT);
	}
	CHECK(l.el[0].field == FS_HUD_FIELD_INFO);   /* field 100, unchanged */
	CHECK(l.el[0].x == 296 && l.el[0].y == 232 && l.el[0].font == 0);

	/* 11b. FS_HudLayout_EnsureFlightTime (v0.0.46): a card with a status line
	 *      and no clock gets the clock at the status line's spot, because 100
	 *      is hidden in flight and the strip would otherwise go blank. */
	{
		FS_HudLayout_t c;

		/* Added: 100 present, 106 absent. Copies everything from the FIRST
		 * 100, not the second, and appends at the end. */
		memset(&c, 0, sizeof(c));
		c.el[0] = (FS_HudElement_t){ FS_HUD_FIELD_HSPEED, 268, 208, 3, 0, 0, 0, 0 };
		c.el[1] = (FS_HudElement_t){ FS_HUD_FIELD_INFO,   280, 220, 6, 1, 2, 1, 0xC3 };
		c.el[2] = (FS_HudElement_t){ FS_HUD_FIELD_INFO,    10,  10, 0, 0, 0, 0, 0 };
		c.count = 3;
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 1);
		CHECK(c.count == 4);
		CHECK(c.el[3].field == FS_HUD_FIELD_FLT_TIME);
		CHECK(c.el[3].x == 280 && c.el[3].y == 220 && c.el[3].font == 6);
		CHECK(c.el[3].units == 1 && c.el[3].decimals == 2);
		CHECK(c.el[3].show_units == 1);
		CHECK(c.el[3].color == 0xC3);
		/* The elements already there are untouched. */
		CHECK(c.el[0].field == FS_HUD_FIELD_HSPEED && c.el[0].x == 268);
		CHECK(c.el[1].field == FS_HUD_FIELD_INFO && c.el[1].x == 280);
		CHECK(c.el[2].field == FS_HUD_FIELD_INFO && c.el[2].x == 10);
		/* Idempotent: a second call finds the 106 it just added. */
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 0);
		CHECK(c.count == 4);

		/* The pre-v0.0.46 template shape: data rows first, 100 last. */
		memset(&c, 0, sizeof(c));
		c.el[0] = (FS_HudElement_t){ FS_HUD_FIELD_HSPEED,   268, 208, 3, 0, 0, 0, 0 };
		c.el[1] = (FS_HudElement_t){ FS_HUD_FIELD_VSPEED,   134, 208, 3, 0, 0, 0, 0 };
		c.el[2] = (FS_HudElement_t){ FS_HUD_FIELD_GLIDE,    250, 147, 4, 0, 2, 0, 0 };
		c.el[3] = (FS_HudElement_t){ FS_HUD_FIELD_BARO_ALT, 250,  73, 4, 0, 0, 0, 0 };
		c.el[4] = (FS_HudElement_t){ FS_HUD_FIELD_INFO,     296, 232, 0, 0, 0, 0, 0 };
		c.count = 5;
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 1);
		CHECK(c.count == 6);
		CHECK(c.el[5].field == FS_HUD_FIELD_FLT_TIME);
		CHECK(c.el[5].x == 296 && c.el[5].y == 232 && c.el[5].font == 0);

		/* No-op: the card already places its own 106, wherever that is. */
		memset(&c, 0, sizeof(c));
		c.el[0] = (FS_HudElement_t){ FS_HUD_FIELD_INFO,     296, 232, 0, 0, 0, 0, 0 };
		c.el[1] = (FS_HudElement_t){ FS_HUD_FIELD_FLT_TIME, 150, 100, 2, 0, 0, 0, 0 };
		c.count = 2;
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 0);
		CHECK(c.count == 2);
		CHECK(c.el[1].x == 150 && c.el[1].y == 100 && c.el[1].font == 2);

		/* No-op: no 100. Split pieces only are left alone. */
		memset(&c, 0, sizeof(c));
		c.el[0] = (FS_HudElement_t){ FS_HUD_FIELD_AL_BATT, 296, 232, 0, 0, 0, 0, 0 };
		c.el[1] = (FS_HudElement_t){ FS_HUD_FIELD_SATS,    200, 232, 0, 0, 0, 0, 0 };
		c.el[2] = (FS_HudElement_t){ FS_HUD_FIELD_VERSION, 100, 232, 0, 0, 0, 0, 0 };
		c.el[3] = (FS_HudElement_t){ FS_HUD_FIELD_HSPEED,  268, 208, 3, 0, 0, 0, 0 };
		c.count = 4;
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 0);
		CHECK(c.count == 4);

		/* No-op: an empty layout. */
		memset(&c, 0, sizeof(c));
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 0);
		CHECK(c.count == 0);

		/* No-op: full. Nothing the wearer placed is pushed out. */
		memset(&c, 0, sizeof(c));
		c.el[0] = (FS_HudElement_t){ FS_HUD_FIELD_INFO, 296, 232, 0, 0, 0, 0, 0 };
		for (uint8_t i = 1; i < FS_HUD_MAX_ELEMENTS; i++)
			c.el[i] = (FS_HudElement_t){ FS_HUD_FIELD_HSPEED, 268, 208, 3, 0, 0, 0, 0 };
		c.count = FS_HUD_MAX_ELEMENTS;
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 0);
		CHECK(c.count == FS_HUD_MAX_ELEMENTS);
		for (uint8_t i = 0; i < FS_HUD_MAX_ELEMENTS; i++)
			CHECK(c.el[i].field != FS_HUD_FIELD_FLT_TIME);

		/* One short of full: the last free slot is used. */
		c.count = FS_HUD_MAX_ELEMENTS - 1;
		CHECK(FS_HudLayout_EnsureFlightTime(&c) == 1);
		CHECK(c.count == FS_HUD_MAX_ELEMENTS);
		CHECK(c.el[FS_HUD_MAX_ELEMENTS - 1].field == FS_HUD_FIELD_FLT_TIME);
		CHECK(c.el[FS_HUD_MAX_ELEMENTS - 1].x == 296);

		/* NULL is tolerated. */
		CHECK(FS_HudLayout_EnsureFlightTime(0) == 0);
	}

	/* 12. The unit as its own draw (v0.0.19). Font heights are what fontList
	 *     reported off the hardware; the advances are upper-bound estimates, and
	 *     what the tests can pin down is the PROPERTY that matters — an advance
	 *     is never smaller than a plausible glyph, and never wider than the
	 *     font is tall. */
	CHECK(FS_HudLayout_FontHeight(0) == 24);
	CHECK(FS_HudLayout_FontHeight(1) == 24);
	CHECK(FS_HudLayout_FontHeight(2) == 38);
	CHECK(FS_HudLayout_FontHeight(3) == 64);
	CHECK(FS_HudLayout_FontHeight(4) == 75);
	CHECK(FS_HudLayout_FontHeight(5) == 82);
	CHECK(FS_HudLayout_FontHeight(6) == 32);
	CHECK(FS_HudLayout_FontHeight(7) == 48);
	/* Out of range is clamped, not read off the end of the table. */
	CHECK(FS_HudLayout_FontHeight(99) == FS_HudLayout_FontHeight(FS_HUD_MAX_FONT));
	CHECK(FS_HudLayout_FontAdvance(99) == FS_HudLayout_FontAdvance(FS_HUD_MAX_FONT));
	for (uint8_t f = 0; f <= FS_HUD_MAX_FONT; f++)
	{
		uint8_t h = FS_HudLayout_FontHeight(f);
		uint8_t a = FS_HudLayout_FontAdvance(f);
		CHECK(a >= h / 2);            /* not so narrow it under-estimates */
		CHECK(a <= h);                /* not so wide it is nonsense       */
		/* A taller font never advances less than a shorter one. */
		if (f > 0)
			CHECK((FS_HudLayout_FontHeight(f) >= FS_HudLayout_FontHeight(f - 1))
			      == (FS_HudLayout_FontAdvance(f) >= FS_HudLayout_FontAdvance(f - 1)));
	}

	/* 12b. The reservation is a function of quantity, unit and precision only —
	 *      never of the live reading. Sign column + integer digits + point. */
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, 0) == 4);
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, 1) == 6);
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, 3) == 8);
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_ALTITUDE, FS_HUD_UNITS_M,  0) == 5);
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_ALTITUDE, FS_HUD_UNITS_FT, 0) == 6);
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_DISTANCE, FS_HUD_UNITS_M,  0) == 6);
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_DISTANCE, FS_HUD_UNITS_KM, 0) == 4);
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_ANGLE, FS_HUD_UNITS_METRIC, 0) == 4);
	/* Unitless: nothing to reserve, because nothing is drawn beside it. */
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_NONE, FS_HUD_UNITS_METRIC, 0) == 0);
	/* A unit that does not fit the quantity reserves what it will be DRAWN in:
	 *  km on a speed renders as km/h, so it reserves a speed's digits. */
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KM, 0)
	      == FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, 0));
	/* Out-of-range precision is folded like everywhere else, not trusted. */
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, -2)
	      == FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, 0));
	CHECK(FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, 9)
	      == FS_HudLayout_ValueChars(FS_HUD_QTY_SPEED, FS_HUD_UNITS_KMH, 3));

	/* 12c. AL_Unit_Show OFF draws nothing extra — for every field, font and
	 *      quantity there is. This is the v0.0.18 output, unchanged. */
	FS_HudUnitDraw_t u;
	FS_HudElement_t ue;
	static const FS_HudQuantity_t all_qty[] = {
		FS_HUD_QTY_SPEED, FS_HUD_QTY_DISTANCE, FS_HUD_QTY_ALTITUDE,
		FS_HUD_QTY_ANGLE, FS_HUD_QTY_NONE
	};
	for (unsigned q = 0; q < sizeof(all_qty)/sizeof(all_qty[0]); q++)
		for (uint8_t f = 0; f <= FS_HUD_MAX_FONT; f++)
		{
			memset(&ue, 0, sizeof(ue));
			ue.field = FS_HUD_FIELD_HSPEED;
			ue.font  = f;
			ue.show_units = 0;
			CHECK(FS_HudLayout_UnitDraw(&ue, all_qty[q], 268, 208, &u) == 0);
		}

	/* 12d. With the flag on, the unit is a font-0 draw, bottom-aligned with the
	 *      value and one gap past the reserved box — toward SMALLER x, because
	 *      the panel mirrors X and a string grows that way from its anchor. */
	memset(&ue, 0, sizeof(ue));
	ue.field      = FS_HUD_FIELD_HSPEED;
	ue.x          = 268;
	ue.y          = 208;
	ue.font       = 3;                    /* 64 px */
	ue.units      = FS_HUD_UNITS_KMH;
	ue.decimals   = 0;
	ue.show_units = 1;
	CHECK(FS_HudLayout_UnitDraw(&ue, FS_HUD_QTY_SPEED, 268, 208, &u) == 1);
	CHECK(u.font == FS_HUD_UNIT_FONT);
	CHECK(strcmp(u.text, "km/h") == 0);
	/* 4 reserved chars * 40 px + 5 px gap, subtracted from the value's x. */
	CHECK(u.x == 268 - 4 * FS_HudLayout_FontAdvance(3) - FS_HUD_UNIT_GAP);
	CHECK(u.x < 268);
	/* Bottom-aligned: 24 px glyphs hanging from an anchor 40 px lower share the
	 * bottom edge with 64 px glyphs hanging from 208. */
	CHECK(u.y == 208 - (64 - 24));

	/* The unit never lands inside the box reserved for the value. */
	CHECK(u.x + (int16_t)FS_HUD_UNIT_GAP
	      <= 268 - 4 * (int16_t)FS_HudLayout_FontAdvance(3));

	/* Same font on both: no vertical shift at all. */
	ue.font = FS_HUD_UNIT_FONT;
	CHECK(FS_HudLayout_UnitDraw(&ue, FS_HUD_QTY_SPEED, 268, 208, &u) == 1);
	CHECK(u.y == 208);

	/* 12e. Nothing is drawn for a unitless quantity, an empty slot, or any of
	 *      the status family — where the flag means the PREFIX instead, inside
	 *      the value's own string, and a second txt would be a stray "km/h"
	 *      next to a battery percentage. */
	ue.font = 4;
	CHECK(FS_HudLayout_UnitDraw(&ue, FS_HUD_QTY_NONE, 250, 147, &u) == 0);
	ue.field = FS_HUD_FIELD_NONE;
	CHECK(FS_HudLayout_UnitDraw(&ue, FS_HUD_QTY_SPEED, 250, 147, &u) == 0);
	for (uint8_t f = FS_HUD_FIELD_INFO; f <= FS_HUD_FIELD_STATUS_MAX; f++)
	{
		ue.field = f;
		CHECK(FS_HudLayout_UnitDraw(&ue, FS_HUD_QTY_SPEED, 296, 232, &u) == 0);
		CHECK(FS_HudLayout_UnitDraw(&ue, FS_HUD_QTY_ALTITUDE, 296, 232, &u) == 0);
	}
	CHECK(FS_HudLayout_UnitDraw(0, FS_HUD_QTY_SPEED, 296, 232, &u) == 0);

	/* 12f. Whatever the element asks for, the unit lands ON the panel. */
	for (uint8_t f = 0; f <= FS_HUD_MAX_FONT; f++)
		for (uint8_t un = 0; un <= FS_HUD_UNITS_MAX; un++)
			for (int8_t d = 0; d <= 3; d++)
				for (unsigned q = 0; q < sizeof(all_qty)/sizeof(all_qty[0]); q++)
				{
					memset(&ue, 0, sizeof(ue));
					ue.field      = FS_HUD_FIELD_BARO_ALT;
					ue.font       = f;
					ue.units      = un;
					ue.decimals   = d;
					ue.show_units = 1;
					if (!FS_HudLayout_UnitDraw(&ue, all_qty[q], 303, 255, &u))
						continue;
					CHECK(u.x >= 0 && u.x < FS_HUD_PANEL_W);
					CHECK(u.y >= 0 && u.y < FS_HUD_PANEL_H);
					CHECK(u.font == FS_HUD_UNIT_FONT);
					CHECK(u.text[0] != '\0');
				}

	/* 12g. The frame budget the renderer sizes AL_FRAME_MAX_PKTS against: every
	 *      element can now cost TWO packets, and the frame still has to close
	 *      with its holdFlush(FLUSH) — a dropped FLUSH leaves the glasses held
	 *      and the HUD frozen with the link up. */
	CHECK(FS_HUD_MAX_ELEMENTS * 2 + 3 <= 24);

	printf("%d checks, %d failures\n", g_checks, g_fail);
	return g_fail ? 1 : 0;
}
