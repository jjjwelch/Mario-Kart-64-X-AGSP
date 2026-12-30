/* mk_audio.c -- the game's sound, made on the console's processor.
 *
 * The game's own sound program (src/audio) is the N64's: src/audio/synthesis.c says what is to be done with every note, 160 samples at a time, as commands to
 * the N64's sound processor. The commands (src/audio/mixer.h) are plain functions here, on a small piece of memory laid out as that processor's was: unpack
 * the samples, bring them to the note's pitch, mix them into the left, the right and the two echo channels.
 *
 * It is made on the game's thread, a little ahead of what plays (mk_audio_fill), into a ring that the thread in arm_audio.c takes from: the sound program was
 * never meant to run at the same moment as the game. */
#include <arm_neon.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <ultra64.h>
#include "audio/internal.h"
#include "audio/data.h"
#include "audio/heap.h"
#include "audio/load.h"
#include "audio/synthesis.h"
#include "audio/mixer.h"
#include "arm.h"
#include "mk_host.h"

#define UP16(v) (((v) + 15) & ~15)
#define UP32(v) (((v) + 31) & ~31)

static uint8_t sMem[64 + 4096 + 256] __attribute__((aligned(16)));
#define AT(a) (sMem + 64 + (a))
#define S16(a) ((int16_t *)AT(a))
static struct { uint16_t in, out, n; } sBuf;                    /* aSetBuffer's */
static struct { uint16_t vol[2], rate[2], wet; } sEnv;
static int16_t sBook[8][2][8];
static const int16_t *sLoop;

static const int16_t sTaps[64][4] = {
    {0x0c39, 0x66ad, 0x0d46, 0xffdf}, {0x0b39, 0x6696, 0x0e5f, 0xffd8}, {0x0a44, 0x6669, 0x0f83, 0xffd0}, {0x095a, 0x6626, 0x10b4, 0xffc8},
    {0x087d, 0x65cd, 0x11f0, 0xffbf}, {0x07ab, 0x655e, 0x1338, 0xffb6}, {0x06e4, 0x64d9, 0x148c, 0xffac}, {0x0628, 0x643f, 0x15eb, 0xffa1},
    {0x0577, 0x638f, 0x1756, 0xff96}, {0x04d1, 0x62cb, 0x18cb, 0xff8a}, {0x0435, 0x61f3, 0x1a4c, 0xff7e}, {0x03a4, 0x6106, 0x1bd7, 0xff71},
    {0x031c, 0x6007, 0x1d6c, 0xff64}, {0x029f, 0x5ef5, 0x1f0b, 0xff56}, {0x022a, 0x5dd0, 0x20b3, 0xff48}, {0x01be, 0x5c9a, 0x2264, 0xff3a},
    {0x015b, 0x5b53, 0x241e, 0xff2c}, {0x0101, 0x59fc, 0x25e0, 0xff1e}, {0x00ae, 0x5896, 0x27a9, 0xff10}, {0x0063, 0x5720, 0x297a, 0xff02},
    {0x001f, 0x559d, 0x2b50, 0xfef4}, {0xffe2, 0x540d, 0x2d2c, 0xfee8}, {0xffac, 0x5270, 0x2f0d, 0xfedb}, {0xff7c, 0x50c7, 0x30f3, 0xfed0},
    {0xff53, 0x4f14, 0x32dc, 0xfec6}, {0xff2e, 0x4d57, 0x34c8, 0xfebd}, {0xff0f, 0x4b91, 0x36b6, 0xfeb6}, {0xfef5, 0x49c2, 0x38a5, 0xfeb0},
    {0xfedf, 0x47ed, 0x3a95, 0xfeac}, {0xfece, 0x4611, 0x3c85, 0xfeab}, {0xfec0, 0x4430, 0x3e74, 0xfeac}, {0xfeb6, 0x424a, 0x4060, 0xfeaf},
    {0xfeaf, 0x4060, 0x424a, 0xfeb6}, {0xfeac, 0x3e74, 0x4430, 0xfec0}, {0xfeab, 0x3c85, 0x4611, 0xfece}, {0xfeac, 0x3a95, 0x47ed, 0xfedf},
    {0xfeb0, 0x38a5, 0x49c2, 0xfef5}, {0xfeb6, 0x36b6, 0x4b91, 0xff0f}, {0xfebd, 0x34c8, 0x4d57, 0xff2e}, {0xfec6, 0x32dc, 0x4f14, 0xff53},
    {0xfed0, 0x30f3, 0x50c7, 0xff7c}, {0xfedb, 0x2f0d, 0x5270, 0xffac}, {0xfee8, 0x2d2c, 0x540d, 0xffe2}, {0xfef4, 0x2b50, 0x559d, 0x001f},
    {0xff02, 0x297a, 0x5720, 0x0063}, {0xff10, 0x27a9, 0x5896, 0x00ae}, {0xff1e, 0x25e0, 0x59fc, 0x0101}, {0xff2c, 0x241e, 0x5b53, 0x015b},
    {0xff3a, 0x2264, 0x5c9a, 0x01be}, {0xff48, 0x20b3, 0x5dd0, 0x022a}, {0xff56, 0x1f0b, 0x5ef5, 0x029f}, {0xff64, 0x1d6c, 0x6007, 0x031c},
    {0xff71, 0x1bd7, 0x6106, 0x03a4}, {0xff7e, 0x1a4c, 0x61f3, 0x0435}, {0xff8a, 0x18cb, 0x62cb, 0x04d1}, {0xff96, 0x1756, 0x638f, 0x0577},
    {0xffa1, 0x15eb, 0x643f, 0x0628}, {0xffac, 0x148c, 0x64d9, 0x06e4}, {0xffb6, 0x1338, 0x655e, 0x07ab}, {0xffbf, 0x11f0, 0x65cd, 0x087d},
    {0xffc8, 0x10b4, 0x6626, 0x095a}, {0xffd0, 0x0f83, 0x6669, 0x0a44}, {0xffd8, 0x0e5f, 0x6696, 0x0b39}, {0xffdf, 0x0d46, 0x66ad, 0x0c39},
};

