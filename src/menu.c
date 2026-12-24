/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * menu.c - the menu over the game (included by radiovi.c): how often each song plays, songs asked for, a search, and songs of
 * the player's own. keys.c writes, menudraw.c draws.
 *
 * RB + D-pad left (or F3) opens and closes it, at the right side of the screen. It is a small window of this process above
 * the game's, which lets every click through; it touches nothing of the game's own picture. A frequency counts after it is
 * saved, from the next song the station picks. As one or two are picked in advance, a notice in front of the menu says so
 * after saving, until the player marks "Don't show this again" there (kept in RadioVI.ini).
 *
 * The buttons arrive in a thread of the game, which must not wait: there only the state (Menu) changes. What takes a moment is
 * left as a wish for the menu's own thread, which also draws; what takes longer goes to the thread of jobs.c.
 */
#define MENU_W 440
#define MENU_HEAD 92
#define MENU_BAR 56 /* the search and the + */
#define MENU_STRIP 32
#define MENU_LIST (MENU_HEAD + MENU_BAR + MENU_STRIP)
#define MENU_ROW 52
#define MENU_ROWS 10
#define MENU_FOOT 108
#define MENU_H (MENU_LIST + MENU_ROW * MENU_ROWS + MENU_FOOT)
#define KB_H 264      /* the small keyboard, over the bottom of the menu */
#define KB_SEES ((MENU_H - KB_H - MENU_LIST) / MENU_ROW) /* rows of the list that stay visible above it */
#define MENU_KEY VK_F3 /* the other function keys are often taken by other mods */

static const float k_level[] = {0, 0.25f, 0.5f, 1, 2, 3, 4};
#define LEVELS ((int)(sizeof k_level / sizeof k_level[0]))

enum { PG_LIST, PG_FILES, PG_NAMES, PG_ADDING };
enum { AT_SEARCH, AT_PLUS, AT_LIST };
enum { BOX_NONE, BOX_SAVED, BOX_SONG, BOX_REMOVE, BOX_SAY };
enum { TX_FIND, TX_TITLE, TX_BY, TX_ALL };
enum { SAY_NOTHING, SAY_SAVED, SAY_FAILED, SAY_SAME, SAY_LOCKED, SAY_NO_RADIO, SAY_FULL, SAY_TAKEN_BACK, SAY_REMOVED, SAY_EMPTY };
enum { WISH_SAVE = 1, WISH_MUTE = 2, WISH_ASK = 4, WISH_FILES = 8, WISH_ENTER = 16, WISH_UP = 32, WISH_ADD = 64, WISH_CANCEL = 128, WISH_REMOVE = 256 };
#define WISH_JOBS (WISH_FILES | WISH_ENTER | WISH_UP | WISH_ADD | WISH_REMOVE)

typedef struct { int n, at; wchar_t s[NAME_MAX_LETTERS + 1]; } Field; /* a text; at = where the next letter goes */

/* everything that can be seen: when two of these are equal, the picture is the same */
typedef struct {
    int open, page, box, focus; /* focus: the line of the box, or of the page with the names */
    /* the songs */
    int at, sel, top, n, all; /* all: how many there are without the search */
    int order[SONG_MAX];      /* the list: numbers of g_song */
    float w[SONG_MAX], was[SONG_MAX]; /* by number of g_song: chosen, and as saved */
    int changes, say, mark;   /* mark: the small box in the notice */
    ULONGLONG sayUntil;
    int ask[ASK_MAX], nask;
    /* the files */
    int fsel, ftop, fn, busy;
    wchar_t folder[80];
    /* a song that is added (song = -1) or gets another name */
    int song, secs, percent;
    wchar_t file[120];
    const char *why;
    /* writing */
    Field text[TX_ALL];
    struct { int open, which, row, x, caps, byHand, signs; } kb;
    int blink;
    int keys; /* the last to be used was the real keyboard, not the controller */
    unsigned seen; /* counts what changed outside of this */
    unsigned wish;
    int wishSong;
} Menu;
static Menu g_menu;
static SRWLOCK g_menuLock = SRWLOCK_INIT;
static ULONGLONG g_menuShut; /* when it was closed */

typedef struct { WORD dir; ULONGLONG since, next; } Repeat;
static Repeat g_padRepeat, g_keyRepeat;

static void menu_see(Menu *m);
static void menu_typed(Menu *m);
static void menu_written(Menu *m, BOOL done);
#include "keys.c"

/* ------------------------------------------------------------- the list (g_menuLock is taken from here on) */
static void menu_say(Menu *m, int what)
{
    m->say = what;
    m->sayUntil = GetTickCount64() + 2600;
}

static void menu_count(Menu *m)
{
    int i;
    for (m->changes = i = 0; i < SONGS; i++)
        m->changes += !g_song[i].gone && !same_weight(m->w[i], m->was[i]);
}

/* what the file says, for all that was not changed here */
static void menu_weights(Menu *m)
{
    int i;
    AcquireSRWLockShared(&g_cfgLock);
    for (i = 0; i < SONG_MAX; i++) {
        if (same_weight(m->w[i], m->was[i]))
            m->w[i] = g_cfg.weight[i];
        m->was[i] = g_cfg.weight[i];
    }
    ReleaseSRWLockShared(&g_cfgLock);
    menu_count(m);
}

