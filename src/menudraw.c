/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * menudraw.c - how the menu looks (included by menu.c). All measures are for a screen 1080 high; Pen.s makes them fit any other.
 *
 * menu_draw paints everything that stands still, menu_frame puts on it what moves by itself (snow, candles) and cuts the corners.
 */
typedef struct {
    float s;
    int theme;
    BOOL moves;        /* something moves by itself */
    Canvas back, base; /* the empty menu, and the menu as it stands */
    Canvas lamp[3];    /* the corner with the pumpkins: both candles out, the big one lit, the small one lit */
    int lampX;
    size_t room;
    TextDc td;
} Look;
#define LAMP_W 136

typedef struct { const Canvas *c; TextDc *td; const Theme *h; float s; } Pen;

/* ---------------------------------------------------------------- the pen */
static int pen_px(const Pen *p, float v) { return (int)floorf(v * p->s + .5f); }

static float pen_width(const Pen *p, const wchar_t *t, float size, int weight) { return text_width(p->td, t, pen_px(p, size), weight) / p->s; }

/* one line; returns how wide it became */
static float pen_text(const Pen *p, float x, float y, float w, const wchar_t *t, float size, int weight, DWORD rgb, int align, float a)
{
    return cv_text(p->c, p->td, pen_px(p, x), pen_px(p, y), pen_px(p, w), t, pen_px(p, size), weight, rgb, align, a) / p->s;
}
/* the same with the middle of its letters at cy */
static float pen_mid(const Pen *p, float x, float cy, float w, const wchar_t *t, float size, int weight, DWORD rgb, int align, float a)
{
    return pen_text(p, x, cy - size * .70f, w, t, size, weight, rgb, align, a);
}

static void pen_box(const Pen *p, float x, float y, float w, float h, float r, DWORD rgb, float a)
{
    cv_rr(p->c, x * p->s, y * p->s, w * p->s, h * p->s, r * p->s, rgb, a);
}
static void pen_edge(const Pen *p, float x, float y, float w, float h, float r, float th, DWORD rgb, float a)
{
    cv_rr_line(p->c, x * p->s, y * p->s, w * p->s, h * p->s, r * p->s, th * p->s, rgb, a);
}
static void pen_line(const Pen *p, float x0, float y0, float x1, float y1, float th, DWORD rgb, float a)
{
    cv_line(p->c, x0 * p->s, y0 * p->s, x1 * p->s, y1 * p->s, th * p->s, rgb, a);
}
static void pen_shape(const Pen *p, float cx, float cy, float r, Shape in, DWORD rgb, float a) { cv_shape(p->c, cx * p->s, cy * p->s, r * p->s, 0, in, rgb, a); }

/* a box with two colours */
static void pen_fade(const Pen *p, float x, float y, float w, float h, float r, DWORD from, DWORD to, float down, float a)
{
    int i, j, x0 = pen_px(p, x), y0 = pen_px(p, y), wd = pen_px(p, w), hd = pen_px(p, h);
    for (j = 0; j < hd; j++)
        for (i = 0; i < wd; i++) {
            float in = clamp01(.5f - sd_rr(i + .5f, j + .5f, 0, 0, (float)wd, (float)hd, r * p->s));
            if (in > 0)
                cv_px(p->c, x0 + i, y0 + j, mix(from, to, (float)i / wd * (1 - down) + (float)j / hd * down), in * a);
        }
}

static BOOL sh_up(float x, float y) { return y >= -.62f && y <= .62f && fabsf(x) <= (y + .62f) * .68f; }
static BOOL sh_down(float x, float y) { return sh_up(x, -y); }
static BOOL sh_left(float x, float y) { return sh_up(y, x); }
static BOOL sh_right(float x, float y) { return sh_up(y, -x); }
static BOOL sh_lines(float x, float y) { return fabsf(x) < .62f && (fabsf(y) < .10f || fabsf(fabsf(y) - .42f) < .10f); }
static BOOL sh_shift(float x, float y) { return (y >= -.80f && y <= .10f && fabsf(x) <= (y + .80f) * .92f) || (y > 0 && y < .72f && fabsf(x) < .36f); }
static BOOL sh_erase(float x, float y) /* a tag that points left, with a cross in it */
{
    float u = x - .18f, v = fabsf(y);
    if (v > .60f || x > .95f || x < -.95f + v * .72f)
        return FALSE;
    return !(fabsf(u) < .34f && v < .34f && fabsf(fabsf(u) - v) < .13f);
}

/* the button of the controller, or the key of the PC that does the same. Returns its width; draw = FALSE only measures */
static float pen_key(const Pen *p, float x, float cy, WORD b, BOOL keys, BOOL draw, DWORD ink, float r)
{
    static const struct { WORD b; const wchar_t *pad, *key; } k[] = {{B_A, L"A", L"Enter"}, {B_B, L"B", L"Bksp"}, {B_X, L"X", L"Ins"}, {B_Y, L"Y", L"Home"}, {B_START, L"", L"Del"}};
    float w;
    int i;
    if (b & B_DPAD) {
        if (draw) {
            pen_shape(p, x + 7, cy, 8.5f, b & B_UP ? sh_up : sh_left, ink, 1);
            pen_shape(p, x + 21, cy, 8.5f, b & B_UP ? sh_down : sh_right, ink, 1);
        }
        return 28;
    }
    for (i = 0; i < 4 && k[i].b != b; i++)
        ;
    if (!keys) {
        if (draw) {
            cv_disc(p->c, (x + r) * p->s, cy * p->s, r * p->s, ink, .24f);
            if (b == B_START)
                pen_shape(p, x + r, cy, r * .80f, sh_lines, ink, 1);
            else
                pen_mid(p, x - 2, cy, 2 * r + 4, k[i].pad, r * 1.25f, FW_BOLD, ink, TC, 1);
        }
        return 2 * r;
    }
    w = pen_width(p, k[i].key, r * 1.05f, FW_BOLD) + 13;
    if (draw) {
        pen_box(p, x, cy - r * .92f, w, r * 1.84f, 5, ink, .24f);
        pen_mid(p, x - 2, cy, w + 4, k[i].key, r * 1.05f, FW_BOLD, ink, TC, 1);
    }
    return w;
}

