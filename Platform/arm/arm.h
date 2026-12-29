/* arm.h -- what Platform/arm's files share. */
#ifndef ARM_H
#define ARM_H
#include <stdint.h>

int arm_cfg_int(const char *key, int def);              /* mk64.ini (next to the program): key=value lines */
void arm_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));       /* mk64.log; the last run's is mk64.prev.log */
void arm_log_flush(void);
uint64_t arm_now_ms(void);
void arm_exit_now(void);
void arm_fpu_setup(void);                               /* every thread that runs the game's code */
void arm_display_beat(double us);                       /* the display showed a picture then */

void arm_pads_init(void);                               /* arm_pads.c */
int arm_audio_init(void);                               /* arm_audio.c */
int arm_audio_ahead(void);                              /* frames of sound to keep made */
void arm_audio_report(char *out, int n);
void arm_audio_short(void);                             /* it ran out for no reason of the game's */
void arm_save_frame(void);                              /* arm_save.c: once a picture: what the game has finished writing */
void arm_save_flush(void);
void gfx_init(void);                                    /* gfx_arm.c */
#endif