/* keeps what is selected on the screen */
static void menu_see(Menu *m)
{
    int rows = m->kb.open ? KB_SEES : MENU_ROWS;
    if (m->sel < 0 || m->sel >= m->n)
        m->sel = 0;
    if (m->sel < m->top)
        m->top = m->sel;
    if (m->sel >= m->top + rows)
        m->top = m->sel - rows + 1;
    if (m->top > m->n - rows)
        m->top = m->n - rows;
    if (m->top < 0)
        m->top = 0;
}

/* the songs that fit what was typed: the best first, otherwise the player's own (the newest first), this build's, the station's */
static void menu_fill(Menu *m, int select)
{
    static int all[SONG_MAX];
    static BYTE fit[SONG_MAX];
    wchar_t typed[200];
    int i, k, n = 0;
    for (k = g_owns - 1; k >= 0; k--)
        if (guest_ready(k) && g_song[g_ownSong[k]].added)
            all[n++] = g_ownSong[k];
    for (k = 0; k < g_owns; k++)
        if (guest_ready(k) && !g_song[g_ownSong[k]].added)
            all[n++] = g_ownSong[k];
    for (i = 0; i < SONGS && n < SONG_MAX; i++)
        if (!g_song[i].own)
            all[n++] = i;
    fold(m->text[TX_FIND].s, typed, 200, 0);
    for (i = 0; i < n; i++)
        fit[i] = (BYTE)song_fits(&g_song[all[i]], typed);
    for (m->n = 0, k = 3; k > 0; k--)
        for (i = 0; i < n; i++)
            if (fit[i] == k)
                m->order[m->n++] = all[i];
    m->all = n;
    for (i = 0; i < m->n && m->order[i] != select; i++)
        ;
    m->sel = i < m->n ? i : 0;
    menu_see(m);
}

static int menu_song(const Menu *m) { return m->at == AT_LIST && m->sel < m->n ? m->order[m->sel] : -1; }

static void menu_open(Menu *m)
{
    int was = menu_song(m);
    if (m->page != PG_ADDING && GetTickCount64() - g_menuShut > 600000) /* somebody who only looked something up finds it as it was */
        m->page = PG_LIST;
    menu_weights(m);
    if (m->page == PG_LIST) {
        field_set(&m->text[TX_FIND], L"");
        m->at = AT_LIST;
        menu_fill(m, was);
    }
    m->say = SAY_NOTHING;
    m->box = BOX_NONE;
    m->kb.open = 0;
    m->open = 1;
}

static void menu_shut(Menu *m)
{
    m->open = 0;
    m->kb.open = 0;
    m->box = BOX_NONE;
    g_menuShut = GetTickCount64();
}

/* one step up or down in how often a song plays */
static void menu_weight(Menu *m, int song, BOOL up)
{
    float *v = &m->w[song];
    int i;
    if (g_song[song].locked) {
        menu_say(m, SAY_LOCKED);
        return;
    }
    if (up) {
        for (i = 0; i < LEVELS && k_level[i] <= *v + 0.0005f; i++)
            ;
        if (i < LEVELS)
            *v = k_level[i];
    } else {
        for (i = LEVELS - 1; i >= 0 && k_level[i] >= *v - 0.0005f; i--)
            ;
        if (i >= 0)
            *v = k_level[i];
    }
    m->say = SAY_NOTHING;
    menu_count(m);
}

static void list_do(Menu *m, WORD b)
{
    int song = menu_song(m);
    if (b == B_UP || b == B_DOWN) {
        int to = m->at != AT_LIST ? (b == B_UP ? m->n - 1 : 0) : b == B_UP ? m->sel - 1 : m->sel + 1;
        m->at = to >= 0 && to < m->n ? AT_LIST : AT_SEARCH;
        m->sel = m->at == AT_LIST ? to : 0;
        menu_see(m);
    } else if (b == B_LEFT || b == B_RIGHT) {
        if (m->at != AT_LIST)
            m->at = b == B_RIGHT ? AT_PLUS : AT_SEARCH;
        else if (song >= 0)
            menu_weight(m, song, b == B_RIGHT);
    } else if (b == B_Y || (b == B_A && m->at == AT_SEARCH)) {
        m->at = AT_SEARCH;
        kb_open(m, TX_FIND);
    } else if (b == B_A && m->at == AT_PLUS) {
        if (!g_guestReady)
            menu_say(m, SAY_NO_RADIO);
        else {
            m->page = PG_FILES;
            m->busy = 1;
            m->fn = 0;
            m->wish |= WISH_FILES;
        }
    } else if (b == B_A)
        m->wish |= WISH_SAVE;
    else if (b == B_X && song >= 0) {
        if (g_song[song].locked)
            menu_say(m, SAY_LOCKED);
        else {
            m->wish |= WISH_ASK;
            m->wishSong = song;
        }
    } else if (b == B_START && song >= 0 && g_song[song].added) {
        m->box = BOX_SONG;
        m->focus = 0;
        m->song = song;
    } else if (b == B_B && m->text[TX_FIND].n) { /* first back to the whole list */
        field_set(&m->text[TX_FIND], L"");
        m->at = AT_LIST;
        menu_fill(m, song);
    } else if (b == B_B)
        menu_shut(m);
}

