/* refglue.c -- the reference build's (link_test.py --ref): the Xbox port's display-list interpreter drawn by its harness's software rasteriser; the pictures are
 * saved at the numbers the console build saves its own. */
#include <stdio.h>
#include <stdlib.h>
#include "arm.h"
extern int gTestSwaps;
const unsigned int* soft_framebuffer(int* w, int* h);
void soft_set_wide(void);
void arm_frame_done(void);
void _exit(int);
unsigned gGfxDropped, gGfxTris, gGfxCut, gGfxBehind, gGfxAway, gGfxOff;
int arm_menu_beat(void);
static int every, from, to = 1 << 30, ini; static const char* dir;
static int wanted(void) { return every && gTestSwaps >= from && gTestSwaps <= to && (gTestSwaps - from) % every == 0; }
extern void gfx_draw_tris(const void*, int), gfx_frame_begin(void);
void R_gfx_draw_tris(const void* v, int n) { if (wanted()) gfx_draw_tris(v, n); }
void R_gfx_frame_begin(void) { if (wanted()) gfx_frame_begin(); }
void host_frame_done(void) {
    if (!ini) { const char* e = getenv("SB_SHOT"); ini = 1; soft_set_wide(); if (e) sscanf(e, "%d:%d:%d", &every, &from, &to); dir = getenv("SB_SHOTDIR"); }
    if (wanted()) {
        int w, h; const unsigned* p = soft_framebuffer(&w, &h); char n[600]; FILE* f; snprintf(n, sizeof n, "%s/f%05d.ppm", dir, gTestSwaps); f = fopen(n, "wb");
        fprintf(f, "P6 %d %d 255\n", w, h); for (int i = 0; i < w * h; i++) fwrite(&p[i], 1, 3, f); fclose(f); }
    if (++gTestSwaps >= (getenv("SB_FRAMES") ? atoi(getenv("SB_FRAMES")) : 1 << 30)) _exit(0);
    arm_frame_done();
}
