/* arm_save.c -- what the game keeps: the cartridge's EEPROM (records, Grand Prix points, options) in save/mk64.eep and the Controller Pak's one file (the
 * time trials' ghosts) in save/mk64.gho.
 *
 * The game writes a save as a burst of small writes over a few pictures; each file is written once its burst is over, beside the old one and then put in
 * its place, so a failed write leaves the last good save. A thread of its own does it, from a copy: an SD card can take a good part of a second. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "arm.h"
#include "mk_host.h"

#define QUIET 30                /* pictures with no write before a file is stored */
static const struct { const char *path; int size; } sFile[SAVE_SLOTS] = { { "save/mk64.eep", 512 }, { "save/mk64.gho", 32768 } };
static uint8_t *sImage[SAVE_SLOTS];             /* as the game has it */
static int sGone[SAVE_SLOTS];                   /* there is none */
static int sQuiet[SAVE_SLOTS] = { [0 ... SAVE_SLOTS - 1] = -1 };        /* pictures since the last write; -1 when stored */

static int image(int slot)
{
    FILE *f;

    if (slot < 0 || slot >= SAVE_SLOTS) return 0;
    if (sImage[slot]) return 1;
    if ((sImage[slot] = calloc(1, (size_t)sFile[slot].size)) == NULL) return 0;
    sGone[slot] = 1;
    if ((f = fopen(sFile[slot].path, "rb")) == NULL) return 1;
    if (fread(sImage[slot], 1, (size_t)sFile[slot].size, f) > 0) sGone[slot] = 0;
    fclose(f);
    return 1;
}

int arm_save_read(int slot, void *to, int size)
{
    if (!image(slot) || sGone[slot] || size > sFile[slot].size) return 0;
    memcpy(to, sImage[slot], (size_t)size);
    return 1;
}

void arm_save_write(int slot, const void *from, int size)
{
    if (!image(slot) || size > sFile[slot].size) return;
    memcpy(sImage[slot], from, (size_t)size);
    sGone[slot] = 0;
    sQuiet[slot] = 0;
}

void arm_save_delete(int slot)
{
    if (!image(slot)) return;
    memset(sImage[slot], 0, (size_t)sFile[slot].size);
    sGone[slot] = 1;
    sQuiet[slot] = -1;
    remove(sFile[slot].path);
}

typedef struct { int slot, n; uint8_t d[]; } Job;

static void put(const Job *j)
{
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    const char *p = sFile[j->slot].path;
    char t[72];
    int fd, ok;

    pthread_mutex_lock(&mu);
    mkdir("save", 0755);
    snprintf(t, sizeof(t), "%s.new", p);
    fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ok = fd >= 0 && write(fd, j->d, (size_t)j->n) == j->n;
    if (fd >= 0) { ok = fsync(fd) == 0 && ok; ok = close(fd) == 0 && ok; }
    if (ok) ok = rename(t, p) == 0;
    pthread_mutex_unlock(&mu);
    if (!ok) arm_log("save: %s was not written (%s)\n", p, strerror(errno));
}

/* one thread, one job at a time, in the order they came: the newest copy of a file is always the last one written */
static pthread_mutex_t sMu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sCv = PTHREAD_COND_INITIALIZER, sIdle = PTHREAD_COND_INITIALIZER;
static Job *sJobs[SAVE_SLOTS];
static int sBusy, sRunning;

static void *writer(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&sMu);
    for (;;)
    {
        Job *j = NULL;
        int i;

        for (i = 0; i < SAVE_SLOTS && !j; i++) if (sJobs[i]) { j = sJobs[i]; sJobs[i] = NULL; }
        if (!j) { sBusy = 0; pthread_cond_broadcast(&sIdle); pthread_cond_wait(&sCv, &sMu); continue; }
        sBusy = 1;
        pthread_mutex_unlock(&sMu);
        put(j);
        free(j);
        pthread_mutex_lock(&sMu);
    }
    return NULL;
}

static void store(int slot)
{
    const uint8_t *d = sImage[slot];
    const int n = sFile[slot].size;
    Job *j;

    if ((j = malloc(sizeof(*j) + (size_t)n)) == NULL) return;
    j->slot = slot;
    j->n = n;
    memcpy(j->d, d, (size_t)n);
    if (!sRunning)
    {
        pthread_t th;

        if (pthread_create(&th, NULL, writer, NULL) != 0) { put(j); free(j); return; }
        pthread_detach(th);
        sRunning = 1;
    }
    pthread_mutex_lock(&sMu);
    free(sJobs[slot]);
    sJobs[slot] = j;
    sBusy = 1;
    pthread_cond_signal(&sCv);
    pthread_mutex_unlock(&sMu);
}

void arm_save_frame(void)
{
    int i;

    for (i = 0; i < SAVE_SLOTS; i++) if (sQuiet[i] >= 0 && ++sQuiet[i] >= QUIET) { sQuiet[i] = -1; store(i); }
}

void arm_save_flush(void)
{
    int i;

    for (i = 0; i < SAVE_SLOTS; i++) if (sQuiet[i] >= 0) { sQuiet[i] = -1; store(i); }
    if (sRunning)               /* leaving: not before the last of them is on the card */
    {
        pthread_mutex_lock(&sMu);
        while (sBusy) pthread_cond_wait(&sIdle, &sMu);
        pthread_mutex_unlock(&sMu);
    }
}