/* ================================================================ the commands */
void aClearBufferImpl(uint16_t a, int n) { if (n > 0) memset(AT(a), 0, UP16(n)); }
void aLoadBufferImpl(const void *from, uint16_t a, uint16_t n) { memcpy(AT(a), from, n & ~15); }
void aSaveBufferImpl(uint16_t a, int16_t *to, uint16_t n) { memcpy(to, AT(a), n & ~15); }
void aSetBufferImpl(uint8_t f, uint16_t in, uint16_t out, uint16_t n) { (void)f; sBuf.in = in; sBuf.out = out; sBuf.n = n; }
void aDMEMMoveImpl(uint16_t in, uint16_t out, int n) { if (n > 0) memmove(AT(out), AT(in), UP16(n)); }
void aSetLoopImpl(ADPCM_STATE *s) { sLoop = (const int16_t *)s; }

/* one block, over and over behind each other: the wave of a note that is made rather than recorded */
void aDMEMMove2Impl(uint8_t times, uint16_t in, uint16_t out, uint16_t n)
{
    for (; times > 0; times--, out += n) memmove(AT(out), AT(in), n);
}

/* the instruments' tables lie in the ROM's byte order */
static void from_rom(int16_t *to, const int16_t *from, int n)
{
    int i;

    for (i = 0; i < n; i += 8) vst1q_s16(to + i, vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8((const uint8_t *)(from + i)))));
}

void aLoadADPCMImpl(int bytes, const int16_t *book)
{
    from_rom(sBook[0][0], book, (bytes > (int)sizeof(sBook) ? (int)sizeof(sBook) : bytes) / 2);
}