/* ------------------------------------------------------------- choosing a file */
static BOOL can_choose(int i)
{
    const Picks *k = &g_picks[g_pickShown];
    return i >= 0 && i < k->n && k->e[i].kind != PK_HEAD;
}

static void files_see(Menu *m)
{
    if (m->fsel < m->ftop + (m->fsel > 0 && !can_choose(m->fsel - 1))) /* with the heading above it */
        m->ftop = m->fsel - (m->fsel > 0 && !can_choose(m->fsel - 1));
    if (m->fsel >= m->ftop + MENU_ROWS)
        m->ftop = m->fsel - MENU_ROWS + 1;
    if (m->ftop < 0)
        m->ftop = 0;
}

static void files_do(Menu *m, WORD b)
{
    int to = m->fsel, step = b == B_UP || b == B_LEFT ? -1 : 1, n;
    if (b == B_B) {
        m->wish |= WISH_UP;
        return;
    }
    if (m->busy || !m->fn)
        return;
    if (b == B_UP || b == B_DOWN) {
        do
            to = (to + m->fn + step) % m->fn;
        while (!can_choose(to) && to != m->fsel);
        m->fsel = to;
    } else if (b == B_LEFT || b == B_RIGHT) { /* a page */
        for (n = 0, to += step; to >= 0 && to < m->fn && n < MENU_ROWS - 1; to += step, n++)
            if (can_choose(to))
                m->fsel = to;
    } else if (b == B_A && can_choose(m->fsel)) {
        m->busy = 1;
        m->wish |= WISH_ENTER;
    }
    files_see(m);
}

/* ------------------------------------------------------------- the names of a song */
static void names_do(Menu *m, WORD b)
{
    if (b == B_UP || b == B_DOWN)
        m->focus = (m->focus + (b == B_UP ? 2 : 1)) % 3;
    else if (b == B_A && m->focus < 2)
        kb_open(m, TX_TITLE + m->focus);
    else if (b == B_A && !m->busy) {
        field_clean(&m->text[TX_TITLE]);
        field_clean(&m->text[TX_BY]);
        if (!m->text[TX_TITLE].n || !m->text[TX_BY].n) {
            m->focus = m->text[TX_TITLE].n ? 1 : 0;
            menu_say(m, SAY_EMPTY);
        } else {
            m->busy = 1;
            m->wish |= WISH_ADD;
        }
    } else if (b == B_B && !m->busy) {
        m->page = m->song < 0 ? PG_FILES : PG_LIST;
        m->say = SAY_NOTHING;
    }
}

/* the text that is being written changed */
static void menu_typed(Menu *m)
{
    m->say = SAY_NOTHING;
    if (m->kb.which == TX_FIND) {
        m->top = 0;
        menu_fill(m, -1);
    }
}

/* the keyboard goes away: from the search to what it found, from a name to what is still missing */
static void menu_written(Menu *m, BOOL done)
{
    int which = m->kb.which;
    m->kb.open = 0;
    if (which == TX_FIND) {
        m->at = m->n && (m->text[TX_FIND].n || !done) ? AT_LIST : AT_SEARCH;
        menu_see(m);
    } else if (done) {
        m->focus = 2;
        if (which == TX_TITLE && !m->text[TX_BY].n)
            kb_open(m, TX_BY);
        if (m->kb.open || !m->text[TX_BY].n)
            m->focus = 1;
    }
}

/* ------------------------------------------------------------- what stands in front */
static void box_do(Menu *m, WORD b)
{
    int lines = m->box == BOX_SAY ? 1 : m->box == BOX_SONG ? 3 : 2;
    if (b == B_UP || b == B_DOWN)
        m->focus = (m->focus + (b == B_UP ? lines - 1 : 1)) % lines;
    else if (b == B_B)
        m->box = BOX_NONE;
    else if (b == B_A && m->box == BOX_SAVED) {
        if (!m->focus)
            m->mark = !m->mark;
        else {
            m->box = BOX_NONE;
            if (m->mark)
                m->wish |= WISH_MUTE;
        }
    } else if (b == B_A && m->box == BOX_SONG && m->focus < 2) {
        if (m->focus) {
            m->box = BOX_REMOVE;
            m->focus = 1;
        } else {
            m->box = BOX_NONE;
            m->page = PG_NAMES;
            m->busy = m->secs = 0;
            m->file[0] = 0;
            m->say = SAY_NOTHING;
            field_set(&m->text[TX_TITLE], g_song[m->song].title);
            field_set(&m->text[TX_BY], g_song[m->song].by);
        }
    } else if (b == B_A) {
        if (m->box == BOX_REMOVE && !m->focus)
            m->wish |= WISH_REMOVE;
        m->box = BOX_NONE;
    }
}

/* one press, or a direction that is held */
static void menu_do(Menu *m, WORD b)
{
    if (m->box)
        box_do(m, b);
    else if (m->kb.open)
        kb_do(m, b);
    else if (m->page == PG_LIST)
        list_do(m, b);
    else if (m->page == PG_FILES)
        files_do(m, b);
    else if (m->page == PG_NAMES)
        names_do(m, b);
    else if (b == B_B)
        m->wish |= WISH_CANCEL;
}

