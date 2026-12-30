/***************************************************************************
**  Host tests for the HUD part of the CONFIG.TXT parser, FlySight/config.c.
**
**  The real parser over an in-memory file. Written for AL_Color (0.0.49): the
**  key is a palette code, so an impossible one must mean "default" and never
**  the nearest possible one, and — like AL_Units, AL_Dec and AL_Unit_Show — it
**  must not by itself switch the HUD away from the built-in layout. Said twice
**  under one AL_Line it means nothing at all; config.c says why.
****************************************************************************/
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "ff.h"
#include "state.h"

static int g_checks = 0, g_fail = 0;
#define CHECK(cond) do { \
	g_checks++; \
	if (!(cond)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #cond); } \
} while (0)

/* ---------------- one file in memory ---------------- */
static char g_file[20000];

FRESULT f_open(FIL *fp, const char *path, int mode)
{
	(void)path;
	fp->pos = 0;
	fp->err = 0;
	if (mode & FA_WRITE) g_file[0] = '\0';
	return FR_OK;
}
char *f_gets(char *buff, int len, FIL *fp)
{
	int n = 0;
	while (n < len - 1 && g_file[fp->pos] != '\0') {
		buff[n++] = g_file[fp->pos++];
		if (buff[n - 1] == '\n') break;
	}
	buff[n] = '\0';
	return n ? buff : NULL;
}
int f_puts(const char *str, FIL *fp)
{
	(void)fp;
	snprintf(g_file, sizeof(g_file), "%s", str);
	return (int)strlen(str);
}
FRESULT f_close(FIL *fp) { (void)fp; return FR_OK; }

static const FS_State_Data_t g_state;
const FS_State_Data_t *FS_State_Get(void) { return &g_state; }

static const FS_Config_Data_t *parse(const char *text)
{
	snprintf(g_file, sizeof(g_file), "%s", text);
	FS_Config_Init();
	CHECK(FS_Config_Read("/config.txt") == FS_CONFIG_OK);
	return FS_Config_Get();
}

