/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * queue.c - what the station is about to play (included by radiovi.c).
 *
 * The station keeps a short queue: the song that plays, the one after it, and the words of the host around them. At each of
 * its updates it asks, with one call (RVA_NEXT_CALL), for whatever is missing at the end of the queue. This part stands in
 * front of that call and
 *   - remembers which of our own songs each item stands for (for the game they are all the host song), also after the game
 *     threw its items away and made them again, as it does to jump ahead;
 *   - makes room for a song the player asked for: what was picked in advance is taken back with the game's own function, and
 *     the next pick is that song. So it plays right after the one that is playing.
 * It also notices when a saved game brings the radio back (RVA_RESTORE_CALL).
 */
#define RVA_NEXT 0x002199C0u         /* void next(station) */
#define RVA_NEXT_CALL 0x050E5623u    /* the only call to it */
#define RVA_DROP 0x0245F1D0u         /* void drop(station): takes back every item that has not started; the game calls it itself in the same update */
#define RVA_CURRENT 0x05103000u      /* Item *current(station): the last item that has started */
#define RVA_RESTORE 0x02460540u      /* void restore(station, saved) */
#define RVA_RESTORE_CALL 0x02462924u /* the only call to it */
#define RVA_STATIONS 0x0AB5CDF8u
#define RVA_SLOTS 0x0A9246E8u
#define SLOT_SIZE 0x868u

#define ST_COUNT 0x14
#define ST_ITEMS 0x18
#define ST_META 0x360
#define ST_KIND 0x368     /* what kind of thing comes next, used once */
#define ST_SKIP 0x3A8     /* double: seconds the station jumps ahead at its next update */
#define ST_SCRIPTED 0x5EC /* songs of a list given by a mission */
#define ST_FROZEN 0x650

enum { IT_NEW = 1, IT_PREPARING, IT_PREPARED, IT_STARTING, IT_PLAYING, IT_FINISHED };

typedef struct {
    ULONG_PTR item;
    double start;       /* on the clock of the station */
    uint32_t hash;      /* the song, as the game sees it */
    uint32_t state;
    uint32_t id;        /* given by us; the same for as long as it stands for the same thing */
    int who;            /* 0 = the song itself, 1... = one of ours in its place */
    BYTE play, asked;   /* the game already told it to play; asked for by the player */
} Queued;
#define QUEUE_MAX 8
static Queued g_q[QUEUE_MAX];
static int g_nq;
static uint32_t g_qIds, g_airId;
static SRWLOCK g_qLock = SRWLOCK_INIT;
static volatile LONG g_queueOn;     /* the redirect is in: g_q can be trusted */
static volatile LONG g_linkSeen;    /* streams whose item was found through the address of their packets */
static BYTE *volatile g_flash;      /* the station, as last seen in its own update */
static ULONG_PTR g_catMusic;        /* the game's record for "a song" */
static volatile LONG64 g_restoredAt; /* when a saved game last brought the station back */

static struct { BOOL any; uint32_t hash; int who; BYTE asked; } g_drew; /* what the draw chose during this very call */

/* the songs that were on the air since the game was opened, newest first, ours by their own mark */
static uint32_t g_played[KEEP];
static int g_nplayed;

/* ---------------------------------------------------------------- songs asked for */
#define ASK_MAX 16
static struct { int song, tries; } g_ask[ASK_MAX]; /* in the order they will play */
static int g_nask;
static SRWLOCK g_askLock = SRWLOCK_INIT;
static volatile LONG g_askPlayed = -1; /* the last one that came on the air */
static volatile LONG g_askLost = -1;   /* the last one that was given up */

/* its place in the line: 1 = next; 0 = not asked for */
static int ask_place(int song)
{
    int i, r = 0;
    AcquireSRWLockShared(&g_askLock);
    for (i = 0; i < g_nask && !r; i++)
        if (g_ask[i].song == song)
            r = i + 1;
    ReleaseSRWLockShared(&g_askLock);
    return r;
}

static int ask_first(void)
{
    int r;
    AcquireSRWLockShared(&g_askLock);
    r = g_nask ? g_ask[0].song : -1;
    ReleaseSRWLockShared(&g_askLock);
    return r;
}

