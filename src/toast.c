/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * toast.c - the notices at the top of the screen, in the middle (included by radiovi.c): a circle appears, opens into a pill
 * with the text, closes again and goes away. A new song that the story opened is announced like an achievement, with a sound.
 *
 * A thread and a window of its own, the same kind as the menu's; one notice after the other, only while the game is in front.
 */
enum { TOAST_UNLOCKED, TOAST_ASKED, TOAST_ADDED, TOAST_NOT_NOW, TOAST_FAILED, TOAST_KINDS };
#define TOAST_LINE 160
typedef struct { int kind; ULONGLONG when; wchar_t text[TOAST_LINE]; } Toast;
#define TOASTS_MAX 8

static Toast g_toast[TOASTS_MAX];
static int g_toasts;
static SRWLOCK g_toastLock = SRWLOCK_INIT;
static HANDLE g_toastEvent;

static const struct { const wchar_t *head; Shape icon; float size, stays; int sound; } k_toast[TOAST_KINDS] = {
    {L"New song unlocked", sh_trophy, .62f, 5.2f, SND_CHIME},
    {L"Your song will be played soon on FLASH FM", sh_note, .50f, 3.6f, SND_BLIP},
    {L"Added to FLASH FM", sh_hook, .72f, 3.6f, SND_BLIP},
    {L"FLASH FM can't play this song right now", sh_bang, .52f, 3.6f, SND_NONE},
    {L"The song was not added", sh_bang, .52f, 4.6f, SND_NONE},
};

static DWORD WINAPI toast_thread(LPVOID unused);

/* from any thread but the game's own: the first one makes the window's thread */
static void toast_put(int kind, const wchar_t *text)
{
    HANDLE t;
    AcquireSRWLockExclusive(&g_toastLock);
    if (!g_toastEvent) {
        g_toastEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        t = g_toastEvent ? CreateThread(NULL, 0, toast_thread, NULL, 0, NULL) : NULL;
        if (t)
            CloseHandle(t);
    }
    if (g_toasts < TOASTS_MAX) {
        Toast *o = &g_toast[g_toasts++];
        o->kind = kind;
        o->when = GetTickCount64();
        wcsncpy(o->text, text, TOAST_LINE - 1);
        o->text[TOAST_LINE - 1] = 0;
    }
    ReleaseSRWLockExclusive(&g_toastLock);
    if (g_toastEvent)
        SetEvent(g_toastEvent);
}

static void toast_song(int kind, int song)
{
    wchar_t t[TOAST_LINE * 2];
    _snwprintf(t, TOAST_LINE * 2 - 1, L"%ls - %ls", g_song[song].title, g_song[song].by);
    t[TOAST_LINE * 2 - 1] = 0;
    toast_put(kind, t);
}

/* ---------------------------------------------------------------- how it looks */
#define PILL_H 84
#define PILL_MIN 330
#define PILL_MAX 760
#define PILL_ROOM 12 /* around it, for the moment when it is a little too big */
#define T_OPEN .42f  /* seconds: the circle is there, the pill opens... */
#define T_WIDE .95f  /* ...and is open */
#define T_AWAY .95f  /* how long it takes to go */

static float ease_out(float t) { t = 1 - clamp01(t); return 1 - t * t * t * t; }
static float ease_both(float t) { t = clamp01(t); return t < .5f ? 4 * t * t * t : 1 - 4 * (1 - t) * (1 - t) * (1 - t); }
static float ease_back(float t) { t = clamp01(t) - 1; return 1 + 2.4f * t * t * t + 1.4f * t * t; } /* a little too far, then back */

typedef struct {
    int kind, w, h; /* of the pill, open */
    float s, stays;
    const Theme *t;
    Canvas ink;     /* the two lines of text, white on black */
    int inkX;       /* where they begin in the pill */
    BOOL snow;
} Pill;

/* the text, once; the picture must have room for w * h */
static void pill_text(Pill *p, TextDc *td, const wchar_t *text, BYTE *room, size_t cap)
{
    const wchar_t *head = k_toast[p->kind].head;
    int big = (int)(22 * p->s + .5f), small = (int)(17 * p->s + .5f), w1 = text_width(td, head, big, FW_BOLD), w2 = text_width(td, text, small, FW_SEMIBOLD), w, most;
    p->h = (int)(PILL_H * p->s + .5f);
    p->inkX = p->h + (int)(14 * p->s);
    most = (int)(PILL_MAX * p->s) - p->inkX - (int)(38 * p->s);
    w = (w1 > w2 ? w1 : w2) + 2;
    w = w > most ? most : w;
    p->ink.px = room;
    p->ink.w = w;
    p->ink.h = p->h;
    if ((size_t)w * p->h * 4 > cap)
        p->ink.h = (int)(cap / 4 / (size_t)w);
    memset(room, 0, (size_t)w * p->ink.h * 4);
    cv_text(&p->ink, td, 0, (int)(13 * p->s + .5f), w, head, big, FW_BOLD, WHITE, TL, 1);
    cv_text(&p->ink, td, 0, (int)(43 * p->s + .5f), w, text, small, FW_SEMIBOLD, WHITE, TL, .86f);
    p->w = p->inkX + w + (int)(38 * p->s);
    if (p->w < (int)(PILL_MIN * p->s))
        p->w = (int)(PILL_MIN * p->s);
}