/* 9 bytes to 16 samples: each from the two before it by the table, and 4 bits of its own */
void aADPCMdecImpl(uint8_t flags, ADPCM_STATE state)
{
    static const int8_t at0[] = { -1, 0, -1, 0, -1, 1, -1, 1, -1, 2, -1, 2, -1, 3, -1, 3 }, at1[] = { -1, 4, -1, 4, -1, 5, -1, 5, -1, 6, -1, 6, -1, 7, -1, 7 };
    static const int16_t by[] = { 1, 16, 1, 16, 1, 16, 1, 16 }, first[] = { 0, 0, 0, 0, 0, 0, 0, 1 << 11 };
    const int8x16_t p0 = vld1q_s8(at0), p1 = vld1q_s8(at1);
    const int16x8_t mult = vld1q_s16(by), mask = vdupq_n_s16((int16_t)0xF000), one = vld1q_s16(first);
    const uint8_t *in = AT(sBuf.in);
    int16_t *out = S16(sBuf.out);
    int n = UP32(sBuf.n), i, k;
    int16x8_t last;

    if (flags & A_INIT) memset(out, 0, 32);
    else if (flags & A_LOOP) from_rom(out, sLoop, 16);
    else memcpy(out, state, 32);
    out += 16;
    last = vld1q_s16(out - 8);
    for (; n > 0; n -= 32, in += 8)
    {
        const int shift = *in >> 4;
        const int16_t (*tbl)[8] = sBook[*in++ & 7];
        const int8x8_t v = vld1_s8((const int8_t *)in);
        const int16x8_t t0 = vld1q_s16(tbl[0]), t1 = vld1q_s16(tbl[1]), down = vdupq_n_s16((int16_t)(shift - 12));
        int16x8_t x[2] = { vreinterpretq_s16_s8(vcombine_s8(vtbl1_s8(v, vget_low_s8(p0)), vtbl1_s8(v, vget_high_s8(p0)))),
                           vreinterpretq_s16_s8(vcombine_s8(vtbl1_s8(v, vget_low_s8(p1)), vtbl1_s8(v, vget_high_s8(p1)))) };
        int16x8_t t[8];

        t[0] = vextq_s16(one, t1, 7); t[1] = vextq_s16(one, t1, 6); t[2] = vextq_s16(one, t1, 5); t[3] = vextq_s16(one, t1, 4);
        t[4] = vextq_s16(one, t1, 3); t[5] = vextq_s16(one, t1, 2); t[6] = vextq_s16(one, t1, 1); t[7] = one;
        for (k = 0; k < 2; k++) x[k] = vqshlq_s16(vandq_s16(vmulq_s16(x[k], mult), mask), down);
        for (i = 0; i < 2; i++)
        {
            const int16x4_t l = vget_high_s16(last), a = vget_low_s16(x[i]), b = vget_high_s16(x[i]);
            int32x4_t s0 = vmlal_lane_s16(vmull_lane_s16(vget_low_s16(t0), l, 2), vget_low_s16(t1), l, 3);
            int32x4_t s1 = vmlal_lane_s16(vmull_lane_s16(vget_high_s16(t0), l, 2), vget_high_s16(t1), l, 3);

            s0 = vmlal_lane_s16(s0, vget_low_s16(t[0]), a, 0); s0 = vmlal_lane_s16(s0, vget_low_s16(t[1]), a, 1);
            s0 = vmlal_lane_s16(s0, vget_low_s16(t[2]), a, 2); s0 = vmlal_lane_s16(s0, vget_low_s16(t[3]), a, 3);
            s1 = vmlal_lane_s16(s1, vget_high_s16(t[0]), a, 0); s1 = vmlal_lane_s16(s1, vget_high_s16(t[1]), a, 1);
            s1 = vmlal_lane_s16(s1, vget_high_s16(t[2]), a, 2); s1 = vmlal_lane_s16(s1, vget_high_s16(t[3]), a, 3);
            s1 = vmlal_lane_s16(s1, vget_high_s16(t[4]), b, 0); s1 = vmlal_lane_s16(s1, vget_high_s16(t[5]), b, 1);
            s1 = vmlal_lane_s16(s1, vget_high_s16(t[6]), b, 2); s1 = vmlal_lane_s16(s1, vget_high_s16(t[7]), b, 3);
            last = vcombine_s16(vqshrn_n_s32(s0, 11), vqshrn_n_s32(s1, 11));
            vst1q_s16(out, last);
            out += 8;
        }
    }
    memcpy(state, out - 16, 32);
}

/* to another pitch: every sample from the four round its place */
void aResampleImpl(uint8_t flags, uint16_t pitch, RESAMPLE_STATE state)
{
    int16_t was[16], *const start = S16(sBuf.in), *in = start, *out = S16(sBuf.out);
    int n = UP16(sBuf.n), i;
    uint32_t at;
    const uint32_t step = (uint32_t)pitch << 1;

    if (flags & A_INIT) memset(was, 0, sizeof(was));
    else memcpy(was, state, 32);
    if (flags & 2) { memcpy(in - 8, was + 8, 16); in -= was[5] / 2; }
    in -= 4;
    at = (uint16_t)was[4];
    memcpy(in, was, 8);
    do
    {
        int16x4_t s[8];
        int16x4x2_t z;
        int16x4_t a, b, c, d;

        for (i = 0; i < 8; i++, at += step) s[i] = vqrdmulh_s16(vld1_s16(&in[at >> 16]), vld1_s16(sTaps[at >> 10 & 63]));
        a = vpadd_s16(s[0], s[1]); b = vpadd_s16(s[2], s[3]); c = vpadd_s16(s[4], s[5]); d = vpadd_s16(s[6], s[7]);
        z = vuzp_s16(a, b); a = vqadd_s16(z.val[0], z.val[1]);
        z = vuzp_s16(c, d); c = vqadd_s16(z.val[0], z.val[1]);
        vst1q_s16(out, vcombine_s16(a, c));
        out += 8;
        n -= 16;
    } while (n > 0);
    in += at >> 16;
    state[4] = (int16_t)at;
    memcpy(state, in, 8);
    i = (int)(in - start + 4) & 7;
    in -= i;
    if (i != 0) i = -8 - i;
    state[5] = (int16_t)i;
    memcpy(state + 8, in, 16);
}

