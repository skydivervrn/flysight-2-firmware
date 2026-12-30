/* Mock: the one call activelook_client.c makes into app_ble.c. */
#ifndef MOCK_CLIENT_APP_BLE_H_
#define MOCK_CLIENT_APP_BLE_H_
#include <stdint.h>
void APP_BLE_Engo_TerminateRefused(uint8_t status);
#endif
