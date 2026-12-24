/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * guest.c - plays the added songs on the station (included by sound.c). In here they are "ours".
 *
 * The station only knows its own songs. When the draw chooses one of ours, the guest, the game is told to play the host
 * song, and while the host's packets go to the decoder they are replaced, one for one, by the guest's. All of ours use the
 * same host; which one a sound stands for is known from the item of the queue it belongs to (queue.c).
 * The game keeps doing the rest: volume, car filter, pausing, changing the station.
 *
 * The place inside the host is known from the packets themselves: host.rvp has the fingerprint of each packet of the host,
 * a number to know it by, no sound. What is missing there is learned while it plays and written back.
 * The guest is shorter than the host: after its end comes silence, and the station is asked to skip the rest.
 *
 * A song is read into memory when it gets into the queue, and let go some time after it was last needed.
 */
#define HOST_CAP 16384
#define HOST_SLOTS 65536u
#define FOLLOW 32

typedef struct {
    BYTE *data;            /* the packets: 2-byte length + packet, again and again; NULL = not in memory now */
    uint32_t *at;          /* where each packet starts */
    uint32_t n;            /* how many; 0 = it cannot play */
    BYTE *whole;           /* the file as it was read */
    const wchar_t *path;
    const char *screen[2]; /* title and artist, as the game shows them */
    volatile LONG want;    /* read it */
    uint32_t used;         /* when it was last needed */
} Guest;
static Guest g_own[OWN_MAX]; /* by number - 1 */
static uint32_t g_gMax;      /* the packets of the longest of them */
static uint64_t g_hPrint[HOST_CAP];
static uint16_t g_hSlot[HOST_SLOTS]; /* index + 1 of a fingerprint */
static uint32_t g_hFirst, g_hTotal, g_hKnown;
static SRWLOCK g_guestLock = SRWLOCK_INIT;
/* g_guestReady: everything is in place; g_guestOn: which one has the place (0 = none, 1...), only without the queue */
static volatile LONG g_guestReady, g_guestOn, g_guestDone, g_guestSkip, g_learned, g_learnedAll;
static uint32_t g_skipId;
static struct { int any, who; uint32_t idx; const char *how; } g_heard; /* for the log */
static const BYTE k_silence[5] = {3, 0, 0xFC, 0xFF, 0xFE};

typedef struct {
    BYTE *dec;
    const BYTE *next; /* where its next packet should be if nothing jumped */
    uint32_t idx, tick, id; /* id: the item of the queue */
    int guest;        /* 0 = the host as itself, 1... = one of ours; for as long as this stream lasts */
    BYTE sure, ended;
} Follow;
static Follow g_fol[FOLLOW];

static int host_find(uint64_t print)
{
    uint32_t i = (uint32_t)(print >> 20) % HOST_SLOTS, k;
    for (k = 0; k < 64 && g_hSlot[i]; k++, i = (i + 1) % HOST_SLOTS)
        if (g_hPrint[g_hSlot[i] - 1] == print)
            return g_hSlot[i] - 1;
    return -1;
}

static void host_add(uint32_t idx, uint64_t print)
{
    uint32_t i = (uint32_t)(print >> 20) % HOST_SLOTS, k;
    if (idx >= HOST_CAP || !print || g_hPrint[idx] || host_find(print) >= 0)
        return;
    for (k = 0; k < 64 && g_hSlot[i]; k++)
        i = (i + 1) % HOST_SLOTS;
    if (g_hSlot[i])
        return;
    g_hPrint[idx] = print;
    g_hSlot[i] = (uint16_t)(idx + 1);
    g_hKnown++;
}

static void guest_reset(BYTE *dec)
{
    int i;
    AcquireSRWLockExclusive(&g_guestLock);
    for (i = 0; i < FOLLOW; i++)
        if (g_fol[i].dec == dec)
            g_fol[i].dec = NULL;
    ReleaseSRWLockExclusive(&g_guestLock);
}

