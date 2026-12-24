/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * theme.c - the colours of the menu and of the notices, what moves on them, and the small pictures (included by radiovi.c).
 *
 * By the date of the PC: December is red and white with snow, October orange and black with pumpkins, the rest of the year
 * purple into pink. "Theme = normal", "christmas" or "halloween" in RadioVI.ini holds one of them.
 */
#define WHITE 0xFFFFFF
enum { TH_NORMAL, TH_CHRISTMAS, TH_HALLOWEEN };

typedef struct {
    DWORD head[2], name, sub;      /* the top, left to right; the name of the mod there and the line under it */
    DWORD body[3];                 /* from the top left to the bottom right */
    DWORD box[2], edge;            /* what stands in front of the menu, and the notice */
    DWORD act[2], actText;         /* a button of the menu */
    DWORD sel, lit;                /* the edge of what is selected; marks that are on */
    DWORD seal, sealText;          /* the small seal beside songs that are not the game's */
    DWORD disc[2], icon;           /* the circle of the notice and what is in it */
} Theme;

static const Theme k_theme[3] = {
    {{0x7A2BEB, 0xE8388F}, 0xFFFFFF, 0xFFFFFF, {0x2A0B55, 0x5F1A8C, 0xB8246F}, {0x5A1FB8, 0xC22C85}, 0xFFB0DE, {0xFF3FA4, 0x8E33F2}, 0xFFFFFF, 0xFF9AD5, 0xFF8AD0, 0xFF62B8, 0xFFFFFF, {0xFF4DAA, 0x9A3AF6}, 0xFFFFFF},
    {{0xB01020, 0xE23440}, 0xFFFFFF, 0xFFFFFF, {0x4A0510, 0x86101F, 0xBE2536}, {0x98121F, 0xCB2C3B}, 0xFFFFFF, {0xFFFFFF, 0xFFE1E1}, 0xB8142A, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xC8172B, {0xFFFFFF, 0xFFE4E4}, 0xC8172B},
    {{0x0D0704, 0x2B1206}, 0xFF9020, 0xFFC489, {0x0B0705, 0x1B0E07, 0x522409}, {0x120A05, 0x34190A}, 0xFF8412, {0xFFA135, 0xEE6206}, 0x1A0C02, 0xFF9A2E, 0xFF8A18, 0xFF8A18, 0x1A0C02, {0xFF9C2C, 0xEA5C04}, 0x1A0C02},
};

static int theme_now(void)
{
    SYSTEMTIME t;
    int k = g_cfg.theme;
    if (k >= 1 && k <= 3)
        return k - 1;
    GetLocalTime(&t);
    return t.wMonth == 12 ? TH_CHRISTMAS : t.wMonth == 10 ? TH_HALLOWEEN : TH_NORMAL;
}

static DWORD mix(DWORD a, DWORD b, float t)
{
    DWORD o = 0;
    int k;
    for (k = 0; k < 24; k += 8)
        o |= (DWORD)((float)(a >> k & 255) + ((float)(b >> k & 255) - (float)(a >> k & 255)) * t + 0.5f) << k;
    return o;
}

