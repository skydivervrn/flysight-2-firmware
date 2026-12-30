/* Mock: the device id, all config.c asks of state.h. */
#ifndef MOCK_CONFIG_STATE_H_
#define MOCK_CONFIG_STATE_H_
#include <stdint.h>
typedef struct { uint32_t device_id[3]; } FS_State_Data_t;
const FS_State_Data_t *FS_State_Get(void);
#endif
