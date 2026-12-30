/***************************************************************************
**  Host tests for the glasses' GATT client, STM32_WPAN/App/activelook_client.c,
**  under the real HUD state machine, FlySight/activelook.c.
**
**  WHY THIS EXISTS
**  Since 0.0.49 the client asks the glasses what display they have. The link
**  setup is the most fragile part of this firmware, so what matters is less
**  that the question gets answered than that asking it can cost nothing. Here
**  the test plays the glasses: every aci_* call lands in a script that answers
**  it, refuses it, or stays silent, and whatever it does
**    - "ENGO link ready" comes after exactly the procedures it always took;
**    - the HUD draws on every tick after that;
**    - two GATT procedures are never open at once;
**    - EVENT.CSV gets one "ENGO display:" line for the connection, if the
**      layout has a colour;
**    - a layout with no colour in it puts nothing new on the link, and no line;
**    - the display is colour only if the glasses said so on THIS link.
****************************************************************************/
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "activelook.h"          /* real */
#include "activelook_client.h"   /* real */
#include "activelook_mode0.h"
#include "app_common.h"          /* mock */
#include "ble.h"                 /* mock over the real event structures */
#include "app_ble.h"             /* mock */
#include "config.h"              /* mock */
#include "engo_bind.h"
#include "log.h"                 /* mock */