/* ------------------------------------------------------------- the buttons */
/* the buttons that belong to the menu now, so that the game must not see them */
static WORD menu_owns(const Menu *m)
{
    int song = menu_song(m);
    if (m->kb.open && !m->box)
        return B_DPAD | B_A | B_B | B_X | B_Y | B_LB | B_RB | B_START;
    if (m->page == PG_LIST && !m->box && song >= 0 && g_song[song].added)
        return B_DPAD | B_A | B_B | B_X | B_Y | B_START;
    return B_DPAD | B_A | B_B | B_X | B_Y;
}

/* r = the direction being held on this controller or keyboard. Returns the buttons to hide */
static WORD menu_act(Menu *m, WORD raw, WORD pressed, ULONGLONG now, Repeat *r, BOOL *changed)
{
    static const WORD k_order[] = {B_A, B_X, B_Y, B_START, B_LB, B_RB, B_B};
    WORD d, mine, held;
    int i;
    if ((raw & B_RB) && (pressed & B_LEFT) && !(raw & (B_UP | B_DOWN | B_RIGHT))) {
        if (m->open)
            menu_shut(m);
        else
            menu_open(m);
        r->dir = 0;
        *changed = TRUE;
        return B_LEFT;
    }
    if (!m->open)
        return 0;
    mine = menu_owns(m);
    if (pressed & B_START & ~mine) { /* it has no use here: the game pauses, and the menu gets out of the way */
        menu_shut(m);
        *changed = TRUE;
        return 0;
    }
    held = B_DPAD | (m->kb.open ? B_X : 0);
    for (i = 0; i < (int)(sizeof k_order / sizeof k_order[0]) && m->open; i++)
        if (pressed & mine & k_order[i] & (WORD)~(held & B_X)) {
            menu_do(m, k_order[i]);
            *changed = TRUE;
        }
    if (!m->open)
        return mine;
    d = pressed & held;
    if (d & B_X)
        d = B_X;
    if (d & (d - 1)) /* a corner of the D-pad: up and down win */
        d &= B_UP | B_DOWN;
    if (d && !(d & (d - 1)) && (d == B_X || !(raw & B_RB))) {
        r->dir = d;
        r->since = now;
        r->next = now + 380;
        menu_do(m, d);
        *changed = TRUE;
    } else if (r->dir && !(raw & r->dir & held))
        r->dir = 0;
    else if (r->dir && now >= r->next) {
        BOOL slow = !m->kb.open && m->page == PG_LIST && (r->dir & (B_LEFT | B_RIGHT));
        r->next = now + (m->box ? 400 : slow ? 230 : m->kb.open ? 110 : now - r->since > 1500 ? 45 : 95);
        menu_do(m, r->dir);
        *changed = TRUE;
    }
    return mine;
}

/* called from the game's own reading of the controller, so it must be quick: no file, no drawing */
static WORD menu_pad(WORD raw, WORD pressed, ULONGLONG now)
{
    BOOL changed = FALSE;
    WORD hide;
    if (!g_menuEvent || (!raw && !g_padRepeat.dir))
        return 0;
    AcquireSRWLockExclusive(&g_menuLock);
    hide = menu_act(&g_menu, raw, pressed, now, &g_padRepeat, &changed);
    if (changed)
        g_menu.keys = 0;
    ReleaseSRWLockExclusive(&g_menuLock);
    if (changed)
        SetEvent(g_menuEvent);
    return hide;
}

/* ------------------------------------------------------------- the wishes (the menu's own thread, without the lock) */
static void menu_save(void)
{
    static float w[SONG_MAX];
    int i, changes, tell;
    BOOL ok = TRUE;
    AcquireSRWLockExclusive(&g_menuLock);
    menu_weights(&g_menu); /* the file may have been edited by hand in the meantime: only what was changed here is written */
    changes = g_menu.changes;
    memcpy(w, g_menu.w, sizeof w);
    ReleaseSRWLockExclusive(&g_menuLock);
    if (changes) {
        ok = ini_save(g_iniPath, w);
        splog("menu: %d changes %s", changes, ok ? "saved" : "could NOT be saved");
        if (ok) {
            AcquireSRWLockExclusive(&g_cfgLock);
            memcpy(g_cfg.weight, w, sizeof w);
            ReleaseSRWLockExclusive(&g_cfgLock);
        }
    }
    AcquireSRWLockShared(&g_cfgLock);
    tell = g_cfg.notice;
    ReleaseSRWLockShared(&g_cfgLock);
    AcquireSRWLockExclusive(&g_menuLock);
    for (i = 0; ok && i < SONG_MAX; i++) {
        if (same_weight(g_menu.w[i], g_menu.was[i]))
            g_menu.w[i] = w[i];
        g_menu.was[i] = w[i];
    }
    menu_count(&g_menu);
    menu_say(&g_menu, !changes ? SAY_SAME : ok ? SAY_SAVED : SAY_FAILED);
    if (ok && changes && tell && g_menu.open && g_menu.page == PG_LIST && !g_menu.kb.open && !g_menu.box) {
        g_menu.box = BOX_SAVED;
        g_menu.focus = 1;
        g_menu.mark = 0;
    }
    ReleaseSRWLockExclusive(&g_menuLock);
}