/* (the echo's share stays as it is through a piece: this game's sound program has no ramp for it) */
void aEnvSetup1Impl(uint8_t wet, uint16_t unused, uint16_t rateLeft, uint16_t rateRight)
{
    (void)unused;
    sEnv.wet = (uint16_t)(wet << 8);
    sEnv.rate[0] = rateLeft;
    sEnv.rate[1] = rateRight;
}
void aEnvSetup2Impl(uint16_t left, uint16_t right) { sEnv.vol[0] = left; sEnv.vol[1] = right; }

static inline int16x8_t part(int16x8_t x, uint16_t vol)
{
    const int32x4_t v = vdupq_n_s32(vol);

    return vcombine_s16(vshrn_n_s32(vmulq_s32(vmovl_s16(vget_low_s16(x)), v), 16), vshrn_n_s32(vmulq_s32(vmovl_s16(vget_high_s16(x)), v), 16));
}

/* a note into the left and the right channel, louder or softer by the 8 samples, and of that into the echo's */
void aEnvMixerImpl(uint16_t inAt, uint16_t count, int swap, int negLeft, int negRight, uint16_t dl, uint16_t dr, uint16_t wl, uint16_t wr)
{
    const int16_t *in = S16(inAt);
    int16_t *out[4] = { S16(dl), S16(dr), S16(swap ? wr : wl), S16(swap ? wl : wr) };
    const int16x8_t neg[2] = { vdupq_n_s16(negLeft ? -1 : 0), vdupq_n_s16(negRight ? -1 : 0) };
    int n = UP16(count), c;

    if (!((sEnv.vol[0] | sEnv.vol[1] | sEnv.rate[0] | sEnv.rate[1]) || negLeft || negRight)) return;
    for (; n > 0; n -= 8, in += 8)
    {
        const int16x8_t x = vld1q_s16(in);

        for (c = 0; c < 2; c++)
        {
            const int16x8_t v = veorq_s16(part(x, sEnv.vol[c]), neg[c]);

            vst1q_s16(out[c], vqaddq_s16(vld1q_s16(out[c]), v));
            out[c] += 8;
            if (sEnv.wet) { vst1q_s16(out[2 + c], vqaddq_s16(vld1q_s16(out[2 + c]), part(v, sEnv.wet))); out[2 + c] += 8; }
            sEnv.vol[c] += sEnv.rate[c];
        }
    }
}

void aSMixImpl(uint16_t in, uint16_t out, uint16_t n)
{
    int i;

    for (i = 0; i < UP16(n) / 2; i += 8) vst1q_s16(S16(out) + i, vqaddq_s16(vld1q_s16(S16(out) + i), vld1q_s16(S16(in) + i)));
}

void aMixImpl(int16_t gain, uint16_t in, uint16_t out, uint16_t n)
{
    int i;

    for (i = 0; i < UP16(n) / 2; i += 8) vst1q_s16(S16(out) + i, vqaddq_s16(vld1q_s16(S16(out) + i), vqdmulhq_n_s16(vld1q_s16(S16(in) + i), gain)));
}

void aDownsampleHalfImpl(uint16_t samples, uint16_t in, uint16_t out)
{
    const int16_t *s = S16(in);
    int16_t *d = S16(out);
    int i;

    for (i = 0; i < samples; i += 8, s += 16, d += 8) vst1q_s16(d, vld2q_s16(s).val[0]);
}

void aInterleaveImpl(uint16_t left, uint16_t right)
{
    const int16_t *l = S16(left), *r = S16(right);
    int16_t *d = S16(sBuf.out);
    int n = UP16(sBuf.n) / 2;

    for (; n > 0; n -= 8, l += 8, r += 8, d += 16) { const int16x8x2_t x = { { vld1q_s16(l), vld1q_s16(r) } }; vst2q_s16(d, x); }
}

