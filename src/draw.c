/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * draw.c - which song comes next (included by radiovi.c).
 *
 * The game first decides what comes next on a station (a song, the host, news, commercials). Only when it decided on a song
 * does it draw one, with one call to one function (RVA_DRAW_CALL). The mod answers that call for Flash FM: the same list of
 * available songs plus the added ones, drawn with the weights of RadioVI.ini. Everything else goes to the game's own function.
 */
#define RVA_DRAW 0x01140970u      /* void draw(station, Item *out, category, List *available) */
#define RVA_DRAW_CALL 0x0245EBF9u /* the only call to it */

typedef struct { ULONG_PTR track, category, flags; } Item;
typedef struct { uint32_t x, count; Item *item; } List;
typedef void (*DrawFn)(BYTE *station, Item *out, BYTE *category, List *l);
static DrawFn o_draw;

static BOOL guest_ready(int k);
static void guest_drawn(int who); /* 0 = the host as itself, 1... = one of ours */
static BOOL hosted(uint32_t hash) { return hash == HOST_HASH || own_song(hash); }

static uint32_t g_mine[KEEP]; /* the songs this mod drew, newest first */
static int g_nmine;
static uint64_t g_rng = 88172645463325252ull;
static SRWLOCK g_drawLock = SRWLOCK_INIT;

static double rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (double)(g_rng >> 11) * (1.0 / 9007199254740992.0);
}

/* the last songs the station played, newest first, from the game's own history */
static int history(const BYTE *st, uint32_t *out, int max)
{
    ULONG_PTR h = kind_box((ULONG_PTR)st, 0x3D0, CAT_MUSIC), arr = 0;
    uint32_t v[3];
    int i, k = 0;
    if (!h || !rd(h + 0x10, v, 12) || !rd(h + 0x20, &arr, 8) || !v[0] || v[0] > 1024 || v[1] > v[0] || v[2] >= v[0])
        return 0;
    for (i = 0; i < (int)v[1] && k < max; i++) {
        ULONG_PTR e = 0, tr = 0;
        uint32_t hash;
        if (!rd(arr + ((v[2] + (uint32_t)i) % v[0]) * 8ull, &e, 8) || !rd(e + 8, &tr, 8) || !tr || !rd(tr + 8, &hash, 4))
            break;
        out[k++] = hash;
    }
    return k;
}

/* the game's history only knows the host: put our song's name where it was one of ours */
static void history_guest(uint32_t *h, int n)
{
    int j, q = 0;
    if (g_queueOn) { /* what was on the air is known exactly, in the same order */
        for (j = 0; j < n; j++)
            if (h[j] == HOST_HASH) {
                while (q < g_nplayed && !hosted(g_played[q]))
                    q++;
                if (q >= g_nplayed)
                    return;
                h[j] = g_played[q++];
            }
        return;
    }
    for (j = 0; j < n; j++) /* what was drawn is a little ahead of it */
        for (q = j; h[j] == HOST_HASH && q < g_nmine && q <= j + 8; q++)
            if (hosted(g_mine[q])) {
                h[j] = g_mine[q];
                break;
            }
}

static int same_artist(int a, int b)
{
    int i, j;
    if (a < 0 || b < 0)
        return 0;
    for (i = 0; i < ARTISTS && g_song[a].artist[i]; i++)
        for (j = 0; j < ARTISTS && g_song[b].artist[j]; j++)
            if (g_song[a].artist[i] == g_song[b].artist[j])
                return 1;
    return 0;
}

/*
 * The songs drawn by this mod that are still waiting in the station's queue. Loading a saved game throws away
 * what was drawn just before, so a drawn song counts only until a newer one shows up in the game's history;
 * from there on the history knows what really played.
 */
static int waiting(uint32_t *out, const uint32_t *hist, int nh, int gap)
{
    int i, j;
    for (i = 0; i < g_nmine; i++) {
        for (j = 0; j < nh && j < (gap > 1 ? gap : 1); j++)
            if (hist[j] == g_mine[i])
                return i;
        out[i] = g_mine[i];
    }
    return i;
}

typedef struct { uint32_t h[2][KEEP]; int idx[2][KEEP], n[2]; } Recent; /* [0] drawn by us, [1] the game's history */

/*
 * Two of ours close together share one place, and which one a sound belongs to has to be told apart. The queue does that
 * (queue_who); until that worked once in this session, or without the queue, they are kept a few songs apart.
 */