/* OK with the box marked */
static void menu_mute(void)
{
    AcquireSRWLockExclusive(&g_cfgLock);
    g_cfg.notice = 0;
    ReleaseSRWLockExclusive(&g_cfgLock);
    splog("menu: the notice will not be shown again%s", ini_update(g_iniPath, NULL, 0) ? "" : " (only until the game closes: the file could not be written)");
}

/* "play this one next"; the same again takes it back */
static void menu_ask(int song)
{
    int say = SAY_NOTHING;
    if (ask_place(song)) {
        ask_drop(song);
        splog("asked for: %s, not any more", g_song[song].label);
        say = SAY_TAKEN_BACK;
    } else if (!g_radioOn)
        say = SAY_NO_RADIO;
    else if (!ask_add(song))
        say = SAY_FULL;
    else
        toast_song(TOAST_ASKED, song);
    AcquireSRWLockExclusive(&g_menuLock);
    menu_say(&g_menu, say);
    ReleaseSRWLockExclusive(&g_menuLock);
}

/* the folders on the way to where the menu is; [0] = the first page. Only the menu's own thread */
static struct { wchar_t path[PATH_LONG]; int sel, top; } g_dirs[24];
static int g_depth;
static wchar_t g_chosen[PATH_LONG]; /* the file */

static void files_leave(void)
{
    AcquireSRWLockExclusive(&g_menuLock);
    g_menu.page = PG_LIST;
    g_menu.at = AT_PLUS;
    g_menu.busy = 0;
    menu_fill(&g_menu, -1);
    ReleaseSRWLockExclusive(&g_menuLock);
}

/* something for the thread of jobs.c; FALSE = it is still busy with something else */
static BOOL menu_job(unsigned wish)
{
    static wchar_t title[NAME_MAX_LETTERS + 1], by[NAME_MAX_LETTERS + 1];
    int song, sel, top, kind = PK_HEAD;
    if (wish == WISH_UP && g_job.kind) { /* a slow disk: do not wait for it */
        if (g_job.kind != JOB_LOOK)
            files_leave();
        else {
            AcquireSRWLockExclusive(&g_menuLock);
            g_menu.busy = 0;
            ReleaseSRWLockExclusive(&g_menuLock);
        }
        return TRUE;
    }
    if (g_job.kind || g_job.done)
        return FALSE;
    AcquireSRWLockShared(&g_menuLock);
    song = g_menu.song;
    sel = g_menu.fsel;
    top = g_menu.ftop;
    wcscpy(title, g_menu.text[TX_TITLE].s);
    wcscpy(by, g_menu.text[TX_BY].s);
    ReleaseSRWLockShared(&g_menuLock);
    if (wish == WISH_FILES) {
        g_depth = 0;
        memset(&g_dirs[0], 0, sizeof g_dirs[0]);
        g_dirs[0].sel = -1;
        return job_ask(JOB_FOLDER, g_dirs[0].path, NULL, NULL, 0);
    }
    if (wish == WISH_ENTER) {
        const Picks *k = &g_picks[g_pickShown]; /* only this thread changes it */
        if (can_choose(sel))
            kind = k->e[sel].kind;
        if (kind == PK_SONG) {
            wcsncpy(g_chosen, k->e[sel].path, PATH_LONG - 1);
            return job_ask(JOB_LOOK, g_chosen, NULL, NULL, 0);
        }
        if (kind == PK_HEAD || g_depth + 1 >= (int)(sizeof g_dirs / sizeof g_dirs[0]))
            return TRUE;
        g_dirs[g_depth].sel = sel;
        g_dirs[g_depth].top = top;
        g_depth++;
        wcsncpy(g_dirs[g_depth].path, k->e[sel].path, PATH_LONG - 1);
        g_dirs[g_depth].sel = -1;
        g_dirs[g_depth].top = 0;
        return job_ask(JOB_FOLDER, g_dirs[g_depth].path, NULL, NULL, 0);
    }
    if (wish == WISH_UP) {
        if (!g_depth) {
            files_leave();
            return TRUE;
        }
        g_depth--;
        AcquireSRWLockExclusive(&g_menuLock);
        g_menu.busy = 1;
        ReleaseSRWLockExclusive(&g_menuLock);
        return job_ask(JOB_FOLDER, g_dirs[g_depth].path, NULL, NULL, 0);
    }
    if (wish == WISH_REMOVE)
        return job_ask(JOB_REMOVE, NULL, NULL, NULL, song);
    if (song >= 0)
        return job_ask(JOB_RENAME, NULL, title, by, song);
    if (!job_ask(JOB_ADD, g_chosen, title, by, 0))
        return FALSE;
    AcquireSRWLockExclusive(&g_menuLock);
    g_menu.page = PG_ADDING;
    g_menu.percent = 0;
    g_menu.busy = 0;
    ReleaseSRWLockExclusive(&g_menuLock);
    return TRUE;
}

/* the last part of a path, as the menu shows it: "Music", "Disk (D:)" */
static void path_name(const wchar_t *path, wchar_t *out, int cap)
{
    size_t n = wcslen(path), k;
    while (n && path[n - 1] == '\\')
        n--;
    for (k = n; k && path[k - 1] != '\\'; k--)
        ;
    if (n == 2 && path[1] == ':')
        _snwprintf(out, (size_t)cap - 1, L"Disk (%c:)", path[0]);
    else
        _snwprintf(out, (size_t)cap - 1, L"%.*ls", (int)(n - k), path + k);
    out[cap - 1] = 0;
}

