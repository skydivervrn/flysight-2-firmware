/***************************************************************************
**  "Nothing changes for a layout with no colour in it", checked against what
**  the firmware sent BEFORE per-field colour existed.
**
**  fixtures/mode0_golden.h is every packet HUD 0.0.48 — the last release
**  without AL_Color — handed to the radio over the scenarios below. It was
**  written by this same file, compiled with -DGOLDEN_DUMP against the 0.0.48
**  sources, so the reference is the old renderer's output and not today's
**  code's opinion of it. The run then replays the scenarios
**    - with no colour, on a grey display and on a colour one;
**    - with a colour on EVERY element, on a grey display;
**  and all three have to reproduce that stream byte for byte.
**
**  Regenerating the fixture is only right when the HUD is MEANT to draw
**  something different for everybody. From Tests/:
**    make mode0_golden_dump && ./mode0_golden_dump > new.h
**    mv new.h fixtures/mode0_golden.h
**
**  HUD_VERSION is pinned by the Makefile for this binary: the status line
**  carries it, and a version bump is not a change of drawing.
****************************************************************************/
#include <stdio.h>
#include <string.h>

#include "activelook_mode0.h"
#include "activelook_client.h"   /* mock */
#include "app_common.h"          /* mock */
#include "activelook_proto.h"
#include "baro.h"
#include "comp_corridor.h"
#include "config.h"
#include "engo_bind.h"
#include "flight_detect.h"
#include "gnss.h"
#include "vbat.h"

#ifndef GOLDEN_DUMP
#include "fixtures/mode0_golden.h"
#endif

/* ---------------- device-state mocks ---------------- */
static uint32_t         g_tick;
static FS_Config_Data_t g_cfg;
static FS_GNSS_Data_t   g_gnss;
static FS_VBAT_Data_t   g_vbat;
static FS_Baro_Data_t   g_baro;
static bool             g_inFlight;
static uint32_t         g_flightSec;

uint32_t HAL_GetTick(void) { return g_tick; }
const FS_Config_Data_t *FS_Config_Get(void) { return &g_cfg; }
const FS_GNSS_Data_t   *FS_GNSS_GetData(void) { return &g_gnss; }
bool     FS_GNSS_IsStale(void) { return false; }
uint32_t FS_GNSS_MsSinceUpdate(void) { return 0; }
const FS_VBAT_Data_t   *FS_VBAT_GetData(void) { return &g_vbat; }
const FS_Baro_Data_t   *FS_Baro_GetData(void) { return &g_baro; }
void FS_EngoBind_LogLinkedOnce(void) { }
bool FS_FlightDetect_InFlight(void) { return g_inFlight; }
bool FS_FlightDetect_ElapsedSec(uint32_t *out)
{
	if (!g_inFlight) return false;
	*out = g_flightSec;
	return true;
}
void FS_Log_WriteEventAsync(const char *format, ...) { (void)format; }

/* ---------------- radio mock: every packet, as a line of hex ------------- */
#define MAX_LINES 1200
static char g_line[MAX_LINES][170];
static int  g_lineN;

tBleStatus FS_ActiveLook_Client_WriteWithoutResp(const uint8_t *data, uint16_t length)
{
	if (g_lineN < MAX_LINES && length <= 80) {
		char *p = g_line[g_lineN++];
		for (uint16_t i = 0; i < length; i++)
			p += sprintf(p, "%02X", data[i]);
	}
	return BLE_STATUS_SUCCESS;
}
bool    FS_ActiveLook_Client_CanSend(void) { return true; }
uint8_t FS_ActiveLook_Client_GetBatteryLevel(void) { return 80; }

/* Nothing in 0.0.48 calls this; the dump carries it so that it also builds
 * against sources that do. */
static bool g_colorDisplay;
bool FS_ActiveLook_Client_IsColorDisplay(void) { return g_colorDisplay; }

/* Set by the replay that paints every element; the dump never sees it. */
static int g_paintAll;

/* ---------------- scenarios ---------------- */
static void add(uint8_t field, int16_t x, int16_t y, uint8_t font,
                uint8_t units, int8_t dec, uint8_t show)
{
	FS_HudElement_t *el = &g_cfg.al_layout.el[g_cfg.al_layout.count++];
	memset(el, 0, sizeof(*el));
	el->field = field;  el->x = x;  el->y = y;  el->font = font;
	el->units = units;  el->decimals = dec;  el->show_units = show;
	g_cfg.al_layout_valid = 1;
}

