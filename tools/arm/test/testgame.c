/* testgame.c -- the game's side of the test build (see testsdl.c): straight into a race, as the menus begin one.
 *   SB_COURSE=n     that course (0-19), at picture SB_AT (default 30); SB_PLAYERS, SB_MODE (0 Grand Prix, 1 time trials, 2 versus, 3 battle), SB_CC (0-3: 50, 100,
 *                   150, extra), SB_CHAR=abcd (a digit for each player), SB_LAYOUT=1 (two players: side by side)
 *   SB_DEMO=1       the computer drives for the players, as in the title screen's demonstrations
 *   SB_STATE=n      that state of the game instead (5: the award ceremony, 9: the credits) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ultra64.h>
#include <defines.h>
#include <main.h>
extern int gTestSwaps;
extern void arm_frame_done(void);
extern s8 gCupSelection, gCourseIndexInCup, gPlayerCount;
extern s8 gCharacterSelections[4];
extern s8 gCupSelectionByCourseId[], gPerCupIndexByCourseId[];
extern s16 gCurrentCourseId;
extern s32 D_800DC540, gScreenModeSelection, gIsMirrorMode;
extern u16 gDemoMode;
extern s8 gDemoUseController, gGhostPlayerInit;
extern s8 gCharacterIdByGPOverallRank[];
extern void func_8000F124(void);
static int env(const char* n, int def) { const char* p = getenv(n); return p ? (int) strtol(p, 0, 0) : def; }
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
    arm_frame_done();
}