/* the place it got, or 0 if there is no room */
static int ask_add(int song)
{
    int i, r = 0;
    if (song < 0 || song >= SONGS || g_song[song].gone)
        return 0;
    AcquireSRWLockExclusive(&g_askLock);
    for (i = 0; i < g_nask && !r; i++)
        if (g_ask[i].song == song)
            r = i + 1;
    if (!r && g_nask < ASK_MAX) {
        g_ask[g_nask].song = song;
        g_ask[g_nask].tries = 0;
        r = ++g_nask;
    }
    ReleaseSRWLockExclusive(&g_askLock);
    if (r)
        splog("asked for: %s, %d in line", g_song[song].label, r);
    return r;
}

static BOOL ask_drop(int song)
{
    int i;
    BOOL r = FALSE;
    AcquireSRWLockExclusive(&g_askLock);
    for (i = 0; i < g_nask; i++)
        if (g_ask[i].song == song) {
            memmove(g_ask + i, g_ask + i + 1, sizeof g_ask[0] * (size_t)(g_nask - i - 1));
            g_nask--;
            r = TRUE;
            break;
        }
    ReleaseSRWLockExclusive(&g_askLock);
    return r;
}

/* the same song under another number: it keeps its place in the line */
static void ask_move(int from, int to)
{
    int i;
    AcquireSRWLockExclusive(&g_askLock);
    for (i = 0; i < g_nask; i++)
        if (g_ask[i].song == from)
            g_ask[i].song = to;
    ReleaseSRWLockExclusive(&g_askLock);
}

/* the station does not offer the first one: after a few times it is given up */
static void ask_failed(int song)
{
    BOOL gone = FALSE;
    AcquireSRWLockExclusive(&g_askLock);
    if (g_nask && g_ask[0].song == song)
        gone = ++g_ask[0].tries >= 3;
    ReleaseSRWLockExclusive(&g_askLock);
    if (gone && ask_drop(song)) {
        InterlockedExchange(&g_askLost, song);
        splog("asked for: the station does not have %s now; given up", g_song[song].label);
    }
}

/* ---------------------------------------------------------------- reading the queue */
static ULONG_PTR flash_station(void)
{
    ULONG_PTR man = 0, st = (ULONG_PTR)g_flash, meta = 0;
    uint32_t count = 0, i, name = 0;
    if (st && rd(st + ST_META, &meta, 8) && rd(meta + 8, &name, 4) && name == FLASH_FM)
        return st;
    if (!rd(g_game + RVA_STATIONS, &man, 8) || !rd(man + 0x840, &count, 4) || count > 1000)
        return 0;
    for (i = 0; i < count; i++)
        if (rd(man + 0x40 + 8ull * i, &st, 8) && rd(st + ST_META, &meta, 8) && rd(meta + 8, &name, 4) && name == FLASH_FM)
            return st;
    return 0;
}

/*
 * The songs (and other main things, like the news) in the queue that are not over, in order. Only inside the station's own
 * update: there the queue belongs to this thread, and hk_next catches it if something in it cannot be read.
 */
static int queue_read(const BYTE *st, Queued *q)
{
    const BYTE *const *arr = *(const BYTE *const *const *)(st + ST_ITEMS);
    uint32_t cnt = *(const uint32_t *)(st + ST_COUNT), i;
    int n = 0;
    for (i = 0; arr && i < cnt && cnt <= 256 && n < QUEUE_MAX; i++) {
        const BYTE *it = arr[i], *track;
        Queued *o = &q[n];
        uint32_t state = it ? *(const uint32_t *)(it + 0x54) : 0;
        if (state < IT_NEW || state >= IT_FINISHED || *(const uint32_t *)(it + 0x90) != 1)
            continue;
        track = *(const BYTE *const *)(it + 0x2F8);
        memset(o, 0, sizeof *o);
        o->item = (ULONG_PTR)it;
        o->state = state;
        o->play = it[0x62] == 1;
        o->start = *(const double *)(it + 0x80);
        o->hash = track ? *(const uint32_t *)(track + 8) : 0;
        n++;
    }
    return n;
}

static void queue_carry(Queued *to, const Queued *from)
{
    to->id = from->id;
    to->who = from->who;
    to->asked = from->asked;
}