/* a pixel of a gradient; the small pattern hides the steps between neighbouring colours */
static void put_px(const Canvas *c, int x, int y, DWORD a, DWORD b, float t)
{
    static const BYTE k_dots[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    float d = (k_dots[(y & 3) * 4 + (x & 3)] + 0.5f) / 16.0f;
    BYTE *p = c->px + ((size_t)y * c->w + x) * 4;
    int k;
    t = clamp01(t);
    for (k = 0; k < 3; k++) {
        float u = (float)(a >> (k * 8) & 255), v = (float)(b >> (k * 8) & 255);
        int q = (int)(u + (v - u) * t + d);
        p[k] = (BYTE)(q > 255 ? 255 : q);
    }
    p[3] = 255;
}

/* always the same "random" number from 0 to 1 for the same i */
static float chance(uint32_t i)
{
    i = (i ^ 61) ^ (i >> 16);
    i *= 9;
    i ^= i >> 4;
    i *= 0x27D4EB2D;
    i ^= i >> 15;
    return (float)(i & 0xFFFFFF) / 16777216.0f;
}

/* ---------------------------------------------------------------- snow */
/* a crystal: six arms with two small twigs each */
static BOOL sh_flake(float x, float y)
{
    float a = atan2f(y, x), r = sqrtf(x * x + y * y), u, v;
    a -= floorf(a / 1.04719755f + .5f) * 1.04719755f; /* all arms are the same one */
    u = r * cosf(a);
    v = fabsf(r * sinf(a));
    if (u > 1)
        return FALSE;
    return v < .085f || (u > .50f && fabsf(v - (u - .50f) * .75f) < .075f && v < .30f);
}

/* the whole snowfall is worked out from the time alone: nothing has to be kept. n = how many flakes */
static void snow(const Canvas *c, double t, float s, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        float far = chance((uint32_t)i * 7 + 1), speed = (16 + 26 * far) * s, tall = (float)c->h + 24 * s;
        double y = chance((uint32_t)i * 7 + 2) * tall + t * speed;
        float py = (float)(y - floor(y / tall) * tall) - 12 * s;
        float px = chance((uint32_t)i * 7 + 3 + 977u * (uint32_t)(int)floor(y / tall)) * (float)c->w + sinf((float)(t * (.5 + far * .6) + i * 1.7)) * 9 * s;
        if (i % 4 == 0)
            cv_shape(c, px, py, (4.2f + 3.6f * far) * s, (float)(t * (i % 8 ? .45 : -.35)) + i, sh_flake, WHITE, .45f + .30f * far);
        else
            cv_disc(c, px, py, (.9f + 1.5f * far) * s, WHITE, .30f + .38f * far);
    }
}

/* a thin layer of snow lying on a line, higher here and lower there */
static float drift(float x, float s)
{
    x /= s;
    return (5.2f + 2.6f * sinf(x * .037f + .6f) + 1.7f * sinf(x * .091f + 2.1f) + .9f * sinf(x * .21f)) * s;
}
static void snow_lying(const Canvas *c, float y, float s)
{
    int i, j;
    for (i = 0; i < c->w; i++) {
        float h = drift((float)i, s), low = 2.2f * s + 1.4f * s * sinf(i / s * .13f + 1);
        for (j = (int)(y - h) - 1; j <= (int)(y + low) + 1; j++)
            cv_px(c, i, j, j > y ? 0xF1DDE0 : WHITE, clamp01(j + .5f - (y - h) + .5f) * clamp01(y + low - (j + .5f) + .5f) * .96f);
    }
}

/* ---------------------------------------------------------------- pumpkins */
/* a candle: mostly steady, it trembles, and now and then it nearly goes out. 0..1 */
static float smooth_noise(double t, uint32_t seed)
{
    double f = floor(t);
    float u = (float)(t - f), a = chance(seed + (uint32_t)(int)f), b = chance(seed + (uint32_t)(int)f + 1);
    return a + (b - a) * u * u * (3 - 2 * u);
}
static float candle(double t, uint32_t seed)
{
    float dip = smooth_noise(t * 1.3, seed + 5000), v = .72f + .16f * smooth_noise(t * 3.1, seed) + .18f * smooth_noise(t * 11.7, seed + 900);
    if (dip > .80f)
        v -= (dip - .80f) * 2.2f * (.6f + .4f * smooth_noise(t * 17, seed + 7000));
    return clamp01(v);
}