static void menu_trouble(Menu *m, const char *why)
{
    m->why = why;
    m->box = BOX_SAY;
    m->focus = 0;
}

/* the thread of jobs.c has finished something */
static void menu_done(void)
{
    Menu *m = &g_menu;
    LONG k = g_job.done;
    const char *why = g_job.why;
    int song = g_job.song, i;
    float moved = -1;
    BOOL failed = FALSE;
    AcquireSRWLockExclusive(&g_menuLock);
    if (k == JOB_FOLDER && m->page == PG_FILES && m->busy && !wcscmp(g_job.path, g_dirs[g_depth].path)) {
        g_pickShown = !g_pickShown;
        m->fn = g_picks[g_pickShown].n;
        m->fsel = g_dirs[g_depth].sel;
        m->ftop = g_dirs[g_depth].top;
        if (!can_choose(m->fsel)) {
            for (i = 0; i < m->fn && !can_choose(i); i++)
                ;
            m->fsel = i < m->fn ? i : 0;
            m->ftop = 0;
        }
        files_see(m);
        path_name(g_job.path, m->folder, 80);
        m->busy = 0;
        m->seen++;
    } else if (k == JOB_LOOK && m->page == PG_FILES && m->busy && !wcscmp(g_job.path, g_chosen)) {
        const wchar_t *file = wcsrchr(g_chosen, L'\\');
        m->busy = 0;
        if (why)
            menu_trouble(m, why);
        else {
            field_set(&m->text[TX_TITLE], g_job.title);
            field_set(&m->text[TX_BY], g_job.by);
            wcsncpy(m->file, file ? file + 1 : g_chosen, 119);
            m->file[119] = 0;
            m->secs = g_job.secs;
            m->song = -1;
            m->page = PG_NAMES;
            m->focus = !m->text[TX_TITLE].n ? 0 : !m->text[TX_BY].n ? 1 : 2;
            m->say = SAY_NOTHING;
        }
    } else if (k == JOB_ADD || k == JOB_RENAME) {
        int old = k == JOB_RENAME ? m->song : -1;
        m->busy = 0;
        if (song >= 0) {
            menu_weights(m);
            if (old >= 0) { /* it plays as often as before */
                m->w[song] = m->w[old];
                moved = m->was[old];
            }
            m->page = PG_LIST;
            m->at = AT_LIST;
            field_set(&m->text[TX_FIND], L"");
            menu_fill(m, song);
            menu_count(m);
        } else {
            m->page = PG_NAMES;
            m->focus = 2;
            failed = why && strcmp(why, STOPPED);
            if (failed && m->open) {
                menu_trouble(m, why);
                failed = FALSE;
            }
        }
    } else if (k == JOB_REMOVE) {
        i = m->sel;
        menu_fill(m, -1);
        m->sel = i < m->n ? i : m->n - 1;
        menu_see(m);
        menu_count(m);
        menu_say(m, SAY_REMOVED);
    }
    ReleaseSRWLockExclusive(&g_menuLock);
    InterlockedExchange(&g_job.done, JOB_NONE);
    if (k == JOB_ADD && song >= 0)
        toast_song(TOAST_ADDED, song);
    if (failed) { /* nobody is looking at the menu */
        wchar_t t[160];
        wide(why, strlen(why), t, 160);
        toast_put(TOAST_FAILED, t);
    }
    if (moved >= 0 && !same_weight(moved, 1)) { /* only this line of the file, not what else was changed in the menu */
        static float w[SONG_MAX];
        AcquireSRWLockExclusive(&g_cfgLock);
        g_cfg.weight[song] = moved;
        memcpy(w, g_cfg.weight, sizeof w);
        ReleaseSRWLockExclusive(&g_cfgLock);
        ini_save(g_iniPath, w);
        AcquireSRWLockExclusive(&g_menuLock);
        m->was[song] = moved;
        menu_count(m);
        ReleaseSRWLockExclusive(&g_menuLock);
    }
}

/* songs went away by themselves (added_look): out of the menu too, which otherwise stays as it is */
static void menu_lost(Menu *m)
{
    int at = m->sel, had = m->n, song = menu_song(m);
    if (m->song >= 0 && g_song[m->song].gone && (m->page == PG_NAMES || m->box == BOX_SONG || m->box == BOX_REMOVE)) {
        m->page = PG_LIST;
        m->box = BOX_NONE;
        m->kb.open = 0;
    }
    menu_fill(m, song);
    if (song >= 0 && g_song[song].gone) { /* the next one takes its line */
        m->sel = at < m->n ? at : m->n - 1;
        menu_see(m);
    }
    menu_count(m);
    if (m->n < had && m->page == PG_LIST)
        menu_say(m, SAY_REMOVED);
}

