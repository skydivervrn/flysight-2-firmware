/***************************************************************************
**                                                                        **
**  FlySight 2 firmware                                                   **
**  Copyright 2025 Bionic Avionics Inc.                                   **
**                                                                        **
**  This program is free software: you can redistribute it and/or modify  **
**  it under the terms of the GNU General Public License as published by  **
**  the Free Software Foundation, either version 3 of the License, or     **
**  (at your option) any later version.                                   **
**                                                                        **
**  This program is distributed in the hope that it will be useful,       **
**  but WITHOUT ANY WARRANTY; without even the implied warranty of        **
**  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         **
**  GNU General Public License for more details.                          **
**                                                                        **
**  You should have received a copy of the GNU General Public License     **
**  along with this program.  If not, see <http://www.gnu.org/licenses/>. **
**                                                                        **
****************************************************************************
**  Contact: Bionic Avionics Inc.                                         **
**  Website: http://flysight.ca/                                          **
****************************************************************************/

#include "activelook_client.h"
#include "activelook.h"
#include "activelook_proto.h"
#include "app_common.h"
#include "ble_diag.h"
#include "log.h"
#include "dbg_trace.h"
#include "ble.h"
#include "tl.h"
#include "app_ble.h"
#include <stdio.h>
#include <string.h>

#ifndef UNPACK_2_BYTE_PARAMETER
#define UNPACK_2_BYTE_PARAMETER(ptr) \
    (uint16_t)( ((uint16_t)(*((uint8_t *)(ptr)))) \
              | ((uint16_t)(*(((uint8_t *)(ptr))+1)) << 8U) )
#endif

/* ActiveLook Commands service UUID
 * 0783B03E-8535-B5A0-7140-A304D2495CB7 */
static const uint8_t ACTIVELK_SERVICE_UUID[16] =
{
  0xB7, 0x5C, 0x49, 0xD2,
  0x04, 0xA3, 0x40, 0x71,
  0xA0, 0xB5, 0x35, 0x85,
  0x3E, 0xB0, 0x83, 0x07
};

/* Rx characteristic UUID (write commands to glasses)
 * 0783B03E-8535-B5A0-7140-A304D2495CBA */
static const uint8_t ACTIVELK_RX_CHAR_UUID[16] =
{
  0xBA, 0x5C, 0x49, 0xD2,
  0x04, 0xA3, 0x40, 0x71,
  0xA0, 0xB5, 0x35, 0x85,
  0x3E, 0xB0, 0x83, 0x07
};

/* TX notify characteristic UUID (glasses → phone responses/acks)
 * 0783B03E-8535-B5A0-7140-A304D2495CB8 */
static const uint8_t ACTIVELK_TX_CHAR_UUID[16] =
{
  0xB8, 0x5C, 0x49, 0xD2,
  0x04, 0xA3, 0x40, 0x71,
  0xA0, 0xB5, 0x35, 0x85,
  0x3E, 0xB0, 0x83, 0x07
};

/* Control / flow-control characteristic UUID
 * 0783B03E-8535-B5A0-7140-A304D2495CB9 */
static const uint8_t ACTIVELK_CTRL_CHAR_UUID[16] =
{
  0xB9, 0x5C, 0x49, 0xD2,
  0x04, 0xA3, 0x40, 0x71,
  0xA0, 0xB5, 0x35, 0x85,
  0x3E, 0xB0, 0x83, 0x07
};

/* Discovery states — one state per descriptor-discovery or CCCD-write step.
 * Flow: EXCH_MTU → SVC → CHAR
 *       → BAT_DESC → BAT_CCCD_WRITE
 *       → TX_DESC  → TX_CCCD_WRITE
 *       → CTRL_DESC → CTRL_CCCD_WRITE
 *       → complete (IDLE, linkUp=true, callback)
 * Steps are skipped when the corresponding char was not found. */
typedef enum {
    DISC_STATE_IDLE = 0,
    DISC_STATE_EXCH_MTU,
    DISC_STATE_SVC_IN_PROGRESS,
    DISC_STATE_CHAR_IN_PROGRESS,
    DISC_STATE_DESC_IN_PROGRESS,        /* battery CCCD discovery  */
    DISC_STATE_BATTERY_NOTIFY_WRITE,    /* battery CCCD write      */
    DISC_STATE_BATTERY_READ,            /* first battery value     */
    DISC_STATE_TX_DESC_IN_PROGRESS,     /* TX (CB8) CCCD discovery */
    DISC_STATE_TX_NOTIFY_WRITE,         /* TX (CB8) CCCD write     */
    DISC_STATE_CTRL_DESC_IN_PROGRESS,   /* Ctrl (CB9) CCCD discov. */
    DISC_STATE_CTRL_NOTIFY_WRITE        /* Ctrl (CB9) CCCD write   */
} DiscoveryState_t;

/* We define a separate enum to track which service we are scanning for chars. */
typedef enum {
    SERVICE_NONE = 0,
    SERVICE_ACTIVELOOK,
    SERVICE_BATTERY
} WhichService_t;

/* What display do these glasses have? Asked by reading the Hardware Revision
 * String (0x2A27) of the Device Information service.
 *
 * NOT part of the discovery chain above, on purpose. A step in that chain that
 * goes unanswered runs into the 10 s discovery watchdog, which drops the link:
 * glasses that would not name their display would then have no HUD at all. So
 * the question is put only once the link is ready and frames are flowing
 * (FS_ActiveLook_Client_PollDisplay, from the HUD tick), and nothing waits for
 * the answer. And only if the layout has a colour in it
 * (FS_ActiveLook_Client_WantDisplay). Until it comes, and if it never does, the display is not colour
 * and the HUD is the one it has always been.
 *
 * It takes two procedures — the service's characteristics, then the value —
 * rather than one "read using characteristic UUID", because these two answer
 * through events this client already lives on, while that one answers through
 * an event nothing here has ever been seen to receive. */
typedef enum {
    DISP_NONE = 0,      /* nobody wants to know: ask nothing, log nothing */
    DISP_WANT_CHARS,    /* to do: list the service's characteristics     */
    DISP_GET_CHARS,     /* asked                                         */
    DISP_WANT_VALUE,    /* to do: read the string                        */
    DISP_GET_VALUE,     /* asked                                         */
    DISP_DONE           /* settled for this connection, one way or other */
} DisplayQuery_t;

/* A step that has not come through for this long is given up. Longer than the
 * link's supervision timeout, so a link that has died under the question is
 * seen as a lost link and not as glasses that refuse to answer. */
#define DISP_STEP_TIMEOUT_MS  10000u

/* An ATT request nobody answers closes the GATT channel after 30 s, and the
 * write-fail watchdog then reconnects. Harmless once; asked again on every
 * link, it would drop the HUD every half minute. So glasses that let the
 * question hang are not asked again until ACTIVE is next entered. A link that
 * merely dropped mid-question gets one more chance: that is what glasses
 * switched off at the wrong moment look like. */
#define DISP_MAX_STRIKES  2u
static uint8_t s_dispStrikes;   /* outlives the link, unlike g_ctx */