static int g_checks = 0, g_fail = 0;
static const char *g_case = "";
#define CHECK(cond) do { \
	g_checks++; \
	if (!(cond)) { g_fail++; printf("FAIL [%s] line %d: %s\n", g_case, __LINE__, #cond); } \
} while (0)

#define CONN     0x0801
#define H_BAT    0x0022
#define H_BATCC  0x0023
#define H_HWREV  0x0034

/* ---------------- scheduler, timer, clock ---------------- */
static void   (*g_task)(void);
static int      g_taskPending;
static void   (*g_timerCb)(void);
static int      g_timerArmed;
static uint32_t g_timerTicks;
static uint32_t g_now;

uint32_t HAL_GetTick(void) { return g_now; }
void UTIL_SEQ_RegTask(uint32_t m, uint32_t f, void (*task)(void)) { (void)m; (void)f; g_task = task; }
void UTIL_SEQ_SetTask(uint32_t m, uint32_t p)
{
	(void)p;
	if (m == (1u << CFG_TASK_FS_ACTIVELOOK_ID)) g_taskPending = 1;
}
void HW_TS_Create(uint32_t p, uint8_t *id, HW_TS_Mode_t mode, HW_TS_pTimerCb_t cb)
{ (void)p; (void)mode; *id = 7; g_timerCb = cb; }
void HW_TS_Start(uint8_t id, uint32_t ticks) { (void)id; g_timerArmed = 1; g_timerTicks = ticks; }
void HW_TS_Stop(uint8_t id)   { (void)id; g_timerArmed = 0; }
void HW_TS_Delete(uint8_t id) { (void)id; g_timerArmed = 0; }

static void pump(void)
{
	for (int i = 0; g_taskPending && i < 100; i++) { g_taskPending = 0; g_task(); }
}

/* ---------------- config, binding, renderer ---------------- */
static FS_Config_Data_t g_cfg = { .al_mode = 1, .al_rate = 250 };
const FS_Config_Data_t *FS_Config_Get(void) { return &g_cfg; }
bool FS_EngoBind_IsBound(void) { return true; }
void APP_BLE_Engo_TerminateRefused(uint8_t s) { (void)s; }

static int g_frames;
static bool g_wantsColor = true;     /* the layout has a coloured element */
bool FS_ActiveLook_Mode0_WantsColor(void) { return g_wantsColor; }
void FS_ActiveLook_Mode0_Init(void) { }
void FS_ActiveLook_Mode0_Update(void)
{
	static const uint8_t pkt[5] = { 0xFF, 0x01, 0x00, 0x05, 0xAA };
	if (FS_ActiveLook_Client_WriteWithoutResp(pkt, sizeof(pkt)) == BLE_STATUS_SUCCESS)
		g_frames++;
}
FS_ActiveLook_SetupStatus_t FS_ActiveLook_Mode0_Setup(void) { return FS_AL_SETUP_DONE; }
void FS_ActiveLook_Mode0_ResetBaroRef(void) { }
const char *FS_ActiveLook_Mode0_HudVersion(void) { return "test"; }
bool FS_ActiveLook_Mode0_HasPendingFrame(void) { return false; }
bool FS_ActiveLook_Mode0_DrainFrame(void) { return true; }

/* ---------------- log ---------------- */
static char g_log[40][96];
static int  g_logN;
static bool g_slotFree = true;
bool FS_Log_EventSlotFree(void) { return g_slotFree; }
void FS_Log_WriteEventAsync(const char *format, ...)
{
	va_list ap;
	if (g_logN >= 40) return;
	va_start(ap, format);
	vsnprintf(g_log[g_logN++], sizeof(g_log[0]), format, ap);
	va_end(ap);
}
static int log_count(const char *prefix)
{
	int n = 0;
	for (int i = 0; i < g_logN; i++)
		if (strncmp(g_log[i], prefix, strlen(prefix)) == 0) n++;
	return n;
}
static int logged(const char *line)
{
	for (int i = 0; i < g_logN; i++)
		if (strcmp(g_log[i], line) == 0) return 1;
	return 0;
}

/* ---------------- the glasses ---------------- */
typedef enum { P_NONE, P_MTU, P_SVC, P_CHARS, P_DESC, P_READ, P_CCCD } Proc_t;
static struct { Proc_t kind; uint16_t handle; } g_open;   /* procedure in flight */
static char g_trace[400];       /* everything started, in order */
static int  g_terminates;
static bool g_wwrDead;          /* GATT channel closed: every write fails */

/* What this pair of glasses is like. */
static const char *g_hw;        /* 0x2A27; NULL = characteristic missing */
static int  g_hwLen;            /* -1 = strlen */
static bool g_hasDis, g_hasBattery;
static bool g_muteChars, g_muteRead;            /* never answers */
static bool g_noValue;                          /* completes with no value */
static uint8_t g_charsErr, g_readErr;           /* completes with an error */
static int  g_refuse;                           /* refuse the next n display commands */

static tBleStatus start(Proc_t kind, uint16_t handle, const char *name)
{
	const bool display = (kind == P_CHARS && handle == 0x30)
	                  || (kind == P_READ && handle == H_HWREV);
	if (display && g_refuse > 0) { g_refuse--; return BLE_STATUS_BUSY; }

	CHECK(g_open.kind == P_NONE);       /* one procedure at a time, always */
	if (g_open.kind != P_NONE) return BLE_STATUS_BUSY;
	g_open.kind = kind;
	g_open.handle = handle;
	strcat(g_trace, name);
	strcat(g_trace, " ");
	return BLE_STATUS_SUCCESS;
}

tBleStatus aci_gatt_exchange_config(uint16_t c) { (void)c; return start(P_MTU, 0, "mtu"); }
tBleStatus aci_gatt_disc_all_primary_services(uint16_t c) { (void)c; return start(P_SVC, 0, "svc"); }
tBleStatus aci_gatt_disc_all_char_of_service(uint16_t c, uint16_t s, uint16_t e)
{
	(void)c; (void)e;
	return start(P_CHARS, s, s == 0x10 ? "chars:al" : s == 0x20 ? "chars:bat" : "chars:dis");
}
tBleStatus aci_gatt_disc_all_char_desc(uint16_t c, uint16_t s, uint16_t e)
{ (void)c; (void)e; return start(P_DESC, s, "desc"); }
tBleStatus aci_gatt_read_char_value(uint16_t c, uint16_t h)
{ (void)c; return start(P_READ, h, h == H_BAT ? "read:bat" : "read:hw"); }
tBleStatus aci_gatt_write_char_desc(uint16_t c, uint16_t h, uint8_t n, const uint8_t *v)
{ (void)c; (void)n; (void)v; return start(P_CCCD, h, h == H_BATCC ? "cccd:bat" : "cccd"); }
tBleStatus aci_gatt_write_without_resp(uint16_t c, uint16_t h, uint8_t n, const uint8_t *v)
{ (void)c; (void)h; (void)n; (void)v; return g_wwrDead ? BLE_STATUS_FAILED : BLE_STATUS_SUCCESS; }
tBleStatus aci_gap_terminate(uint16_t c, uint8_t r)
{ (void)c; (void)r; g_terminates++; return BLE_STATUS_SUCCESS; }

/* ---------------- events, in the stack's own structures ---------------- */
static union { uint8_t raw[300]; uint32_t align; } g_evt;
static uint8_t *evt(uint16_t ecode)
{
	memset(&g_evt, 0, sizeof(g_evt));
	((evt_blecore_aci *)g_evt.raw)->ecode = ecode;
	return ((evt_blecore_aci *)g_evt.raw)->data;
}
static void fire(void) { FS_ActiveLook_Client_EventHandler(g_evt.raw, 0); }

static void complete(uint8_t err)
{
	g_open.kind = P_NONE;
	aci_gatt_proc_complete_event_rp0 *pc =
		(aci_gatt_proc_complete_event_rp0 *)evt(ACI_GATT_PROC_COMPLETE_VSEVT_CODE);
	pc->Connection_Handle = CONN;
	pc->Error_Code = err;
	fire();
}

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void service16(uint16_t s, uint16_t e, uint16_t uuid)
{
	aci_att_read_by_group_type_resp_event_rp0 *r =
		(aci_att_read_by_group_type_resp_event_rp0 *)evt(ACI_ATT_READ_BY_GROUP_TYPE_RESP_VSEVT_CODE);
	r->Connection_Handle = CONN;
	r->Attribute_Data_Length = 6;
	r->Data_Length = 6;
	put16(&r->Attribute_Data_List[0], s);
	put16(&r->Attribute_Data_List[2], e);
	put16(&r->Attribute_Data_List[4], uuid);
	fire();
}

static const uint8_t UUID_TAIL[15] = { 0x5C, 0x49, 0xD2, 0x04, 0xA3, 0x40, 0x71,
	0xA0, 0xB5, 0x35, 0x85, 0x3E, 0xB0, 0x83, 0x07 };

static void service_al(void)
{
	aci_att_read_by_group_type_resp_event_rp0 *r =
		(aci_att_read_by_group_type_resp_event_rp0 *)evt(ACI_ATT_READ_BY_GROUP_TYPE_RESP_VSEVT_CODE);
	r->Connection_Handle = CONN;
	r->Attribute_Data_Length = 20;
	r->Data_Length = 20;
	put16(&r->Attribute_Data_List[0], 0x10);
	put16(&r->Attribute_Data_List[2], 0x1F);
	r->Attribute_Data_List[4] = 0xB7;
	memcpy(&r->Attribute_Data_List[5], UUID_TAIL, 15);
	fire();
}

static void char_al(uint8_t first, uint16_t handle)
{
	aci_att_read_by_type_resp_event_rp0 *r =
		(aci_att_read_by_type_resp_event_rp0 *)evt(ACI_ATT_READ_BY_TYPE_RESP_VSEVT_CODE);
	r->Connection_Handle = CONN;
	r->Handle_Value_Pair_Length = 21;
	r->Data_Length = 21;
	put16(&r->Handle_Value_Pair_Data[0], (uint16_t)(handle - 1));
	put16(&r->Handle_Value_Pair_Data[3], handle);
	r->Handle_Value_Pair_Data[5] = first;
	memcpy(&r->Handle_Value_Pair_Data[6], UUID_TAIL, 15);
	fire();
}

static void chars16(const uint16_t (*list)[2], int n)
{
	aci_att_read_by_type_resp_event_rp0 *r =
		(aci_att_read_by_type_resp_event_rp0 *)evt(ACI_ATT_READ_BY_TYPE_RESP_VSEVT_CODE);
	r->Connection_Handle = CONN;
	r->Handle_Value_Pair_Length = 7;
	r->Data_Length = (uint8_t)(7 * n);
	for (int i = 0; i < n; i++) {
		put16(&r->Handle_Value_Pair_Data[7 * i], (uint16_t)(list[i][0] - 1));
		put16(&r->Handle_Value_Pair_Data[7 * i + 3], list[i][0]);
		put16(&r->Handle_Value_Pair_Data[7 * i + 5], list[i][1]);
	}
	fire();
}

static void value(const char *v, int len)
{
	aci_att_read_resp_event_rp0 *r =
		(aci_att_read_resp_event_rp0 *)evt(ACI_ATT_READ_RESP_VSEVT_CODE);
	r->Connection_Handle = CONN;
	r->Event_Data_Length = (uint8_t)len;
	memcpy(r->Attribute_Value, v, (size_t)len);
	fire();
}

/* Answer the procedure in flight. Returns 0 when there is none, or when these
 * glasses keep silent about it. */
static int answer(void)
{
	switch (g_open.kind)
	{
	case P_NONE: return 0;
	case P_MTU:
	case P_CCCD:
		break;
	case P_SVC:
		service_al();
		if (g_hasBattery) service16(0x20, 0x2F, BATTERY_SERVICE_UUID);
		if (g_hasDis)     service16(0x30, 0x3F, DEVICE_INFORMATION_SERVICE_UUID);
		break;
	case P_CHARS:
		if (g_open.handle == 0x10) {
			char_al(0xBA, 0x12); char_al(0xB8, 0x14); char_al(0xB9, 0x17);
		} else if (g_open.handle == 0x20) {
			static const uint16_t bat[1][2] = { { H_BAT, BATTERY_LEVEL_CHAR_UUID } };
			chars16(bat, 1);
		} else {
			/* Manufacturer, hardware, firmware — over two responses. */
			static const uint16_t a[2][2] = { { 0x32, 0x2A29 }, { H_HWREV, 0x2A27 } };
			static const uint16_t b[1][2] = { { 0x36, 0x2A26 } };
			if (g_muteChars) return 0;
			if (g_charsErr) { complete(g_charsErr); return 1; }
			chars16(a, g_hw ? 2 : 1);
			chars16(b, 1);
		}
		break;
	case P_DESC: {
		aci_att_find_info_resp_event_rp0 *r =
			(aci_att_find_info_resp_event_rp0 *)evt(ACI_ATT_FIND_INFO_RESP_VSEVT_CODE);
		r->Connection_Handle = CONN;
		r->Format = 1;
		r->Event_Data_Length = 5;
		put16(&r->Handle_UUID_Pair[0], (uint16_t)(g_open.handle + 1));
		put16(&r->Handle_UUID_Pair[2], 0x2902);
		fire();
		break;
	}
	case P_READ:
		if (g_open.handle == H_BAT) { value("\x50", 1); break; }
		if (g_muteRead) return 0;
		if (g_readErr) { complete(g_readErr); return 1; }
		if (!g_noValue) value(g_hw, g_hwLen >= 0 ? g_hwLen : (int)strlen(g_hw));
		break;
	}
	complete(0);
	return 1;
}

/* ---------------- one session ---------------- */
#define SETUP_TRACE  "mtu svc chars:al chars:bat desc cccd:bat read:bat " \
                     "desc cccd desc cccd "

static void good_glasses(void)
{
	g_hw = "ALK03-MDP08ACRG";
	g_hwLen = -1;
	g_hasDis = g_hasBattery = true;
	g_muteChars = g_muteRead = g_noValue = false;
	g_charsErr = g_readErr = 0;
	g_refuse = 0;
	g_slotFree = true;
}

static void enter_active(const char *name)
{
	g_case = name;
	g_task = NULL; g_taskPending = 0; g_timerArmed = 0;
	good_glasses();
	FS_ActiveLook_Client_Init();
	FS_ActiveLook_Init();
}

/* Connect and run the setup to "link ready", which must take exactly the
 * procedures 0.0.48 took, whatever these glasses are like. */
static void connect(void)
{
	g_open.kind = P_NONE;
	g_trace[0] = '\0';
	g_logN = 0; g_terminates = 0; g_frames = 0; g_wwrDead = false;

	FS_ActiveLook_OnDiscoveryStart();
	FS_ActiveLook_Client_StartDiscovery(CONN);
	while (!log_count("ENGO link ready") && answer()) pump();

	CHECK(log_count("ENGO link ready") == 1);
	char want[200];
	strcpy(want, g_hasBattery ? SETUP_TRACE "cccd:bat "
	                          : "mtu svc chars:al desc cccd desc cccd ");
	CHECK(strcmp(g_trace, want) == 0);
	CHECK(!FS_ActiveLook_Client_IsColorDisplay());
	pump();
	CHECK(g_timerArmed && g_timerTicks == 250u);
}

/* One HUD tick, then whatever the glasses answer to it. */
static void tick(void)
{
	g_now += 250;
	if (g_timerArmed) g_timerCb();
	pump();
	answer();
	pump();
}
static void ticks(int n) { while (n-- > 0) tick(); }

static void disconnect(void)
{
	g_open.kind = P_NONE;
	FS_ActiveLook_Client_OnDisconnect();
	FS_ActiveLook_OnDisconnect();
	CHECK(!FS_ActiveLook_Client_IsColorDisplay());
	/* One line per connection, or none if nobody asked. */
	CHECK(log_count("ENGO display:") == (g_wantsColor ? 1 : 0));
}

/* The whole life of a link that ends up not colour: ready as ever, a frame on
 * every tick, no disconnect, and the line that says why. */
static void not_color(const char *line, int n)
{
	connect();
	ticks(n);
	CHECK(!FS_ActiveLook_Client_IsColorDisplay());
	CHECK(g_frames == n);
	CHECK(g_terminates == 0);
	CHECK(FS_ActiveLook_Client_GetBatteryLevel() == (g_hasBattery ? 80 : 255));
	if (!logged(line)) {
		printf("  [%s] want: %s\n", g_case, line);
		for (int i = 0; i < g_logN; i++) printf("  log: %s\n", g_log[i]);
	}
	CHECK(logged(line));
	disconnect();
}

int main(void)
{
	/* 1. Colour glasses: asked after link ready, answered within a few ticks,
	 *    and forgotten with the link. */
	enter_active("colour");
	connect();
	CHECK(strstr(g_trace, "dis") == NULL);      /* nothing asked by link ready */
	ticks(6);
	CHECK(FS_ActiveLook_Client_IsColorDisplay());
	CHECK(logged("ENGO display: 'ALK03-MDP08ACRG' colour=1"));
	CHECK(g_frames == 6);
	CHECK(strcmp(g_trace, SETUP_TRACE "cccd:bat chars:dis read:hw ") == 0);
	CHECK(FS_ActiveLook_Client_GetBatteryLevel() == 80);
	ticks(200);                                 /* and never asked again */
	CHECK(strcmp(g_trace, SETUP_TRACE "cccd:bat chars:dis read:hw ") == 0);
	disconnect();

	/* 2. The owner puts on another pair: the answer is theirs, not the last
	 *    pair's. Then the first pair again. */
	g_case = "other glasses";
	g_hw = "ALK02-MDP05xxx";
	not_color("ENGO display: 'ALK02-MDP05xxx' colour=0", 8);
	g_hw = "ALK03-MDP08ACRG";
	connect();
	ticks(6);
	CHECK(FS_ActiveLook_Client_IsColorDisplay());
	disconnect();

	/* 3. Everything that is an answer, but not "colour". */
	enter_active("unknown module");
	g_hw = "ALK09-MDP77";
	not_color("ENGO display: 'ALK09-MDP77' colour=0", 8);
	enter_active("empty string");
	g_hw = "";
	not_color("ENGO display: unknown (empty string) colour=0", 8);
	enter_active("no value event");
	g_noValue = true;
	not_color("ENGO display: unknown (empty string) colour=0", 8);
	enter_active("read error");
	g_readErr = 0x02;
	not_color("ENGO display: unknown (read error 0x02) colour=0", 8);
	enter_active("discovery error");
	g_charsErr = 0x0A;
	not_color("ENGO display: unknown (discovery error 0x0A) colour=0", 8);
	enter_active("no such characteristic");
	g_hw = NULL;
	not_color("ENGO display: unknown (no hardware string) colour=0", 8);
	enter_active("no device information service");
	g_hasDis = false;
	not_color("ENGO display: unknown (no device info service) colour=0", 8);

	/* With no battery service every battery handle is 0. The string must not
	 * be read as a battery level ('A' = 65 %). */
	enter_active("no battery service");
	g_hasBattery = false;
	g_hw = "ALK02-MDP05xxx";
	not_color("ENGO display: 'ALK02-MDP05xxx' colour=0", 8);

	/* Bytes from the radio go into a log line: longer than the buffer, not
	 * text, NUL-terminated. */
	enter_active("hostile string");
	g_hw = "A\n\xFF'MDP05-0123456789012345678901234567890123456789";
	not_color("ENGO display: 'A?" "?'MDP05-012345678901234567890' colour=0", 8);
	enter_active("NUL-terminated");
	g_hw = "ALK03-MDP08\0xx";
	g_hwLen = 14;
	connect();
	ticks(6);
	CHECK(logged("ENGO display: 'ALK03-MDP08' colour=1"));
	disconnect();

	/* 4. The command itself refused: tried again, and in the end given up. */
	enter_active("refused for a while");
	g_refuse = 5;
	connect();
	ticks(12);
	CHECK(FS_ActiveLook_Client_IsColorDisplay());
	CHECK(g_frames == 12);
	disconnect();
	enter_active("refused for ever");
	g_refuse = 100000;
	not_color("ENGO display: unknown (could not ask) colour=0", 60);

	/* 5. The battery CCCD write issued at link-up is still running: the
	 *    question waits for it (start() checks nothing overlaps). */
	enter_active("busy with the battery");
	connect();
	CHECK(g_open.kind == P_CCCD);
	g_now += 250; g_timerCb(); pump();
	CHECK(g_open.kind == P_CCCD);
	CHECK(g_frames == 1);
	ticks(6);
	CHECK(FS_ActiveLook_Client_IsColorDisplay());
	disconnect();

	/* 6. Silence. The HUD goes on, the line says so after 10 s, and an answer
	 *    that turns up later changes nothing. */
	for (int step = 0; step < 2; step++) {
		enter_active(step ? "no answer to the read" : "no answer to the discovery");
		g_muteChars = (step == 0);
		g_muteRead  = (step == 1);
		connect();
		ticks(30);
		CHECK(log_count("ENGO display:") == 0);
		ticks(20);
		CHECK(logged("ENGO display: unknown (no answer) colour=0"));
		CHECK(g_frames == 50);
		CHECK(g_terminates == 0);
		g_muteChars = g_muteRead = false;
		ticks(4);                               /* the late answer */
		CHECK(!FS_ActiveLook_Client_IsColorDisplay());
		disconnect();

		/* Not asked on the next link; asked again in the next ACTIVE. */
		connect();
		ticks(8);
		CHECK(strstr(g_trace, "dis") == NULL);
		CHECK(logged("ENGO display: unknown (not asked, no answer before) colour=0"));
		CHECK(g_frames == 8);
		disconnect();
		FS_ActiveLook_DeInit();
		FS_ActiveLook_Init();
		connect();
		ticks(6);
		CHECK(FS_ActiveLook_Client_IsColorDisplay());
		disconnect();
	}

	/* 7. The stack's own 30 s timeout. It closes the GATT channel, so writes
	 *    fail and the existing watchdog reconnects — once, not every 30 s. */
	enter_active("GATT timeout");
	g_muteRead = true;
	connect();
	ticks(4);
	{
		aci_gatt_proc_timeout_event_rp0 *t =
			(aci_gatt_proc_timeout_event_rp0 *)evt(ACI_GATT_PROC_TIMEOUT_VSEVT_CODE);
		t->Connection_Handle = CONN;
		fire();
		complete(0x91);                         /* should one still follow */
	}
	g_wwrDead = true;
	ticks(12);
	CHECK(logged("ENGO display: unknown (GATT timeout) colour=0"));
	CHECK(g_terminates == 1);
	disconnect();
	connect();
	ticks(300);
	CHECK(strstr(g_trace, "dis") == NULL);
	CHECK(g_frames == 300);
	CHECK(g_terminates == 0);
	disconnect();

	/* 8. The link goes in the middle of the question: a line, a clean slate,
	 *    and the question again on the next link. Twice running, and the
	 *    question itself is the suspect. */
	enter_active("lost mid-question");
	g_muteRead = true;
	connect();
	ticks(4);
	disconnect();
	CHECK(logged("ENGO display: unknown (link lost) colour=0"));
	g_muteRead = false;
	connect();
	ticks(6);
	CHECK(FS_ActiveLook_Client_IsColorDisplay());
	disconnect();
	g_muteRead = true;
	connect(); ticks(4); disconnect();
	connect(); ticks(4); disconnect();
	connect(); ticks(4);
	CHECK(strstr(g_trace, "dis") == NULL);
	disconnect();

	/* Lost before the first tick: still one line, nothing left over. */
	enter_active("lost before the question");
	connect();
	disconnect();
	CHECK(logged("ENGO display: unknown (link lost) colour=0"));

	/* 9. A setup that never gets to link ready says nothing about displays. */
	enter_active("lost during setup");
	g_logN = 0; g_open.kind = P_NONE; g_trace[0] = '\0';
	FS_ActiveLook_OnDiscoveryStart();
	FS_ActiveLook_Client_StartDiscovery(CONN);
	answer(); answer();
	g_open.kind = P_NONE;
	FS_ActiveLook_Client_OnDisconnect();
	FS_ActiveLook_OnDisconnect();
	CHECK(log_count("ENGO display:") == 0);

	/* 10. The log has two slots. With both taken the line waits. */
	enter_active("log full");
	connect();
	g_slotFree = false;
	ticks(10);
	CHECK(FS_ActiveLook_Client_IsColorDisplay());
	CHECK(log_count("ENGO display:") == 0);
	g_slotFree = true;
	ticks(3);
	CHECK(log_count("ENGO display:") == 1);
	disconnect();

	/* 11. No colour in the layout: after link ready the glasses get the battery
	 *     CCCD write 0.0.48 sent and not one procedure more, for a minute and
	 *     a half and across a reconnect — whatever glasses these are. No line
	 *     either, not even when the link goes before the first tick. */
	g_wantsColor = false;
	for (int kind = 0; kind < 3; kind++) {
		enter_active("no colour in the layout");
		g_muteChars  = (kind == 1);
		g_hasBattery = (kind != 2);
		for (int link = 0; link < 2; link++) {
			connect();
			ticks(360);
			CHECK(strcmp(g_trace, g_hasBattery
			             ? SETUP_TRACE "cccd:bat "
			             : "mtu svc chars:al desc cccd desc cccd ") == 0);
			CHECK(g_frames == 360);
			CHECK(g_terminates == 0);
			CHECK(!FS_ActiveLook_Client_IsColorDisplay());
			disconnect();
		}
		connect();
		disconnect();
	}
	/* A colour set later is asked about on the next link. */
	g_case = "colour set later";
	g_wantsColor = true;
	good_glasses();
	connect();
	ticks(6);
	CHECK(FS_ActiveLook_Client_IsColorDisplay());
	disconnect();

	printf("activelook_client: %d/%d checks passed\n", g_checks - g_fail, g_checks);
	return g_fail ? 1 : 0;
}