/*
 * What is known about the old items goes to the new ones. again: the items may have been made anew since the last look (then
 * they are in the same order, and only the first ones can be missing); otherwise what is unknown is new.
 */
static void queue_match(Queued *now, int n, BOOL again)
{
    BOOL used[QUEUE_MAX] = {0};
    int i, j, known = 0, pass;
    for (pass = 0; pass < 2; pass++) /* the same item; its start may have been moved a little, so in the second round without it */
        for (i = 0; i < n && (!pass || known || !again); i++)
            for (j = 0; j < g_nq && !now[i].id; j++)
                if (!used[j] && now[i].item == g_q[j].item && now[i].hash == g_q[j].hash && (pass || now[i].start == g_q[j].start)) {
                    queue_carry(&now[i], &g_q[j]);
                    used[j] = TRUE;
                    known++;
                }
    if (!known && again)
        for (i = n - 1, j = g_nq - 1; i >= 0 && j >= 0 && now[i].hash == g_q[j].hash; i--, j--)
            queue_carry(&now[i], &g_q[j]);
    for (i = 0; i < n; i++)
        if (!now[i].id)
            now[i].id = ++g_qIds;
    memcpy(g_q, now, sizeof g_q[0] * (size_t)n);
    g_nq = n;
}

/* the one the station calls the current one: the last that has started; -1 = none */
static int queue_air(const Queued *q, int n)
{
    int i;
    for (i = n - 1; i >= 0; i--)
        if (q[i].state == IT_PLAYING || (q[i].state >= IT_PREPARING && q[i].play))
            return i;
    return -1;
}

/* what an item really is, by its number in g_song; -1 = not a song of the list (news, a mission's song) */
static int queued_song(const Queued *q) { return q->who > 0 ? own_index(q->who) : q->hash ? song_index(q->hash) : -1; }

/* ---------------------------------------------------------------- the update of the station */
typedef void (*NextFn)(BYTE *station);
typedef void (*RestoreFn)(BYTE *station, BYTE *saved);
typedef ULONG_PTR (*CurrentFn)(BYTE *station);
static NextFn o_next, o_drop;
static RestoreFn o_restore;
static CurrentFn o_current;

static BOOL is_flash(const BYTE *st)
{
    const BYTE *meta = st ? *(BYTE *const *)(st + ST_META) : NULL;
    return meta && *(const uint32_t *)(meta + 8) == FLASH_FM;
}