#define HOST_APART 4
#define ASKED_APART 2 /* asked for by the player, without the queue: the game draws two songs ahead */
static int place_taken(const Recent *r, uint32_t hash)
{
    int l, i;
    if (g_queueOn && g_linkSeen)
        return 0;
    for (l = 0; hosted(hash) && l < 2; l++)
        for (i = 0; i < r->n[l] && i < HOST_APART; i++)
            if (r->h[l][i] != hash && hosted(r->h[l][i]))
                return 1;
    return 0;
}

static int place_busy(const uint32_t *hist, int nh, uint32_t hash)
{
    int i;
    if (g_queueOn || !hosted(hash))
        return 0;
    if (nh > 0 && hist[0] != hash && hosted(hist[0]))
        return 1;
    for (i = 0; i < g_nmine && i < ASKED_APART; i++)
        if (g_mine[i] != hash && hosted(g_mine[i]))
            return 1;
    return 0;
}

static int blocked(const Recent *r, uint32_t hash, int idx, int gap, int artistGap)
{
    int l, i;
    if (place_taken(r, hash))
        return 1;
    for (l = 0; l < 2; l++)
        for (i = 0; i < r->n[l] && (i < gap || i < artistGap); i++) {
            if (i < gap && r->h[l][i] == hash)
                return 1;
            if (i < artistGap && same_artist(idx, r->idx[l][i]))
                return 1;
        }
    return 0;
}

/* a song asked for that is not in the queue already */
static int ask_wanted(void)
{
    int want = ask_first(), i;
    if (want < 0)
        return -1;
    AcquireSRWLockShared(&g_qLock);
    for (i = 0; i < g_nq; i++)
        if (g_q[i].asked && queued_song(&g_q[i]) == want)
            want = -1;
    ReleaseSRWLockShared(&g_qLock);
    return want;
}

/* which of the available songs comes next (n and up = our own, in the place of the host); -1 = let the game draw */
static int choose(const BYTE *station, const Item *item, int n, const Cfg *c, int *could, int *of, uint32_t *pickedHash, BOOL *asked)
{
    static float w[512 + OWN_MAX];
    static uint32_t hash[512 + OWN_MAX];
    static int idx[512 + OWN_MAX];
    static Recent r;
    uint32_t artistGap = 0;
    ULONG_PTR meta = 0;
    int i, k, pass, hostAt = -1, want;
    if (n < 1 || n > 512)
        return -1;
    if (!rd((ULONG_PTR)station + ST_META, &meta, 8) || !rd(meta + 0x38, &artistGap, 4) || artistGap > 20)
        artistGap = 6;
    r.n[1] = history(station, r.h[1], KEEP);
    history_guest(r.h[1], r.n[1]);
    r.n[0] = waiting(r.h[0], r.h[1], r.n[1], c->gap);
    for (k = 0; k < 2; k++)
        for (i = 0; i < r.n[k]; i++)
            r.idx[k][i] = song_index(r.h[k][i]);
    for (i = 0; i < n; i++) {
        if (!rd(item[i].track + 8, &hash[i], 4))
            return -1;
        idx[i] = song_index(hash[i]);
        if (hash[i] == HOST_HASH)
            hostAt = i;
    }
    for (i = 0; hostAt >= 0 && i < g_owns; i++)
        if (guest_ready(i)) {
            idx[n] = g_ownSong[i];
            hash[n] = g_song[idx[n]].hash;
            n++;
        }
    *could = *of = n;
    want = ask_wanted();
    if (want >= 0 && !place_busy(r.h[1], r.n[1], g_song[want].hash)) {
        for (i = 0; i < n; i++)
            if (idx[i] == want) {
                *pickedHash = hash[i];
                *asked = TRUE;
                return i;
            }
        ask_failed(want);
    }
    if (!c->on) /* the radio as it was; only what is asked for still comes */
        return -1;
    /* first with both rules; if nothing is left, without the one about artists, then with a shorter wait */
    for (pass = 0; pass < 4; pass++) {
        int gap = pass < 2 ? c->gap : pass == 2 ? c->gap / 2 : 1, ag = pass ? 0 : (int)artistGap;
        double sum = 0, x;
        int last = -1, good = 0, goodNow = 0;
        *could = 0;
        for (i = 0; i < n; i++) {
            w[i] = idx[i] >= 0 ? c->weight[idx[i]] : 1.0f;
            if (w[i] <= 0 || blocked(&r, hash[i], idx[i], gap, ag))
                w[i] = 0;
            else
                ++*could;
            if (idx[i] < 0 || c->weight[idx[i]] >= 1) {
                good++;
                goodNow += w[i] > 0;
            }
        }
        /* a long wait keeps most good songs out of the draw; without this the dull ones would fill the gap */
        for (i = 0; i < n; i++) {
            if (w[i] < 1 && goodNow)
                w[i] = w[i] * (float)goodNow / (float)good;
            sum += w[i];
        }
        if (sum <= 0)
            continue;
        x = rnd() * sum;
        for (i = 0; i < n; i++) {
            if (w[i] <= 0)
                continue;
            last = i;
            x -= w[i];
            if (x < 0)
                break;
        }
        *pickedHash = hash[last];
        return last;
    }
    return -1;
}

