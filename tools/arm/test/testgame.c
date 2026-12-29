/* testgame.c -- the game's side of the test build (see testsdl.c): straight into a race. */
#include <stdio.h>
#include <stdlib.h>
extern int gTestSwaps;
extern void arm_frame_done(void);
void T_frame_done(void) { arm_frame_done(); }