static void world(void)
{
	memset(&g_cfg, 0, sizeof(g_cfg));
	memset(&g_gnss, 0, sizeof(g_gnss));
	memset(&g_baro, 0, sizeof(g_baro));
	g_vbat.voltage = 4000;
	g_cfg.al_rate  = 250;
	g_cfg.max_dist = 10000;
	g_tick = 1000;
	g_inFlight = false;
	g_flightSec = 0;
	FS_CompCorridor_Init();
	FS_ActiveLook_Mode0_ResetBaroRef();
}

static void baro(int32_t pa100)
{
	g_baro.pressure = pa100;
	FS_ActiveLook_Mode0_BaroSample(pa100);
}

static void fix(int32_t lat, int32_t lon, int32_t headingDeg, int32_t velD, int32_t gSpeed)
{
	g_gnss.gpsFix  = 3;
	g_gnss.numSV   = 14;
	g_gnss.lat     = lat;
	g_gnss.lon     = lon;
	g_gnss.heading = headingDeg * 100000;
	g_gnss.velD    = velD;
	g_gnss.gSpeed  = gSpeed;
	g_gnss.speed   = gSpeed + 700;
	g_gnss.hMSL    = 2000000;
}

static void begin(void)
{
	if (g_paintAll) {
#ifndef GOLDEN_DUMP
		for (int i = 0; i < g_cfg.al_layout.count; i++)
			g_cfg.al_layout.el[i].color = (uint8_t)(0x3C + i);
#endif
	}
	FS_ActiveLook_Mode0_Init();
}

static void ticks(int n)
{
	while (n-- > 0) {
		g_tick += g_cfg.al_rate;
		baro(g_baro.pressure);
		FS_ActiveLook_Mode0_Update();
	}
}

/* An exit, fed at 5 Hz: the Validation Window opens nine seconds after the
 * descent reaches 10 m/s, flying north from lat 0. */
static void open_window(void)
{
	for (int i = 0; i <= 60; i++) {
		g_gnss.iTOW = 100000u + 200u * (uint32_t)i;
		fix(0, 0, 0, 30000, 3000);
		FS_CompCorridor_Update(&g_gnss);
	}
}

static void at_offset(int32_t lon)
{
	g_gnss.iTOW += 200u;
	fix(100000, lon, 0, 30000, 3000);
	FS_CompCorridor_Update(&g_gnss);
}