typedef struct
{
    uint16_t connHandle;
    DiscoveryState_t discState;

    /* ActiveLook service discovery */
    uint8_t  serviceFound;
    uint16_t serviceStartHandle;
    uint16_t serviceEndHandle;

    uint8_t  rxCharFound;
    uint16_t rxCharHandle;

    /* Store battery service info */
    uint8_t  batteryServiceFound;
    uint16_t batteryServiceStartHandle;
    uint16_t batteryServiceEndHandle;

    uint8_t  batteryCharFound;
    uint16_t batteryCharHandle;
    uint8_t  lastBatteryPercent; /* store the last known battery percent */

    /* CCC descriptor for the battery char */
    uint16_t batteryCCCDHandle;

    /* TX notify characteristic (glasses → phone, ...CB8) */
    uint8_t  txCharFound;
    uint16_t txCharHandle;
    uint16_t txCCCDHandle;

    /* Control / flow-control characteristic (...CB9) */
    uint8_t  ctrlCharFound;
    uint8_t  terminating;          /* a disconnect has been asked for already */
    uint8_t  terminateRefused;     /* the last terminate was refused: still owed */
    uint8_t  terminateRefusedLogged; /* "terminate refused" already logged on this link */
    uint8_t  batteryReadIssued;    /* first battery read already sent */
    uint8_t  ctrlSubscribeStarted; /* CB9 CCCD write was issued... */
    uint8_t  ctrlSubscribed;       /* ...and the procedure came back clean */
    uint16_t ctrlCharHandle;
    uint16_t ctrlCCCDHandle;

    /* Flow-control state */
    uint8_t  lastCtrlByte;  /* last FLOW byte on CB9 (0x01/0x02 only; error codes
                               0x03/0x04/0x06 are logged and do NOT change this) */
    bool     linkUp;        /* true after full discovery + CCCD writes complete */
    uint32_t stopSinceTick; /* HAL_GetTick() when STOP was asserted; 0 = not stopped */
    uint16_t writeFailStreak; /* consecutive failed WWR calls; reset on success */

    /* Negotiated ATT MTU (default BLE minimum until exchanged) */
    uint16_t negotiatedMTU;

    /* Keep track of which service we are currently discovering chars for */
    WhichService_t whichService;

    /* Track which handle we requested to read, so we know how to interpret the response. */
    uint16_t currentReadHandle;

    /* Display query, see DisplayQuery_t. All of it dies with the link. */
    uint8_t  disServiceFound;       /* Device Information service (0x180A) */
    uint16_t disServiceStartHandle;
    uint16_t disServiceEndHandle;
    uint16_t hwRevHandle;           /* value handle of 0x2A27, 0 = not found */
    DisplayQuery_t dispState;
    uint8_t  cccdWriteBusy;         /* the FSM's battery CCCD write is running */
    uint8_t  dispBusy;              /* a procedure of ours is running          */
    uint8_t  dispTimed;             /* dispSinceTick is valid for this step    */
    uint32_t dispSinceTick;
    uint8_t  dispGotValue;
    uint8_t  dispColor;             /* the answer: 1 = colour display          */
    uint8_t  dispLogOwed;           /* dispLine not in EVENT.CSV yet           */
    char     dispHw[32];
    char     dispLine[64];

    /* Callback interface if set */
    const FS_ActiveLook_ClientCb_t *cb;
} FS_ActiveLook_Client_Context_t;

static FS_ActiveLook_Client_Context_t g_ctx;

static void FS_ActiveLook_Client_SetupStatusFailed(const char *step,
                                                   uint8_t status)
{
    FS_Log_WriteEventAsync("ENGO GATT setup failed: %s 0x%02X",
                           step, (unsigned)status);
    APP_DBG_MSG("ActiveLook_Client: %s failed: 0x%02X -- dropping link\n",
                step, status);
    g_ctx.discState = DISC_STATE_IDLE;
    FS_ActiveLook_Client_ForceDisconnect();
}

static void FS_ActiveLook_Client_SetupProcedureFailed(DiscoveryState_t state,
                                                      uint8_t error)
{
    FS_Log_WriteEventAsync(
        "ENGO GATT setup failed: proc state %u err 0x%02X",
        (unsigned)state, (unsigned)error);
    APP_DBG_MSG("ActiveLook_Client: procedure state %u failed: 0x%02X -- dropping link\n",
                (unsigned)state, error);
    g_ctx.discState = DISC_STATE_IDLE;
    FS_ActiveLook_Client_ForceDisconnect();
}

static void FS_ActiveLook_Client_SetupFlowControlFailed(uint8_t error)
{
    FS_Log_WriteEventAsync(
        "ENGO GATT setup failed: no CB9 flow control (started=%u err=0x%02X)",
        (unsigned)g_ctx.ctrlSubscribeStarted, (unsigned)error);
    APP_DBG_MSG("ActiveLook_Client: no CB9 subscription -- dropping link\n");
    g_ctx.discState = DISC_STATE_IDLE;
    FS_ActiveLook_Client_ForceDisconnect();
}

/* Settle the question for this connection. The line is kept and written from
 * the tick (PollDisplay): the async event log has two slots, and this one line
 * per connection is how anyone finds out what the glasses answered. */
static void Display_Settle(const char *why, uint8_t code)
{
    g_ctx.dispState   = DISP_DONE;
    g_ctx.dispColor   = 0;
    g_ctx.dispLogOwed = 1;

    if (why == NULL)
    {
        g_ctx.dispColor = AL_HwRevisionIsColor(g_ctx.dispHw) ? 1 : 0;
        snprintf(g_ctx.dispLine, sizeof(g_ctx.dispLine),
                 "ENGO display: '%s' colour=%u",
                 g_ctx.dispHw, (unsigned)g_ctx.dispColor);
    }
    else if (code != 0)
        snprintf(g_ctx.dispLine, sizeof(g_ctx.dispLine),
                 "ENGO display: unknown (%s 0x%02X) colour=0", why, (unsigned)code);
    else
        snprintf(g_ctx.dispLine, sizeof(g_ctx.dispLine),
                 "ENGO display: unknown (%s) colour=0", why);
}

static void Display_Next(DisplayQuery_t state)
{
    g_ctx.dispState = state;
    g_ctx.dispTimed = 0;
}

/* A GATT procedure finished on a link that is past its setup. There is one at a
 * time per connection, and only two parties start any: the FSM's battery CCCD
 * write and the display query, which waits for that write to be out of the way. */
static void Display_OnProcComplete(uint8_t error)
{
    if (g_ctx.cccdWriteBusy)
    {
        g_ctx.cccdWriteBusy = 0;
        return;
    }
    if (!g_ctx.dispBusy) return;
    g_ctx.dispBusy = 0;

    if (g_ctx.dispState == DISP_GET_CHARS)
    {
        if (error != BLE_STATUS_SUCCESS)
            Display_Settle("discovery error", error);
        else if (g_ctx.hwRevHandle == 0)
            Display_Settle("no hardware string", 0);
        else
            Display_Next(DISP_WANT_VALUE);
    }
    else if (g_ctx.dispState == DISP_GET_VALUE)
    {
        if (error != BLE_STATUS_SUCCESS)
        {
            Display_Settle("read error", error);
            return;
        }
        s_dispStrikes = 0;
        if (!g_ctx.dispGotValue || g_ctx.dispHw[0] == '\0')
            Display_Settle("empty string", 0);
        else
            Display_Settle(NULL, 0);
    }
    /* else: an answer to a step already given up. The line in the log says
     * "unknown", so the display stays what the line says it is. */
}

/* Characteristic declarations of the Device Information service. */
static void Display_OnChars(const aci_att_read_by_type_resp_event_rp0 *pr)
{
    const uint8_t len = pr->Handle_Value_Pair_Length;

    /* handle(2) properties(1) value handle(2) 16-bit UUID(2). A response of
     * 128-bit characteristics has nothing for us. */
    if (len != 7) return;

    for (uint16_t i = 0; i + len <= pr->Data_Length; i += len)
    {
        const uint8_t *decl = &pr->Handle_Value_Pair_Data[i];
        if (UNPACK_2_BYTE_PARAMETER(&decl[5]) == HARDWARE_REVISION_UUID)
            g_ctx.hwRevHandle = UNPACK_2_BYTE_PARAMETER(&decl[3]);
    }
}