/* the moment t (in seconds) of a notice; FALSE = it is over. The picture is ready for the screen */
static BOOL pill_draw(const Canvas *c, const Pill *p, float t)
{
    float s = p->s, end = T_WIDE + p->stays, size, open, text, x0, y0, w, h, r, cx, turn = 0;
    int i, j;
    if (t >= end + T_AWAY)
        return FALSE;
    size = t < end ? ease_back(t / .38f) : 1 - ease_both((t - end - .62f) / .30f);
    open = t < end ? ease_out((t - T_OPEN) / (T_WIDE - T_OPEN)) : 1 - ease_both((t - end - .12f) / .50f);
    text = t < end ? clamp01((t - T_OPEN - .24f) / .30f) : 1 - clamp01((t - end) / .18f);
    if (t < 1.1f) /* the picture in the circle settles down */
        turn = .34f * sinf(t * 15) * (1 - clamp01(t / 1.1f)) * (1 - clamp01(t / 1.1f));
    h = p->h * size;
    w = (p->h + (p->w - p->h) * open) * size;
    x0 = (c->w - w) * .5f;
    y0 = (c->h - h) * .5f;
    r = h * .5f;
    memset(c->px, 0, (size_t)c->w * c->h * 4);
    if (h < 2)
        return TRUE;
    for (j = (int)y0; j <= (int)(y0 + h) && j < c->h; j++)
        for (i = (int)x0; i <= (int)(x0 + w) && i < c->w; i++)
            if (i >= 0 && j >= 0)
                put_px(c, i, j, p->t->box[0], p->t->box[1], (i - x0) / (w > 1 ? w : 1) * .8f + .2f * (j - y0) / h);
    if (p->snow && open > .5f)
        snow(c, t + 20, s * 1.15f, (int)(p->w / s / 26));
    /* the text stands still while the pill opens around it */
    if (text > 0) {
        int at = (int)(c->w * .5f - p->w * .5f) + p->inkX - (int)((1 - text) * 10 * s), top = (c->h - p->h) / 2;
        for (j = 0; j < p->ink.h; j++)
            for (i = 0; i < p->ink.w; i++) {
                BYTE v = p->ink.px[((size_t)j * p->ink.w + i) * 4 + 1];
                if (v && at + i > x0 + h * .9f)
                    cv_px(c, at + i, top + j, WHITE, text * v / 255);
            }
    }
    cx = x0 + r;
    for (j = (int)y0; j <= (int)(y0 + h); j++) /* the circle, a little smaller than the end of the pill */
        for (i = (int)x0; i <= (int)(x0 + h); i++) {
            float dx = i + .5f - cx, dy = j + .5f - y0 - r, d = r - 5 * s * size - sqrtf(dx * dx + dy * dy);
            if (d > -1)
                cv_px(c, i, j, mix(p->t->disc[0], p->t->disc[1], clamp01((dx + dy) / (2.4f * r) + .5f)), clamp01(d + .5f));
        }
    cv_shape(c, cx, y0 + r, r * k_toast[p->kind].size * (t < end ? ease_back((t - .10f) / .40f) : 1), turn, k_toast[p->kind].icon, p->t->icon, 1);
    /* a thin edge, and everything outside goes */
    cv_rr_line(c, x0 + .75f * s, y0 + .75f * s, w - 1.5f * s, h - 1.5f * s, r - .75f * s, 1.5f * s, p->t->edge, .80f);
    for (j = 0; j < c->h; j++)
        for (i = 0; i < c->w; i++) {
            BYTE *q = c->px + ((size_t)j * c->w + i) * 4;
            float a;
            if (!q[3])
                continue;
            a = clamp01(.5f - sd_rr(i + .5f, j + .5f, x0, y0, w, h, r)) * .97f;
            q[0] = (BYTE)(q[0] * a);
            q[1] = (BYTE)(q[1] * a);
            q[2] = (BYTE)(q[2] * a);
            q[3] = (BYTE)(255 * a);
        }
    return TRUE;
}

/* ---------------------------------------------------------------- the window */
static HWND game_window(RECT *rc, POINT *at);
static BOOL canvas_new(Canvas *c, HBITMAP *bmp, int w, int h);
static HWND picture_window(const wchar_t *name);
static void picture_show(HWND wnd, HDC mem, int w, int h, int x, int y, float shown);

/* a new song, from the story or from the player, sounds like the month */
static int toast_sound(int kind, int theme)
{
    if ((kind == TOAST_UNLOCKED || kind == TOAST_ADDED) && theme != TH_NORMAL)
        return theme == TH_CHRISTMAS ? SND_SLEIGH : SND_GHOST;
    return k_toast[kind].sound;
}

