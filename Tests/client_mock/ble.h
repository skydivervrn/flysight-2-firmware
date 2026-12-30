/* Mock of the STM32_WPAN "ble.h" umbrella for host-testing activelook_client.c.
 * The event structures, event codes and UUIDs are the REAL vendor headers, so
 * the test builds its events with the layout the stack uses; only the radio
 * behind the aci_* calls is played by the test TU. */
#ifndef MOCK_CLIENT_BLE_H_
#define MOCK_CLIENT_BLE_H_

#include <stdint.h>
#include "ble_types.h"
#include "ble_vs_codes.h"
#include "ble_gatt_aci.h"
#include "ble_gap_aci.h"
#include "uuid.h"

/* tl.h, which carries this one, drags in the whole transport layer. */
typedef struct __attribute__((packed))
{
	uint16_t ecode;
	uint8_t  data[1];
} evt_blecore_aci;

#endif