static void queue_before(BYTE *st)
{
    static ULONGLONG dropped;
    static int drops, dropsFor = -1;
    Queued now[QUEUE_MAX], air;
    int n = queue_read(st, now), a, song, want, next, left = 0;
    ULONGLONG t = GetTickCount64();
    BOOL fresh = FALSE;
    uint32_t cat = 0;
    memset(&air, 0, sizeof air);
    AcquireSRWLockExclusive(&g_qLock);
    queue_match(now, n, TRUE);
    a = queue_air(g_q, g_nq);
    if (a >= 0 && g_q[a].id != g_airId) { /* another one came on the air */
        g_airId = g_q[a].id;
        air = g_q[a];
        fresh = TRUE;
        song = queued_song(&air);
        if (song >= 0) {
            memmove(g_played + 1, g_played, sizeof g_played - sizeof g_played[0]);
            g_played[0] = g_song[song].hash;
            if (g_nplayed < KEEP)
                g_nplayed++;
        }
        g_q[a].asked = 0;
    }
    ReleaseSRWLockExclusive(&g_qLock);
    if (fresh) {
        song = queued_song(&air);
        if (song >= 0) { /* asked for: done, also if it came by itself just now */
            BOOL asked = ask_drop(song);
            splog("on the air: %s%s", g_song[song].label, asked ? " (asked for)" : "");
            if (asked)
                InterlockedExchange(&g_askPlayed, song);
        } else
            splog("on the air: %08X", air.hash);
    }

    want = ask_first();
    if (want != dropsFor) {
        dropsFor = want;
        drops = 0;
    }
    if (*(BYTE *)(st + ST_FROZEN) || *(uint32_t *)(st + ST_SCRIPTED))
        return;
    if (a < 0 && g_nq && g_q[0].id == g_airId) /* the one that was playing, made anew by a jump: it is about to go on */
        a = 0;
    next = a + 1; /* g_q only changes in this thread */
    if (want < 0) {
        if (next < g_nq && g_q[next].asked && !ask_place(queued_song(&g_q[next])) && g_q[next].state <= IT_PREPARED && !g_q[next].play &&
            o_drop && t - dropped > 300) { /* asked for, and then not any more */
            dropped = t;
            o_drop(st);
        }
        return;
    }
    if (next < g_nq) {
        if (queued_song(&g_q[next]) == want) { /* it is the next one already */
            AcquireSRWLockExclusive(&g_qLock);
            g_q[next].asked = 1;
            ReleaseSRWLockExclusive(&g_qLock);
            drops = 0;
            return;
        }
        left = 1;
        if (g_q[next].state <= IT_PREPARED && !g_q[next].play && o_drop && t - dropped > 300) {
            dropped = t;
            if (++drops > 5) { /* the station picks in a way that does not ask this mod */
                if (ask_drop(want)) {
                    InterlockedExchange(&g_askLost, want);
                    splog("asked for: the station does not take %s now; given up", g_song[want].label);
                }
                return;
            }
            splog("asked for: %s comes next; %s was taken back", g_song[want].label,
                  queued_song(&g_q[next]) >= 0 ? g_song[queued_song(&g_q[next])].label : "something else");
            o_drop(st);
            left = 0;
        }
    }
    /* the pick must be a song, and not the news: the game has a place for that, used once */
    if (!left && g_catMusic && !*(ULONG_PTR *)(st + ST_KIND) && rd(g_catMusic + 8, &cat, 4) && cat == CAT_MUSIC)
        *(ULONG_PTR *)(st + ST_KIND) = g_catMusic;
}

static void queue_after(BYTE *st)
{
    Queued now[QUEUE_MAX];
    int n = queue_read(st, now), i;
    uint32_t last;
    AcquireSRWLockExclusive(&g_qLock);
    last = g_qIds;
    queue_match(now, n, FALSE);
    for (i = 0; i < g_nq; i++)
        if (g_q[i].id > last && g_drew.any && g_q[i].hash == g_drew.hash) { /* the pick that was just made */
            g_q[i].who = g_drew.who;
            g_q[i].asked = g_drew.asked;
            g_drew.any = FALSE;
        }
    ReleaseSRWLockExclusive(&g_qLock);
}

static void hk_next(BYTE *st)
{
    static volatile LONG faults;
    BOOL ours = FALSE;
    if (faults < 20) {
        __try {
            ours = is_flash(st);
            if (ours) {
                g_flash = st;
                queue_before(st);
                g_drew.any = FALSE;
            }
        } __except (only_faults(GetExceptionCode())) {
            InterlockedIncrement(&faults);
            ours = FALSE;
        }
    }
    o_next(st);
    if (ours && faults < 20) {
        __try {
            queue_after(st);
        } __except (only_faults(GetExceptionCode())) {
            InterlockedIncrement(&faults);
        }
    }
    if (faults >= 20 && InterlockedExchange(&g_queueOn, 0))
        splog("queue: too many faults; back to the way without it");
}

/* a saved game brings a station back */
static void hk_restore(BYTE *st, BYTE *saved)
{
    BOOL ours = FALSE;
    __try {
        ours = is_flash(st);
    } __except (only_faults(GetExceptionCode())) {
        ours = FALSE;
    }
    if (ours)
        InterlockedExchange64(&g_restoredAt, (LONG64)GetTickCount64());
    o_restore(st, saved);
    if (ours)
        splog("a saved game brought the station back");
}

