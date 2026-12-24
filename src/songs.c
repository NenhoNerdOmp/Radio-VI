/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * songs.c - the list of songs (included by radiovi.c): the station's own (songs_gen.h) and the ones the player added.
 *
 * The list only grows while the game is open: a song keeps its number for good, and one that was taken out is only marked.
 * It is written completely before it is counted, so that other threads can read without waiting.
 */
#define SONG_MAX 512
#define ARTISTS 5

typedef struct {
    uint32_t hash;               /* the game's mark, or our own */
    uint32_t artist[ARTISTS];    /* numbers of the artists, 0 = none */
    const char *label;           /* "Title - Artists", as in the ini and the log */
    const wchar_t *title, *by;   /* as the menu shows them */
    const wchar_t *fTitle, *fBy; /* the same for searching: see fold() */
    int own;                     /* 0 = the station's own; 1... = its number in g_own */
    BYTE added;                  /* put there by the player */
    volatile BYTE gone;          /* taken out by the player */
    volatile BYTE locked;        /* the story has not opened it yet */
} SongEnt;
static SongEnt g_song[SONG_MAX];
static volatile LONG g_songs;
#define SONGS ((int)g_songs)

/* our own ones, which play in the place of one song of the station (guest.c), have a second number: 1... */
#define OWN_MAX 400
static int g_ownSong[OWN_MAX]; /* the number in g_song of each of them */
static volatile LONG g_owns;

static int song_index(uint32_t hash)
{
    int i, n = SONGS;
    for (i = 0; i < n; i++)
        if (g_song[i].hash == hash)
            return i;
    return -1;
}

/* 1... if it is one of our own, 0 if not */
static int own_song(uint32_t hash)
{
    int i = song_index(hash);
    return i >= 0 ? g_song[i].own : 0;
}
static int own_index(int who) { return who > 0 && who <= g_owns ? g_ownSong[who - 1] : -1; }

static const char *song_label(uint32_t hash)
{
    int i = song_index(hash);
    return i >= 0 ? g_song[i].label : "?";
}

/* ---------------------------------------------------------------- texts */
static void wide(const char *s, size_t n, wchar_t *out, int cap)
{
    int k = MultiByteToWideChar(CP_UTF8, 0, s, (int)n, out, cap - 1);
    out[k > 0 ? k : 0] = 0;
}

static wchar_t *keep_wide(const wchar_t *s)
{
    size_t n = (wcslen(s) + 1) * sizeof *s;
    wchar_t *p = HeapAlloc(GetProcessHeap(), 0, n);
    if (p)
        memcpy(p, s, n);
    return p;
}

static char *keep_utf8(const wchar_t *s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    char *p = n > 0 ? HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n) : NULL;
    if (p)
        WideCharToMultiByte(CP_UTF8, 0, s, -1, p, n, NULL, NULL);
    return p;
}

/*
 * For searching: small letters without accents, words apart by one space, nothing else. With names = 1 the text is a list of
 * artists, and a line break stands between two of them ("Robyn, CA7RIEL & Paco Amoroso").
 */
static void fold(const wchar_t *s, wchar_t *out, int cap, int names)
{
    static const struct { wchar_t c; const wchar_t *as; } k_odd[] = {
        {0x00DF, L"ss"}, {0x00F8, L"o"}, {0x0111, L"d"}, {0x0142, L"l"}, {0x00E6, L"ae"}, {0x0153, L"oe"}, {0x0131, L"i"},
        {0x00F0, L"d"},  {0x00FE, L"th"}, {L'$', L"s"},
    };
    wchar_t t[600];
    int n = FoldStringW(MAP_COMPOSITE, s, -1, t, 600), i, k = 0, z, gap = 0;
    if (n <= 0) {
        for (n = 0; s[n] && n < 599; n++)
            t[n] = s[n];
        t[n++] = 0;
    }
    CharLowerBuffW(t, (DWORD)n - 1);
    for (i = 0; t[i] && k < cap - 4; i++) {
        wchar_t c = t[i];
        const wchar_t *as = NULL;
        if ((c >= 0x0300 && c <= 0x036F) || c == '\'' || c == 0x2019 || c == '`')
            continue;
        if (names && (c == ',' || c == '&' || c == ';' || c == '/')) {
            gap = 2;
            continue;
        }
        if (names && gap == 1 && !wcsncmp(t + i, L"feat", 4) && (t[i + 4] == '.' || t[i + 4] == ' ')) {
            i += 4;
            gap = 2;
            continue;
        }
        if (names && gap == 1 && !wcsncmp(t + i, L"ft", 2) && (t[i + 2] == '.' || t[i + 2] == ' ')) {
            i += 2;
            gap = 2;
            continue;
        }
        for (z = 0; z < (int)(sizeof k_odd / sizeof k_odd[0]); z++)
            if (c == k_odd[z].c)
                as = k_odd[z].as;
        if (!as && !IsCharAlphaNumericW(c)) {
            if (gap < 1)
                gap = 1;
            continue;
        }
        if (gap && k)
            out[k++] = gap == 2 ? '\n' : ' ';
        gap = 0;
        if (as)
            while (*as)
                out[k++] = *as++;
        else
            out[k++] = c;
    }
    out[k] = 0;
}

