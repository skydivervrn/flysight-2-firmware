/***************************************************************************
**  FlySight 2 firmware — ActiveLook protocol helpers (PURE, host-testable)
**
**  These functions contain NO hardware/HAL/BLE dependencies so they can be
**  unit-tested on the host (see Tests/test_activelook.c). The BLE transport
**  (activelook_client.c) and the display logic (activelook_mode0.c) build on
**  top of these.
****************************************************************************/
#ifndef ACTIVELOOK_PROTO_H_
#define ACTIVELOOK_PROTO_H_

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* ActiveLook command IDs (subset we use) */
#define AL_CMD_CLEAR          0x01u
#define AL_CMD_BATTERY        0x05u
#define AL_CMD_VERS           0x06u
#define AL_CMD_LUMA           0x10u
#define AL_CMD_COLOR          0x30u
#define AL_CMD_LINE           0x32u
#define AL_CMD_RECT           0x33u  /* outline only  */
#define AL_CMD_RECTF          0x34u  /* filled        */
#define AL_CMD_TXT            0x37u
#define AL_CMD_HOLD_FLUSH     0x39u
/* Colour glasses only. The two above that take a level — AL_CMD_COLOR (0x30),
 * grey despite its name, and AL_CMD_TXT (0x37) — each have a twin that takes a
 * red-green palette code instead. RG in the name keeps them apart. */
#define AL_CMD_RG_PEN         0x3Du  /* like 0x30: applies to later shapes  */
#define AL_CMD_RG_TXT         0x3Eu  /* like 0x37: carries its own colour   */
#define AL_CMD_LAYOUT_SAVE    0x60u
#define AL_CMD_LAYOUT_DISPLAY 0x62u
#define AL_CMD_PAGE_SAVE      0x80u
#define AL_CMD_PAGE_DISPLAY   0x83u
#define AL_CMD_PAGE_CLEARDISP 0x86u
#define AL_CMD_CFG_WRITE      0xD0u
#define AL_CMD_CFG_SET        0xD2u

/* holdFlush actions */
#define AL_HOLD   0x00u
#define AL_FLUSH  0x01u
#define AL_RESET  0xFFu

/* ActiveLook flow-control bytes on the Control characteristic (...CB9) */
#define AL_FLOW_OK            0x01u  /* OK to send                      */
#define AL_FLOW_STOP          0x02u  /* RX buffer >=75%, pause sending  */
#define AL_FLOW_ERR_CMD       0x03u  /* command incomplete/corrupt      */
#define AL_FLOW_ERR_OVERFLOW  0x04u  /* RX queue overflow (engine reset)*/
#define AL_FLOW_ERR_NOCFG     0x06u  /* cfg-modifying cmd w/o cfgWrite  */

/* ActiveLook command-frame overhead: 0xFF cmd fmt len ... 0xAA  (1-byte len) */
#define AL_FRAME_OVERHEAD     5u
#define AL_FRAME_MAX          255u  /* 1-byte length field cap */

/*
 * Build an ActiveLook command frame with a 1-byte length and no QueryID:
 *   0xFF | cmd | 0x00 | total_len | data[datalen] | 0xAA
 * where total_len = datalen + 5 (the whole frame, header+footer included).
 *
 * Writes into `out` (capacity `outcap`). Returns the total frame length, or
 * 0 if it would not fit in `outcap` or exceeds the 255-byte 1-byte-length cap.
 * `data` may be NULL iff `datalen` == 0.
 */
size_t AL_BuildFrame(uint8_t *out, size_t outcap,
                     uint8_t cmd, const uint8_t *data, size_t datalen);

/*
 * Flow-control gate. Returns true only when the link is up AND the last
 * control byte received on ...CB9 permits sending (AL_FLOW_OK). Any STOP/error
 * byte, or link down, returns false.
 */
bool AL_FlowCanSend(uint8_t last_ctrl_byte, bool link_up);

/*
 * Build a complete ActiveLook txt (0x37) command frame:
 *   0xFF 0x37 0x00 len  x(2,BE) y(2,BE) rotation font color  <str> 0x00  0xAA
 * The string is NUL-terminated inside the payload (ActiveLook requires it).
 * Returns the total frame length, or 0 if it won't fit in outcap / exceeds 255.
 * `str` may be NULL (treated as empty).
 */
size_t AL_BuildText(uint8_t *out, size_t outcap,
                    int16_t x, int16_t y,
                    uint8_t rotation, uint8_t font, uint8_t color,
                    const char *str);

/*
 * The same draw in a palette colour: txtColor (0x3E). Identical payload, except
 * that the colour byte is a red-green code (0..255) and not a grey level.
 * ONLY for glasses with a colour display.
 */
size_t AL_BuildTextRG(uint8_t *out, size_t outcap,
                      int16_t x, int16_t y,
                      uint8_t rotation, uint8_t font, uint8_t rg,
                      const char *str);

/*
 * Set the colour of the shapes that follow: color (0x3D), one byte, the colour
 * counterpart of the grey level (0x30).
 *   0xFF 0x3D 0x00 0x06  rg  0xAA
 * ONLY for glasses with a colour display.
 */
size_t AL_BuildPenRG(uint8_t *out, size_t outcap, uint8_t rg);

/*
 * True when the glasses' Hardware Revision String (GATT 0x2A27) names a colour
 * display. The string reads ALKxx-MDPyyzzzz, where MDP08 is the colour module
 * and MDP05 the grey one. Anything else — NULL, empty, a module nobody has
 * described yet — is NOT colour: the colour commands exist only on colour
 * glasses, while the grey ones work on both.
 */
bool AL_HwRevisionIsColor(const char *hw);

/*
 * Build a two-point graphics frame — line (0x32), rect (0x33) or rectf (0x34),
 * which take the same payload:
 *   0xFF cmd 0x00 len  x0(2,BE) y0(2,BE) x1(2,BE) y1(2,BE)  0xAA
 *
 * Coordinates are signed on purpose: the glasses clip, so a shape may hang off
 * the panel. Returns the total frame length, or 0 if it won't fit in outcap.
 *
 * Unlike txt (0x37), these carry NO colour of their own — they use whatever
 * grey level the last AL_CMD_COLOR (0x30) set, which persists. Send one before
 * the first shape of a frame or inherit whatever the last frame left behind.
 */
size_t AL_BuildShape(uint8_t *out, size_t outcap, uint8_t cmd,
                     int16_t x0, int16_t y0, int16_t x1, int16_t y1);

/*
 * Battery percentage from millivolts, clamped to [0,100].
 * Linear across [AL_VBAT_EMPTY_MV, AL_VBAT_FULL_MV].
 */
#define AL_VBAT_EMPTY_MV  3300u
#define AL_VBAT_FULL_MV   4200u
uint8_t AL_BatteryPct(uint16_t mv);

#endif /* ACTIVELOOK_PROTO_H_ */
