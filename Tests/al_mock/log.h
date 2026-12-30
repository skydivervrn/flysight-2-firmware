/* Minimal log mock for host-testing FlySight/activelook.c. */
#ifndef MOCK_LOG_H_
#define MOCK_LOG_H_
#include <stdbool.h>
void FS_Log_WriteEventAsync(const char *format, ...);
bool FS_Log_EventSlotFree(void);
#endif
