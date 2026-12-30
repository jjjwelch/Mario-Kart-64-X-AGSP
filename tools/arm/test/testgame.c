/* testgame.c -- the game's side of the test build (see testsdl.c): straight into a race, as the menus begin one.
 *   SB_COURSE=n     that course (0-19), at picture SB_AT (default 30); SB_PLAYERS, SB_MODE (0 Grand Prix, 1 time trials, 2 versus, 3 battle), SB_CC (0-3: 50, 100,
 *                   150, extra), SB_CHAR=abcd (a digit for each player), SB_LAYOUT=1 (two players: side by side)
 *   SB_DEMO=1       the computer drives for the players, as in the title screen's demonstrations
 *   SB_DRIVE=mask   the computer drives for these players in an ordinary race
 *   SB_STATE=n      that state of the game instead (5: the award ceremony, 9: the credits) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ultra64.h>
#include <defines.h>
#include <main.h>
#include <common_structs.h>
#include "audio/internal.h"
#include "audio/data.h"
#include "audio/external.h"
extern s32 gLapCountByPlayerId[]; extern s32 gGPCurrentRaceRankByPlayerId[]; extern s32 gGamestate;
extern int gTestSwaps;
extern void arm_frame_done(void);
extern void mk_audio_fill(int frames);
extern int mk_audio_take(s16* out, int frames);
extern int arm_audio_init(void);
extern int force_30fps;
static int env(const char* n, int def) { const char* p = getenv(n); return p ? (int) strtol(p, 0, 0) : def; }
/* SB_PCM=file: no device; the sound that belongs to each picture goes there (26800 Hz, stereo, 16 bits) */
int T_audio_init(void) { return getenv("SB_PCM") ? 0 : arm_audio_init(); }
static void pcm(void) {
    static FILE* f; static s16 b[4000]; int n = force_30fps ? 894 : 447;
    if (!getenv("SB_PCM")) return;
    if (!f) f = fopen(getenv("SB_PCM"), "wb");
    /* SB_GULP=frames: as the console's device does it, that much at a time (1125: 42 ms) with 90 ms kept ahead */
    if (getenv("SB_GULP")) {
        static int due; const int g = env("SB_GULP", 1125); int m;
        for (due += n; due >= g; due -= g) { m = mk_audio_take(b, g); fwrite(b, 4, m, f); }
        mk_audio_fill(2412 + n); return;
    }
    /* SB_LAG=k: every 50th picture takes k times as long, by the sound */
    { static int at; int k = ++at % 50 == 0 ? env("SB_LAG", 1) : 1, m; for (; k > 0; k--) { mk_audio_fill(n); m = mk_audio_take(b, n); fwrite(b, 4, m, f); } }
    fflush(f);
}
extern s8 gCupSelection, gCourseIndexInCup, gPlayerCount;
extern s8 gCharacterSelections[4];
extern s8 gCupSelectionByCourseId[], gPerCupIndexByCourseId[];
extern s16 gCurrentCourseId;
extern s32 D_800DC540, gScreenModeSelection, gIsMirrorMode;
extern u16 gDemoMode;
extern s8 gDemoUseController, gGhostPlayerInit;
extern s8 gCharacterIdByGPOverallRank[];
extern void func_8000F124(void);
extern struct SequencePlayer gSequencePlayers[];
/* effects that sound though the game has forgotten them: nothing would ever stop these */
static void orphans(void) {
    static int since[16], told[16]; int c, b, i;
    for (c = 0; c < 16; c++) {
        struct SequenceChannel* ch = gSequencePlayers[2].channels[c]; int owned = 0;
        for (b = 0; b < SOUND_BANK_COUNT; b++) for (i = 0; i < 20; i++) if (sSoundBanks[b][i].soundStatus >= 2 && sSoundBanks[b][i].unk2C == c) owned = 1;
        /* ... or that are not the one the game has there: the last one's end, or this one's beginning, was lost */
        { static int wrong[16]; int id = -1; u32 bits = 0;
          for (b = 0; b < SOUND_BANK_COUNT; b++) for (i = 0; i < 20; i++) if (sSoundBanks[b][i].soundStatus >= 3 && sSoundBanks[b][i].unk2C == c) id = (bits = sSoundBanks[b][i].soundBits) & 255;
          if (id >= 0 && ch->enabled && id != (u8) ch->soundScriptIO[4]) { if (++wrong[c] == 30) { printf("WRONG at picture %d: channel %d plays %02x, the game has %08x there\n", gTestSwaps, c, (u8) ch->soundScriptIO[4], bits); fflush(stdout); } } else { if (wrong[c] >= 30) printf("... until picture %d\n", gTestSwaps); wrong[c] = 0; } }
        if (owned || !ch->enabled || !ch->layers[0] || !ch->layers[0]->enabled || ch->layers[0]->finished) { since[c] = 0; told[c] = 0; continue; }
        if (++since[c] >= 300 && !told[c]) { told[c] = 1; printf("ORPHAN at picture %d: channel %d, sound %02x\n", gTestSwaps, c, (u8) ch->soundScriptIO[4]); fflush(stdout); }
    }
}
void T_frame_done(void) {
    static int gone;
    if (!gone && (getenv("SB_COURSE") || getenv("SB_STATE")) && gTestSwaps >= env("SB_AT", 30)) {
        const char* who = getenv("SB_CHAR"); int i, n = env("SB_PLAYERS", 1);
        gone = 1;
        gModeSelection = env("SB_MODE", n > 1 ? 2 : 0); gCCSelection = env("SB_CC", 1); gIsMirrorMode = gCCSelection == 3;
        gPlayerCountSelection1 = gPlayerCount = n; gScreenModeSelection = n == 1 ? 0 : n > 2 ? 3 : env("SB_LAYOUT", 0) ? 2 : 1;
        for (i = 0; i < 4; i++) gCharacterSelections[i] = who && (int) strlen(who) > i ? who[i] - '0' : i;
        gCurrentCourseId = env("SB_COURSE", 0);
        gCupSelection = gCupSelectionByCourseId[gCurrentCourseId]; D_800DC540 = gCupSelection; gCourseIndexInCup = gPerCupIndexByCourseId[gCurrentCourseId];
        if (gModeSelection == 1) gGhostPlayerInit = 1;
        gDemoMode = env("SB_DEMO", 0); gDemoUseController = gDemoMode;
        for (i = 0; i < 8; i++) gCharacterIdByGPOverallRank[i] = i;
        func_8000F124();
        gGamestateNext = env("SB_STATE", 4);
    }
    if (getenv("SB_DRIVE") && gGamestate == 4) {
        int i, m = env("SB_DRIVE", 0);
        for (i = 0; i < 4; i++) if (m >> i & 1 && (gPlayers[i].type & PLAYER_HUMAN) && !(gPlayers[i].type & PLAYER_START_SEQUENCE)) gPlayers[i].type |= PLAYER_CPU;
    }
    { extern void use_thunder_item(Player*); if (getenv("SB_THUNDER") && gTestSwaps == env("SB_THUNDER", 0)) use_thunder_item(&gPlayers[env("SB_WHO", 0)]); }     /* lightning at that picture */
    { extern void consume_item(s32), func_8007ABFC(s32, s32); int i, k = env("SB_ITEMS", 0);     /* every so many pictures an item box for each player */
      if (k && gGamestate == 4 && gTestSwaps > 900) for (i = 0; i < gPlayerCountSelection1; i++) { if (gTestSwaps % k == k - 2) consume_item(i); if (gTestSwaps % k == 0) func_8007ABFC(i, 0); } }
    if (getenv("SB_SAY")) {
        extern s32 gMenuSelection; extern s16 gCurrentCourseId; static int g = -1, m, c, l; int l1 = gLapCountByPlayerId[0];
        if (g != gGamestate || m != gMenuSelection || c != gCurrentCourseId || l != l1) printf("SAY picture %d: state %d menu %d course %d lap %d rank %d\n", gTestSwaps, g = gGamestate, m = gMenuSelection, c = gCurrentCourseId, l = l1, gGPCurrentRaceRankByPlayerId[0]);
        fflush(stdout);
    }
    orphans();
    arm_frame_done();
    pcm();
}