/* everything the menu's own thread does apart from showing it */
static void menu_work(ULONGLONG now)
{
    static LONG cfgSeen = -1, listSeen;
    static unsigned news;
    Menu *m = &g_menu;
    unsigned wish, w;
    int song, i, state = 0;
    if (g_job.done)
        menu_done();
    AcquireSRWLockExclusive(&g_menuLock);
    wish = m->wish;
    m->wish = 0;
    song = m->wishSong;
    ReleaseSRWLockExclusive(&g_menuLock);
    if (wish & WISH_SAVE)
        menu_save();
    if (wish & WISH_MUTE)
        menu_mute();
    if (wish & WISH_ASK)
        menu_ask(song);
    if (wish & WISH_CANCEL)
        InterlockedExchange(&g_job.cancel, 1);
    for (w = 1; w <= WISH_JOBS; w <<= 1)
        if ((wish & WISH_JOBS & w) && !menu_job(w)) { /* later */
            AcquireSRWLockExclusive(&g_menuLock);
            m->wish |= w;
            ReleaseSRWLockExclusive(&g_menuLock);
        }
    if (!m->open)
        return;
    /* what changes by itself */
    AcquireSRWLockExclusive(&g_menuLock);
    if (cfgSeen != g_cfgGen) {
        cfgSeen = g_cfgGen;
        menu_weights(m);
    }
    if (listSeen != g_listGen) {
        listSeen = g_listGen;
        menu_lost(m);
    }
    for (i = 0; i < SONGS; i++) /* locks */
        state = state * 31 + g_song[i].locked;
    if (news != (unsigned)state) {
        news = (unsigned)state;
        m->seen++;
    }
    AcquireSRWLockShared(&g_askLock);
    m->nask = g_nask;
    for (i = 0; i < ASK_MAX; i++)
        m->ask[i] = i < g_nask ? g_ask[i].song : -1;
    ReleaseSRWLockShared(&g_askLock);
    if (m->page == PG_ADDING)
        m->percent = g_job.percent;
    m->blink = m->kb.open && now / 530 % 2;
    if (m->say && now > m->sayUntil)
        m->say = SAY_NOTHING;
    ReleaseSRWLockExclusive(&g_menuLock);
}

#include "menudraw.c"

/* --------------------------------------------------------------------------- the window */
static HWND g_menuWnd;

/* the game's window, when it is the one in front */
static HWND game_window(RECT *rc, POINT *at)
{
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (!w || w == g_menuWnd)
        return NULL;
    GetWindowThreadProcessId(w, &pid);
    at->x = at->y = 0;
    return pid == GetCurrentProcessId() && GetClientRect(w, rc) && rc->right >= 300 && rc->bottom >= 200 && ClientToScreen(w, at) ? w : NULL;
}

/* the keyboard, and the controller when it does not pass through the filter of pad.c */
static void menu_keys(BOOL front, ULONGLONG now)
{
    typedef struct { DWORD packet; WORD buttons; BYTE rest[10]; } XState;
    typedef DWORD(WINAPI * XGet)(DWORD, XState *);
    static const struct { BYTE vk; WORD b; } k_key[] = {{VK_UP, B_UP}, {VK_DOWN, B_DOWN}, {VK_LEFT, B_LEFT}, {VK_RIGHT, B_RIGHT}, {VK_RETURN, B_A},
                                                        {VK_BACK, B_B}, {VK_INSERT, B_X}, {VK_HOME, B_Y}, {VK_DELETE, B_START}};
    static WORD last, lastPad;
    static BOOL lastKey;
    static XGet xget;
    static int looked;
    WORD raw = 0, pad = 0;
    BOOL key = (GetAsyncKeyState(MENU_KEY) & 0x8001) != 0, changed = FALSE, padChanged = FALSE; /* also a press between two looks */
    int i;
    if (g_padState < 0 && !looked) {
        HMODULE x = LoadLibraryW(L"xinput1_4.dll");
        looked = 1;
        xget = x ? (XGet)(void *)GetProcAddress(x, "XInputGetState") : NULL;
    }
    if (front) {
        XState st;
        for (i = 0; i < (int)(sizeof k_key / sizeof k_key[0]); i++)
            if (GetAsyncKeyState(k_key[i].vk) & 0x8000)
                raw |= k_key[i].b;
        for (i = 0; xget && i < 4 && !pad; i++)
            if (!xget((DWORD)i, &st))
                pad = st.buttons;
    }
    key = key && front && !(GetAsyncKeyState(VK_MENU) & 0x8000);
    AcquireSRWLockExclusive(&g_menuLock);
    if (key && !lastKey) {
        if (g_menu.open)
            menu_shut(&g_menu);
        else
            menu_open(&g_menu);
        g_menu.keys = 1;
        g_keyRepeat.dir = 0;
    } else if (g_menu.open && (raw || g_keyRepeat.dir)) {
        WORD pressed = raw & (WORD)~last;
        if ((pressed & B_START) && !(menu_owns(&g_menu) & B_START)) /* Delete is not the button that pauses */
            pressed &= (WORD)~B_START;
        menu_act(&g_menu, raw, pressed, now, &g_keyRepeat, &changed);
        if (changed)
            g_menu.keys = 1;
    }
    if (xget) {
        menu_act(&g_menu, pad, pad & (WORD)~lastPad, now, &g_padRepeat, &padChanged);
        if (padChanged)
            g_menu.keys = 0;
    }
    if (g_menu.open && !front) /* another window came to the front */
        menu_shut(&g_menu);
    ReleaseSRWLockExclusive(&g_menuLock);
    last = raw;
    lastPad = pad;
    lastKey = key;
}