/* a button of the menu. strong: it does something now; soft: it stands behind the other one; key = who presses it, 0 = nobody */
static void pen_action(const Pen *p, float x, float y, float w, float h, const wchar_t *text, BOOL strong, BOOL soft, BOOL focus, WORD key, BOOL keys)
{
    DWORD ink = soft ? WHITE : p->h->actText;
    float tw = pen_width(p, text, 19, FW_BOLD), kw = key ? pen_key(p, 0, 0, key, keys, FALSE, 0, 12) + 9 : 0, at = x + (w - tw - kw) * .5f;
    if (soft)
        pen_box(p, x, y, w, h, 14, WHITE, strong ? .17f : .08f);
    else if (strong)
        pen_fade(p, x, y, w, h, 14, p->h->act[0], p->h->act[1], 0, 1);
    else {
        pen_box(p, x, y, w, h, 14, WHITE, .10f);
        ink = WHITE;
    }
    if (focus)
        pen_edge(p, x + .5f, y + .5f, w - 1, h - 1, 14, 2, WHITE, .95f);
    else if (soft && strong)
        pen_edge(p, x + .5f, y + .5f, w - 1, h - 1, 14, 1.25f, WHITE, .38f);
    if (key)
        pen_key(p, at, y + h * .5f, key, keys, TRUE, ink, 12);
    pen_mid(p, at + kw, y + h * .5f, tw + 6, text, 19, FW_BOLD, ink, TL, strong ? 1 : .55f);
}

typedef struct { WORD b; const wchar_t *text; } Help;
static void draw_help(const Pen *p, float cy, const Help *h, int n, BOOL keys)
{
    float kw[8], tw[8], all = 0, gap, x;
    int i;
    for (i = 0; i < n; i++) {
        kw[i] = pen_key(p, 0, 0, h[i].b, keys, FALSE, 0, 11) + 7;
        tw[i] = pen_width(p, h[i].text, 15, FW_SEMIBOLD);
        all += kw[i] + tw[i];
    }
    gap = n > 1 ? (MENU_W - 32 - all) / (n - 1) : 0;
    gap = gap > 26 ? 26 : gap < 6 ? 6 : gap;
    x = (MENU_W - all - gap * (n - 1)) * .5f;
    for (i = 0; i < n; i++) {
        pen_key(p, x, cy, h[i].b, keys, TRUE, WHITE, 11);
        pen_mid(p, x + kw[i], cy, tw[i] + 8, h[i].text, 15, FW_SEMIBOLD, WHITE, TL, 1);
        x += kw[i] + tw[i] + gap;
    }
}

/* a text that is being written: the part around the place where the next letter goes */
static void draw_field(const Pen *p, const Field *f, float x, float cy, float w, float size, BOOL caret)
{
    wchar_t t[NAME_MAX_LETTERS + 1];
    float to;
    int from = 0;
    for (;; from++) {
        memset(t, 0, sizeof t);
        memcpy(t, f->s + from, (size_t)(f->at - from) * sizeof *t);
        to = pen_width(p, t, size, FW_SEMIBOLD);
        if (to <= w - 8 || from >= f->at)
            break;
    }
    pen_mid(p, x, cy, w, f->s + from, size, FW_SEMIBOLD, WHITE, TL, 1);
    if (caret)
        pen_box(p, x + to + 1, cy - size * .62f, 2, size * 1.24f, 1, p->h->sel, 1);
}

/* words, on as many lines as they need; returns how many */
static int draw_wrap(const Pen *p, float x, float y, float w, float line, const wchar_t *text, float size, int weight, float a)
{
    wchar_t t[300], *from = t, *cut, *next, keep;
    int n = 0;
    wcsncpy(t, text, 299);
    t[299] = 0;
    while (*from && n < 6) {
        for (cut = from + wcslen(from); cut > from; cut = next) {
            keep = *cut;
            *cut = 0;
            if (pen_width(p, from, size, weight) <= w)
                break;
            *cut = keep;
            for (next = cut - 1; next > from && *next != ' '; next--)
                ;
            if (next <= from)
                break;
        }
        keep = *cut;
        if (cut > from && !keep) { /* cut here above, or the end of the text */
            pen_text(p, x, y + n++ * line, w, from, size, weight, WHITE, TC, a);
            from = cut + (cut < t + wcslen(text) && cut - t < 299 ? 1 : 0);
            if (cut - t >= (int)wcslen(text))
                break;
        } else {
            pen_text(p, x, y + n++ * line, w, from, size, weight, WHITE, TC, a);
            break;
        }
    }
    return n;
}