/* the packet to play instead of this one (its length in front), or NULL to leave it alone */
static const BYTE *guest_packet(BYTE *dec, const BYTE *at, uint64_t print, uint32_t bytes, uint32_t now, uint32_t *size)
{
    Follow *f = NULL;
    const BYTE *r = NULL;
    int i, hit, spare = 0;
    AcquireSRWLockExclusive(&g_guestLock);
    for (i = 0; i < FOLLOW; i++) {
        if (g_fol[i].dec == dec)
            f = &g_fol[i];
        if (!g_fol[i].dec || (g_fol[spare].dec && (int32_t)(g_fol[i].tick - g_fol[spare].tick) < 0))
            spare = i;
    }
    hit = bytes > 8 ? host_find(print) : -1;
    if (hit >= 0) {
        if (!f) {
            const char *how = "by the draw";
            f = &g_fol[spare];
            f->dec = dec;
            f->id = 0;
            if (g_queueOn)
                f->guest = queue_who((ULONG_PTR)at, (uint32_t)hit < g_hFirst + 500, &f->id, &how);
            else {
                if (g_guestOn && g_guestDone && (uint32_t)hit < g_hFirst + 500) /* it already played: now the host plays as itself */
                    g_guestOn = 0;
                f->guest = g_guestOn;
            }
            f->ended = 0;
            if (!g_heard.any) {
                g_heard.who = f->guest;
                g_heard.idx = (uint32_t)hit;
                g_heard.how = how;
                g_heard.any = 1;
            }
        }
        f->idx = (uint32_t)hit;
        f->sure = 1;
    } else if (f) {
        f->idx++;
        if (now - f->tick > 400 && at != f->next) /* a pause alone (menu, scene) changes nothing */
            f->sure = 0; /* it may have been moved to another place: follow, but learn nothing */
        if (bytes > 8 && f->idx < HOST_CAP && g_hPrint[f->idx]) {
            f->dec = NULL; /* not the host any more */
            f = NULL;
        } else if (f->sure && bytes > 8) {
            host_add(f->idx, print);
            if (f->idx + 1 == g_hTotal || f->idx == g_hFirst + g_gMax)
                g_learnedAll = 1;
            g_learned = 1;
        }
    }
    if (f) {
        f->tick = now;
        f->next = at + bytes + 2;
        if (f->guest && f->idx >= g_hFirst) {
            uint32_t k = f->idx - g_hFirst;
            Guest *g = &g_own[f->guest - 1];
            g->used = now;
            if (k < g->n) {
                if (g->data) {
                    r = g->data + g->at[k];
                    *size = *(const uint16_t *)r + 2u;
                } else { /* still being read: better nothing than the song of somebody else */
                    g->want = 1;
                    r = k_silence;
                    *size = sizeof k_silence;
                }
            } else {
                r = k_silence;
                *size = sizeof k_silence;
                /* once; without the queue: if another of ours was drawn in the meantime, that one has not played yet */
                if (!g_queueOn && f->guest == g_guestOn ? !InterlockedExchange(&g_guestDone, 1) : !f->ended) {
                    g_skipId = f->id;
                    g_guestSkip = (LONG)f->idx;
                }
                f->ended = 1;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_guestLock);
    return r;
}

static BOOL guest_ready(int k) { return g_guestReady && k < g_owns && g_own[k].n && !g_song[g_ownSong[k]].gone; }

/* the draw chose the host's recording: as itself (0) or as one of ours */
static void guest_drawn(int who)
{
    AcquireSRWLockExclusive(&g_guestLock);
    g_guestOn = who;
    g_guestDone = 0;
    if (who > 0)
        g_own[who - 1].want = 1;
    ReleaseSRWLockExclusive(&g_guestLock);
}

static BYTE *whole_file(const wchar_t *path, DWORD *n, DWORD max)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD size, got = 0;
    BYTE *p = NULL;
    if (f == INVALID_HANDLE_VALUE)
        return NULL;
    size = GetFileSize(f, NULL);
    if (size >= 16 && size <= max && (p = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) != NULL &&
        (!ReadFile(f, p, size, &got, NULL) || got != size)) {
        VirtualFree(p, 0, MEM_RELEASE);
        p = NULL;
    }
    CloseHandle(f);
    *n = size;
    return p;
}

/* a file in the mod's folder */
static void guest_path(wchar_t *out, const wchar_t *file)
{
    _snwprintf(out, MAX_PATH - 1, L"%ls\\%ls", g_appDir, file);
    out[MAX_PATH - 1] = 0;
}

#ifndef HOST_FILE
#define HOST_FILE L"host.rvp" /* the fingerprints of the host */
#endif

/*
 * A file of ours. RVM1, without names: "RVM1", streams (1), channels (2), number of packets, then the packets, each with its
 * length in front. RVM2, for the songs the player adds: "RVM2", streams, channels, number of packets, bytes of text, bytes of
 * packets, fingerprint of the packets, 0; then the text (title, 0, artist, 0, in UTF-8), then the packets.
 */
#define RVM1 0x314D5652u
#define RVM2 0x324D5652u
#define OWN_FILE_MAX (32u * 1024 * 1024)

/* what the start of such a file says; TRUE = it can be one of ours. size = of the whole file */
static BOOL rvm_head(const BYTE *b, DWORD have, uint64_t size, uint32_t *n, uint32_t *text, uint32_t *packets)
{
    uint32_t h[8];
    if (have < 16)
        return FALSE;
    memcpy(h, b, 16);
    if (h[1] != 1 || h[2] != 2 || !h[3] || h[3] > HOST_CAP)
        return FALSE;
    *n = h[3];
    if (h[0] == RVM1) {
        *text = 0;
        *packets = 16;
        return size > 16;
    }
    if (h[0] != RVM2 || have < 32)
        return FALSE;
    memcpy(h, b, 32);
    *text = h[4];
    *packets = 32 + h[4];
    return h[4] >= 4 && h[4] <= 4096 && size == 32ull + h[4] + h[5];
}

/* reads one of ours, checked from end to end before anything of it is used; the places of its packets in *at */
static BYTE *rvm_read(const wchar_t *path, uint32_t **at, uint32_t *n, uint32_t *start, const char **why)
{
    DWORD size = 0, o, i;
    uint32_t text = 0, h[8], *p;
    BYTE *a = whole_file(path, &size, OWN_FILE_MAX);
    *why = "there is no file, or it cannot be read";
    if (!a)
        return NULL;
    *why = "the file is not understood";
    if (rvm_head(a, size, size, n, &text, start)) {
        p = HeapAlloc(GetProcessHeap(), 0, *n * sizeof *p);
        for (o = *start, i = 0; p && i < *n; i++) {
            uint16_t len;
            if (o + 2 > size)
                break;
            memcpy(&len, a + o, 2);
            if (!len || len > 640 || o + 2 + len > size || (a[o + 2] & 0xFC) != 0xFC)
                break;
            p[i] = o - *start;
            o += 2u + len;
        }
        memcpy(h, a, 32 < size ? 32 : 16);
        if (p && i == *n && (!text || (o == size && (uint32_t)fingerprint(a + *start, h[5]) == h[6]))) {
            *at = p;
            return a;
        }
        *why = "the file is damaged";
        if (p)
            HeapFree(GetProcessHeap(), 0, p);
    }
    VirtualFree(a, 0, MEM_RELEASE);
    return NULL;
}

/* brings one of ours into memory (only the mod's own thread) */
static BOOL own_load(int k)
{
    Guest *g = &g_own[k];
    uint32_t *at = NULL, n = 0, start = 0;
    const char *why = "", *label = g_song[g_ownSong[k]].label;
    BYTE *a;
    g->want = 0;
    if (g->data)
        return TRUE;
    if (!g->path || !g->n)
        return FALSE;
    a = rvm_read(g->path, &at, &n, &start, &why);
    if (a && n != g->n) {
        why = "the file was changed";
        VirtualFree(a, 0, MEM_RELEASE);
        HeapFree(GetProcessHeap(), 0, at);
        a = NULL;
    }
    AcquireSRWLockExclusive(&g_guestLock);
    if (a) {
        g->whole = a;
        g->at = at;
        g->used = GetTickCount();
        g->data = a + start;
    } else
        g->n = 0; /* not again */
    ReleaseSRWLockExclusive(&g_guestLock);
    if (!a)
        splog("guest: %s cannot play: %s", label, why);
    return a != NULL;
}

static void own_free(int k)
{
    Guest *g = &g_own[k];
    BYTE *a;
    uint32_t *at;
    AcquireSRWLockExclusive(&g_guestLock);
    a = g->whole;
    at = g->at;
    g->data = g->whole = NULL;
    g->at = NULL;
    ReleaseSRWLockExclusive(&g_guestLock);
    if (a)
        VirtualFree(a, 0, MEM_RELEASE);
    if (at)
        HeapFree(GetProcessHeap(), 0, at);
}

/* one of ours gets its number: who (1...) is what song_put gave it. Everything here stays for good */
static void own_set(int who, const wchar_t *path, uint32_t n, const char *title, const char *artist)
{
    Guest *g = &g_own[who - 1];
    memset(g, 0, sizeof *g);
    g->path = keep_wide(path);
    g->screen[0] = title;
    g->screen[1] = artist;
    if (n > g_gMax)
        g_gMax = n;
    MemoryBarrier();
    g->n = g->path ? n : 0;
}

/* the fingerprints of the host, and the songs of this build if it has any; FALSE = without the host nothing of ours can play */
static BOOL guest_load(void)
{
    wchar_t path[MAX_PATH];
    DWORD m = 0, i;
    BYTE *b;
    uint32_t h[4];
    int k, who, ready = 0;
    guest_path(path, HOST_FILE);
    b = whole_file(path, &m, 1024 * 1024);
    if (!b) {
        splog("guest: %ls is missing; no song can be added, the station keeps only its own", HOST_FILE);
        return FALSE;
    }
    memcpy(h, b, 16);
    if (h[0] != 0x31505652u || h[1] > HOST_CAP || m != 16 + 8 * h[1] || h[2] >= h[1] || h[3] > HOST_CAP) {
        splog("guest: the list of the host song is not understood; not used");
        VirtualFree(b, 0, MEM_RELEASE);
        return FALSE;
    }
    g_hFirst = h[2];
    g_hTotal = h[3];
    for (i = 0; i < h[1]; i++) {
        uint64_t v;
        memcpy(&v, b + 16 + 8 * i, 8);
        host_add(i, v);
    }
    VirtualFree(b, 0, MEM_RELEASE);
    for (k = 0; k < (int)(sizeof k_own / sizeof k_own[0]); k++) {
        BYTE head[16];
        uint32_t n = 0, text, start;
        DWORD got = 0;
        HANDLE f;
        if (!k_own[k].file || (who = own_song(k_own[k].song.hash)) == 0)
            continue;
        guest_path(path, k_own[k].file);
        f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE || !ReadFile(f, head, 16, &got, NULL) || !rvm_head(head, got, GetFileSize(f, NULL), &n, &text, &start) ||
            g_hTotal < g_hFirst + n) {
            splog("guest: %s has no file, or one that does not fit", g_song[g_ownSong[who - 1]].label);
            n = 0;
        }
        if (f != INVALID_HANDLE_VALUE)
            CloseHandle(f);
        own_set(who, path, n, k_own[k].title, k_own[k].artist);
        ready += n != 0;
    }
    if (ready)
        splog("guest: %d songs came with the mod", ready);
    splog("guest: %u places of the host song known, it has %u", g_hKnown, g_hTotal);
    return TRUE;
}