/* ================================================================ the ring */
#define RING 16384              /* frames, a power of two: 0.6 s */
static int16_t sRing[RING * 2];
static volatile uint32_t sHead, sTail;
static int sLive;

void create_next_audio_buffer(s16 *samples, u32 num_samples);
extern volatile u8 gAudioResetStatus;

void mk_audio_fill(int frames)
{
    static int16_t piece[(480 + 16) * 2] __attribute__((aligned(16)));
    int k;

    if (!sLive) return;
    for (k = 0; k < 24 && (int)(sHead - sTail) < frames; k++)
    {
        const int n = gAudioBufferParameters.samplesPerFrameTarget;             /* one of the N64's video fields */
        const uint32_t head = sHead;
        int i;

        if (n > 480) return;
        if (gAudioResetStatus != 0 || n == 0) { memset(piece, 0, sizeof(piece)); create_next_audio_buffer(piece, 0); if (n == 0) continue; }
        else create_next_audio_buffer(piece, (u32)n);
        for (i = 0; i < n; i++) memcpy(&sRing[((head + (uint32_t)i) & (RING - 1)) * 2], &piece[i * 2], 4);
        __sync_synchronize();
        sHead = head + (uint32_t)n;
    }
}

/* The original starts the whole sound system again, with its own number of voices and its own echo, when a race
 * or a menu begins: the players stop, what still sounds fades in a third of a second, everything is loaded anew.
 * (Without this the effects' script could miss how many are playing, and look sounds up in the wrong tables.) */
void mk_audio_reset(int preset)
{
    static int16_t piece[(480 + 16) * 2] __attribute__((aligned(16)));
    extern u8 gAudioResetPresetIdToLoad;
    int k;

    gAudioResetPresetIdToLoad = (u8)preset;
    gAudioResetStatus = 5;
    for (k = 0; k < 64 && gAudioResetStatus != 0; k++)
    {
        const int n = gAudioBufferParameters.samplesPerFrameTarget;
        const uint32_t head = sHead;
        int i;

        if (gAudioResetStatus < 3 || n > 480) { audio_shut_down_and_reset_step(); continue; }
        create_next_audio_buffer(piece, (u32)n);
        if (gAudioResetStatus < 3 || !sLive || (int)(head + (uint32_t)n - sTail) > RING) continue;
        for (i = 0; i < n; i++) memcpy(&sRing[((head + (uint32_t)i) & (RING - 1)) * 2], &piece[i * 2], 4);
        __sync_synchronize();
        sHead = head + (uint32_t)n;
    }
}

int mk_audio_waiting(void) { return (int)(sHead - sTail); }

int mk_audio_take(int16_t *out, int frames)
{
    const uint32_t tail = sTail;
    int have = (int)(sHead - tail), i;

    __sync_synchronize();
    if (have > frames) have = frames;
    for (i = 0; i < have; i++) memcpy(&out[i * 2], &sRing[((tail + (uint32_t)i) & (RING - 1)) * 2], 4);
    memset(out + have * 2, 0, (size_t)(frames - have) * 4);
    __sync_synchronize();
    sTail = tail + (uint32_t)have;
    return have;
}

/* ================================================================ the ROM's pieces of it */
extern u8 *_audio_banksSegmentRomStart, *_audio_tablesSegmentRomStart, *_instrument_setsSegmentRomStart, *_sequencesSegmentRomStart;
void audio_init(void);
void sound_init(void);

static u8 *whole(const char *name, size_t least)
{
    char p[64];
    FILE *f;
    long n;
    u8 *d;

    snprintf(p, sizeof(p), "dc_data/%s.bin", name);
    if ((f = fopen(p, "rb")) == NULL) { arm_log("%s is missing\n", p); arm_exit_now(); }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    rewind(f);
    d = memalign(32, (size_t)n + 64 < least ? least : (size_t)n + 64);
    if (d == NULL || fread(d, 1, (size_t)n, f) != (size_t)n) { arm_log("%s was not read\n", p); arm_exit_now(); }
    fclose(f);
    return d;
}

void mk_audio_start(void)
{
    _audio_banksSegmentRomStart = whole("audiobanks", 0);
    _audio_tablesSegmentRomStart = whole("audiotables", 0);
    _instrument_setsSegmentRomStart = whole("instrument_sets", 256);
    _sequencesSegmentRomStart = whole("sequences", 0);
    audio_init();
    sound_init();
    sLive = 1;
}