/* ---------------------------------------------------------------- the parts */
static void draw_head(const Pen *p, const wchar_t *sub, BOOL bars)
{
    static const BYTE k_bar[5] = {18, 34, 46, 28, 14};
    int i;
    pen_text(p, 24, 15, 300, L"RADIO VI", 34, FW_BOLD, p->h->name, TL, 1);
    pen_text(p, 25, 57, 300, sub, 16, FW_SEMIBOLD, p->h->sub, TL, .92f);
    for (i = 0; bars && i < 5; i++)
        pen_box(p, MENU_W - 80 + i * 12, MENU_HEAD * .5f - k_bar[i] * .5f, 7, k_bar[i], 3.5f, WHITE, .92f);
}

static void draw_search(const Pen *p, const Menu *m)
{
    const float y = MENU_HEAD + 8, h = 42, cy = y + h / 2;
    const Field *f = &m->text[TX_FIND];
    BOOL on = m->at == AT_SEARCH, plus = m->at == AT_PLUS;
    pen_box(p, 12, y, 366, h, 12, WHITE, on ? .24f : .13f);
    if (on)
        pen_edge(p, 12.5f, y + .5f, 365, h - 1, 12, 1.5f, p->h->sel, .95f);
    pen_shape(p, 34, cy, 10, sh_glass, WHITE, f->n || on ? 1 : .75f);
    if (f->n || m->kb.open)
        draw_field(p, f, 54, cy, 300, 17, m->kb.open && !m->blink);
    else
        pen_mid(p, 54, cy, 260, L"Search songs or artists", 16, FW_SEMIBOLD, WHITE, TL, .66f);
    if (on && !m->kb.open)
        pen_key(p, m->keys ? 322 : 346, cy, B_A, m->keys, TRUE, WHITE, 11);
    pen_box(p, 386, y, 42, h, 12, WHITE, plus ? .24f : .13f);
    if (plus)
        pen_edge(p, 386.5f, y + .5f, 41, h - 1, 12, 1.5f, p->h->sel, .95f);
    pen_line(p, 398, cy, 416, cy, 3, WHITE, 1);
    pen_line(p, 407, cy - 9, 407, cy + 9, 3, WHITE, 1);
}

static const wchar_t *say_text(const Menu *m, wchar_t *t, int cap)
{
    static const wchar_t *const k[] = {L"", L"Saved", L"Could not save", L"Nothing to save", L"Locked: the story opens this song", L"The radio is not ready yet",
                                       L"Too many requests already", L"Request cancelled", L"Removed from FLASH FM", L"Write the song and the artist first"};
    if (m->say)
        return k[m->say];
    if (m->at == AT_PLUS)
        return L"Add a song from this PC";
    if (m->changes)
        _snwprintf(t, (size_t)cap - 1, m->changes == 1 ? L"%d change not saved" : L"%d changes not saved", m->changes);
    else if (m->text[TX_FIND].n)
        _snwprintf(t, (size_t)cap - 1, m->n == 1 ? L"%d song found" : L"%d songs found", m->n);
    else
        return L"All songs";
    t[cap - 1] = 0;
    return t;
}

static void draw_strip(const Pen *p, const wchar_t *left, const wchar_t *right)
{
    pen_text(p, 24, MENU_HEAD + MENU_BAR + 4, 300, left, 15, FW_SEMIBOLD, WHITE, TL, 1);
    pen_text(p, MENU_W - 124, MENU_HEAD + MENU_BAR + 4, 100, right, 15, FW_SEMIBOLD, WHITE, TR, .85f);
}

static void draw_selected(const Pen *p, float y)
{
    pen_box(p, 12, y + 1, MENU_W - 32, MENU_ROW - 3, 11, WHITE, .20f);
    pen_edge(p, 12.5f, y + 1.5f, MENU_W - 33, MENU_ROW - 4, 11, 1.5f, p->h->sel, .95f);
}

static void draw_bar(const Pen *p, int top, int rows, int n)
{
    float all = MENU_ROW * rows - 8, h = all * rows / (n > 0 ? n : 1), y = MENU_LIST + 2;
    if (n <= rows)
        return;
    h = h < 24 ? 24 : h;
    pen_box(p, MENU_W - 14, y, 5, all, 2.5f, WHITE, .16f);
    pen_box(p, MENU_W - 14, y + (all - h) * top / (n - rows), 5, h, 2.5f, WHITE, .75f);
}