int main(void)
{
	const FS_Config_Data_t *c;

	/* The range, and everything outside it. */
	static const struct { const char *text; int want; } v[] = {
		{ "0", 0 }, { "1", 1 }, { "195", 195 }, { "255", 255 },
		{ "256", 0 }, { "300", 0 }, { "-1", 0 }, { "65791", 0 }, { "red", 0 },
	};
	for (unsigned i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
		char text[100];
		snprintf(text, sizeof(text), "AL_Line: 0\nAL_Color: %s ; note\nAL_X: 100\n", v[i].text);
		c = parse(text);
		CHECK(c->al_layout.count == 1);
		CHECK(c->al_layout.el[0].color == v[i].want);
		CHECK(c->al_layout.el[0].x == 100);
	}

	/* Absent: the default. */
	c = parse("AL_Line: 0\nAL_X: 100\n");
	CHECK(c->al_layout.el[0].color == FS_HUD_COLOR_DEFAULT);

	/* Repeated: cancelled, for good, whatever the values and whatever comes
	 * between them. */
	static const char *const twice[] = {
		"AL_Line: 0\nAL_X: 1\nAL_Color: 60\nAL_Color: 195\n",
		"AL_Line: 0\nAL_X: 1\nAL_Color: 60\nAL_Color: 60\n",
		"AL_Line: 0\nAL_X: 1\nAL_Color: 60\nAL_Color: 300\n",
		"AL_Line: 0\nAL_X: 1\nAL_Color: 0\nAL_Color: 195\n",
		"AL_Line: 0\nAL_X: 1\nAL_Color: 300\nAL_Color: 195\n",
		"AL_Line: 0\nAL_Color: 60\nAL_X: 1\nAL_Color: 195\nAL_Dec: 1\nAL_Color: 4\n",
	};
	for (unsigned i = 0; i < sizeof(twice) / sizeof(twice[0]); i++)
		CHECK(parse(twice[i])->al_layout.el[0].color == FS_HUD_COLOR_DEFAULT);

	/* What an app that does not know the key makes of a coloured layout: every
	 * AL_Color in a heap under the last element. Nobody gets a stray colour,
	 * and a new element after the heap starts afresh. */
	c = parse("AL_Line: 0\nAL_X: 1\nAL_Line: 1\nAL_X: 2\n"
	          "AL_Color: 60\nAL_Color: 0\nAL_Color: 195\n"
	          "AL_Line: 2\nAL_Color: 4\nAL_X: 3\n");
	CHECK(c->al_layout.count == 3);
	CHECK(c->al_layout.el[0].color == 0);
	CHECK(c->al_layout.el[1].color == 0);
	CHECK(c->al_layout.el[2].color == 4);
	CHECK(c->al_layout.el[1].x == 2);

	/* Each element has its own, in any order among the keys. */
	c = parse("AL_Line: 0\nAL_X: 1\nAL_Color: 60\n"
	          "AL_Line: 1\nAL_X: 2\n"
	          "AL_Line: 100\nAL_Color: 195\nAL_X: 3\n");
	CHECK(c->al_layout.count == 3);
	CHECK(c->al_layout.el[0].color == 60);
	CHECK(c->al_layout.el[1].color == 0);
	CHECK(c->al_layout.el[2].color == 195);

	/* Under a rejected AL_Line it touches nobody: an impossible id... */
	c = parse("AL_Line: 0\nAL_X: 1\nAL_Color: 60\n"
	          "AL_Line: 999\nAL_Color: 195\n");
	CHECK(c->al_layout.count == 1);
	CHECK(c->al_layout.el[0].color == 60);
	/* ...a ninth element... */
	{
		char text[600] = "";
		for (int i = 0; i < 9; i++)
			sprintf(text + strlen(text), "AL_Line: 0\nAL_X: 1\nAL_Color: %d\n", 10 + i);
		c = parse(text);
		CHECK(c->al_layout.count == FS_HUD_MAX_ELEMENTS);
		CHECK(c->al_layout.el[FS_HUD_MAX_ELEMENTS - 1].color == 17);
	}
	/* ...or no AL_Line at all, which must not paint the built-in layout. */
	c = parse("AL_Color: 195\n");
	for (int i = 0; i < c->al_layout.count; i++)
		CHECK(c->al_layout.el[i].color == FS_HUD_COLOR_DEFAULT);

	/* It states no position. */
	c = parse("AL_Line: 0\nAL_Color: 195\n");
	CHECK(c->al_layout_valid == 0);
	c = parse("AL_Line: 0\nAL_Color: 195\nAL_Y: 5\n");
	CHECK(c->al_layout_valid == 1);

	/* A second file, read over the first, starts its elements clean. */
	parse("AL_Line: 0\nAL_Color: 195\nAL_X: 1\n");
	snprintf(g_file, sizeof(g_file), "AL_Line: 0\nAL_X: 1\n");
	CHECK(FS_Config_Read("/other.txt") == FS_CONFIG_OK);
	CHECK(FS_Config_Get()->al_layout.el[0].color == FS_HUD_COLOR_DEFAULT);

	/* The template written to an empty card explains the key and uses it as
	 * the default, so it parses to a layout with no colour in it. */
	CHECK(FS_Config_Write("/config.txt") == FS_CONFIG_OK);
	CHECK(strstr(g_file, "\nAL_Color:") != NULL);
	FS_Config_Init();
	CHECK(FS_Config_Read("/config.txt") == FS_CONFIG_OK);
	c = FS_Config_Get();
	CHECK(c->al_layout_valid == 1);
	CHECK(c->al_layout.count == 6);
	for (int i = 0; i < c->al_layout.count; i++)
		CHECK(c->al_layout.el[i].color == FS_HUD_COLOR_DEFAULT);

	printf("config: %d/%d checks passed\n", g_checks - g_fail, g_checks);
	return g_fail ? 1 : 0;
}