static void Display_OnValue(const aci_att_read_resp_event_rp0 *pRead)
{
    uint8_t n = 0;

    /* It goes into a log line and nowhere else, so whatever is not plain text
     * is made visible rather than trusted. */
    while (n < pRead->Event_Data_Length && n < sizeof(g_ctx.dispHw) - 1
           && pRead->Attribute_Value[n] != '\0')
    {
        const uint8_t c = pRead->Attribute_Value[n];
        g_ctx.dispHw[n] = (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
        n++;
    }
    g_ctx.dispHw[n]    = '\0';
    g_ctx.dispGotValue = 1;
}

/******************************************************************************
 * Initialize
 ******************************************************************************/
void FS_ActiveLook_Client_Init(void)
{
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.discState      = DISC_STATE_IDLE;
    g_ctx.connHandle     = 0xFFFF;  /* invalid / no connection */
    g_ctx.negotiatedMTU  = 23;  /* BLE default ATT_MTU */
    g_ctx.lastBatteryPercent = 255;  /* 255 = unknown */
}

/******************************************************************************
 * Register optional callback interface
 ******************************************************************************/
void FS_ActiveLook_Client_RegisterCb(const FS_ActiveLook_ClientCb_t *cb)
{
    g_ctx.cb = cb;

    /* Registered once per ACTIVE entry: a new session may ask the glasses about
     * their display again, whatever happened in the last one. */
    s_dispStrikes = 0;
}

/******************************************************************************
 * Start discovery (including MTU exchange) after connecting
 ******************************************************************************/
void FS_ActiveLook_Client_StartDiscovery(uint16_t connectionHandle)
{
    g_ctx.connHandle = connectionHandle;
    g_ctx.discState  = DISC_STATE_EXCH_MTU;  /* Start with MTU exchange */

    /* Clear everything so we re-discover from scratch */
    g_ctx.serviceFound          = 0;
    g_ctx.serviceStartHandle    = 0;
    g_ctx.serviceEndHandle      = 0;
    g_ctx.rxCharFound           = 0;
    g_ctx.rxCharHandle          = 0;

    g_ctx.batteryServiceFound   = 0;
    g_ctx.batteryServiceStartHandle = 0;
    g_ctx.batteryServiceEndHandle   = 0;
    g_ctx.batteryCharFound      = 0;
    g_ctx.batteryCharHandle     = 0;
    g_ctx.batteryCCCDHandle     = 0;
    g_ctx.lastBatteryPercent    = 255; /* 255 = unknown */

    g_ctx.txCharFound           = 0;
    g_ctx.txCharHandle          = 0;
    g_ctx.txCCCDHandle          = 0;

    g_ctx.ctrlCharFound         = 0;
    g_ctx.batteryReadIssued     = 0;
    g_ctx.ctrlSubscribeStarted  = 0;
    g_ctx.ctrlSubscribed        = 0;
    g_ctx.ctrlCharHandle        = 0;
    g_ctx.ctrlCCCDHandle        = 0;

    /* Send-by-default once linkUp: ActiveLook glasses don't necessarily push an
     * initial 0x01 on CB9, so assume OK and only pause when they send 0x02 (STOP). */
    g_ctx.lastCtrlByte          = AL_FLOW_OK;
    g_ctx.linkUp                = false;
    g_ctx.stopSinceTick         = 0;
    g_ctx.writeFailStreak       = 0;
    g_ctx.terminating           = 0;
    g_ctx.terminateRefused      = 0;
    g_ctx.terminateRefusedLogged = 0;
    g_ctx.negotiatedMTU         = 23;  /* reset to default; updated on MTU resp */

    g_ctx.whichService = SERVICE_NONE;

    g_ctx.disServiceFound       = 0;
    g_ctx.disServiceStartHandle = 0;
    g_ctx.disServiceEndHandle   = 0;
    g_ctx.hwRevHandle           = 0;
    g_ctx.dispState             = DISP_NONE;
    g_ctx.cccdWriteBusy         = 0;
    g_ctx.dispBusy              = 0;
    g_ctx.dispTimed             = 0;
    g_ctx.dispGotValue          = 0;
    g_ctx.dispColor             = 0;
    g_ctx.dispLogOwed           = 0;
    g_ctx.dispHw[0]             = '\0';

    /* Step 1: request a bigger ATT MTU from the peripheral */
    tBleStatus s = aci_gatt_exchange_config(connectionHandle);
    FS_BleDiag_Log("ENGO GATT start handle=0x%04X mtu_cmd=0x%02X",
                   (unsigned) connectionHandle, (unsigned) s);
    if (s == BLE_STATUS_SUCCESS)
    {
        APP_DBG_MSG("ActiveLook_Client: Requesting MTU exchange...\n");
    }
    else
    {
        FS_ActiveLook_Client_SetupStatusFailed("MTU request", s);
    }
}

/******************************************************************************
 * Event Handler
 ******************************************************************************/
void FS_ActiveLook_Client_EventHandler(void *p_blecore_evt, uint8_t hci_event_evt_code)
{
    evt_blecore_aci *blecore_evt = (evt_blecore_aci*) p_blecore_evt;

    switch (blecore_evt->ecode)
    {
        /**********************************************************************
         * The peripheral responded to MTU exchange:
         *********************************************************************/
        case ACI_ATT_EXCHANGE_MTU_RESP_VSEVT_CODE:
        {
            /* This event indicates the peripheral accepted some MTU.  */
            aci_att_exchange_mtu_resp_event_rp0 *mtu_resp =
                (aci_att_exchange_mtu_resp_event_rp0*) blecore_evt->data;
            /* Store the negotiated MTU so callers can avoid oversized writes. */
            g_ctx.negotiatedMTU = mtu_resp->Server_RX_MTU;
            APP_DBG_MSG("ActiveLook_Client: ACI_ATT_EXCHANGE_MTU_RESP, final MTU=%d\r\n",
                        mtu_resp->Server_RX_MTU);
            /* Wait for ACI_GATT_PROC_COMPLETE_VSEVT_CODE to know the procedure is done. */
        }
        break;

        /**********************************************************************
         * GATT procedure complete => check if we were in MTU exchange, or
         * discovering service, or discovering char, etc.
         *********************************************************************/
        case ACI_GATT_PROC_COMPLETE_VSEVT_CODE:
        {
            aci_gatt_proc_complete_event_rp0 *pc =
                (aci_gatt_proc_complete_event_rp0*) blecore_evt->data;

            if (pc->Connection_Handle != g_ctx.connHandle)
                break; /* Not for us */

            /* The diagnostic breadcrumb from the public branch: every GATT
             * procedure completion, state and status, in BLEDIAG.TXT. */
            FS_BleDiag_Log("ENGO GATT proc state=%u err=0x%02X",
                           (unsigned) g_ctx.discState,
                           (unsigned) pc->Error_Code);

            /* Ignore late completions after a failure has already initiated
             * disconnect. Otherwise one failed procedure can produce multiple
             * EVENT.CSV entries while the termination command is in flight.
             * On a link that IS up this is one of the procedures started after
             * the setup, and none of those may touch the discovery states. */
            if (g_ctx.discState == DISC_STATE_IDLE)
            {
                if (g_ctx.linkUp)
                    Display_OnProcComplete(pc->Error_Code);
                break;
            }

            /* Only a successful procedure may advance discovery. Keep the
             * existing, more specific CB9 diagnostic for the required
             * flow-control subscription. */
            if (pc->Error_Code != BLE_STATUS_SUCCESS &&
                g_ctx.discState == DISC_STATE_BATTERY_READ)
            {
                /* A battery level we could not read is a missing nicety, not a
                 * broken link. Carry on with the setup. */
                APP_DBG_MSG("ActiveLook_Client: battery read failed 0x%02X — continuing\n",
                            pc->Error_Code);
                g_ctx.currentReadHandle = 0;
                g_ctx.discState = DISC_STATE_BATTERY_NOTIFY_WRITE;
            }
            else if (pc->Error_Code != BLE_STATUS_SUCCESS)
            {
                if (g_ctx.discState == DISC_STATE_CTRL_NOTIFY_WRITE)
                    FS_ActiveLook_Client_SetupFlowControlFailed(pc->Error_Code);
                else
                    FS_ActiveLook_Client_SetupProcedureFailed(g_ctx.discState,
                                                              pc->Error_Code);
                return;
            }

            if (g_ctx.discState == DISC_STATE_EXCH_MTU)
            {
                /* Done exchanging MTU => discover all primary services */
                g_ctx.discState = DISC_STATE_SVC_IN_PROGRESS;
                tBleStatus s = aci_gatt_disc_all_primary_services(g_ctx.connHandle);
                if (s == BLE_STATUS_SUCCESS)
                {
                    APP_DBG_MSG("ActiveLook_Client: MTU ok, now discovering all services...\n");
                }
                else
                {
                    FS_ActiveLook_Client_SetupStatusFailed("service discovery", s);
                    return;
                }
            }
            else if (g_ctx.discState == DISC_STATE_SVC_IN_PROGRESS)
            {
                /* Done discovering all services. Next, discover chars. */
                if (g_ctx.serviceFound)
                {
                    g_ctx.discState    = DISC_STATE_CHAR_IN_PROGRESS;
                    g_ctx.whichService = SERVICE_ACTIVELOOK;
                    tBleStatus s = aci_gatt_disc_all_char_of_service(
                                       g_ctx.connHandle,
                                       g_ctx.serviceStartHandle,
                                       g_ctx.serviceEndHandle);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        APP_DBG_MSG("ActiveLook_Client: Discovering chars in ActiveLook service...\n");
                    }
                    else
                    {
                        FS_ActiveLook_Client_SetupStatusFailed(
                            "ActiveLook characteristic discovery", s);
                        return;
                    }
                }
                else
                {
                    FS_Log_WriteEventAsync("ENGO GATT setup failed: ActiveLook service not found");
                    g_ctx.discState = DISC_STATE_IDLE;
                    FS_ActiveLook_Client_ForceDisconnect();
                    return;
                }
            }
            else if (g_ctx.discState == DISC_STATE_CHAR_IN_PROGRESS)
            {
                /* Done discovering chars for whichever service we were on. */
                if (g_ctx.whichService == SERVICE_ACTIVELOOK)
                {
                    if (!g_ctx.rxCharFound || (g_ctx.rxCharHandle == 0))
                    {
                        FS_Log_WriteEventAsync(
                            "ENGO GATT setup failed: RX characteristic not found");
                        g_ctx.discState = DISC_STATE_IDLE;
                        FS_ActiveLook_Client_ForceDisconnect();
                        return;
                    }

                    if (!g_ctx.ctrlCharFound || (g_ctx.ctrlCharHandle == 0))
                    {
                        FS_ActiveLook_Client_SetupFlowControlFailed(0);
                        return;
                    }

                    /* If battery service also found, discover battery chars now */
                    if (g_ctx.batteryServiceFound)
                    {
                        g_ctx.whichService = SERVICE_BATTERY;
                        tBleStatus s = aci_gatt_disc_all_char_of_service(
                                           g_ctx.connHandle,
                                           g_ctx.batteryServiceStartHandle,
                                           g_ctx.batteryServiceEndHandle);
                        if (s == BLE_STATUS_SUCCESS)
                        {
                            APP_DBG_MSG("ActiveLook_Client: Now discovering battery char...\n");
                            return; /* Wait next event for the battery char discovery response */
                        }
                        else
                        {
                            FS_ActiveLook_Client_SetupStatusFailed(
                                "battery characteristic discovery", s);
                            return;
                        }
                    }
                }

                APP_DBG_MSG("ActiveLook_Client: Char discovery complete. Rx=0x%04X Tx=0x%04X Ctrl=0x%04X Bat=0x%04X\n",
                            g_ctx.rxCharHandle, g_ctx.txCharHandle,
                            g_ctx.ctrlCharHandle, g_ctx.batteryCharHandle);

                /* Step into descriptor discovery pipeline: battery first. */
                if (g_ctx.batteryCharFound && (g_ctx.batteryCharHandle != 0))
                {
                    g_ctx.discState = DISC_STATE_DESC_IN_PROGRESS;
                    tBleStatus s = aci_gatt_disc_all_char_desc(
                                       g_ctx.connHandle,
                                       g_ctx.batteryCharHandle,
                                       g_ctx.batteryCharHandle + 2);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        APP_DBG_MSG("ActiveLook_Client: Discovering battery descriptors...\n");
                        return;
                    }
                    FS_ActiveLook_Client_SetupStatusFailed(
                        "battery descriptor discovery", s);
                    return;
                }

                /* No battery descriptors to process — jump to TX desc step. */
                if (g_ctx.txCharFound && (g_ctx.txCharHandle != 0))
                {
                    g_ctx.discState = DISC_STATE_TX_DESC_IN_PROGRESS;
                    tBleStatus s = aci_gatt_disc_all_char_desc(
                                       g_ctx.connHandle,
                                       g_ctx.txCharHandle,
                                       g_ctx.txCharHandle + 2);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        APP_DBG_MSG("ActiveLook_Client: Discovering TX descriptors...\n");
                        return;
                    }
                    FS_ActiveLook_Client_SetupStatusFailed(
                        "TX descriptor discovery", s);
                    return;
                }

                /* No TX descriptors to process — jump to Ctrl desc step. */
                if (g_ctx.ctrlCharFound && (g_ctx.ctrlCharHandle != 0))
                {
                    g_ctx.discState = DISC_STATE_CTRL_DESC_IN_PROGRESS;
                    tBleStatus s = aci_gatt_disc_all_char_desc(
                                       g_ctx.connHandle,
                                       g_ctx.ctrlCharHandle,
                                       g_ctx.ctrlCharHandle + 2);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        APP_DBG_MSG("ActiveLook_Client: Discovering Ctrl descriptors...\n");
                        return;
                    }
                    FS_ActiveLook_Client_SetupStatusFailed(
                        "CB9 descriptor discovery", s);
                    return;
                }

                /* A required CB9 characteristic always enters descriptor
                 * discovery above. Reaching this path means flow control could
                 * not be subscribed, so preserve the existing no-link-up rule:
                 * without CB9 the glasses cannot ask us to stop, and pushing
                 * frames at a renderer that cannot say "wait" is what freezes
                 * their display. */
                FS_ActiveLook_Client_SetupFlowControlFailed(0);
                return;
            }
            else if (g_ctx.discState == DISC_STATE_DESC_IN_PROGRESS)
            {
                /* Done discovering battery descriptors. Write battery CCCD if found. */
                APP_DBG_MSG("ActiveLook_Client: Battery descriptor discovery complete.\n");

                if (g_ctx.batteryCCCDHandle != 0)
                {
                    tBleStatus s2 = FS_ActiveLook_Client_EnableBatteryNotifications();
                    APP_DBG_MSG("ActiveLook_Client: EnableBatteryNotifications => 0x%02X\n", s2);
                    if (s2 == BLE_STATUS_SUCCESS)
                    {
                        g_ctx.discState = DISC_STATE_BATTERY_NOTIFY_WRITE;
                        return;
                    }
                    FS_ActiveLook_Client_SetupStatusFailed("battery CCCD write", s2);
                    return;
                }
                /* Battery CCCD not found — fall through to TX desc step by
                 * setting state and letting the shared advance logic below run. */
                g_ctx.discState = DISC_STATE_BATTERY_NOTIFY_WRITE; /* treated as already done */
            }

            /* --- Shared advance logic: runs when an individual step completes and we
             *     need to move to the next one.  Each branch either returns (step issued)
             *     or falls through to the next check. --- */

            if (g_ctx.discState == DISC_STATE_BATTERY_READ)
            {
                /* The battery level is a nicety; the HUD works without it. Fall
                 * through to the TX descriptor step either way. */
                g_ctx.currentReadHandle = 0;
                g_ctx.discState = DISC_STATE_BATTERY_NOTIFY_WRITE;
            }

            if (g_ctx.discState == DISC_STATE_BATTERY_NOTIFY_WRITE)
            {
                /* Battery CCCD write complete (or was skipped). Issue immediate battery
                 * read if applicable, then advance to TX descriptor discovery. */
                if (!g_ctx.batteryReadIssued
                    && g_ctx.batteryCharFound && (g_ctx.batteryCharHandle != 0)
                    && (g_ctx.batteryCCCDHandle != 0))
                {
                    /* Only read if we actually wrote the CCCD — and then WAIT
                     * for it. The stack runs one GATT client procedure per
                     * connection at a time, so starting the TX descriptor
                     * discovery in the same breath as this read got the second
                     * one refused as busy. That used to be shrugged off; since
                     * the setup path started treating a refused procedure as a
                     * failure, it would drop the link instead — on exactly the
                     * glasses that do expose a battery service. */
                    g_ctx.batteryReadIssued = 1;
                    g_ctx.currentReadHandle = g_ctx.batteryCharHandle;
                    tBleStatus rs = aci_gatt_read_char_value(g_ctx.connHandle,
                                                             g_ctx.batteryCharHandle);
                    if (rs == BLE_STATUS_SUCCESS)
                    {
                        APP_DBG_MSG("ActiveLook_Client: Requesting immediate battery read...\n");
                        g_ctx.discState = DISC_STATE_BATTERY_READ;
                        return;
                    }

                    APP_DBG_MSG("ActiveLook_Client: Battery read failed => 0x%02X\n", rs);
                    g_ctx.currentReadHandle = 0;
                }

                if (g_ctx.txCharFound && (g_ctx.txCharHandle != 0))
                {
                    tBleStatus s = aci_gatt_disc_all_char_desc(
                                       g_ctx.connHandle,
                                       g_ctx.txCharHandle,
                                       g_ctx.txCharHandle + 2);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        g_ctx.discState = DISC_STATE_TX_DESC_IN_PROGRESS;
                        APP_DBG_MSG("ActiveLook_Client: Discovering TX descriptors...\n");
                        return;
                    }
                    FS_ActiveLook_Client_SetupStatusFailed(
                        "TX descriptor discovery", s);
                    return;
                }
                g_ctx.discState = DISC_STATE_TX_NOTIFY_WRITE; /* skip TX step */
            }

            if (g_ctx.discState == DISC_STATE_TX_DESC_IN_PROGRESS)
            {
                /* Done discovering TX descriptors. Write TX CCCD if found. */
                APP_DBG_MSG("ActiveLook_Client: TX descriptor discovery complete.\n");

                if (g_ctx.txCCCDHandle != 0)
                {
                    uint16_t enable = 0x0001;
                    tBleStatus s = aci_gatt_write_char_desc(
                                       g_ctx.connHandle,
                                       g_ctx.txCCCDHandle,
                                       2,
                                       (uint8_t*)&enable);
                    APP_DBG_MSG("ActiveLook_Client: Enable TX notify => 0x%02X\n", s);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        g_ctx.discState = DISC_STATE_TX_NOTIFY_WRITE;
                        return;
                    }
                    FS_ActiveLook_Client_SetupStatusFailed("TX CCCD write", s);
                    return;
                }
                g_ctx.discState = DISC_STATE_TX_NOTIFY_WRITE; /* no TX CCCD */
            }

            if (g_ctx.discState == DISC_STATE_TX_NOTIFY_WRITE)
            {
                /* TX CCCD write complete (or skipped). Advance to Ctrl desc discovery. */
                APP_DBG_MSG("ActiveLook_Client: TX step done, trying Ctrl desc...\n");

                if (g_ctx.ctrlCharFound && (g_ctx.ctrlCharHandle != 0))
                {
                    tBleStatus s = aci_gatt_disc_all_char_desc(
                                       g_ctx.connHandle,
                                       g_ctx.ctrlCharHandle,
                                       g_ctx.ctrlCharHandle + 2);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        g_ctx.discState = DISC_STATE_CTRL_DESC_IN_PROGRESS;
                        APP_DBG_MSG("ActiveLook_Client: Discovering Ctrl descriptors...\n");
                        return;
                    }
                    FS_ActiveLook_Client_SetupStatusFailed(
                        "CB9 descriptor discovery", s);
                    return;
                }
                g_ctx.discState = DISC_STATE_CTRL_NOTIFY_WRITE; /* no Ctrl char */
            }

            if (g_ctx.discState == DISC_STATE_CTRL_DESC_IN_PROGRESS)
            {
                /* Done discovering Ctrl descriptors. Write Ctrl CCCD if found. */
                APP_DBG_MSG("ActiveLook_Client: Ctrl descriptor discovery complete.\n");

                if (g_ctx.ctrlCCCDHandle != 0)
                {
                    uint16_t enable = 0x0001;
                    tBleStatus s = aci_gatt_write_char_desc(
                                       g_ctx.connHandle,
                                       g_ctx.ctrlCCCDHandle,
                                       2,
                                       (uint8_t*)&enable);
                    APP_DBG_MSG("ActiveLook_Client: Enable Ctrl notify => 0x%02X\n", s);
                    if (s == BLE_STATUS_SUCCESS)
                    {
                        g_ctx.ctrlSubscribeStarted = 1;
                        g_ctx.discState = DISC_STATE_CTRL_NOTIFY_WRITE;
                        return;
                    }
                    FS_ActiveLook_Client_SetupFlowControlFailed(s);
                    return;
                }
                g_ctx.discState = DISC_STATE_CTRL_NOTIFY_WRITE; /* no Ctrl CCCD */
            }

            if (g_ctx.discState == DISC_STATE_CTRL_NOTIFY_WRITE)
            {
                /* CB9 carries the glasses' STOP. Without it we would push
                 * frames at a renderer that has no way of telling us to wait,
                 * and over-driving that buffer is exactly what freezes their
                 * display while BLE stays up — the failure this whole layer is
                 * built to avoid. So a link whose flow control did not
                 * subscribe is not a link we bring up: log it, terminate, and
                 * let the rescan try again.
                 *
                 * Deliberate behaviour change: glasses that expose no CB9
                 * descriptor at all now fail to connect instead of running
                 * blind. That is a visible, diagnosable failure rather than a
                 * display that freezes in the air. */
                if (g_ctx.ctrlSubscribeStarted)
                {
                    g_ctx.ctrlSubscribed = 1;
                }

                if (!g_ctx.ctrlSubscribed)
                {
                    FS_ActiveLook_Client_SetupFlowControlFailed(pc->Error_Code);
                    return;
                }

                g_ctx.discState = DISC_STATE_IDLE;
                g_ctx.linkUp    = true;
                APP_DBG_MSG("ActiveLook_Client: Full discovery done. Rx=0x%04X linkUp=true\n",
                            g_ctx.rxCharHandle);
                if (g_ctx.rxCharFound && g_ctx.cb && g_ctx.cb->OnDiscoveryComplete)
                {
                    FS_BleDiag_Log("ENGO GATT ready handle=0x%04X rx=0x%04X",
                                   (unsigned) g_ctx.connHandle,
                                   (unsigned) g_ctx.rxCharHandle);
                    g_ctx.cb->OnDiscoveryComplete();
                }
                else
                {
                    FS_BleDiag_Log("ENGO GATT incomplete: RX missing, reconnecting");
                    FS_ActiveLook_Client_ForceDisconnect();
                }
            }
        }
        break;

        /**********************************************************************
         * "Read by group type" => primary service
         *********************************************************************/
        case ACI_ATT_READ_BY_GROUP_TYPE_RESP_VSEVT_CODE:
        {
            if (g_ctx.discState == DISC_STATE_SVC_IN_PROGRESS)
            {
                aci_att_read_by_group_type_resp_event_rp0 *pr =
                    (aci_att_read_by_group_type_resp_event_rp0*) blecore_evt->data;

                uint8_t idx = 0;
                while (idx < pr->Data_Length)
                {
                    uint16_t startHdl = UNPACK_2_BYTE_PARAMETER(&pr->Attribute_Data_List[idx]);
                    uint16_t endHdl   = UNPACK_2_BYTE_PARAMETER(&pr->Attribute_Data_List[idx+2]);
                    const uint8_t *uuid = &pr->Attribute_Data_List[idx+4];

                    /* The length is pr->Attribute_Data_Length for each record. */
                    /* If it’s 6, the UUID is 16 bits. If it’s 20, the UUID is 128 bits. */

                    if (pr->Attribute_Data_Length == 20)
                    {
                        /* 128-bit UUID */
                        if (memcmp(uuid, ACTIVELK_SERVICE_UUID, 16) == 0)
                        {
                            APP_DBG_MSG("ActiveLook_Client: Found ActiveLook Service 0x%04X–0x%04X\n", startHdl, endHdl);
                            g_ctx.serviceFound       = 1;
                            g_ctx.serviceStartHandle = startHdl;
                            g_ctx.serviceEndHandle   = endHdl;
                        }
                    }
                    else if (pr->Attribute_Data_Length == 6)
                    {
                        /* 16-bit UUID => check if 0x180F (Battery) */
                        uint16_t short_uuid = UNPACK_2_BYTE_PARAMETER(uuid);
                        if (short_uuid == BATTERY_SERVICE_UUID)
                        {
                            APP_DBG_MSG("ActiveLook_Client: Found Battery Service 0x%04X–0x%04X\n", startHdl, endHdl);
                            g_ctx.batteryServiceFound       = 1;
                            g_ctx.batteryServiceStartHandle = startHdl;
                            g_ctx.batteryServiceEndHandle   = endHdl;
                        }
                        else if (short_uuid == DEVICE_INFORMATION_SERVICE_UUID)
                        {
                            /* Only noted: this list is fetched anyway. Used
                             * after the link is up, see DisplayQuery_t. */
                            g_ctx.disServiceFound       = 1;
                            g_ctx.disServiceStartHandle = startHdl;
                            g_ctx.disServiceEndHandle   = endHdl;
                        }
                    }

                    idx += pr->Attribute_Data_Length;
                }
            }
        }
        break;

        /**********************************************************************
         * "Read by type response" => characteristics
         *********************************************************************/
        case ACI_ATT_READ_BY_TYPE_RESP_VSEVT_CODE:
        {
            if (g_ctx.dispState == DISP_GET_CHARS)
            {
                aci_att_read_by_type_resp_event_rp0 *pr =
                    (aci_att_read_by_type_resp_event_rp0*) blecore_evt->data;
                if (pr->Connection_Handle == g_ctx.connHandle)
                    Display_OnChars(pr);
                break;
            }

            if (g_ctx.discState == DISC_STATE_CHAR_IN_PROGRESS)
            {
                aci_att_read_by_type_resp_event_rp0 *pr =
                    (aci_att_read_by_type_resp_event_rp0*) blecore_evt->data;
                uint8_t idx = 0;
                while (idx < pr->Data_Length)
                {
                    /* typical format: 2B decl handle, 1B props, 2B value handle, then the UUID */
                    uint16_t declHandle = UNPACK_2_BYTE_PARAMETER(&pr->Handle_Value_Pair_Data[idx]);
                    idx += 2;

                    uint8_t properties = pr->Handle_Value_Pair_Data[idx++];
                    uint16_t valHandle = UNPACK_2_BYTE_PARAMETER(&pr->Handle_Value_Pair_Data[idx]);
                    idx += 2;

                    /* length of the UUID depends on pr->Handle_Value_Pair_Length */
                    uint8_t uuidLen = pr->Handle_Value_Pair_Length - 5; // we used up 5 bytes so far
                    const uint8_t *uuid = &pr->Handle_Value_Pair_Data[idx];
                    idx += uuidLen;

                    if (g_ctx.whichService == SERVICE_ACTIVELOOK)
                    {
                        if (uuidLen == 16)
                        {
                            /* Rx (write commands) ...CBA */
                            if (memcmp(uuid, ACTIVELK_RX_CHAR_UUID, 16) == 0)
                            {
                                APP_DBG_MSG("ActiveLook_Client: Found RxChar=0x%04X\n", valHandle);
                                g_ctx.rxCharFound  = 1;
                                g_ctx.rxCharHandle = valHandle;
                            }
                            /* TX notify (responses) ...CB8 */
                            else if (memcmp(uuid, ACTIVELK_TX_CHAR_UUID, 16) == 0)
                            {
                                APP_DBG_MSG("ActiveLook_Client: Found TxChar=0x%04X\n", valHandle);
                                g_ctx.txCharFound  = 1;
                                g_ctx.txCharHandle = valHandle;
                            }
                            /* Control / flow-control ...CB9 */
                            else if (memcmp(uuid, ACTIVELK_CTRL_CHAR_UUID, 16) == 0)
                            {
                                APP_DBG_MSG("ActiveLook_Client: Found CtrlChar=0x%04X\n", valHandle);
                                g_ctx.ctrlCharFound  = 1;
                                g_ctx.ctrlCharHandle = valHandle;
                            }
                        }
                    }
                    else if (g_ctx.whichService == SERVICE_BATTERY)
                    {
                        /* Compare to the known 16-bit Battery Level char UUID=0x2A19 */
                        if (uuidLen == 2)
                        {
                            uint16_t short_uuid = UNPACK_2_BYTE_PARAMETER(uuid);
                            if (short_uuid == BATTERY_LEVEL_CHAR_UUID)
                            {
                                APP_DBG_MSG("ActiveLook_Client: Found BatteryChar=0x%04X\n", valHandle);
                                g_ctx.batteryCharFound  = 1;
                                g_ctx.batteryCharHandle = valHandle;
                            }
                        }
                    }
                }
            }
        }
        break;

        /* Listen for notifications (including Battery Level) */
        case ACI_GATT_NOTIFICATION_VSEVT_CODE:
        {
            aci_gatt_notification_event_rp0 *pNotif =
                (aci_gatt_notification_event_rp0*) blecore_evt->data;

            if (pNotif->Connection_Handle == g_ctx.connHandle)
            {
                /* Battery Level characteristic (0x2A19) — 1-byte [0..100]. */
                if (pNotif->Attribute_Handle == g_ctx.batteryCharHandle)
                {
                    if (pNotif->Attribute_Value_Length >= 1)
                    {
                        g_ctx.lastBatteryPercent = pNotif->Attribute_Value[0];
                        APP_DBG_MSG("ActiveLook_Client: Battery notification => %d%%\n", g_ctx.lastBatteryPercent);
                    }
                }
                /* Control characteristic (...CB9). Per the ActiveLook API this
                 * carries BOTH flow control (0x01 resume / 0x02 stop) AND async
                 * error codes (0x03 corrupt cmd, 0x04 RX-queue overflow, 0x06
                 * missing cfgWrite). Only 0x01/0x02 may touch lastCtrlByte —
                 * an error byte previously clobbered it and, since CanSend()
                 * requires ==0x01, silenced ALL sends until the next 0x01
                 * (which may never come) => HUD frozen while BLE stays up. */
                else if (g_ctx.ctrlCharFound &&
                         (pNotif->Attribute_Handle == g_ctx.ctrlCharHandle) &&
                         (pNotif->Attribute_Value_Length >= 1))
                {
                    uint8_t v = pNotif->Attribute_Value[0];
                    APP_DBG_MSG("ActiveLook_Client: Ctrl notification => 0x%02X\n", v);
                    switch (v)
                    {
                    case AL_FLOW_OK:
                        g_ctx.lastCtrlByte  = AL_FLOW_OK;
                        g_ctx.stopSinceTick = 0;
                        /* Tell the app the gate opened. Without this the resume
                         * changed a variable and woke nothing, so a frame that
                         * STOP had paused mid-way waited for the next update
                         * tick — and that tick skips entirely when no value
                         * changed, leaving the glasses held on a stale screen.
                         * Same direction of call as OnDiscoveryComplete above:
                         * the client notifies, the app decides. */
                        FS_ActiveLook_OnFlowResume();
                        break;
                    case AL_FLOW_STOP:
                        if (g_ctx.lastCtrlByte != AL_FLOW_STOP)
                            g_ctx.stopSinceTick = HAL_GetTick();
                        g_ctx.lastCtrlByte = AL_FLOW_STOP;
                        break;
                    case 0x03:
                        FS_Log_WriteEventAsync("ENGO ctrl: corrupt command (0x03)");
                        break;
                    case 0x04:
                        FS_Log_WriteEventAsync("ENGO ctrl: RX queue overflow (0x04)");
                        break;
                    case 0x06:
                        FS_Log_WriteEventAsync("ENGO ctrl: missing cfgWrite (0x06)");
                        break;
                    default:
                        FS_Log_WriteEventAsync("ENGO ctrl: unknown code 0x%02X", v);
                        break;
                    }
                }
                /* TX notify characteristic (...CB8) — command responses/acks.
                   Logged here; upper layers may parse if needed. */
                else if (g_ctx.txCharFound &&
                         (pNotif->Attribute_Handle == g_ctx.txCharHandle))
                {
                    APP_DBG_MSG("ActiveLook_Client: TX notification len=%d\n",
                                pNotif->Attribute_Value_Length);
                }
            }
        }
        break;

        case ACI_ATT_FIND_INFO_RESP_VSEVT_CODE:
        {
            /* Triggered during aci_gatt_disc_all_char_desc — dispatch based on
             * which char's descriptors we are currently discovering. */
            DiscoveryState_t ds = g_ctx.discState;
            if (ds == DISC_STATE_DESC_IN_PROGRESS ||
                ds == DISC_STATE_TX_DESC_IN_PROGRESS ||
                ds == DISC_STATE_CTRL_DESC_IN_PROGRESS)
            {
                aci_att_find_info_resp_event_rp0 *resp =
                    (aci_att_find_info_resp_event_rp0 *)blecore_evt->data;

                /* Format=0x01 => 16-bit UUIDs (the common case for CCCD 0x2902) */
                if (resp->Format == 0x01)
                {
                    /* Each entry: 2B handle + 2B UUID */
                    uint8_t numDesc = (resp->Event_Data_Length - 1) / 4;
                    uint8_t *ptr    = resp->Handle_UUID_Pair;
                    for (uint8_t i = 0; i < numDesc; i++)
                    {
                        uint16_t descHandle = UNPACK_2_BYTE_PARAMETER(ptr);
                        ptr += 2;
                        uint16_t descUUID   = UNPACK_2_BYTE_PARAMETER(ptr);
                        ptr += 2;

                        if (descUUID == 0x2902) /* Client Characteristic Configuration */
                        {
                            if (ds == DISC_STATE_DESC_IN_PROGRESS)
                            {
                                g_ctx.batteryCCCDHandle = descHandle;
                                APP_DBG_MSG("ActiveLook_Client: Found Battery CCCD=0x%04X\n", descHandle);
                            }
                            else if (ds == DISC_STATE_TX_DESC_IN_PROGRESS)
                            {
                                g_ctx.txCCCDHandle = descHandle;
                                APP_DBG_MSG("ActiveLook_Client: Found TX CCCD=0x%04X\n", descHandle);
                            }
                            else if (ds == DISC_STATE_CTRL_DESC_IN_PROGRESS)
                            {
                                g_ctx.ctrlCCCDHandle = descHandle;
                                APP_DBG_MSG("ActiveLook_Client: Found Ctrl CCCD=0x%04X\n", descHandle);
                            }
                        }
                    }
                }
                /* Format=0x02 => 128-bit UUIDs — not typical for CCCD, ignore. */
            }
        }
        break;

        case ACI_ATT_READ_RESP_VSEVT_CODE:
        {
            aci_att_read_resp_event_rp0 *pRead =
                (aci_att_read_resp_event_rp0*) blecore_evt->data;

            /* Check if it's our connection */
            if (pRead->Connection_Handle == g_ctx.connHandle)
            {
                /* Once the link is up the only read there can be is the display
                 * query's. It must not reach the battery branch below: with no
                 * read queued and no battery service both handles there are 0,
                 * and the first letter of the string would become a charge. */
                if (g_ctx.linkUp)
                {
                    if (g_ctx.dispState == DISP_GET_VALUE)
                        Display_OnValue(pRead);
                    break;
                }

                /* If we had queued up a read to batteryCharHandle, interpret it now */
                if (g_ctx.currentReadHandle == g_ctx.batteryCharHandle)
                {
                    if (pRead->Event_Data_Length >= 1)
                    {
                        g_ctx.lastBatteryPercent = pRead->Attribute_Value[0];
                        APP_DBG_MSG("ActiveLook_Client: Immediate battery read => %d%%\n",
                                    g_ctx.lastBatteryPercent);
                    }
                }

                /* Reset it so we don't confuse subsequent read responses. */
                g_ctx.currentReadHandle = 0;
            }
        }
        break;

        case ACI_GATT_PROC_TIMEOUT_VSEVT_CODE:
        {
            /* 30 s without an answer: the stack has closed the GATT channel.
             * The write-fail watchdog reconnects, as it would after any other
             * procedure; here it only matters not to ask again. */
            aci_gatt_proc_timeout_event_rp0 *pt =
                (aci_gatt_proc_timeout_event_rp0*) blecore_evt->data;

            if (pt->Connection_Handle == g_ctx.connHandle && g_ctx.dispBusy)
            {
                g_ctx.dispBusy = 0;
                s_dispStrikes  = DISP_MAX_STRIKES;
                if (g_ctx.dispState != DISP_DONE)
                    Display_Settle("GATT timeout", 0);
            }
        }
        break;

        default:
            break;
    }
}