static void draw_song(const Pen *p, const Menu *m, int id, float y, BOOL on)
{
    const SongEnt *e = &g_song[id];
    float v = m->w[id], cx = MENU_W - 92, dim = e->locked ? .40f : 1, tw;
    wchar_t t[40];
    int i, lit, place = 0;
    for (i = 0; i < m->nask; i++)
        if (m->ask[i] == id)
            place = i + 1;
    if (on)
        draw_selected(p, y);
    tw = pen_text(p, 28, y + 4, e->own || e->locked ? 226 : 250, e->title, 19, on ? FW_BOLD : FW_SEMIBOLD, WHITE, TL, dim);
    if (e->own)
        seal(p->c, (28 + tw + 14) * p->s, (y + 18.5f) * p->s, 8.5f * p->s, p->h, 1);
    else if (e->locked)
        pen_shape(p, 28 + tw + 14, y + 17.5f, 9, sh_lock, WHITE, .75f);
    tw = pen_text(p, 28, y + 27, place ? 196 : 250, e->by, 14, FW_NORMAL, WHITE, TL, (on ? .95f : .80f) * dim);
    if (place) {
        if (place == 1)
            wcscpy(t, L"NEXT");
        else
            _snwprintf(t, 39, L"#%d", place);
        v = pen_width(p, t, 11, FW_BOLD);
        pen_box(p, 28 + tw + 8, y + 29, v + 14, 16, 8, p->h->seal, 1);
        pen_mid(p, 28 + tw + 8, y + 37, v + 14, t, 11, FW_BOLD, p->h->sealText, TC, 1);
        v = m->w[id];
    }
    if (e->locked) {
        pen_mid(p, cx - 50, y + 25, 100, L"Locked", 15, FW_SEMIBOLD, WHITE, TC, .55f);
        return;
    }
    if (v <= 0)
        wcscpy(t, L"Never");
    else
        _snwprintf(t, 39, L"%gx", (double)v);
    pen_text(p, cx - 40, y + 5, 80, t, 18, FW_BOLD, WHITE, TC, 1);
    for (lit = i = 0; i < LEVELS - 1; i++) /* six marks: from never to 4x */
        lit += v >= k_level[i + 1] - .0005f;
    for (i = 0; i < LEVELS - 1; i++)
        pen_box(p, cx + (i - 3) * 11 + 1, y + 35, 9, 5, 2.5f, i < lit ? p->h->lit : WHITE, i < lit ? 1 : .22f);
    if (on) {
        pen_shape(p, cx - 50, y + 18, 9.5f, sh_left, WHITE, v > 0 ? 1 : .3f);
        pen_shape(p, cx + 50, y + 18, 9.5f, sh_right, WHITE, v < 4 ? 1 : .3f);
    }
    if (!same_weight(v, m->was[id])) /* changed, not saved yet */
        cv_disc(p->c, 20 * p->s, (y + 18) * p->s, 3 * p->s, WHITE, 1);
}

static void draw_keyboard(const Pen *p, const Menu *m)
{
    static const wchar_t *const k_what[K_LOW] = {NULL, L"#+=", NULL, NULL, NULL, L"Done"};
    const float top = MENU_H - KB_H, wd = (MENU_W - 24) / 10.0f, hd = 43;
    const Field *f = &m->text[m->kb.which];
    int i, j;
    wchar_t t[2] = {0, 0};
    for (j = pen_px(p, top); j < p->c->h; j++) /* the menu behind it goes away, its colours stay */
        for (i = 0; i < p->c->w; i++)
            cv_px(p->c, i, j, mix(p->h->body[0], p->h->body[1], .35f), 1);
    pen_box(p, 0, top, MENU_W, 1.5f, 0, WHITE, .30f);
    for (i = 0; i < 4; i++)
        for (j = 0; j < 10; j++) {
            float x = 12 + j * wd, y = top + 10 + i * hd;
            BOOL on = m->kb.row == i && m->kb.x / 10 == j;
            t[0] = k_letters[m->kb.signs][i][j];
            if (m->kb.caps)
                t[0] = (wchar_t)(ULONG_PTR)CharUpperW((LPWSTR)(ULONG_PTR)t[0]);
            if (on)
                pen_fade(p, x + 2, y + 2, wd - 4, hd - 5, 8, p->h->act[0], p->h->act[1], 1, 1);
            else
                pen_box(p, x + 2, y + 2, wd - 4, hd - 5, 8, WHITE, i ? .13f : .07f);
            pen_mid(p, x, y + hd * .5f - .5f, wd, t, 18, on ? FW_BOLD : FW_SEMIBOLD, on ? p->h->actText : WHITE, TC, 1);
        }
    for (i = 0; i < K_LOW; i++) {
        float x = 12 + k_low[i] * wd / 10, w = (k_low[i + 1] - k_low[i]) * wd / 10, y = top + 10 + 4 * hd, cy = y + hd * .5f - .5f, cx = x + w * .5f;
        BOOL on = m->kb.row == 4 && kb_low(m->kb.x) == i, held = (i == K_SHIFT && m->kb.caps == 2) || (i == K_SIGNS && m->kb.signs);
        DWORD ink = on ? p->h->actText : WHITE;
        if (on)
            pen_fade(p, x + 2, y + 2, w - 4, hd - 5, 8, p->h->act[0], p->h->act[1], 1, 1);
        else
            pen_box(p, x + 2, y + 2, w - 4, hd - 5, 8, WHITE, held ? .36f : .20f);
        if (k_what[i])
            pen_mid(p, x, cy, w, k_what[i], 16, FW_BOLD, ink, TC, 1);
        else if (i == K_SHIFT)
            pen_shape(p, cx, cy, 10, sh_shift, ink, m->kb.caps ? 1 : .60f);
        else if (i == K_ACCENT) {
            wchar_t c = f->at ? next_accent(f->s[f->at - 1]) : 0;
            t[0] = c ? c : 0x00E1;
            pen_mid(p, x, cy, w, t, 18, FW_BOLD, ink, TC, c ? 1 : .45f);
        } else if (i == K_SPACE)
            pen_box(p, cx - 26, cy + 3, 52, 2.5f, 1.2f, ink, 1);
        else
            pen_shape(p, cx, cy, 12, sh_erase, ink, 1);
    }
    if (m->keys)
        pen_mid(p, 0, MENU_H - 19, MENU_W, L"Type on your keyboard, Enter when it is done", 14, FW_SEMIBOLD, WHITE, TC, .85f);
    else {
        static const Help k_help[] = {{B_A, L"Type"}, {B_X, L"Delete"}, {B_Y, L"Space"}, {B_B, L"Close"}};
        draw_help(p, MENU_H - 19, k_help, 4, FALSE);
    }
}

