/* mk_host.h -- what the console's side (Platform/arm) and the game's side of it (mk_host.c, mk_audio.c, gfx_arm.c) have of each other. */
#ifndef MK_HOST_H
#define MK_HOST_H
#include <stdint.h>

#define MK_AUDIO_RATE 26800             /* the rate the game makes its sound at (src/audio/audio_session_presets.c) */

/* the game (src/main.c) */
void mk64_run(void);                    /* its main loop: it does not return */

/* a pad as the N64's (arm_pads.c) */
typedef struct { uint16_t buttons; int8_t x, y; uint8_t connected; } MkPad;
void arm_pad_read(int player, MkPad *p);
#define MK_A 0x8000
#define MK_B 0x4000
#define MK_Z 0x2000
#define MK_START 0x1000
#define MK_DU 0x0800
#define MK_DD 0x0400
#define MK_DL 0x0200
#define MK_DR 0x0100
#define MK_L 0x0020
#define MK_R 0x0010
#define MK_CU 0x0008
#define MK_CD 0x0004
#define MK_CL 0x0002
#define MK_CR 0x0001

/* the time and the pace (arm_sys.c) */
uint64_t arm_time_ns(void);
int arm_pace(int fields);
void arm_pace_reset(void);
void arm_frame_done(void);
void arm_loading(void);                 /* now and then while something is loaded or unpacked: the sound goes on */

/* the saves (arm_save.c) */
enum { SAVE_EEPROM, SAVE_GHOSTS, SAVE_SLOTS };
int arm_save_read(int slot, void *to, int size);        /* 0: there is none yet */
void arm_save_write(int slot, const void *from, int size);
void arm_save_delete(int slot);

/* the sound (mk_audio.c makes it on the game's thread; arm_audio.c plays it) */
void mk_audio_start(void);
void mk_audio_fill(int frames);
int mk_audio_waiting(void);
int mk_audio_take(int16_t *out, int frames);
#endif
