/* arm_pads.c -- the console's pads (SDL) as the N64's four controllers.
 *
 * Players: the pads that are plugged in or paired, in SDL's order, then the console's own (always listed first by the system).
 *
 * Which pad button is which N64 button comes from buttons.txt (arm_padmap.h; the AGSP Game Tool's Controls tab writes it), or from the built-in layout,
 * which is the same text. */
#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arm.h"
#include "mk_host.h"

#define MAXSRC 8
#define STICK_MAX 80            /* the N64 stick's full deflection */
#define DEAD 7000               /* of the pad's stick's 32767, round the centre */
#define IDLE 8                  /* an N64 stick axis this near the centre lets the D-pad in */

typedef struct {
    SDL_JoystickID id;
    SDL_GameController *gc;
    SDL_Joystick *js;
    int stock;
    int kind;                   /* K_CONSOLE, K_PS4 or K_PAD: the buttons.txt section */
    int idx;                    /* SDL's device index (for the log) */
    uint32_t prev;
} Src;

static Src sSrc[MAXSRC];
static int sSrcN, sSeen = -1;

#include "arm_padmap.h"

static int is_stock(int idx)
{
    const char *n = SDL_JoystickNameForIndex(idx);

    return (n && (strstr(n, "ShanWan") || strstr(n, "Shanwan") || strstr(n, "SHANWAN"))) || SDL_JoystickGetDeviceVendor(idx) == 0x20bc;
}

static void rescan(void)
{
    int i, pass, n = SDL_NumJoysticks();

    if (!sMapsLoaded) load_maps();
    for (i = 0; i < sSrcN; i++)
    {
        if (sSrc[i].gc) SDL_GameControllerClose(sSrc[i].gc);
        else if (sSrc[i].js) SDL_JoystickClose(sSrc[i].js);
    }
    sSrcN = 0;
    for (pass = 0; pass < 2; pass++)
        for (i = 0; i < n && sSrcN < MAXSRC; i++)
        {
            Src *s = &sSrc[sSrcN];

            if (is_stock(i) != pass) continue;
            memset(s, 0, sizeof(*s));
            s->stock = pass;
            s->idx = i;
            s->kind = pass ? K_CONSOLE : SDL_JoystickGetDeviceVendor(i) == 0x054c ? K_PS4 : K_PAD;
            if (SDL_IsGameController(i)) s->gc = SDL_GameControllerOpen(i);
            /* The built-in layout reads a PlayStation pad by SDL's names, as every other; only a buttons.txt speaks its raw button numbers. */
            if (s->kind == K_PS4 && s->gc && !sHaveButtonsFile) s->kind = K_PAD;
            s->js = s->gc ? SDL_GameControllerGetJoystick(s->gc) : SDL_JoystickOpen(i);
            if (!s->js) continue;
            s->id = SDL_JoystickInstanceID(s->js);
            sSrcN++;
        }
    if (sSeen != n)
    {
        for (i = 0; i < n; i++)
            arm_log("pad: #%d \"%s\" %04x:%04x is a gamecontroller: %d (%s)\n", i, SDL_JoystickNameForIndex(i) ? SDL_JoystickNameForIndex(i) : "?",
                    SDL_JoystickGetDeviceVendor(i), SDL_JoystickGetDeviceProduct(i), SDL_IsGameController(i) ? 1 : 0,
                    is_stock(i) ? "[console]" : SDL_JoystickGetDeviceVendor(i) == 0x054c ? "[ps4]" : "[pad]");
        for (i = 0; i < sSrcN; i++) arm_log("pad: player %d is #%d\n", i + 1, sSrc[i].idx);
        sSeen = n;
    }
}

/* a joystick's state is only current after its event pump: once a millisecond at most, the game asks several times a picture */
static void poll(void)
{
    static uint64_t lastCheck, lastPump;
    const uint64_t now = arm_now_ms();

    if (now != lastPump)
    {
        lastPump = now;
        SDL_PumpEvents();
        SDL_JoystickUpdate();
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);         /* the state is read directly; nothing else takes them */
    }
    if (sSeen < 0 || (now - lastCheck > 1000 && SDL_NumJoysticks() != sSeen)) { lastCheck = now; rescan(); }
}

void arm_pads_init(void) { poll(); }

/* -32768..32767 with a dead zone, to the N64's -80..80 */
static int axis(int v)
{
    int m = v < 0 ? -v : v;

    if (m <= DEAD) return 0;
    m = (m - DEAD) * STICK_MAX / (32767 - DEAD);
    if (m > STICK_MAX) m = STICK_MAX;
    return v < 0 ? -m : m;
}

void arm_pad_read(int player, MkPad *p)
{
    static const struct { unsigned act, bit; } to[] = {
        { PM_A, MK_A }, { PM_B, MK_B }, { PM_Z, MK_Z }, { PM_L, MK_L }, { PM_R, MK_R }, { PM_START, MK_START }, { PM_CU, MK_CU }, { PM_CD, MK_CD },
        { PM_CL, MK_CL }, { PM_CR, MK_CR }, { PM_DU, MK_DU }, { PM_DD, MK_DD }, { PM_DL, MK_DL }, { PM_DR, MK_DR },
    };
    unsigned act = 0;
    Src *s;
    size_t i;
    int a, x, y;

    memset(p, 0, sizeof(*p));
    poll();
    if (player < 0 || player >= sSrcN) return;
    s = &sSrc[player];
    log_presses(s);
    for (a = 0; a < NACT; a++) if (list_down(s, &sMap[s->kind].act[a])) act |= sActs[a].mask;
    if (s->gc && SDL_GameControllerGetButton(s->gc, SDL_CONTROLLER_BUTTON_GUIDE)) { extern volatile uint64_t arm_pad_guide_ms; arm_pad_guide_ms = arm_now_ms(); }
    p->connected = 1;
    for (i = 0; i < sizeof(to) / sizeof(to[0]); i++) if (act & to[i].act) p->buttons |= (uint16_t)to[i].bit;
    src_stick(s, sMap[s->kind].stick, &x, &y);
    x = axis(x);
    y = -axis(y);
    /* the D-pad steers too, on an axis the stick leaves idle (the game itself only looks at it in the menus) */
    if (abs(x) < IDLE) x = p->buttons & MK_DL ? -STICK_MAX : p->buttons & MK_DR ? STICK_MAX : x;
    if (abs(y) < IDLE) y = p->buttons & MK_DU ? STICK_MAX : p->buttons & MK_DD ? -STICK_MAX : y;
    p->x = (int8_t)x;
    p->y = (int8_t)y;
}