/* ---------------------------------------------------------------- the pages */
static void draw_list(const Pen *p, const Menu *m)
{
    static const Help k_help[] = {{B_UP, L"Song"}, {B_LEFT, L"Frequency"}, {B_Y, L"Search"}, {B_B, L"Close"}};
    static const Help k_added[] = {{B_LEFT, L"Frequency"}, {B_Y, L"Search"}, {B_START, L"Edit"}, {B_B, L"Close"}};
    int k, rows = m->kb.open ? KB_SEES : MENU_ROWS, song = menu_song(m), asked = 0;
    BOOL finding = m->text[TX_FIND].n != 0;
    Help help[4];
    wchar_t t[80], c[40];
    draw_search(p, m);
    if (m->at != AT_LIST && !finding)
        _snwprintf(c, 39, L"%d", m->all);
    else
        _snwprintf(c, 39, L"%d / %d", m->at == AT_LIST && m->n ? m->sel + 1 : m->n, m->at == AT_LIST ? m->n : m->all);
    draw_strip(p, say_text(m, t, 80), c);
    for (k = 0; k < rows && m->top + k < m->n; k++)
        draw_song(p, m, m->order[m->top + k], MENU_LIST + MENU_ROW * k, m->at == AT_LIST && m->top + k == m->sel);
    draw_bar(p, m->top, rows, m->n);
    if (!m->n) {
        pen_text(p, 20, MENU_LIST + 96, MENU_W - 40, L"No song found", 22, FW_BOLD, WHITE, TC, 1);
        pen_text(p, 20, MENU_LIST + 130, MENU_W - 40, L"The + button adds one from this PC", 16, FW_SEMIBOLD, WHITE, TC, .80f);
    }
    if (m->kb.open)
        return;
    for (k = 0; k < m->nask; k++)
        asked |= m->ask[k] == song;
    pen_action(p, 12, MENU_H - 100, 204, 48, L"Save", m->changes > 0, FALSE, FALSE, m->at == AT_LIST ? B_A : 0, m->keys);
    pen_action(p, 224, MENU_H - 100, 204, 48, asked ? L"Cancel request" : L"Request", song >= 0 && !g_song[song].locked, TRUE, FALSE, B_X, m->keys);
    memcpy(help, song >= 0 && g_song[song].added ? k_added : k_help, sizeof help);
    if (finding)
        help[3].text = L"Show all";
    draw_help(p, MENU_H - 27, help, 4, m->keys);
}

static void draw_line_box(const Pen *p, Shape icon, const wchar_t *text, const wchar_t *right)
{
    const float y = MENU_HEAD + 8, cy = y + 21;
    float w = right ? pen_width(p, right, 15, FW_SEMIBOLD) + 12 : 0;
    pen_box(p, 12, y, MENU_W - 24, 42, 12, WHITE, .13f);
    pen_shape(p, 34, cy, 11, icon, WHITE, .95f);
    pen_mid(p, 56, cy, MENU_W - 24 - 56 - w, text, 17, FW_BOLD, WHITE, TL, 1);
    if (right)
        pen_mid(p, MENU_W - 26 - w, cy, w, right, 15, FW_SEMIBOLD, WHITE, TR, .85f);
}

static void draw_files(const Pen *p, const Menu *m)
{
    static const Help k_help[] = {{B_UP, L"Choose"}, {B_LEFT, L"Page"}, {B_B, L"Back"}};
    static const Shape k_icon[] = {NULL, sh_folder, sh_disk, sh_note};
    const Picks *l = &g_picks[g_pickShown];
    int i, k, songs = 0, kind = 0;
    wchar_t t[60];
    draw_line_box(p, m->folder[0] ? sh_folder : sh_disk, m->folder[0] ? m->folder : L"This PC", NULL);
    for (i = 0; i < m->fn && i < l->n; i++)
        songs += l->e[i].kind == PK_SONG;
    if (m->busy)
        wcscpy(t, L"One moment...");
    else if (!m->folder[0])
        wcscpy(t, L"MP3, M4A, FLAC, WAV, WMA, OPUS");
    else
        _snwprintf(t, 59, songs == 1 ? L"%d music file" : L"%d music files", songs);
    draw_strip(p, t, L"");
    for (k = 0; k < MENU_ROWS && m->ftop + k < m->fn && m->ftop + k < l->n; k++) {
        const Pick *e = &l->e[m->ftop + k];
        float y = MENU_LIST + MENU_ROW * k;
        BOOL on = m->ftop + k == m->fsel && e->kind != PK_HEAD;
        if (on) {
            draw_selected(p, y);
            kind = e->kind;
        }
        if (e->kind == PK_HEAD) {
            pen_text(p, 24, y + 24, 300, e->show, 15, FW_BOLD, WHITE, TL, .70f);
            continue;
        }
        pen_shape(p, 40, y + 25, 11, k_icon[e->kind], e->kind == PK_SONG ? p->h->lit : WHITE, m->busy ? .5f : .95f);
        if (e->under) {
            pen_text(p, 62, y + 4, MENU_W - 90, e->show, 17, on ? FW_BOLD : FW_SEMIBOLD, WHITE, TL, m->busy ? .6f : 1);
            pen_text(p, 62, y + 27, MENU_W - 90, e->under, 13, FW_NORMAL, WHITE, TL, .80f);
        } else
            pen_mid(p, 62, y + 25, MENU_W - 90, e->show, 18, on ? FW_BOLD : FW_SEMIBOLD, WHITE, TL, m->busy ? .6f : 1);
    }
    draw_bar(p, m->ftop, MENU_ROWS, m->fn);
    if (!m->fn && !m->busy)
        pen_text(p, 20, MENU_LIST + 96, MENU_W - 40, L"No music files or folders here", 18, FW_SEMIBOLD, WHITE, TC, .90f);
    pen_action(p, 12, MENU_H - 100, MENU_W - 24, 48, kind == PK_SONG ? L"Choose this song" : L"Open", kind && !m->busy, FALSE, FALSE, B_A, m->keys);
    draw_help(p, MENU_H - 27, k_help, 3, m->keys);
}