static void guest_save(void)
{
    static uint64_t v[HOST_CAP];
    wchar_t path[MAX_PATH], tmp[MAX_PATH + 8];
    uint32_t h[4] = {0x31505652u, 0, 0, 0}, i;
    HANDLE f;
    DWORD w = 0, w2 = 0;
    AcquireSRWLockShared(&g_guestLock);
    memcpy(v, g_hPrint, sizeof v);
    h[2] = g_hFirst;
    h[3] = g_hTotal;
    ReleaseSRWLockShared(&g_guestLock);
    for (i = 0; i < HOST_CAP; i++)
        if (v[i])
            h[1] = i + 1;
    guest_path(path, HOST_FILE);
    _snwprintf(tmp, MAX_PATH + 7, L"%ls.new", path);
    tmp[MAX_PATH + 7] = 0;
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    WriteFile(f, h, sizeof h, &w, NULL);
    WriteFile(f, v, h[1] * 8, &w2, NULL);
    CloseHandle(f);
    if (w == sizeof h && w2 == h[1] * 8)
        MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
    else
        DeleteFileW(tmp);
}

/* seconds of the host that are still to come after this packet */
static double host_rest(uint32_t idx)
{
    ULONG_PTR st = flash_station(), arr = 0, it;
    uint32_t cnt = 0, i, v[6], kind;
    double total = g_hTotal * 0.02;
    if (st && rd(st + ST_COUNT, &cnt, 4) && rd(st + ST_ITEMS, &arr, 8))
        for (i = 0; i < cnt && i < 32; i++) /* what the station itself says about the length */
            if (rd(arr + 8ull * i, &it, 8) && rd(it, v, sizeof v) && rd(it + 0x90, &kind, 4) && kind == 1 && v[2] && v[5] > v[2] &&
                (v[5] - v[2]) / 1000.0 > total - 3 && (v[5] - v[2]) / 1000.0 < total + 3)
                total = (v[5] - v[2]) / 1000.0;
    return total - idx * 0.02;
}