static BOOL canvas_new(Canvas *c, HBITMAP *bmp, int w, int h)
{
    BITMAPINFO bi;
    void *bits = NULL;
    HBITMAP nb;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    nb = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!nb || !bits)
        return FALSE;
    *bmp = nb;
    c->px = (BYTE *)bits;
    c->w = w;
    c->h = h;
    return TRUE;
}

/* a window that is only a picture: it lets clicks through and never takes the place of the game's */
static HWND picture_window(const wchar_t *name)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = g_self;
    wc.lpszClassName = name;
    RegisterClassW(&wc);
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, name, L"", WS_POPUP, 0, 0, 8, 8,
                           NULL, NULL, g_self, NULL);
}

static void picture_show(HWND wnd, HDC mem, int w, int h, int x, int y, float shown)
{
    POINT at = {x, y}, zero = {0, 0};
    SIZE sz = {w, h};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)(255 * shown), AC_SRC_ALPHA};
    UpdateLayeredWindow(wnd, NULL, &at, &sz, mem, &zero, 0, &bf, ULW_ALPHA);
    if (!IsWindowVisible(wnd))
        SetWindowPos(wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static DWORD WINAPI menu_thread(LPVOID unused)
{
    static Look look;
    static Menu now, drawn;
    HDC mem = NULL;
    HBITMAP bmp = NULL;
    Canvas c;
    float shown = 0;
    int x = 0, y = 0, said = 0;
    ULONGLONG begun = GetTickCount64(), framed = 0;
    (void)unused;
    memset(&c, 0, sizeof c);
    for (;;) {
        MSG msg;
        RECT rc;
        POINT o = {0, 0};
        HWND game;
        ULONGLONG t;
        BOOL redraw;
        WaitForSingleObject(g_menuEvent, shown > 0 && (shown < 1 || !now.open) ? 12 : now.open || g_padState < 0 ? 16 : 50);
        while (g_menuWnd && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        t = GetTickCount64();
        game = game_window(&rc, &o);
        menu_keys(game != NULL, t);
        menu_work(t);
        AcquireSRWLockShared(&g_menuLock);
        now = g_menu;
        ReleaseSRWLockShared(&g_menuLock);
        type_switch(now.open && now.kb.open && !now.box);
        if (!now.open && shown <= 0)
            continue;
        if (!now.open) { /* going away */
            shown = game ? shown - 0.25f : 0;
            if (shown <= 0) {
                shown = 0;
                ShowWindow(g_menuWnd, SW_HIDE);
            } else
                picture_show(g_menuWnd, mem, c.w, c.h, x + (int)((1 - shown) * 40 * look.s), y, shown);
            continue;
        }
        if (!g_menuWnd) {
            g_menuWnd = picture_window(L"RadioVIMenu");
            mem = g_menuWnd ? CreateCompatibleDC(NULL) : NULL;
            if (!mem) { /* never keep the buttons of the game for a menu that nobody sees */
                splog("menu: the window could not be created (%lu)", GetLastError());
                AcquireSRWLockExclusive(&g_menuLock);
                g_menu.open = 0;
                g_menuEvent = NULL;
                ReleaseSRWLockExclusive(&g_menuLock);
                type_switch(FALSE);
                return 0;
            }
        }
        redraw = memcmp(&now, &drawn, sizeof now) != 0;
        if (!look_ready(&look, rc.bottom, theme_now(), &redraw)) {
            AcquireSRWLockExclusive(&g_menuLock);
            menu_shut(&g_menu);
            ReleaseSRWLockExclusive(&g_menuLock);
            continue;
        }
        if (!c.px || c.w != look.back.w || c.h != look.back.h) {
            HBITMAP nb = NULL;
            if (!canvas_new(&c, &nb, look.back.w, look.back.h)) {
                c.px = NULL;
                AcquireSRWLockExclusive(&g_menuLock);
                menu_shut(&g_menu);
                ReleaseSRWLockExclusive(&g_menuLock);
                continue;
            }
            SelectObject(mem, nb);
            if (bmp)
                DeleteObject(bmp);
            bmp = nb;
            redraw = TRUE;
        }
        x = o.x + rc.right - c.w - (int)(28 * look.s);
        y = o.y + (int)(36 * look.s);
        if (redraw) {
            menu_draw(&look, &now);
            drawn = now;
        }
        if (redraw || shown < 1 || (look.moves && t - framed >= 30)) {
            if (redraw || look.moves)
                menu_frame(&look, &c, now.box != BOX_NONE, (t - begun) / 1000.0);
            framed = t;
            shown = shown + 0.2f > 1 ? 1 : shown + 0.2f;
            picture_show(g_menuWnd, mem, c.w, c.h, x + (int)((1 - shown) * 40 * look.s), y, shown);
            if (!said++)
                splog("menu: open at (%d, %d), %dx%d, %d songs", x, y, c.w, c.h, now.n);
        }
    }
    return 0;
}

static void menu_start(void)
{
    HANDLE t;
    g_menuEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    t = g_menuEvent ? CreateThread(NULL, 0, menu_thread, NULL, 0, NULL) : NULL;
    if (t)
        CloseHandle(t);
    else
        g_menuEvent = NULL;
}