static void draw_names(const Pen *p, const Menu *m)
{
    static const Help k_help[] = {{B_UP, L"Move"}, {B_A, L"Choose"}, {B_B, L"Back"}};
    static const wchar_t *const k_name[2] = {L"Song name", L"Artist"};
    int i, most = (int)((g_hTotal - g_hFirst) / 50);
    wchar_t t[200];
    float y;
    if (m->song < 0) {
        _snwprintf(t, 199, L"%d:%02d", m->secs / 60, m->secs % 60);
        draw_line_box(p, sh_note, m->file, m->secs ? t : NULL);
    } else
        draw_line_box(p, sh_note, g_song[m->song].title, NULL);
    for (i = 0; i < 2; i++) {
        const Field *f = &m->text[TX_TITLE + i];
        BOOL on = m->focus == i, writing = m->kb.open && m->kb.which == TX_TITLE + i;
        y = 164 + i * 88.0f;
        pen_text(p, 24, y, 300, k_name[i], 15, FW_SEMIBOLD, WHITE, TL, .85f);
        pen_box(p, 12, y + 24, MENU_W - 24, 48, 12, WHITE, on ? .22f : .13f);
        if (on)
            pen_edge(p, 12.5f, y + 24.5f, MENU_W - 25, 47, 12, 1.5f, p->h->sel, .95f);
        if (f->n || writing)
            draw_field(p, f, 28, y + 48, MENU_W - 28 - (on && !writing ? 86 : 44), 19, writing && !m->blink);
        else
            pen_mid(p, 28, y + 48, 260, i ? L"Who sings it?" : L"What is it called?", 17, FW_SEMIBOLD, WHITE, TL, .50f);
        if (on && !writing)
            pen_key(p, m->keys ? 368 : 394, y + 48, B_A, m->keys, TRUE, WHITE, 11);
    }
    pen_text(p, 24, 338, MENU_W - 48, L"The game shows them like this on the radio.", 14, FW_SEMIBOLD, WHITE, TL, .75f);
    if (m->song < 0 && m->secs > most + 1) {
        _snwprintf(t, 199, L"Long song: FLASH FM will play the first %d:%02d.", most / 60, most % 60);
        pen_text(p, 24, 360, MENU_W - 48, t, 14, FW_SEMIBOLD, WHITE, TL, .95f);
    }
    pen_action(p, 12, 396, MENU_W - 24, 52, m->busy ? L"One moment..." : m->song < 0 ? L"Add to FLASH FM" : L"Save the names", !m->busy && m->text[TX_TITLE].n && m->text[TX_BY].n,
               FALSE, m->focus == 2, m->focus == 2 && !m->busy ? B_A : 0, m->keys);
    if (m->say)
        pen_text(p, 20, 462, MENU_W - 40, say_text(m, t, 200), 16, FW_SEMIBOLD, WHITE, TC, 1);
    if (!m->kb.open)
        draw_help(p, MENU_H - 27, k_help, 3, m->keys);
}

static void draw_adding(const Pen *p, const Menu *m)
{
    wchar_t t[200];
    float w = MENU_W - 96;
    pen_shape(p, MENU_W / 2, 268, 34, sh_note, WHITE, .95f);
    pen_text(p, 20, 330, MENU_W - 40, L"Adding to FLASH FM", 26, FW_BOLD, WHITE, TC, 1);
    pen_text(p, 28, 370, MENU_W - 56, m->text[TX_TITLE].s, 19, FW_SEMIBOLD, WHITE, TC, 1);
    pen_text(p, 28, 396, MENU_W - 56, m->text[TX_BY].s, 16, FW_NORMAL, WHITE, TC, .85f);
    pen_box(p, 48, 442, w, 12, 6, WHITE, .20f);
    if (m->percent > 0)
        pen_box(p, 48, 442, 12 + (w - 12) * m->percent / 100, 12, 6, p->h->lit, 1);
    _snwprintf(t, 199, L"%d%%", m->percent);
    pen_text(p, 48, 462, w, t, 16, FW_BOLD, WHITE, TC, 1);
    pen_text(p, 20, 516, MENU_W - 40, L"You can close the menu, it goes on by itself.", 15, FW_SEMIBOLD, WHITE, TC, .80f);
    pen_action(p, 12, MENU_H - 100, MENU_W - 24, 48, L"Cancel", TRUE, TRUE, FALSE, B_B, m->keys);
}