/* does this text start with what was typed? Spaces do not count: "hot to go" and "hottogo" are the same */
static BOOL starts(const wchar_t *text, const wchar_t *typed)
{
    for (; *typed; typed++) {
        if (*typed == ' ')
            continue;
        while (*text == ' ')
            text++;
        if (*text != *typed)
            return FALSE;
        text++;
    }
    return TRUE;
}

/* does a word of this text start with the first n letters of w? */
static BOOL word_starts(const wchar_t *text, const wchar_t *w, int n)
{
    for (;;) {
        if (!wcsncmp(text, w, (size_t)n))
            return TRUE;
        while (*text && *text != ' ' && *text != '\n')
            text++;
        if (!*text)
            return FALSE;
        text++;
    }
}

/*
 * How well a song fits what was typed (already folded): 3 = its name starts like that, 2 = the name of one of its artists
 * does, 1 = only from the third letter on: every word typed starts a word somewhere in both ("cabello"), 0 = not at all.
 */
static int song_fits(const SongEnt *s, const wchar_t *typed)
{
    const wchar_t *p;
    int letters = 0;
    for (p = typed; *p; p++)
        letters += *p != ' ';
    if (!letters)
        return 1;
    if (starts(s->fTitle, typed))
        return 3;
    for (p = s->fBy; p; p = (p = wcschr(p, '\n')) ? p + 1 : NULL)
        if (starts(p, typed))
            return 2;
    if (letters < 3)
        return 0;
    for (p = typed; *p;) {
        int n = (int)wcscspn(p, L" ");
        if (n && !word_starts(s->fTitle, p, n) && !word_starts(s->fBy, p, n))
            return 0;
        p += n;
        p += wcsspn(p, L" ");
    }
    return 1;
}

/* ---------------------------------------------------------------- filling the list */
static uint32_t text_hash(const wchar_t *s, size_t n)
{
    uint32_t h = 2166136261u;
    for (; n; n--, s++)
        h = (h ^ *s) * 16777619u;
    return h;
}

/* the number of an artist the player typed: the one the station already uses for that name, or a new one */
static uint32_t artist_number(const wchar_t *name, size_t n)
{
    int i;
    for (i = 0; i < SONGS; i++) /* only songs with one artist: there the name and the number belong together for sure */
        if (g_song[i].artist[0] && !g_song[i].artist[1] && wcslen(g_song[i].fBy) == n && !wcsncmp(g_song[i].fBy, name, n))
            return g_song[i].artist[0];
    return 0x80000000u | text_hash(name, n);
}

/* title and artists in, everything that is derived from them out; FALSE = no memory */
static BOOL song_texts(SongEnt *e, const wchar_t *title, const wchar_t *by, const char *label)
{
    wchar_t t[600];
    const wchar_t *p;
    int k = 0;
    if (!label) {
        _snwprintf(t, 599, L"%ls - %ls", title, by);
        t[599] = 0;
        label = keep_utf8(t);
    }
    e->label = label;
    e->title = keep_wide(title);
    e->by = keep_wide(by);
    fold(title, t, 600, 0);
    e->fTitle = keep_wide(t);
    fold(by, t, 600, 1);
    e->fBy = keep_wide(t);
    if (!e->label || !e->title || !e->by || !e->fTitle || !e->fBy)
        return FALSE;
    if (e->added)
        for (memset(e->artist, 0, sizeof e->artist), p = e->fBy; p && *p && k < ARTISTS;) {
            size_t n = wcscspn(p, L"\n");
            e->artist[k++] = artist_number(p, n);
            p = p[n] ? p + n + 1 : NULL;
        }
    return TRUE;
}

