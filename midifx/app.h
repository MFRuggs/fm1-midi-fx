/* SPDX-License-Identifier: MPL-2.0 */
/* MIDI Moth for the M-VAVE FM-1: a box that sits between a sequencer and a mono synth. MIDI in on the 3.5 mm jack,
 * processed (chance, octave jumps, stutter, harmony), out over USB (the port plays host to the synth).
 * Built on fm1-base's template. This header is the app's half of the contract with the platform. */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "MIDI MOTH"
#define APP_SPLASH_RGB RGB(72, 190, 242)
#define APP_BLOCK 256u                   /* frames per audio block: 5.8 ms at 44.1 kHz */
#define APP_TICK                         /* the effects run on the 1 kHz tick: stutters need finer time than a block */
#define APP_USB_HOST_NAME                /* the synth plugged in, by its own name, for the screen */

/* the store: the app's objects, the panel calibration (the platform's) and Bluetooth's address and pairing among
 * them, and their flash offsets */
enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_BLE, OBJ_NOBJ };
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u}

#define APP_FILE_OBJS {{OBJ_SETTINGS, PLAT_FK_SETTINGS, PLAT_FF_READ | PLAT_FF_WRITE, "settings"}}
int app_file_busy(void);                 /* 1: no file written now */
void app_file_changed(uint32_t obj);     /* the computer wrote obj: load it again */

void app_init(void);
void app_tick(void);                     /* 1 kHz: MIDI in, the effects, MIDI out */
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);   /* audio interrupt: n stereo frames, 24-bit */
void app_panic(void);                    /* silence now (before an update rewrites the flash) */
void app_ui_init(void);
void app_frame(void);                    /* the UI: input and a redraw, about 60 times a second */
void app_input_only(void);               /* between frames: input only */
void app_say(const char *a, const char *b);

/* the host simulator's checks (host/plat_host.c "expect") */
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