static BOOL in_tri(float x, float y, float ax, float ay, float bx, float by, float cx, float cy)
{
    float p = (bx - ax) * (y - ay) - (by - ay) * (x - ax), q = (cx - bx) * (y - by) - (cy - by) * (x - bx), r = (ax - cx) * (y - cy) - (ay - cy) * (x - cx);
    return (p >= 0 && q >= 0 && r >= 0) || (p <= 0 && q <= 0 && r <= 0);
}
/* two slanted eyes, a nose, a grin with teeth */
static BOOL sh_face(float x, float y)
{
    float m = fabsf(x), top, low;
    if (in_tri(m, y, .16f, -.05f, .56f, -.05f, .50f, -.42f) || in_tri(x, y, -.09f, .13f, .09f, .13f, 0, -.03f))
        return TRUE;
    if (m > .60f || y < .10f || y > .62f)
        return FALSE;
    top = .24f - .20f * m * m; /* the grin goes up at the ends */
    low = .56f - .92f * m * m;
    if (y < top || y > low)
        return FALSE;
    if (m > .12f && m < .27f && y < top + .13f) /* teeth */
        return FALSE;
    return !(m < .09f && y > low - .13f);
}
static BOOL sh_stalk(float x, float y)
{
    float mid = .10f + (y + .74f) * (y + .74f) * 1.6f;
    return y > -1.0f && y < -.66f && fabsf(x - mid) < .075f + (y + 1.0f) * .10f;
}

/* its middle is at (cx, cy), it is about 2 r wide; light = how bright the candle in it is */
static void pumpkin(const Canvas *c, float cx, float cy, float r, float light)
{
    static const float k_rib[5][3] = {{-.62f, .37f, .60f}, {.62f, .37f, .60f}, {-.33f, .40f, .69f}, {.33f, .40f, .69f}, {0, .36f, .73f}};
    int i, j, k;
    float y0 = cy + .07f * r;
    for (j = (int)(cy - 2.6f * r); j <= (int)(cy + 1.6f * r); j++) /* its light on what is around it */
        for (i = (int)(cx - 2.6f * r); i <= (int)(cx + 2.6f * r); i++) {
            float x = (i + .5f - cx) / (2.5f * r), y = (j + .5f - cy) / (2.5f * r), q = 1 - (x * x + y * y);
            if (q > 0)
                cv_px(c, i, j, 0xFF7A12, .34f * light * q * q);
        }
    cv_shape(c, cx, cy, r, 0, sh_stalk, 0x6F7A2A, 1);
    for (k = 0; k < 5; k++) {
        float x0 = cx + k_rib[k][0] * r, rx = k_rib[k][1] * r, ry = k_rib[k][2] * r;
        cv_oval(c, x0, y0, rx + .05f * r, ry + .03f * r, 1, 0x6B2503, .85f); /* the dark line between two ribs */
        cv_oval(c, x0, y0, rx, ry, 1, mix(0xC24A06, 0xE96A0C, k / 4.0f), 1);
        cv_oval(c, x0 - .06f * r, y0 - .22f * r, rx * .55f, ry * .50f, .5f * r, 0xFF9A3C, .32f);
    }
    cv_oval(c, cx, y0 + .10f * r, .70f * r, .50f * r, .55f * r, 0xFFB03A, .38f * light); /* shines through the skin */
    cv_shape(c, cx, y0 - .02f * r, r * 1.05f, 0, sh_face, 0x4A1602, 1);
    cv_shape(c, cx, y0, r, 0, sh_face, mix(0xC24706, 0xFFE27A, light), 1);
}

/* ---------------------------------------------------------------- small pictures */
static BOOL in_box(float x, float y, float l, float t, float r, float b) { return x >= l && x <= r && y >= t && y <= b; }
static BOOL in_oval(float x, float y, float cx, float cy, float rx, float ry) { x = (x - cx) / rx; y = (y - cy) / ry; return x * x + y * y <= 1; }

/* an eighth note */
static BOOL sh_note(float x, float y)
{
    float u = (x + .24f) * .94f + (y - .56f) * -.34f, v = (y - .56f) * .94f + (x + .24f) * .34f, top;
    if (in_oval(u, v, 0, 0, .36f, .27f) || in_box(x, y, -.02f, -.86f, .12f, .54f))
        return TRUE;
    if (x < .12f || x > .66f || y > .20f)
        return FALSE;
    top = -.86f + .52f * (float)sqrt(clamp01((x - .12f) / .54f)); /* the flag: away from the stem, down, and to a point */
    return y >= top && y <= top + .34f * (1 - (x - .12f) / .54f) + .05f + (x > .46f ? (x - .46f) * 2.2f : 0);
}