/* puts a song at the end of the list; its number, or -1 */
static int song_put(const SongEnt *e)
{
    static SRWLOCK lock = SRWLOCK_INIT;
    int i = -1;
    AcquireSRWLockExclusive(&lock);
    if (SONGS < SONG_MAX && (!e->own || g_owns < OWN_MAX)) {
        i = SONGS;
        g_song[i] = *e;
        if (e->own) {
            g_song[i].own = g_owns + 1;
            g_ownSong[g_owns] = i;
        }
        MemoryBarrier();
        InterlockedExchange(&g_songs, i + 1);
        if (e->own)
            InterlockedIncrement(&g_owns);
    }
    ReleaseSRWLockExclusive(&lock);
    return i;
}

/* songs that come with a build of the mod: the line of the list, the file in the mod's folder, title and artist on the game's
   screen. This one has none; the player adds what they like */
typedef struct { Song song; const wchar_t *file; const char *title, *artist; } OwnSong;
#if RV_OWN
#include "own_songs.h"
#else
static const OwnSong k_own[1] = {{{0, {0}, NULL}, NULL, NULL, NULL}};
#endif

static void song_known(const Song *s, int own)
{
    const char *dash = s->label ? strstr(s->label, " - ") : NULL;
    wchar_t title[300], by[300];
    SongEnt e;
    int k;
    if (!dash)
        return;
    memset(&e, 0, sizeof e);
    e.hash = s->hash;
    e.own = own;
    for (k = 0; k < SONG_ARTISTS && k < ARTISTS; k++)
        e.artist[k] = s->artist[k];
    wide(s->label, (size_t)(dash - s->label), title, 300);
    wide(dash + 3, strlen(dash + 3), by, 300);
    if (song_texts(&e, title, by, s->label))
        song_put(&e);
}

/* the songs that are known from the start */
static void songs_start(void)
{
    int i;
    if (SONGS)
        return;
    for (i = 0; i < (int)(sizeof k_songs / sizeof k_songs[0]); i++)
        song_known(&k_songs[i], 0);
    for (i = 0; i < (int)(sizeof k_own / sizeof k_own[0]); i++)
        song_known(&k_own[i].song, 1);
}

/* ---------------------------------------------------------------- which ones the story has not opened yet */
#define RVA_META 0x0764E3B0u /* the third metadata store of the game: songs, lists, artists */
static ULONG_PTR flash_station(void);

static ULONG_PTR meta_chunk(ULONG_PTR store, uint32_t ref)
{
    ULONG_PTR c = 0;
    uint16_t n = 0;
    BYTE state = 0;
    if (!rd(store + 0x60, &n, 2) || ref >> 24 >= n || !rd(store + 0x58, &c, 8) || !c)
        return 0;
    c += (ULONG_PTR)(ref >> 24) * 0xF8;
    return rd(c + 0xF1, &state, 1) && state == 1 ? c : 0;
}

/* a reference inside the metadata -> where the record is in memory, or 0 */
static ULONG_PTR meta_at(ULONG_PTR store, uint32_t ref)
{
    ULONG_PTR c, tab = 0, data = 0;
    uint32_t lo = ref & 0x7FFFF, n = 0, place = 0;
    if (ref > 0xFFFFFFFDu || (ref >> 20 & 15) > 9 || (c = meta_chunk(store, ref)) == 0)
        return 0;
    if (ref & 0x80000) {
        if (!rd(c + 0x1C, &n, 4) || lo >= n || !rd(c + 0x28, &tab, 8) || !rd(tab + lo * 8ull + 4, &place, 4))
            return 0;
        place = (place & 0xFFFFFF) | (ref & 0xFF000000u);
    } else if (!rd(c + 0x94, &n, 4) || lo >= n || !rd(c + 0x98, &tab, 8) || !rd(tab + lo * 10ull + 4, &place, 4))
        return 0;
    if (place + 2 < 3 || (c = meta_chunk(store, place)) == 0 || !rd(c + 0x18, &n, 4) || (place & 0xFFFFFF) >= n || !rd(c + 0x10, &data, 8))
        return 0;
    return data + (place & 0xFFFFFF);
}