static DWORD WINAPI toast_thread(LPVOID unused)
{
    static TextDc td;
    HWND wnd = NULL;
    HDC mem = NULL;
    BYTE *room = NULL;
    size_t cap = 0;
    (void)unused;
    for (;;) {
        Toast now;
        Pill p;
        Canvas c;
        HBITMAP bmp = NULL;
        RECT rc;
        POINT o;
        MSG msg;
        LARGE_INTEGER t0, t, f;
        DWORD bytes;
        int theme, more, sound;
        AcquireSRWLockExclusive(&g_toastLock);
        more = g_toasts;
        if (more)
            now = g_toast[0];
        ReleaseSRWLockExclusive(&g_toastLock);
        if (!more) {
            WaitForSingleObject(g_toastEvent, INFINITE);
            continue;
        }
        if (!game_window(&rc, &o)) { /* wait until the player is back */
            Sleep(250);
            continue;
        }
        AcquireSRWLockExclusive(&g_toastLock);
        memmove(g_toast, g_toast + 1, sizeof g_toast[0] * (size_t)--g_toasts);
        more = g_toasts;
        ReleaseSRWLockExclusive(&g_toastLock);
        if (now.kind != TOAST_UNLOCKED && GetTickCount64() - now.when > 60000) /* old news */
            continue;

        theme = theme_now();
        memset(&p, 0, sizeof p);
        p.kind = now.kind;
        p.s = rc.bottom / 1080.0f;
        p.t = &k_theme[theme];
        p.snow = theme == TH_CHRISTMAS;
        p.stays = k_toast[now.kind].stays * (more ? .6f : 1);
        if (cap < (size_t)(PILL_MAX * p.s * PILL_H * p.s * 4) + 4096) {
            big_free(room);
            cap = (size_t)(PILL_MAX * p.s * PILL_H * p.s * 4) + 4096;
            room = big_new(cap);
        }
        if (!wnd)
            wnd = picture_window(L"RadioVINotice");
        if (wnd && !mem)
            mem = CreateCompatibleDC(NULL);
        if (!room || !mem) {
            splog("notice: there is no window for it (%lu)", GetLastError());
            cap = 0;
            Sleep(1000);
            continue;
        }
        pill_text(&p, &td, now.text, room, cap);
        if (!canvas_new(&c, &bmp, p.w + 2 * (int)(PILL_ROOM * p.s), p.h + 2 * (int)(PILL_ROOM * p.s)))
            continue;
        SelectObject(mem, bmp);
        sound = toast_sound(now.kind, theme);
        chime_get(sound, &bytes); /* working it out takes a moment: before the picture starts */
        splog("notice: %ls", k_toast[now.kind].head);
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        chime_play(sound);
        for (;;) {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            QueryPerformanceCounter(&t);
            if (!game_window(&rc, &o) || !pill_draw(&c, &p, (float)((double)(t.QuadPart - t0.QuadPart) / (double)f.QuadPart)))
                break;
            picture_show(wnd, mem, c.w, c.h, o.x + (rc.right - c.w) / 2, o.y + (int)((36 - PILL_ROOM) * p.s), 1);
            Sleep(12);
        }
        ShowWindow(wnd, SW_HIDE);
        DeleteDC(mem); /* it holds the picture */
        DeleteObject(bmp);
        mem = CreateCompatibleDC(NULL);
    }
    return 0;
}

/* ---------------------------------------------------------------- what the story opened */
/*
 * Called once a second. A saved game holds nothing about the locks: the game's own scripts open them again a moment after it was
 * loaded. So nothing is said for a while after a load, and before the first one not either.
 */
#define QUIET_LOAD 90000u
#define QUIET_START 600000u
#define SURE 5          /* seconds a song must stay open before it is announced */
#define TOO_MANY 6      /* at once: that is not the story but a menu of cheats, or a load that was not seen */

static void locks_step(const BYTE *closed, ULONGLONG now, ULONGLONG restored)
{
    static BYTE known[SONG_MAX], opened[SONG_MAX]; /* 0 = not known, 1 = open, 2 = locked; seconds it has been open since */
    static ULONGLONG first;
    int i, n = 0, news[SONG_MAX];
    BOOL quiet;
    if (!first)
        first = now;
    quiet = restored ? now - restored < QUIET_LOAD : now - first < QUIET_START;
    for (i = 0; i < SONGS; i++) {
        BYTE is = closed[i] ? 2 : 1;
        g_song[i].locked = closed[i];
        if (known[i] == 2 && is == 1 && !quiet) {
            if (++opened[i] < SURE)
                continue;
            news[n++] = i;
        }
        known[i] = is;
        opened[i] = 0;
    }
    if (!n)
        return;
    for (i = 0; i < n; i++) {
        splog("the story opened %s", g_song[news[i]].label);
        if (n <= TOO_MANY)
            toast_song(TOAST_UNLOCKED, news[i]);
    }
}

static void locks_tick(void)
{
    static BYTE closed[SONG_MAX];
    LONG lost = InterlockedExchange(&g_askLost, -1);
    if (lost >= 0)
        toast_song(TOAST_NOT_NOW, lost);
    if (locks_read(closed, CAT_MUSIC))
        locks_step(closed, GetTickCount64(), (ULONGLONG)g_restoredAt);
}
