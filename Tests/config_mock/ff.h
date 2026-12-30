/* Minimal FatFs mock for host-testing config.c: one file, held in memory by the
 * test TU. Result codes as in Middlewares/Third_Party/FatFs/src/ff.h. */
#ifndef MOCK_CONFIG_FF_H_
#define MOCK_CONFIG_FF_H_
#include <stddef.h>

typedef int FRESULT;
#define FR_OK       0
#define FR_DISK_ERR 1
#define FR_NO_FILE  4
#define FR_NO_PATH  5

#define FA_READ          0x01
#define FA_WRITE         0x02
#define FA_CREATE_ALWAYS 0x08

typedef struct { size_t pos; int err; } FIL;
#define f_error(fp) ((fp)->err)

FRESULT f_open(FIL *fp, const char *path, int mode);
char   *f_gets(char *buff, int len, FIL *fp);
int     f_puts(const char *str, FIL *fp);
FRESULT f_close(FIL *fp);
#endif