/* the station's box for one kind of thing (songs), in one of its tables by kind: 0x3B8 = its lists, 0x3D0 = its history */
static ULONG_PTR kind_box(ULONG_PTR st, uint32_t table, uint32_t kind)
{
    ULONG_PTR tab = 0, node = 0, box = 0;
    uint32_t n = 0, key = 0;
    int guard = 0;
    if (!rd(st + table, &tab, 8) || !rd(st + table + 8, &n, 4) || !n || n > 4096 || !rd(tab + (kind % n) * 8ull, &node, 8))
        return 0;
    while (node && guard++ < 64) {
        if (!rd(node, &key, 4))
            return 0;
        if (key == kind)
            return rd(node + 8, &box, 8) ? box : 0;
        if (!rd(node + 16, &node, 8))
            return 0;
    }
    return 0;
}

#define LISTS_MAX 128 /* what the marks inside the box have room for */
static struct {
    ULONG_PTR box;
    uint32_t lists;
    int n;
    struct { uint16_t list, song; } in[1024]; /* which song is in which list */
} g_lists;

/* reads once which songs are in which list of the station; only the marks of the lists change later */
static BOOL lists_read(ULONG_PTR st, uint32_t kind)
{
    ULONG_PTR box = kind_box(st, 0x3B8, kind), entries = 0, store = 0, rec, arr;
    uint32_t lists = 0, k, t, m, ext, ref, hash;
    int n = 0;
    if (!box || !rd(box + 4, &lists, 4) || !lists || lists > LISTS_MAX)
        return FALSE;
    if (box == g_lists.box && lists == g_lists.lists)
        return TRUE;
    if (!rd(box + 8, &entries, 8) || !rd(g_game + RVA_META, &store, 8) || !store)
        return FALSE;
    for (k = 0; k < lists; k++) {
        if (!rd(entries + 16ull * k, &rec, 8) || !rec || !rd(rec + 0x44, &ext, 4))
            return FALSE;
        if (ext != 0xFFFFFFFFu) { /* the songs are in a list of their own */
            ULONG_PTR out = meta_at(store, ext);
            if (!out || !rd(out + 8, &m, 4))
                return FALSE;
            arr = out + 0xC;
        } else {
            uint16_t few = 0;
            if (!rd(rec + 0x48, &few, 2))
                return FALSE;
            m = few;
            arr = rec + 0x4C;
        }
        for (t = 0; t < m && t < 400; t++) {
            ULONG_PTR song;
            int i;
            if (!rd(arr + 4ull * t, &ref, 4) || (song = meta_at(store, ref)) == 0 || !rd(song + 8, &hash, 4))
                continue; /* not loaded, like the game itself would find */
            i = song_index(hash);
            if (i >= 0 && n < (int)(sizeof g_lists.in / sizeof g_lists.in[0])) {
                g_lists.in[n].list = (uint16_t)k;
                g_lists.in[n++].song = (uint16_t)i;
            }
        }
    }
    if (!n)
        return FALSE;
    g_lists.n = n;
    g_lists.lists = lists;
    g_lists.box = box;
    return TRUE;
}

/* closed[song] = 1 if every list with that song is still locked; FALSE = cannot tell now */
static BOOL locks_read(BYTE *closed, uint32_t kind)
{
    uint32_t mask[LISTS_MAX / 32];
    static BYTE open[SONG_MAX];
    ULONG_PTR st = flash_station();
    int i;
    if (!st || !lists_read(st, kind) || !rd(g_lists.box + 0x10, mask, (g_lists.lists + 31) / 32 * 4))
        return FALSE;
    memset(open, 0, sizeof open);
    memset(closed, 0, SONG_MAX);
    for (i = 0; i < g_lists.n; i++)
        if (mask[g_lists.in[i].list / 32] >> (g_lists.in[i].list % 32) & 1)
            closed[g_lists.in[i].song] = 1;
        else
            open[g_lists.in[i].song] = 1;
    for (i = 0; i < SONG_MAX; i++)
        closed[i] &= !open[i];
    return TRUE;
}