static int try_draw(BYTE *station, Item *out, BYTE *category, List *l)
{
    static Cfg c;
    ULONG_PTR meta = 0;
    uint32_t name = 0, cat = 0, hash = 0, v;
    int i, k, could = 0, of = 0, s;
    BOOL asked = FALSE;
    if (!station || !out || !category || !l || !rd((ULONG_PTR)station + ST_META, &meta, 8) || !rd(meta + 8, &name, 4) ||
        name != FLASH_FM || !rd((ULONG_PTR)category + 8, &cat, 4) || cat != CAT_MUSIC)
        return 0;
    if (!TryAcquireSRWLockExclusive(&g_drawLock))
        return 0;
    g_catMusic = (ULONG_PTR)category;
    AcquireSRWLockShared(&g_cfgLock);
    c = g_cfg;
    ReleaseSRWLockShared(&g_cfgLock);
    i = l->item ? choose(station, l->item, (int)l->count, &c, &could, &of, &hash, &asked) : -1;
    if (i >= (int)l->count) /* one of ours: the game gets the host */
        for (k = 0, i = -1; k < (int)l->count; k++)
            if (rd(l->item[k].track + 8, &v, 4) && v == HOST_HASH)
                i = k;
    if (i >= 0) {
        *out = l->item[i];
        s = song_index(hash);
        g_drew.hash = hosted(hash) ? HOST_HASH : hash;
        g_drew.who = own_song(hash);
        g_drew.asked = (BYTE)asked;
        g_drew.any = TRUE;
        if (hosted(hash))
            guest_drawn(own_song(hash));
        if (asked && !g_queueOn && ask_drop(s)) /* nobody will see it come on the air */
            InterlockedExchange(&g_askPlayed, s);
        memmove(g_mine + 1, g_mine, sizeof g_mine - sizeof g_mine[0]);
        g_mine[0] = hash;
        if (g_nmine < KEEP)
            g_nmine++;
        if (asked)
            splog("next song: %s (asked for)", song_label(hash));
        else if (s >= 0)
            splog("next song: %s (weight %g; %d of %d could play)", g_song[s].label, (double)c.weight[s], could, of);
        else
            splog("next song: %08X (not in the list of this mod; %d of %d could play)", hash, could, of);
    } else if (c.on)
        splog("next song: left to the game (%u available)", l->count);
    ReleaseSRWLockExclusive(&g_drawLock);
    return i >= 0;
}

static void hk_draw(BYTE *station, Item *out, BYTE *category, List *l)
{
    static volatile LONG faults;
    int done = 0;
    if (faults < 3) {
        __try {
            done = try_draw(station, out, category, l);
        } __except (only_faults(GetExceptionCode())) {
            done = 0;
            InterlockedIncrement(&faults); /* the lock stays taken: from here on the game draws by itself */
            splog("the draw faulted; back to the game's own");
        }
    }
    if (!done)
        o_draw(station, out, category, l);
}

/* only if the code around the call is that of the version this was made for */
static BOOL radio_install(void)
{
    if (!code_is(g_game + RVA_DRAW_CALL - 19, 20, 0x39d2109a04fac12eull) || !code_is(g_game + RVA_DRAW_CALL + 5, 13, 0x78eb1e820fcf681full)) {
        splog("radio: this is not the version of the game this mod was made for; nothing was changed");
        return FALSE;
    }
    if (!stubs_ready(g_game, GAME_SIZE)) {
        splog("radio: no free memory close to the game; nothing was changed");
        return FALSE;
    }
    return hook_call(g_game + RVA_DRAW_CALL, g_game + RVA_DRAW, (const void *)hk_draw, (void **)&o_draw, "song draw");
}
