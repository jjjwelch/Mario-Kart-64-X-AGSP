/* mk_host.c -- what the game's code asks of the machine round it, on the console: the time, the saves, and the odds and ends of the N64's library and of the
 * Dreamcast's that its sources still name (Platform/xbox/kos.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <PR/ultratypes.h>
#include <PR/os_message.h>
#include <PR/os_pi.h>
#include <PR/os_vi.h>
#include <PR/os_time.h>
#include <PR/libultra.h>
#include <ultra64.h>
#include <macros.h>
#include "save.h"
#include "save_data.h"
#include <kos.h>
#include "arm.h"
#include "mk_host.h"

int force_30fps = 1;                    /* a picture is two of the N64's video fields (1) or one (src/main.c) */

/* ---- the time */
uint64_t timer_ns_gettime64(void) { return arm_time_ns(); }
uint64_t timer_us_gettime64(void) { return arm_time_ns() / 1000u; }
uint64_t timer_ms_gettime64(void) { return arm_time_ns() / 1000000u; }

/* ---- nothing here runs at the same moment as the game: there is nothing to lock */
int mutex_init(mutex_t *m, int type) { return 0; }
int mutex_lock(mutex_t *m) { return 0; }
int mutex_unlock(mutex_t *m) { return 0; }
int mutex_destroy(mutex_t *m) { return 0; }
void shim__mutex_unlock_cleanup(mutex_t **m) {}
void genwait_wake_all(void *obj) {}
kthread_t *thd_create_ex(const kthread_attr_t *attr, void *(*routine)(void *), void *param) { return NULL; }
void osSpTaskYield(void) {}
OSYieldResult osSpTaskYielded(OSTask *task) { return 0; }
int _Printf(void *pfn, void *arg, const char *fmt, void *ap) { return 0; }
void draw_vmu_icon(int controller, int charid) {}
int32_t Pak_Memory;
int vmu_status(int channel) { Pak_Memory = 200; return 0; }     /* 0: the place for the ghosts is there */

/* ---- the cartridge's EEPROM: gSaveData, 512 bytes, addressed in eights */
#define EEPROM 512
extern s32 D_800DC5AC;
void func_800B46D0(void);

s32 osEepromProbe(UNUSED OSMesgQueue *mq)
{
    static const u8 none[EEPROM];
    u8 b[EEPROM];

    if (!arm_save_read(SAVE_EEPROM, b, EEPROM))
    {
        arm_save_write(SAVE_EEPROM, none, EEPROM);
        func_800B46D0();                /* a new one: the game's own first records */
        D_800DC5AC = 0;
    }
    return EEPROM_TYPE_4K;
}

s32 osEepromLongRead(UNUSED OSMesgQueue *mq, unsigned char address, unsigned char *buffer, s32 length)
{
    u8 b[EEPROM];
    const int at = address * 8;

    if (length <= 0 || at + length > EEPROM || !arm_save_read(SAVE_EEPROM, b, EEPROM)) return 1;
    memcpy(buffer, b + at, length);
    return 0;
}
s32 osEepromRead(OSMesgQueue *mq, u8 address, u8 *buffer) { return osEepromLongRead(mq, address, buffer, 8); }

s32 osEepromLongWrite(UNUSED OSMesgQueue *mq, unsigned char address, unsigned char *buffer, s32 length)
{
    u8 b[EEPROM];
    const int at = address * 8;

    if (length <= 0 || at + length > EEPROM) return 1;
    if (!arm_save_read(SAVE_EEPROM, b, EEPROM)) memset(b, 0, EEPROM);
    memcpy(b + at, buffer, length);
    arm_save_write(SAVE_EEPROM, b, EEPROM);
    return 0;
}
s32 osEepromWrite(OSMesgQueue *mq, unsigned char address, unsigned char *buffer) { return osEepromLongWrite(mq, address, buffer, 8); }

/* ---- the Controller Pak: the game keeps one file on it, the time trials' ghosts */
#define GHOSTS 32768
static u8 sGhosts[GHOSTS];
static int sGhostsRead;                 /* 1 there are some, -1 there are none */
static OSPfsState sState;

static int ghosts(void)
{
    if (!sGhostsRead) sGhostsRead = arm_save_read(SAVE_GHOSTS, sGhosts, GHOSTS) ? 1 : -1;
    return sGhostsRead > 0;
}

static void known(u16 company_code, u32 game_code, const u8 *game_name, const u8 *ext_name)
{
    memset(&sState, 0, sizeof(sState));
    sState.company_code = company_code;
    sState.game_code = game_code;
    if (game_name) strncpy(sState.game_name, (const char *)game_name, sizeof(sState.game_name) - 1);
    if (ext_name) strncpy(sState.ext_name, (const char *)ext_name, sizeof(sState.ext_name) - 1);
}

s32 osPfsIsPlug(UNUSED OSMesgQueue *queue, u8 *pattern) { *pattern = 1; return 0; }

s32 osPfsInit(OSMesgQueue *queue, OSPfs *pfs, int channel)
{
    if (channel != 0) return PFS_NO_PAK_INSERTED;
    pfs->queue = queue;
    pfs->channel = channel;
    pfs->status = PFS_INITIALIZED;
    return PFS_NO_ERROR;
}

s32 osPfsNumFiles(UNUSED OSPfs *pfs, s32 *max_files, s32 *files_used) { *max_files = 1; *files_used = ghosts(); return PFS_NO_ERROR; }
s32 osPfsFileState(UNUSED OSPfs *pfs, UNUSED s32 file_no, OSPfsState *state) { if (state) *state = sState; return PFS_NO_ERROR; }
s32 osPfsFreeBlocks(UNUSED OSPfs *pfs, s32 *bytes_not_used) { *bytes_not_used = GHOSTS * 4; return PFS_NO_ERROR; }

s32 osPfsAllocateFile(UNUSED OSPfs *pfs, u16 company_code, u32 game_code, u8 *game_name, u8 *ext_name, UNUSED int size, s32 *file_no)
{
    if (!ghosts()) { memset(sGhosts, 0, GHOSTS); sGhostsRead = 1; }
    known(company_code, game_code, game_name, ext_name);
    arm_save_write(SAVE_GHOSTS, sGhosts, GHOSTS);
    *file_no = 0;
    return PFS_NO_ERROR;
}

s32 osPfsFindFile(UNUSED OSPfs *pfs, u16 company_code, u32 game_code, u8 *game_name, u8 *ext_name, s32 *file_no)
{
    if (!ghosts()) return PFS_ERR_INVALID;
    known(company_code, game_code, game_name, ext_name);
    *file_no = 0;
    return PFS_NO_ERROR;
}

s32 osPfsReadWriteFile(UNUSED OSPfs *pfs, UNUSED s32 file_no, u8 flag, int offset, int size, u8 *data)
{
    if (size <= 0 || offset < 0 || offset + size > GHOSTS || !ghosts()) return PFS_ERR_INVALID;
    if (flag == PFS_READ) { memcpy(data, sGhosts + offset, size); return PFS_NO_ERROR; }
    memcpy(sGhosts + offset, data, size);
    arm_save_write(SAVE_GHOSTS, sGhosts, GHOSTS);
    return PFS_NO_ERROR;
}

s32 osPfsDeleteFile(UNUSED OSPfs *pfs, UNUSED u16 company_code, UNUSED u32 game_code, UNUSED u8 *game_name, UNUSED u8 *ext_name)
{
    arm_save_delete(SAVE_GHOSTS);
    sGhostsRead = -1;
    return PFS_NO_ERROR;
}
void __osPfsCloseAllFiles(void) {}
