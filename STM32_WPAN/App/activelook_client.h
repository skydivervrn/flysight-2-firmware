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

#ifndef ACTIVELOOK_CLIENT_H
#define ACTIVELOOK_CLIENT_H

#include <stdint.h>
#include <stdbool.h>
#include "ble_types.h"

typedef struct
{
    void (*OnDiscoveryComplete)(void);
} FS_ActiveLook_ClientCb_t;

/* Initialize the ActiveLook client state machine */
void FS_ActiveLook_Client_Init(void);

/* Register optional callback interface */
void FS_ActiveLook_Client_RegisterCb(const FS_ActiveLook_ClientCb_t *cb);

/* Start discovery (including MTU exchange) after connecting */
void FS_ActiveLook_Client_StartDiscovery(uint16_t connectionHandle);

/* The main BLE event handler for ActiveLook */
void FS_ActiveLook_Client_EventHandler(void *p_blecore_evt, uint8_t hci_event_evt_code);

/* Check if ActiveLook Rx characteristic is ready */
uint8_t FS_ActiveLook_Client_IsReady(void);

/* Write data to Rx characteristic (WriteWithoutResp) */
tBleStatus FS_ActiveLook_Client_WriteWithoutResp(const uint8_t *data, uint16_t length);

/* Self-heal watchdog inputs: how long CB9 STOP has been asserted (ms, 0 = not
 * stopped) and how many consecutive writes have failed since the last success. */
uint32_t FS_ActiveLook_Client_StopStuckMs(void);
uint16_t FS_ActiveLook_Client_WriteFailStreak(void);

/* Deliberately drop the link (aci_gap_terminate); the normal disconnection
 * event then resets the client/FSM and restarts scanning (self-heal). */
void FS_ActiveLook_Client_ForceDisconnect(void);

/* True while a ForceDisconnect on the current link has been refused by the
 * controller and not yet accepted — i.e. the link is still up and still owed
 * a terminate. The FSM polls this to retry (see FS_ActiveLook_OnTerminateRefused). */
bool FS_ActiveLook_Client_TerminatePending(void);

/**
 * @brief Enable battery notifications for the standard Battery Service.
 *        This writes 0x01 to the CCC descriptor of the Battery Level char.
 *        Should be called after service/char discovery is complete.
 *
 * @return tBleStatus  BLE_STATUS_SUCCESS or an error code.
 */
tBleStatus FS_ActiveLook_Client_EnableBatteryNotifications(void);

/**
 * @brief Get the last known battery level from the glasses (0–100%).
 * @return uint8_t
 */
uint8_t FS_ActiveLook_Client_GetBatteryLevel(void);

/**
 * @brief Reset all client state on disconnect. Idempotent.
 *        Clears rxCharHandle, discState→IDLE, connHandle→invalid,
 *        rxCharFound, linkUp, lastCtrlByte. Must be called from the
 *        HCI_DISCONNECTION_COMPLETE handler (EndDevice branch).
 */
void FS_ActiveLook_Client_OnDisconnect(void);

/**
 * @brief Flow-control gate. Returns true only when the link is up AND
 *        the last control byte on ...CB9 == AL_FLOW_OK. Wraps AL_FlowCanSend.
 */
bool FS_ActiveLook_Client_CanSend(void);

/**
 * @brief Ask for the display type to be found out on this connection. Call once
 *        the link is ready, and only if the answer will be used: without this
 *        call PollDisplay sends nothing and logs nothing.
 */
void FS_ActiveLook_Client_WantDisplay(void);

/**
 * @brief Find out, in the background, what display the glasses have, by reading
 *        their Hardware Revision String. Does nothing unless WantDisplay was
 *        called on this connection. Call once per HUD update tick, i.e.
 *        only once the link is ready and drawing. Issues at most one GATT
 *        procedure per call and never waits; does nothing once the answer (or
 *        its absence) is settled for this connection.
 */
void FS_ActiveLook_Client_PollDisplay(void);

/**
 * @brief True only when the glasses on the CURRENT link have said they carry a
 *        colour display. False before the answer, on any failure to get one,
 *        and with no link.
 */
bool FS_ActiveLook_Client_IsColorDisplay(void);

/**
 * @brief Return the negotiated ATT MTU (stored from ACI_ATT_EXCHANGE_MTU_RESP).
 *        Returns 23 (BLE default) until an exchange has been completed.
 */
uint16_t FS_ActiveLook_Client_GetMTU(void);

#endif /* ACTIVELOOK_CLIENT_H */
