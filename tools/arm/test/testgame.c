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
    if (getenv("SB_SAY")) {
        extern s32 gMenuSelection; extern s16 gCurrentCourseId; static int g = -1, m, c, l; int l1 = gLapCountByPlayerId[0];
        if (g != gGamestate || m != gMenuSelection || c != gCurrentCourseId || l != l1) printf("SAY picture %d: state %d menu %d course %d lap %d rank %d\n", gTestSwaps, g = gGamestate, m = gMenuSelection, c = gCurrentCourseId, l = l1, gGPCurrentRaceRankByPlayerId[0]);
        fflush(stdout);
    }
    arm_frame_done();
    pcm();
}