static void run_scenarios(void)
{
	/* 1. The built-in layout: on the ground, no fix; a fix; then in flight. */
	world();
	baro(10132500);
	begin();
	ticks(2);
	fix(0, 0, 90, 12500, 4100);
	ticks(6);
	g_inFlight = true;  g_flightSec = 72;
	baro(8987600);
	ticks(3);

	/* 2. Units drawn beside values, and the split status pieces. */
	world();
	baro(10132500);
	add(FS_HUD_FIELD_HSPEED,   268, 208, 3, FS_HUD_UNITS_KMH, 0, 1);
	add(FS_HUD_FIELD_VSPEED,   134, 208, 3, FS_HUD_UNITS_MS,  1, 1);
	add(FS_HUD_FIELD_GLIDE,    250, 147, 4, 0, 2, 1);
	add(FS_HUD_FIELD_BARO_ALT, 250,  73, 4, FS_HUD_UNITS_FT, 0, 1);
	add(FS_HUD_FIELD_AL_BATT,  296, 232, 0, 0, 0, 1);
	add(FS_HUD_FIELD_SATS,     200, 232, 0, 0, 0, 0);
	add(FS_HUD_FIELD_VERSION,  120, 232, 0, 0, 0, 0);
	add(FS_HUD_FIELD_FD_MARK,   20, 232, 0, 0, 0, 0);
	g_cfg.al_layout.shift_x = 7;
	g_cfg.al_layout.shift_y = -5;
	begin();
	ticks(1);
	fix(0, 0, 45, 22500, 5200);
	ticks(2);

	/* 3. The arrow: no destination, no fix, pointing — two of them, with a
	 *    status line that gains the derived clock in flight. */
	world();
	baro(10132500);
	add(FS_HUD_FIELD_NAV_ARROW, 250, 160, 5, FS_HUD_UNITS_M, 0, 1);
	add(FS_HUD_FIELD_HSPEED,    150, 100, 2, 0, 0, 0);
	add(FS_HUD_FIELD_NAV_ARROW, 120, 160, 3, FS_HUD_UNITS_KM, 1, 1);
	add(FS_HUD_FIELD_INFO,      296, 232, 0, 0, 0, 0);
	begin();
	ticks(1);
	g_cfg.lat = 100000;  g_cfg.lon = 100000;
	ticks(1);
	fix(0, 0, 10, 5000, 1500);
	ticks(2);
	fix(20000, 0, 100, 5000, 1500);
	ticks(1);
	g_inFlight = true;  g_flightSec = 5;
	ticks(2);

	/* 4. The competition lane: clock, rungs, the solid block, the blink, and
	 *    the bare centre bar — beside an arrow and a number. */
	world();
	baro(10132500);
	g_cfg.hud_mode = 1;
	g_cfg.comp_lat = 1000000;  g_cfg.comp_lon = 0;
	g_cfg.lat      = 1000000;  g_cfg.lon      = 0;
	add(FS_HUD_FIELD_HSPEED,    268, 160, 3, 0, 0, 0);
	add(FS_HUD_FIELD_FLT_TIME,  296, 232, 0, 0, 0, 0);
	add(FS_HUD_FIELD_NAV_ARROW, 120, 160, 3, FS_HUD_UNITS_M, 0, 1);
	begin();
	g_inFlight = true;  g_flightSec = 30;
	ticks(1);
	open_window();
	at_offset(10000);   ticks(2);     /* ~110 m right: rungs   */
	at_offset(-20000);  ticks(1);     /* ~220 m left           */
	at_offset(33000);   ticks(2);     /* ~370 m: solid         */
	at_offset(50000);   ticks(5);     /* ~560 m: solid, blinks */
	g_gnss.gpsFix = 0;  ticks(1);     /* lost: centre bar only */
}

#ifdef GOLDEN_DUMP
int main(void)
{
	run_scenarios();
	printf("/* GENERATED by test_mode0_golden.c (-DGOLDEN_DUMP) from the HUD 0.0.48\n"
	       " * renderer. One packet per line, in send order. Do not edit by hand. */\n"
	       "static const char *const g_golden[] =\n{\n");
	for (int i = 0; i < g_lineN; i++) printf("\t\"%s\",\n", g_line[i]);
	printf("};\n");
	return 0;
}
#else
static int g_checks, g_fail;

static void replay(const char *what, bool colorDisplay, int paintAll)
{
	const int want = (int)(sizeof(g_golden) / sizeof(g_golden[0]));

	g_lineN = 0;
	g_colorDisplay = colorDisplay;
	g_paintAll = paintAll;
	run_scenarios();

	g_checks++;
	if (g_lineN != want) {
		g_fail++;
		printf("FAIL %s: %d packets, 0.0.48 sent %d\n", what, g_lineN, want);
	}
	for (int i = 0; i < want && i < g_lineN; i++) {
		g_checks++;
		if (strcmp(g_line[i], g_golden[i]) != 0) {
			g_fail++;
			printf("FAIL %s: packet %d\n  0.0.48 %s\n  now    %s\n",
			       what, i, g_golden[i], g_line[i]);
			return;   /* one difference tells the story */
		}
	}
}

int main(void)
{
	replay("no colour, grey display",      false, 0);
	replay("no colour, colour display",    true,  0);
	replay("every element coloured, grey", false, 1);

	/* And the harness itself can fail: the same paint on a colour display must
	 * NOT come out as the 0.0.48 stream, or the three above prove nothing. */
	g_lineN = 0;
	g_colorDisplay = true;
	g_paintAll = 1;
	run_scenarios();
	int same = 1;
	for (int i = 0; i < g_lineN && same; i++)
		if (i >= (int)(sizeof(g_golden) / sizeof(g_golden[0]))
		    || strcmp(g_line[i], g_golden[i]) != 0) same = 0;
	g_checks++;
	if (same) { g_fail++; printf("FAIL: colour changed nothing at all\n"); }

	printf("mode0_golden: %d checks, %d failures\n", g_checks, g_fail);
	return g_fail ? 1 : 0;
}
#endif