/******************************************************************************
 * Display query (see DisplayQuery_t)
 ******************************************************************************/
void FS_ActiveLook_Client_WantDisplay(void)
{
    if (g_ctx.linkUp && g_ctx.dispState == DISP_NONE)
        Display_Next(DISP_WANT_CHARS);   /* asked later, by the HUD tick */
}

void FS_ActiveLook_Client_PollDisplay(void)
{
    if (g_ctx.dispLogOwed && FS_Log_EventSlotFree())
    {
        g_ctx.dispLogOwed = 0;
        FS_Log_WriteEventAsync("%s", g_ctx.dispLine);
    }

    if (g_ctx.dispState == DISP_NONE || g_ctx.dispState == DISP_DONE)
        return;
    if (g_ctx.terminating || g_ctx.terminateRefused)
        return;   /* this link is on its way out */

    if (g_ctx.dispState == DISP_WANT_CHARS)
    {
        if (s_dispStrikes >= DISP_MAX_STRIKES)
        {
            Display_Settle("not asked, no answer before", 0);
            return;
        }
        if (!g_ctx.disServiceFound)
        {
            Display_Settle("no device info service", 0);
            return;
        }
    }

    if (!g_ctx.dispTimed)
    {
        g_ctx.dispTimed     = 1;
        g_ctx.dispSinceTick = HAL_GetTick();
    }
    else if (HAL_GetTick() - g_ctx.dispSinceTick >= DISP_STEP_TIMEOUT_MS)
    {
        /* dispBusy stays set: the procedure is still open in the stack, and
         * its completion must not be taken for anything else's. */
        if (g_ctx.dispBusy)
        {
            s_dispStrikes = DISP_MAX_STRIKES;
            Display_Settle("no answer", 0);
        }
        else
            Display_Settle("could not ask", 0);
        return;
    }

    /* One procedure at a time per connection: wait out the battery CCCD write
     * the FSM issues at link-up, and our own. */
    if (g_ctx.cccdWriteBusy || g_ctx.dispBusy)
        return;

    /* A refused command (busy, no buffers) is simply tried again on the next
     * tick, until the step's time is up. */
    if (g_ctx.dispState == DISP_WANT_CHARS)
    {
        if (aci_gatt_disc_all_char_of_service(g_ctx.connHandle,
                                              g_ctx.disServiceStartHandle,
                                              g_ctx.disServiceEndHandle)
            == BLE_STATUS_SUCCESS)
        {
            g_ctx.dispBusy = 1;
            Display_Next(DISP_GET_CHARS);
        }
    }
    else if (g_ctx.dispState == DISP_WANT_VALUE)
    {
        if (aci_gatt_read_char_value(g_ctx.connHandle, g_ctx.hwRevHandle)
            == BLE_STATUS_SUCCESS)
        {
            g_ctx.dispBusy = 1;
            Display_Next(DISP_GET_VALUE);
        }
    }
}