#include "names.c"

#define KEEP_MS 60000u /* a song stays in memory this long after it was last needed; the decoder may still hold a packet */

/* what is in the queue must be in memory; what is not needed any more goes */
static void guest_memory(uint32_t now)
{
    int i, k;
    if (g_queueOn) {
        AcquireSRWLockShared(&g_qLock);
        for (i = 0; i < g_nq; i++)
            if (g_q[i].who > 0) {
                Guest *g = &g_own[g_q[i].who - 1];
                g->used = now;
                if (!g->data && g->n)
                    g->want = 1;
            }
        ReleaseSRWLockShared(&g_qLock);
    } else if (g_guestOn > 0)
        g_own[g_guestOn - 1].used = now;
    for (k = 0; k < g_owns; k++) {
        if (g_own[k].want)
            own_load(k);
        else if (g_own[k].data && now - g_own[k].used > KEEP_MS && (int32_t)(now - g_own[k].used) > 0)
            own_free(k);
    }
}

/* is the item whose sound ended still the one on the air? */
static BOOL still_on(uint32_t id)
{
    int a;
    BOOL r;
    if (!g_queueOn || !id)
        return TRUE;
    AcquireSRWLockShared(&g_qLock);
    a = queue_air(g_q, g_nq);
    r = a < 0 ? id == g_airId : g_q[a].id == id;
    ReleaseSRWLockShared(&g_qLock);
    return r;
}