/* ---------------------------------------------------------------- what stands in front */
static float draw_box(const Pen *p, float w, float h)
{
    size_t n = (size_t)p->c->w * p->c->h * 4, q;
    float x = (MENU_W - w) / 2, y = (MENU_H - h) / 2;
    for (q = 0; q < n; q++) /* the menu behind it goes dark */
        p->c->px[q] = (BYTE)(p->c->px[q] * 2 / 5);
    pen_fade(p, x, y, w, h, 18, p->h->box[0], p->h->box[1], .6f, 1);
    pen_edge(p, x + .5f, y + .5f, w - 1, h - 1, 18, 1.5f, p->h->edge, .95f);
    return y;
}

/* after saving: a few songs were picked before the change, so they still play */
static void draw_saved(const Pen *p, const Menu *m)
{
    float y = draw_box(p, 400, 318), x = 20, bx = x + 30, by = y + 212;
    pen_text(p, x, y + 18, 400, L"Saved!", 30, FW_BOLD, WHITE, TC, 1);
    pen_text(p, x, y + 66, 400, L"The radio picks its songs in advance.", 16, FW_SEMIBOLD, WHITE, TC, 1);
    pen_box(p, x + 74, y + 98, 252, 46, 23, WHITE, .20f);
    pen_text(p, x, y + 105, 400, L"1 or 2 more songs", 24, FW_BOLD, WHITE, TC, 1);
    pen_text(p, x, y + 154, 400, L"may still play before your changes count.", 16, FW_SEMIBOLD, WHITE, TC, 1);
    if (!m->focus) {
        pen_box(p, x + 16, y + 202, 368, 42, 11, WHITE, .20f);
        pen_edge(p, x + 16, y + 202, 368, 42, 11, 1.5f, WHITE, .85f);
        pen_key(p, x + (m->keys ? 324 : 350), y + 223, B_A, m->keys, TRUE, WHITE, 12);
    }
    pen_box(p, bx, by, 22, 22, 5, WHITE, m->mark ? 1 : .12f);
    pen_edge(p, bx, by, 22, 22, 5, 2, WHITE, 1);
    if (m->mark) {
        DWORD ink = mix(p->h->box[0], p->h->box[1], .5f);
        pen_line(p, bx + 5.5f, by + 11.5f, bx + 9.5f, by + 15.5f, 3, ink, 1);
        pen_line(p, bx + 9.5f, by + 15.5f, bx + 16.5f, by + 7, 3, ink, 1);
    }
    pen_text(p, bx + 34, y + 211, 260, L"Don't show this again", 17, FW_SEMIBOLD, WHITE, TL, 1);
    pen_action(p, x + 16, y + 256, 368, 46, L"OK", TRUE, FALSE, m->focus, m->focus ? B_A : 0, m->keys);
}

static void draw_choices(const Pen *p, const Menu *m)
{
    static const wchar_t *const k_song[] = {L"Change the names", L"Remove from FLASH FM", L"Close"}, *const k_remove[] = {L"Remove", L"Keep it"};
    BOOL out = m->box == BOX_REMOVE;
    const SongEnt *e = &g_song[m->song];
    int i, n = out ? 2 : 3;
    float y = draw_box(p, 400, out ? 284 : 304), at = y + (out ? 158 : 122);
    pen_text(p, 40, y + 18, 360, out ? L"Remove this song?" : e->title, 24, FW_BOLD, WHITE, TC, 1);
    pen_text(p, 40, y + 56, 360, out ? e->title : e->by, 17, FW_SEMIBOLD, WHITE, TC, .95f);
    if (out) {
        pen_text(p, 40, y + 80, 360, e->by, 15, FW_NORMAL, WHITE, TC, .85f);
        pen_text(p, 40, y + 114, 360, L"Your music file stays on the PC.", 16, FW_SEMIBOLD, WHITE, TC, 1);
    }
    for (i = 0; i < n; i++)
        pen_action(p, 36, at + i * 56, 368, 48, out ? k_remove[i] : k_song[i], TRUE, m->focus != i, m->focus == i, m->focus == i ? B_A : 0, m->keys);
}

static void draw_trouble(const Pen *p, const Menu *m)
{
    wchar_t t[300];
    float y = draw_box(p, 400, 262);
    pen_shape(p, MENU_W / 2, y + 46, 24, sh_bang, WHITE, 1);
    wide(m->why ? m->why : "", m->why ? strlen(m->why) : 0, t, 300);
    draw_wrap(p, 46, y + 88, 348, 25, t, 17, FW_SEMIBOLD, 1);
    pen_action(p, 36, y + 196, 368, 48, L"OK", TRUE, FALSE, TRUE, B_A, m->keys);
}

/* ---------------------------------------------------------------- all of it */
static void menu_back(const Canvas *c, float s, const Theme *h)
{
    int x, y, head = (int)(MENU_HEAD * s + .5f);
    for (y = 0; y < c->h; y++)
        for (x = 0; x < c->w; x++) {
            float u = (float)x / c->w, v = (float)y / c->h, t = u * .30f + v * .70f;
            if (y < head)
                put_px(c, x, y, h->head[0], h->head[1], u * .85f + .15f * y / head);
            else if (t < .5f)
                put_px(c, x, y, h->body[0], h->body[1], t * 2);
            else
                put_px(c, x, y, h->body[1], h->body[2], t * 2 - 1);
        }
}