bool FS_ActiveLook_Client_IsColorDisplay(void)
{
    return g_ctx.linkUp && g_ctx.dispColor;
}

/******************************************************************************
 * Check if Rx handle is ready (ActiveLook commands)
 ******************************************************************************/
uint8_t FS_ActiveLook_Client_IsReady(void)
{
    return (g_ctx.rxCharFound && g_ctx.rxCharHandle != 0);
}

/******************************************************************************
 * Write data to Rx characteristic (WWR)
 ******************************************************************************/
tBleStatus FS_ActiveLook_Client_WriteWithoutResp(const uint8_t *data, uint16_t length)
{
    if (!FS_ActiveLook_Client_IsReady())
    {
        APP_DBG_MSG("ActiveLook_Client: Not ready, no Rx handle.\n");
        return BLE_STATUS_FAILED;
    }

    tBleStatus s = aci_gatt_write_without_resp(g_ctx.connHandle,
                                               g_ctx.rxCharHandle,
                                               length,
                                               (uint8_t*)data);
    if (s != BLE_STATUS_SUCCESS)
    {
        APP_DBG_MSG("ActiveLook_Client: WWR error=0x%02X\n", s);
        if (g_ctx.writeFailStreak < 0xFFFF)
            g_ctx.writeFailStreak++;
    }
    else
    {
        /* The latch is NOT cleared here: a write that happens to succeed after
         * we have asked for a disconnect does not cancel it. It is cleared by
         * the memset in FS_ActiveLook_Client_OnDisconnect, when the link has
         * actually gone. */
        g_ctx.writeFailStreak = 0;
    }
    return s;
}