/* ---------------------------------------------------------------- which item does a packet belong to? */
/* an item -> the place of its sound -> a slot of the table of long sounds -> its two blocks in memory */
static BOOL item_holds(ULONG_PTR item, ULONG_PTR at)
{
    static const uint32_t k_place[2] = {0x318, 0x330};
    ULONG_PTR table = 0, place, slot, head, block, data;
    uint32_t size;
    int i, h;
    if (!rd(g_game + RVA_SLOTS, &table, 8) || !table)
        return FALSE;
    for (i = 0; i < 2; i++) {
        if (!rd(item + k_place[i], &place, 8) || !place || !rd(place + 0x48, &slot, 8) || slot < table ||
            (slot - table) % SLOT_SIZE || (slot - table) / SLOT_SIZE > 4096 || !rd(slot + 0xD0, &head, 8) || !head ||
            !rd(head + 4, &size, 4) || size < 0x400 || size > 0x4000000)
            continue;
        for (h = 0; h < 2; h++)
            if (rd(slot + 0x6E0 + 0x18 * h, &block, 8) && block && rd(block + 0xA0, &data, 8) && data && at >= data && at < data + size)
                return TRUE;
    }
    return FALSE;
}

/*
 * A stream with the recording of the host begins (or goes on after a jump): which of ours is it? 0 = the host as itself.
 * early: it is at the beginning of the recording. *id = the item, or 0 if it is not known which one.
 */
static int queue_who(ULONG_PTR at, BOOL early, uint32_t *id, const char **how)
{
    int i, n = 0, pick = -1, air, r;
    AcquireSRWLockShared(&g_qLock);
    for (i = 0; i < g_nq; i++)
        if (g_q[i].hash == HOST_HASH && item_holds(g_q[i].item, at)) {
            pick = i;
            *how = "by address";
            InterlockedIncrement(&g_linkSeen);
            break;
        }
    if (pick < 0) { /* by its place in the queue: the one that plays, or at the beginning the one that is about to */
        air = queue_air(g_q, g_nq);
        for (i = 0; i < g_nq; i++)
            if (g_q[i].hash == HOST_HASH) {
                n++;
                if (pick < 0 || (early && g_q[i].state >= IT_PREPARING) || (!early && i <= air))
                    pick = i;
            }
        *how = n == 1 ? "the only one" : "by order";
    }
    r = pick >= 0 ? g_q[pick].who : 0;
    *id = pick >= 0 ? g_q[pick].id : 0;
    if (pick < 0)
        *how = "not in the queue";
    ReleaseSRWLockShared(&g_qLock);
    return r;
}

/* which of ours is on the air, as the game itself sees it: 0 = none of ours, -1 = not known. Only from the game's own threads:
   the function of the game needs something that only they have */
static int air_who(void)
{
    ULONG_PTR it;
    int i, r = -1;
    if (!g_queueOn || !g_flash || !o_current)
        return -1;
    it = o_current(g_flash);
    AcquireSRWLockShared(&g_qLock);
    for (i = 0; i < g_nq && r < 0; i++)
        if (g_q[i].item == it)
            r = g_q[i].who;
    ReleaseSRWLockShared(&g_qLock);
    return r;
}

static BOOL queue_install(void)
{
    BYTE b[5];
    LONG rel;
    if (!code_is(g_game + RVA_NEXT_CALL - 18, 11, 0x4a17a0b815c64a00ull) || !code_is(g_game + RVA_NEXT_CALL + 5, 8, 0x2fa86980c90c01d0ull)) {
        splog("queue: the code of the station's update is not the expected one; songs asked for come when the station picks again");
        return FALSE;
    }
    /* the game's own call to the function that takes items back, a few lines above in the same update */
    if (rd(g_game + 0x00219D77u, b, 5) && b[0] == 0xE8) {
        memcpy(&rel, b + 1, 4);
        if (0x00219D77u + 5 + (uint32_t)rel == RVA_DROP)
            o_drop = (NextFn)(g_game + RVA_DROP);
    }
    if (code_is(g_game + RVA_CURRENT, 5, 0x0b4263e1d191d7ffull))
        o_current = (CurrentFn)(g_game + RVA_CURRENT);
    if (code_is(g_game + RVA_RESTORE_CALL - 10, 11, 0x4ea96625b615d32dull))
        hook_call(g_game + RVA_RESTORE_CALL, g_game + RVA_RESTORE, (const void *)hk_restore, (void **)&o_restore, "saved radio");
    if (!hook_call(g_game + RVA_NEXT_CALL, g_game + RVA_NEXT, (const void *)hk_next, (void **)&o_next, "station queue"))
        return FALSE;
    g_queueOn = 1;
    return TRUE;
}