static void menu_draw(Look *l, const Menu *m)
{
    Pen p = {&l->base, &l->td, &k_theme[l->theme], l->s};
    const wchar_t *sub = m->page == PG_FILES ? L"Add a song: choose the file" : m->page == PG_ADDING ? L"Add a song"
                         : m->page == PG_LIST ? L"How often each song plays" : m->song < 0 ? L"Add a song: its names" : L"Change the names";
    memcpy(l->base.px, l->back.px, (size_t)l->base.w * l->base.h * 4);
    draw_head(&p, sub, l->theme != TH_HALLOWEEN);
    if (m->page == PG_LIST)
        draw_list(&p, m);
    else if (m->page == PG_FILES)
        draw_files(&p, m);
    else if (m->page == PG_NAMES)
        draw_names(&p, m);
    else
        draw_adding(&p, m);
    if (m->kb.open)
        draw_keyboard(&p, m);
    if (m->box == BOX_SAVED)
        draw_saved(&p, m);
    else if (m->box == BOX_SAY)
        draw_trouble(&p, m);
    else if (m->box)
        draw_choices(&p, m);
}

/* the pictures for this size and theme; FALSE = no memory */
static BOOL look_ready(Look *l, int screen, int theme, BOOL *redraw)
{
    float s = screen / 1080.0f;
    int w = (int)(MENU_W * s + .5f), h = MENU_H * screen / 1080, i, y, lw = (int)(LAMP_W * s), lh = (int)(MENU_HEAD * s + .5f);
    size_t need = (size_t)w * h * 8 + (size_t)lw * lh * 12;
    BYTE *px;
    if (l->back.px && l->back.w == w && l->back.h == h && l->theme == theme)
        return TRUE;
    if (need > l->room) {
        big_free(l->back.px);
        l->back.px = big_new(need);
        l->room = l->back.px ? need : 0;
        if (!l->back.px)
            return FALSE;
    }
    px = l->back.px;
    l->back.w = l->base.w = w;
    l->back.h = l->base.h = h;
    l->base.px = px + (size_t)w * h * 4;
    l->s = s;
    l->theme = theme;
    l->moves = theme != TH_NORMAL;
    menu_back(&l->back, s, &k_theme[theme]);
    if (theme == TH_CHRISTMAS)
        snow_lying(&l->back, MENU_HEAD * s, s);
    l->lampX = w - lw;
    for (i = 0; theme == TH_HALLOWEEN && i < 3; i++) {
        l->lamp[i].px = px + (size_t)w * h * 8 + (size_t)i * lw * lh * 4;
        l->lamp[i].w = lw;
        l->lamp[i].h = lh;
        for (y = 0; y < lh; y++)
            memcpy(l->lamp[i].px + (size_t)y * lw * 4, l->back.px + ((size_t)y * w + l->lampX) * 4, (size_t)lw * 4);
        pumpkin(&l->lamp[i], lw - 80 * s, lh - 14.5f * s, 19 * s, i == 2);
        pumpkin(&l->lamp[i], lw - 38 * s, lh - 23 * s, 30 * s, i == 1);
    }
    *redraw = TRUE;
    return TRUE;
}

/* the picture for the screen: round corners, slightly transparent. t = seconds */
static void menu_frame(const Look *l, const Canvas *c, BOOL dark, double t)
{
    int x, y, k, r = (int)(18 * l->s) + 2;
    memcpy(c->px, l->base.px, (size_t)c->w * c->h * 4);
    if (l->theme == TH_HALLOWEEN) {
        int a = (int)(256 * candle(t, 1)), b = (int)(256 * candle(t + 40, 77)), dim = dark ? 102 : 256;
        for (y = 0; y < l->lamp[0].h; y++) {
            const BYTE *p0 = l->lamp[0].px + (size_t)y * l->lamp[0].w * 4, *p1 = l->lamp[1].px + (size_t)y * l->lamp[0].w * 4, *p2 = l->lamp[2].px + (size_t)y * l->lamp[0].w * 4;
            BYTE *o = c->px + ((size_t)y * c->w + l->lampX) * 4;
            for (x = 0; x < l->lamp[0].w * 4; x++) {
                int v = p0[x] + ((p1[x] - p0[x]) * a + (p2[x] - p0[x]) * b) / 256;
                o[x] = (BYTE)((v < 0 ? 0 : v > 255 ? 255 : v) * dim / 256);
            }
        }
    } else if (l->theme == TH_CHRISTMAS)
        snow(c, t, l->s, 34);
    for (y = 0; y < c->h; y++) {
        BYTE *p = c->px + (size_t)y * c->w * 4;
        BOOL corner = y < r || y >= c->h - r;
        for (x = 0; x < c->w; x++, p += 4)
            if (corner && (x < r || x >= c->w - r)) {
                float a = clamp01(.5f - sd_rr(x + .5f, y + .5f, 0, 0, (float)c->w, (float)c->h, 18 * l->s)) * .96f;
                p[0] = (BYTE)(p[0] * a);
                p[1] = (BYTE)(p[1] * a);
                p[2] = (BYTE)(p[2] * a);
                p[3] = (BYTE)(255 * a);
            } else {
                for (k = 0; k < 3; k++)
                    p[k] = (BYTE)(p[k] * 246 >> 8);
                p[3] = 245;
            }
    }
}