/******************************************************************************
 * Self-heal helpers (glidex/official-SDK-informed watchdog inputs)
 ******************************************************************************/

/* How long the glasses have been asserting STOP, in ms (0 = not stopped). */
uint32_t FS_ActiveLook_Client_StopStuckMs(void)
{
    if (!g_ctx.linkUp || g_ctx.lastCtrlByte != AL_FLOW_STOP || g_ctx.stopSinceTick == 0)
        return 0;
    return HAL_GetTick() - g_ctx.stopSinceTick;
}

/* Consecutive failed writes since the last successful one. */
uint16_t FS_ActiveLook_Client_WriteFailStreak(void)
{
    return g_ctx.writeFailStreak;
}

/* Drop the link deliberately; the HCI disconnection event then runs the normal
 * reset + rescan path (app_ble.c), which also self-heals a wedged glasses link. */
void FS_ActiveLook_Client_ForceDisconnect(void)
{
    /* Asked for once per link. The HCI terminate takes a moment to produce its
     * disconnection event — on a link that is already failing, more than a
     * second — and the self-heal checks run every AL_Rate tick. Without this
     * latch one bad patch of radio produced eight identical "self-heal"
     * lines, 250 ms apart, all asking for a disconnect that was already on
     * its way. The log then reads like eight separate faults instead of one.
     *
     * The streak is cleared here too: it has done its job, and leaving it
     * above the threshold is what made every following tick fire again. */
    if (g_ctx.terminating) return;

    if (g_ctx.connHandle == 0xFFFF)
    {
        /* No link to drop: nothing will ever answer, and nothing needs to. */
        g_ctx.terminating = 1;
        return;
    }

    /* The latch is only worth keeping if a disconnection event is actually on
     * its way, i.e. the controller accepted the terminate. It is cleared only
     * by the link reset that event triggers. A refused terminate (controller
     * busy, command disallowed in the current state) produces no event at all,
     * so latching on it would silently disable every self-heal for the rest of
     * this link: the glasses stay wedged until the user power-cycles something.
     * On refusal leave the latch AND the write-fail streak alone so the very
     * next AL_Rate tick trips the same watchdog and asks again. The refusal is
     * logged once per link — a controller that keeps refusing would otherwise
     * add a line every tick, and one line already tells the story.
     *
     * Only the self-heal watchdogs come back on their own, though. The other
     * callers — the 10 s discovery timeout and the GATT setup failures — ask
     * once, and on those paths no frame is ever written, so nothing trips
     * again: a refused terminate there left a link that was up, useless and
     * holding the glasses' only central slot, with the HUD dead until the
     * glasses gave up on it themselves. So a refusal is now also handed to
     * whoever can ask again: the FSM while ACTIVE (before the HUD is up it
     * retries on every AL_Rate tick; after, the watchdogs above already do),
     * app_ble.c outside ACTIVE (the FSM timer is deleted then). They keep
     * asking until the controller takes it or the link is gone. This is
     * not a connect timeout: it only ever tears down a link that is already
     * up and already judged broken. */
    tBleStatus s = aci_gap_terminate(g_ctx.connHandle, 0x13); /* remote user terminated */
    if (s == BLE_STATUS_SUCCESS)
    {
        g_ctx.terminating      = 1;
        g_ctx.terminateRefused = 0;
        g_ctx.writeFailStreak  = 0;
        return;
    }

    g_ctx.terminateRefused = 1;
    if (!g_ctx.terminateRefusedLogged)
    {
        g_ctx.terminateRefusedLogged = 1;
        FS_Log_WriteEventAsync("ENGO self-heal: terminate refused 0x%02X", (unsigned)s);
    }
    if (FS_ActiveLook_IsRunning())
        FS_ActiveLook_OnTerminateRefused();
    else
        APP_BLE_Engo_TerminateRefused(s);
}