/* a cup with two handles on a stand, and a note cut out of it */
static BOOL sh_trophy(float x, float y)
{
    float m = fabsf(x), h;
    if (sh_note((x - .02f) / .37f, (y + .33f) / .37f))
        return FALSE;
    if (m <= .52f && y >= -.86f && y <= -.24f)
        return TRUE;
    if (y > -.24f && y < .27f) {
        h = (y + .24f) / .51f;
        if (m <= .52f * sqrtf(1 - h * h))
            return TRUE;
    }
    h = (m - .54f) * (m - .54f) + (y + .50f) * (y + .50f);
    if (m > .50f && h <= .30f * .30f && h >= .18f * .18f)
        return TRUE;
    return in_box(m, y, 0, .20f, .085f, .55f) || in_box(m, y, 0, .52f, .30f, .64f) || in_box(m, y, 0, .69f, .43f, .84f);
}

/* the seal beside songs that were added: a round shape with soft waves; the hook in it is drawn by seal() */
static BOOL sh_seal(float x, float y)
{
    float r = sqrtf(x * x + y * y);
    return r <= .90f + .09f * cosf(8 * atan2f(y, x));
}
static BOOL sh_hook(float x, float y)
{
    static const float k[3][2] = {{-.42f, .04f}, {-.12f, .34f}, {.42f, -.28f}};
    int i;
    for (i = 0; i < 2; i++) {
        float dx = k[i + 1][0] - k[i][0], dy = k[i + 1][1] - k[i][1], u = clamp01(((x - k[i][0]) * dx + (y - k[i][1]) * dy) / (dx * dx + dy * dy));
        float ex = x - k[i][0] - u * dx, ey = y - k[i][1] - u * dy;
        if (ex * ex + ey * ey < .115f * .115f)
            return TRUE;
    }
    return FALSE;
}
static void seal(const Canvas *c, float cx, float cy, float r, const Theme *h, float a)
{
    cv_shape(c, cx, cy, r, 0, sh_seal, h->seal, a);
    cv_shape(c, cx, cy, r, 0, sh_hook, h->sealText, a);
}

static BOOL sh_lock(float x, float y)
{
    float m = fabsf(x), h;
    if (m <= .62f && y >= -.10f && y <= .80f)
        return !(in_oval(x, y, 0, .26f, .14f, .14f) || in_box(m, y, 0, .28f, .06f, .55f));
    if (y >= -.10f)
        return FALSE;
    if (y >= -.42f)
        return m >= .26f && m <= .44f;
    h = x * x + (y + .42f) * (y + .42f);
    return h <= .44f * .44f && h >= .26f * .26f;
}

static BOOL sh_glass(float x, float y) /* a magnifying glass */
{
    float h = (x + .18f) * (x + .18f) + (y + .18f) * (y + .18f), u = (x + y) * .70711f, v = (y - x) * .70711f;
    return (h <= .62f * .62f && h >= .44f * .44f) || (fabsf(v) < .10f && u > .32f && u < 1.10f);
}
static BOOL sh_folder(float x, float y)
{
    return in_box(x, y, -.86f, -.46f, .86f, .66f) || in_box(x, y, -.86f, -.66f, -.10f, -.40f) || (y > -.66f && y < -.44f && x > -.12f && x < .10f - (y + .66f) * -.5f - .1f);
}
static BOOL sh_disk(float x, float y)
{
    if (!in_box(x, y, -.88f, -.40f, .88f, .46f))
        return FALSE;
    return !in_oval(x, y, .56f, .03f, .14f, .14f) && !in_box(x, y, -.66f, -.03f, .10f, .09f);
}
static BOOL sh_bang(float x, float y) { return in_oval(x, y, 0, .62f, .15f, .15f) || (y > -.80f && y < .34f && fabsf(x) < .17f - (y + .80f) * .055f); }
