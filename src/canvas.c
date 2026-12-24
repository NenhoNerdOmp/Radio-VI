/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Uber VI contributors */
/*
 * canvas.c - drawing on a BGRA picture in memory (included by radiovi.c): smooth shapes and text (GDI).
 * Taken from Uber VI.
 */
typedef struct {
    BYTE *px; /* B G R A */
    int w, h;
} Canvas;

static void cv_px(const Canvas *c, int x, int y, DWORD rgb, float a)
{
    BYTE *p;
    int ia;
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || a <= 0.0f)
        return;
    p = c->px + ((size_t)y * c->w + x) * 4;
    ia = a >= 1.0f ? 256 : (int)(a * 256.0f + 0.5f);
    p[0] = (BYTE)(p[0] + ((((int)(rgb & 255)) - p[0]) * ia) / 256);
    p[1] = (BYTE)(p[1] + ((((int)(rgb >> 8 & 255)) - p[1]) * ia) / 256);
    p[2] = (BYTE)(p[2] + ((((int)(rgb >> 16 & 255)) - p[2]) * ia) / 256);
    p[3] = 255;
}

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* distance to the edge of a rounded box (negative inside) */
static float sd_rr(float px, float py, float x, float y, float w, float h, float r)
{
    float qx = fabsf(px - (x + w * 0.5f)) - (w * 0.5f - r), qy = fabsf(py - (y + h * 0.5f)) - (h * 0.5f - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0, in = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

static void cv_rr(const Canvas *c, float x, float y, float w, float h, float r, DWORD rgb, float a)
{
    int i, j, x0 = (int)floorf(x) - 1, x1 = (int)ceilf(x + w) + 1, y0 = (int)floorf(y) - 1, y1 = (int)ceilf(y + h) + 1;
    int in0 = (int)ceilf(x + r) + 1, in1 = (int)floorf(x + w - r) - 1; /* columns that are never cut by a corner */
    for (j = y0; j < y1; j++) {
        int solid = a >= 1.0f && j >= y + 1 && j + 1 <= y + h - 1 && j >= 0 && j < c->h;
        for (i = x0; i < x1; i++) {
            if (solid && i == in0 && in1 > in0) { /* the middle of the row in one go */
                int k = i < 0 ? 0 : i, e = in1 > c->w ? c->w : in1;
                DWORD *p = (DWORD *)c->px + (size_t)j * c->w, v = 0xFF000000u | rgb;
                for (; k < e; k++)
                    p[k] = v;
                i = in1 - 1;
                continue;
            }
            cv_px(c, i, j, rgb, a * clamp01(0.5f - sd_rr(i + 0.5f, j + 0.5f, x, y, w, h, r)));
        }
    }
}

/* only the outline */
static void cv_rr_line(const Canvas *c, float x, float y, float w, float h, float r, float th, DWORD rgb, float a)
{
    int i, j, x0 = (int)floorf(x - th) - 1, x1 = (int)ceilf(x + w + th) + 1, y0 = (int)floorf(y - th) - 1,
              y1 = (int)ceilf(y + h + th) + 1;
    for (j = y0; j < y1; j++)
        for (i = x0; i < x1; i++)
            cv_px(c, i, j, rgb,
                  a * clamp01(0.5f + th * 0.5f - fabsf(sd_rr(i + 0.5f, j + 0.5f, x, y, w, h, r))));
}

static void cv_disc(const Canvas *c, float cx, float cy, float r, DWORD rgb, float a)
{
    cv_rr(c, cx - r, cy - r, r * 2, r * 2, r, rgb, a);
}

static void cv_line(const Canvas *c, float x0, float y0, float x1, float y1, float th, DWORD rgb, float a)
{
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy, r = th * 0.5f;
    int i, j, l = (int)floorf((x0 < x1 ? x0 : x1) - r) - 1, rr = (int)ceilf((x0 > x1 ? x0 : x1) + r) + 1,
              t = (int)floorf((y0 < y1 ? y0 : y1) - r) - 1, b = (int)ceilf((y0 > y1 ? y0 : y1) + r) + 1;
    if (l < 0)
        l = 0;
    if (t < 0)
        t = 0;
    if (rr > c->w)
        rr = c->w;
    if (b > c->h)
        b = c->h;
    for (j = t; j < b; j++)
        for (i = l; i < rr; i++) {
            float px = i + 0.5f - x0, py = j + 0.5f - y0, k = len2 > 0 ? clamp01((px * dx + py * dy) / len2) : 0;
            float ex = px - dx * k, ey = py - dy * k;
            cv_px(c, i, j, rgb, a * clamp01(0.5f - (sqrtf(ex * ex + ey * ey) - r)));
        }
}

/* an oval; soft = how many pixels its edge takes to fade out */
static void cv_oval(const Canvas *c, float cx, float cy, float rx, float ry, float soft, DWORD rgb, float a)
{
    int i, j;
    float m = rx < ry ? rx : ry;
    for (j = (int)floorf(cy - ry - soft) - 1; j <= (int)ceilf(cy + ry + soft); j++)
        for (i = (int)floorf(cx - rx - soft) - 1; i <= (int)ceilf(cx + rx + soft); i++) {
            float x = (i + 0.5f - cx) / rx, y = (j + 0.5f - cy) / ry;
            cv_px(c, i, j, rgb, a * clamp01(0.5f - (sqrtf(x * x + y * y) - 1) * m / soft));
        }
}

/* a shape given by a question: is this point inside? It is asked on -1..1, 16 times for each pixel; turn = turned by, in radians */
typedef BOOL (*Shape)(float x, float y);
static void cv_shape(const Canvas *c, float cx, float cy, float r, float turn, Shape in, DWORD rgb, float a)
{
    int i, j, k, n;
    float co = cosf(turn) / r, si = sinf(turn) / r;
    for (j = (int)floorf(cy - r * 1.05f) - 1; j <= (int)ceilf(cy + r * 1.05f); j++)
        for (i = (int)floorf(cx - r * 1.05f) - 1; i <= (int)ceilf(cx + r * 1.05f); i++) {
            for (n = k = 0; k < 16; k++) {
                float x = i + ((k & 3) + 0.5f) * 0.25f - cx, y = j + ((k >> 2) + 0.5f) * 0.25f - cy;
                n += in(x * co + y * si, y * co - x * si);
            }
            if (n)
                cv_px(c, i, j, rgb, a * n / 16.0f);
        }
}

/* ------------------------------------------------------------------ text */
typedef struct { int px, weight; HFONT f; } FontEnt;
typedef struct {
    HDC dc;
    HBITMAP bmp;
    BYTE *bits; /* BGRX, white text on black */
    FontEnt font[24];
    int nfont;
} TextDc; /* one per thread that draws */
#define TXT_W 1400 /* the notice on a 4K screen */
#define TXT_H 130

static BOOL text_ready(TextDc *t)
{
    BITMAPINFO bi;
    void *bits = NULL;
    if (t->dc)
        return t->bits != NULL;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = TXT_W;
    bi.bmiHeader.biHeight = -TXT_H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    t->dc = CreateCompatibleDC(NULL);
    if (!t->dc)
        return FALSE;
    t->bmp = CreateDIBSection(t->dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!t->bmp)
        return FALSE;
    SelectObject(t->dc, t->bmp);
    SetBkMode(t->dc, TRANSPARENT);
    SetTextColor(t->dc, RGB(255, 255, 255));
    t->bits = (BYTE *)bits;
    return TRUE;
}

static HFONT text_font(TextDc *t, int px, int weight)
{
    int i;
    HFONT f;
    for (i = 0; i < t->nfont; i++)
        if (t->font[i].px == px && t->font[i].weight == weight)
            return t->font[i].f;
    f = CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (t->nfont < (int)(sizeof t->font / sizeof *t->font)) {
        t->font[t->nfont].px = px;
        t->font[t->nfont].weight = weight;
        t->font[t->nfont++].f = f;
    }
    return f;
}

static int text_width(TextDc *t, const wchar_t *s, int px, int weight)
{
    SIZE z = {0, 0};
    if (!text_ready(t))
        return 0;
    SelectObject(t->dc, text_font(t, px, weight));
    GetTextExtentPoint32W(t->dc, s, (int)wcslen(s), &z);
    return z.cx;
}

enum { TL = 0, TC = 1, TR = 2 };
/* one line of text inside a box of width w (cut with "..." when it does not fit); y = top of the line.
   Returns the width that was used. */
static int cv_text(const Canvas *c, TextDc *t, int x, int y, int w, const wchar_t *s, int px, int weight, DWORD rgb,
                   int align, float a)
{
    RECT rc;
    int h = px * 3 / 2, i, j, tw;
    if (!s || !s[0] || !text_ready(t))
        return 0;
    if (w > TXT_W)
        w = TXT_W;
    if (h > TXT_H)
        h = TXT_H;
    SelectObject(t->dc, text_font(t, px, weight));
    for (j = 0; j < h; j++)
        memset(t->bits + (size_t)j * TXT_W * 4, 0, (size_t)w * 4);
    rc.left = 0;
    rc.top = 0;
    rc.right = w;
    rc.bottom = h;
    DrawTextW(t->dc, s, -1, &rc,
              (align == TC ? DT_CENTER : align == TR ? DT_RIGHT : DT_LEFT) | DT_TOP | DT_SINGLELINE | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
    GdiFlush();
    for (j = 0; j < h; j++) {
        const BYTE *row = t->bits + (size_t)j * TXT_W * 4;
        for (i = 0; i < w; i++)
            if (row[i * 4 + 1])
                cv_px(c, x + i, y + j, rgb, a * row[i * 4 + 1] / 255.0f);
    }
    tw = text_width(t, s, px, weight);
    return tw < w ? tw : w;
}