/* A disconnect was asked for on this link and the controller has not accepted
 * it yet. False once it has been accepted (the disconnection event is on its
 * way) and after the link reset, which clears the whole context. */
bool FS_ActiveLook_Client_TerminatePending(void)
{
    return g_ctx.terminateRefused && !g_ctx.terminating
        && (g_ctx.connHandle != 0xFFFF);
}

/******************************************************************************
 * Enable battery notifications
 ******************************************************************************/
tBleStatus FS_ActiveLook_Client_EnableBatteryNotifications(void)
{
    if (!g_ctx.batteryCharFound || (g_ctx.batteryCharHandle == 0))
    {
        APP_DBG_MSG("ActiveLook_Client: No Battery char found!\n");
        return BLE_STATUS_FAILED;
    }

    if (g_ctx.batteryCCCDHandle == 0)
    {
        APP_DBG_MSG("ActiveLook_Client: No Battery CCCD handle discovered!\n");
        return BLE_STATUS_FAILED;
    }

    /* The BLE spec for notifications: 0x0001 in little-endian => 0x01,0x00 */
    uint16_t enable = 0x0001;
    tBleStatus s = aci_gatt_write_char_desc(
                       g_ctx.connHandle,
                       g_ctx.batteryCCCDHandle,
                       2,
                       (uint8_t*)&enable);
    if (s == BLE_STATUS_SUCCESS)
    {
        APP_DBG_MSG("ActiveLook_Client: Battery notifications enabled.\n");
        /* The setup chain tracks its own writes; this is the FSM's, issued as
         * the link comes up. The display query has to let it finish. */
        if (g_ctx.linkUp)
            g_ctx.cccdWriteBusy = 1;
    }
    else
    {
        APP_DBG_MSG("ActiveLook_Client: EnableBatteryNotifications fail=0x%02X\n", s);
    }
    return s;
}