/* called by the mod's own thread, a few times a second */
static void guest_tick(void)
{
    static ULONG_PTR at;
    static double asked;
    static uint32_t when, saved;
    uint32_t now = GetTickCount();
    LONG v;
    int any, who;
    uint32_t idx;
    const char *how;
    names_tick();
    guest_memory(now);
    AcquireSRWLockExclusive(&g_guestLock);
    any = g_heard.any;
    who = g_heard.who;
    idx = g_heard.idx;
    how = g_heard.how;
    g_heard.any = 0;
    ReleaseSRWLockExclusive(&g_guestLock);
    if (any)
        splog("guest: the sound of %s begins, from %.1f s (%s)", who > 0 ? g_song[own_index(who)].label : "the host song as itself",
              ((double)idx - g_hFirst) * 0.02, how);
    if (at && now - when > 2000) { /* not taken by the station: do not leave it there for the next song */
        double left;
        if (rd(at, &left, 8) && left == asked) {
            *(volatile double *)at = 0;
            splog("guest: the station did not skip; silence until the host ends");
        } else
            splog("guest: the station skipped %.1f s", asked);
        at = 0;
    }
    if ((v = InterlockedExchange(&g_guestSkip, 0)) != 0) {
        ULONG_PTR st = flash_station();
        double rest = host_rest((uint32_t)v) - 0.4, cur;
        BYTE frozen = 1;
        BOOL on = still_on(g_skipId);
        splog("guest: ours ended; %.1f s of the host left%s", rest, on ? "" : ", but the next one is already on the air");
        if (on && st && rest > 1 && rest < 230 && rd(st + ST_FROZEN, &frozen, 1) && !frozen && rd(st + ST_SKIP, &cur, 8) && cur == 0) {
            *(volatile double *)(st + ST_SKIP) = asked = rest;
            at = st + ST_SKIP;
            when = now;
        }
    }
    if (InterlockedExchange(&g_learnedAll, 0))
        splog("guest: the host song is known to the end of ours (%u of %u places)", g_hKnown, g_hTotal);
    if (g_learned && now - saved > 10000) {
        saved = now;
        g_learned = 0;
        guest_save();
    }
}