/******************************************************************************
 * Get the last known battery level
 ******************************************************************************/
uint8_t FS_ActiveLook_Client_GetBatteryLevel(void)
{
    return g_ctx.lastBatteryPercent; /* 0..100, or 255 if unknown */
}

/******************************************************************************
 * Reset all client state on disconnect (idempotent)
 ******************************************************************************/
void FS_ActiveLook_Client_OnDisconnect(void)
{
    FS_BleDiag_Log("ENGO GATT reset handle=0x%04X state=%u up=%u",
                   (unsigned) g_ctx.connHandle,
                   (unsigned) g_ctx.discState,
                   (unsigned) g_ctx.linkUp);

    /* The link went while the glasses still owed an answer. */
    if (g_ctx.dispBusy && s_dispStrikes < DISP_MAX_STRIKES)
        s_dispStrikes++;
    if (g_ctx.dispState != DISP_NONE && g_ctx.dispState != DISP_DONE)
        Display_Settle("link lost", 0);
    if (g_ctx.dispLogOwed)
        FS_Log_WriteEventAsync("%s", g_ctx.dispLine);

    /* Preserve the callback pointer so it survives re-connection. */
    const FS_ActiveLook_ClientCb_t *savedCb = g_ctx.cb;

    memset(&g_ctx, 0, sizeof(g_ctx));

    g_ctx.cb             = savedCb;
    g_ctx.discState      = DISC_STATE_IDLE;
    g_ctx.connHandle     = 0xFFFF;   /* invalid / no connection */
    g_ctx.rxCharFound    = 0;
    g_ctx.rxCharHandle   = 0;
    g_ctx.linkUp         = false;
    g_ctx.lastCtrlByte   = 0;        /* not-ok until first CB9 notification */
    g_ctx.stopSinceTick  = 0;
    g_ctx.writeFailStreak = 0;
    g_ctx.negotiatedMTU  = 23;       /* reset to BLE default */
    g_ctx.lastBatteryPercent = 255;  /* unknown */

    APP_DBG_MSG("ActiveLook_Client: OnDisconnect — state cleared.\n");
}

/******************************************************************************
 * Flow-control gate
 ******************************************************************************/
bool FS_ActiveLook_Client_CanSend(void)
{
    return AL_FlowCanSend(g_ctx.lastCtrlByte, g_ctx.linkUp);
}

/******************************************************************************
 * Return the negotiated ATT MTU
 ******************************************************************************/
uint16_t FS_ActiveLook_Client_GetMTU(void)
{
    return g_ctx.negotiatedMTU;
}
