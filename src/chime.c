/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * chime.c - the sounds of the notices (included by radiovi.c), worked out here from scratch: no recording is used.
 *
 *   a bubble that pops and two small bells on top of it; in December the bells of a reindeer that trots past; in October a ghost of
 *   the cartoons. All of them quiet: the loudest moment is at about a quarter of what is possible.
 */
#define CH_RATE 48000
enum { SND_NONE, SND_BLIP, SND_CHIME, SND_SLEIGH, SND_GHOST, SND_KINDS };

typedef struct { float *l, *r; int n; uint32_t seed; } Mix;

static float mix_rnd(Mix *m) /* -1..1 */
{
    m->seed = m->seed * 1664525u + 1013904223u;
    return (float)(int32_t)m->seed / 2147483648.0f;
}
static float mix_01(Mix *m) { return .5f + .5f * mix_rnd(m); }

static void mix_at(Mix *m, int i, float v, float pan) /* pan: -1 = left, 1 = right */
{
    float a = (pan + 1) * .78539816f;
    if (i < 0 || i >= m->n)
        return;
    m->l[i] += v * cosf(a);
    m->r[i] += v * sinf(a);
}

/* a tone that starts at once and fades: from hz to hz2 in the time glide, half as loud after each "half" seconds */
static void tone(Mix *m, double at, float hz, float hz2, float glide, float attack, float half, float amp, float pan)
{
    int i, from = (int)(at * CH_RATE), n = (int)((half * 11 + attack) * CH_RATE);
    double ph = 0;
    for (i = 0; i < n && from + i < m->n; i++) {
        float t = (float)i / CH_RATE, g = glide > 0 ? clamp01(t / glide) : 1;
        float v = exp2f(-t / half) * (t < attack ? .5f - .5f * cosf(3.14159265f * t / attack) : 1);
        ph += 6.283185307 * (double)(hz + (hz2 - hz) * g * (2 - g)) / CH_RATE;
        mix_at(m, from + i, amp * v * (float)sin(ph), pan);
    }
}

/* a small bell: the tones of a struck bar, the high ones gone first */
static void bell(Mix *m, double at, float hz, float half, float amp, float pan)
{
    static const float k[5][3] = {{1, 1, 1}, {2.01f, .34f, .55f}, {3.02f, .16f, .33f}, {4.17f, .09f, .2f}, {5.43f, .05f, .12f}};
    int i;
    for (i = 0; i < 5; i++) { /* twice, a hair apart, left and right: it seems to float */
        tone(m, at, hz * k[i][0] * .9993f, hz * k[i][0] * .9993f, 0, .002f, half * k[i][2], amp * k[i][1] * .5f, pan - .45f);
        tone(m, at, hz * k[i][0] * 1.0007f, hz * k[i][0] * 1.0007f, 0, .002f, half * k[i][2], amp * k[i][1] * .5f, pan + .45f);
    }
}

/* a room around all of it; walls: how much they give back, .74 = small, .90 = a large hall */
static void room(Mix *m, float wet, float walls)
{
    static const int k_comb[4] = {1687, 1601, 2053, 2251}, k_pass[2] = {347, 113};
    int c, k, i;
    float *b = big_new((size_t)m->n * sizeof *b), *sum = big_new((size_t)m->n * sizeof *sum);
    for (c = 0; b && sum && c < 2; c++) {
        float *x = c ? m->r : m->l;
        memset(sum, 0, (size_t)m->n * sizeof *sum);
        for (k = 0; k < 4; k++) {
            int d = k_comb[k] + c * 37;
            float soft = 0;
            for (i = 0; i < m->n; i++) {
                float back = i >= d ? b[i - d] : 0;
                soft += .45f * (back - soft);
                b[i] = x[i] + walls * soft;
                sum[i] += .25f * back;
            }
        }
        for (k = 0; k < 2; k++) {
            int d = k_pass[k];
            for (i = 0; i < m->n; i++) {
                float back = i >= d ? b[i - d] : 0, in = sum[i];
                b[i] = in + .6f * back;
                sum[i] = back - .6f * b[i];
            }
        }
        for (i = 0; i < m->n; i++)
            x[i] += wet * sum[i];
    }
    big_free(b);
    big_free(sum);
}

static void make_blip(Mix *m)
{
    tone(m, 0, 300, 660, .06f, .004f, .030f, .9f, 0);
    tone(m, .085, 470, 990, .06f, .004f, .034f, .8f, 0);
    room(m, .10f, .74f);
}

static void make_chime(Mix *m)
{
    int i;
    float low = 0, band = 0;
    tone(m, 0, 190, 540, .075f, .005f, .036f, .95f, 0);        /* the bubble */
    tone(m, .100, 380, 1010, .060f, .004f, .030f, .62f, 0);
    tone(m, .330, 659.26f, 659.26f, 0, .020f, .20f, .20f, 0);  /* warm ground under the bells */
    tone(m, .425, 987.77f, 987.77f, 0, .020f, .24f, .16f, 0);
    bell(m, .330, 1318.51f, .19f, .42f, -.15f);                /* E, and B above it */
    bell(m, .425, 1975.53f, .30f, .50f, .15f);
    for (i = (int)(.27 * CH_RATE); i < (int)(.95 * CH_RATE) && i < m->n; i++) { /* a breath of glitter */
        float t = (i / (float)CH_RATE - .27f) / .68f, x = mix_rnd(m);
        low += .62f * (x - low);
        band = x - low;
        mix_at(m, i, .035f * band * sinf(3.14159265f * t) * (1 - t), mix_rnd(m) * .8f);
    }
    room(m, .24f, .74f);
}

/* A bell is a set of tones that every blow wakes again. hit: the blows, one number for each moment; out: what one hears */
static void ring(Mix *m, const float *hit, float *out, float hz)
{
    static const float k_tone[][3] = { /* times the lowest one; how loud; half as loud after so many seconds */
        {1, .46f, .110f}, {2.19f, .36f, .080f}, {2.61f, .32f, .075f}, {3.42f, .42f, .066f}, {3.53f, .42f, .066f}, {3.99f, 1, .060f},
        {4.17f, 1, .060f}, {4.35f, .95f, .057f}, {4.54f, .55f, .052f}, {6.05f, .32f, .030f}, {6.25f, .32f, .030f}};
    int i, k;
    for (k = 0; k < (int)(sizeof k_tone / sizeof k_tone[0]); k++) {
        float w = 6.2831853f * hz * k_tone[k][0] * (1 + .008f * mix_rnd(m)) / CH_RATE, r = exp2f(-1 / (k_tone[k][2] * CH_RATE));
        float a = 2 * r * cosf(w), b = r * r, g = k_tone[k][1] * sinf(w), y1 = 0, y2 = 0;
        for (i = 0; i < m->n; i++) {
            float y = g * hit[i] + a * y1 - b * y2;
            y2 = y1;
            y1 = y;
            out[i] += y;
        }
    }
}

static void blow(Mix *m, float *hit, float at, float amp)
{
    int i = (int)(at * CH_RATE);
    amp *= .35f + .65f * mix_01(m);
    if (i >= 0 && i < m->n)
        hit[i] += mix_rnd(m) < 0 ? -amp : amp;
}

/* the bells on the harness of a reindeer at a trot: every step shakes all of them, the little balls inside jump and ring them again,
 * weaker and weaker, until the next step. They come past and fly away to the right */
static void make_sleigh(Mix *m)
{
    enum { BELLS = 9 };
    static const float k_step = .383f;
    float *hit = big_new((size_t)m->n * sizeof *hit), *out = big_new((size_t)m->n * sizeof *out);
    int b, i, s, h;
    for (b = 0; hit && out && b < BELLS; b++) {
        float hz = 2440 * (1 + .034f * ((b + .5f) * 2 / BELLS - 1)), side = ((b * 4 % BELLS) * 2.0f / (BELLS - 1) - 1) * .50f;
        memset(hit, 0, (size_t)m->n * sizeof *hit);
        memset(out, 0, (size_t)m->n * sizeof *out);
        for (s = 0; s < 8; s++) {
            float at = s * k_step;
            for (h = 0; h < 3; h++) /* the step */
                blow(m, hit, at + .055f * mix_01(m), 1);
            for (h = 0; h < 2; h++) /* the bells swing back */
                blow(m, hit, at + .065f + .075f * mix_01(m), .62f);
            blow(m, hit, at + .175f + .040f * mix_01(m), .50f); /* half a step */
            for (h = 0; h < 6; h++) /* and all the time they tinkle a little */
                blow(m, hit, at + .100f + .283f * mix_01(m), .36f);
        }
        ring(m, hit, out, hz);
        for (i = 0; i < m->n; i++) {
            float t = i / (float)CH_RATE, far = t > 1.25f ? (t - 1.25f) / 1.05f : 0;
            mix_at(m, i, out[i] * expf(-far * far), side + .45f * clamp01(t / 2.8f));
        }
    }
    big_free(hit);
    big_free(out);
    room(m, .20f, .74f);
}

/* a ghost of the cartoons: one voice, almost a whistle, that trembles and slides from note to note, and long echoes from side to side */
static void make_ghost(Mix *m)
{
    static const struct { float at, hz, slide; } k_note[] = {
        {0, 494, .070f}, {.78f, 698, .035f}, {1.62f, 554, .040f}, {2.30f, 932, .050f}, {3.12f, 370, .210f}};
    static const float k_last = 3.75f;
    int i, k = 0, d = (int)(.245f * CH_RATE);
    float pitch = log2f(311), low = 0, band = 0;
    double ph = 0, beat = 0;
    for (i = 0; i < (int)(k_last * CH_RATE) && i < m->n; i++) {
        float t = i / (float)CH_RATE, hz, shake, loud, air, f, u;
        if (k + 1 < (int)(sizeof k_note / sizeof k_note[0]) && t >= k_note[k + 1].at)
            k++;
        pitch += (log2f(k_note[k].hz) - pitch) / (k_note[k].slide * CH_RATE);
        beat += (double)(7.6f + .5f * sinf(t * 1.9f)) / CH_RATE;
        shake = sinf(6.2831853f * (float)(beat - floor(beat)));
        hz = exp2f(pitch) * (1 + .050f * clamp01(t / .45f) * shake);
        ph += (double)hz / CH_RATE;
        u = 6.2831853f * (float)(ph - floor(ph));
        loud = clamp01(t / .16f) * clamp01((k_last - t) / .60f);
        loud = loud * loud * (3 - 2 * loud) * (.86f + .14f * shake);
        f = 2 * sinf(3.14159265f * hz / CH_RATE); /* breath: only the noise around the note */
        air = mix_rnd(m) - low - .16f * band;
        band += f * air;
        low += f * band;
        mix_at(m, i, (sinf(u) + .040f * sinf(2 * u) + .030f * band) * loud, .55f * sinf(t * 1.5f - .7f));
    }
    for (i = d; i < m->n; i++) { /* what the left side says comes back from the right one, and so on */
        float l = m->l[i - d], r = m->r[i - d];
        m->l[i] += .34f * r;
        m->r[i] += .34f * l;
    }
    room(m, .42f, .90f);
}

/* the finished sound, as a WAV file in memory; it stays for as long as the game runs */
static BYTE *chime_get(int kind, DWORD *bytes)
{
    static BYTE *have[SND_KINDS];
    static DWORD size[SND_KINDS];
    static const struct { void (*make)(Mix *); float secs, peak; } k_kind[SND_KINDS] = {
        {NULL, 0, 0}, {make_blip, .5f, .11f}, {make_chime, 2.4f, .24f}, {make_sleigh, 3.3f, .27f}, {make_ghost, 5.4f, .17f}};
    Mix m;
    int i;
    float top = 1e-6f, g;
    if (kind <= SND_NONE || kind >= SND_KINDS)
        return NULL;
    if (!have[kind]) {
        m.n = (int)(k_kind[kind].secs * CH_RATE);
        m.l = big_new((size_t)m.n * sizeof(float));
        m.r = big_new((size_t)m.n * sizeof(float));
        m.seed = 2026;
        size[kind] = 44 + (DWORD)m.n * 4;
        have[kind] = m.l && m.r ? big_new(size[kind]) : NULL;
        if (have[kind]) {
            BYTE *w = have[kind];
            int16_t *p = (int16_t *)(w + 44);
            DWORD v[11] = {0x46464952, size[kind] - 8, 0x45564157, 0x20746D66, 16, 0x00020001, CH_RATE, CH_RATE * 4, 0x00100004, 0x61746164, size[kind] - 44};
            k_kind[kind].make(&m);
            for (i = 0; i < m.n; i++)
                top = fmax2(top, fmax2(fabsf(m.l[i]), fabsf(m.r[i])));
            g = k_kind[kind].peak / top * 32767;
            memcpy(w, v, 44);
            for (i = 0; i < m.n; i++) {
                float out = clamp01((float)(m.n - i) / (.05f * CH_RATE));
                p[2 * i] = (int16_t)(m.l[i] * g * out);
                p[2 * i + 1] = (int16_t)(m.r[i] * g * out);
            }
        }
        big_free(m.l);
        big_free(m.r);
    }
    *bytes = size[kind];
    return have[kind];
}

/* one sound at a time; Windows reads the memory while it plays, so the copy at the wanted volume stays until the next one */
static void chime_play(int kind)
{
    typedef BOOL(WINAPI * Play)(LPCWSTR, HMODULE, DWORD);
    static Play play;
    static BOOL looked;
    static BYTE *quiet;
    int volume = g_cfg.volume, i;
    DWORD n = 0;
    BYTE *w = volume > 0 ? chime_get(kind, &n) : NULL;
    if (!looked) {
        looked = TRUE;
        play = (Play)win_fn(L"winmm.dll", "PlaySoundW");
    }
    if (w && play && volume < 100) {
        play(NULL, NULL, 0);
        big_free(quiet);
        if ((quiet = big_new(n)) != NULL) {
            const int16_t *from = (const int16_t *)(w + 44);
            int16_t *to = (int16_t *)(quiet + 44);
            memcpy(quiet, w, 44);
            for (i = 0; i < (int)(n - 44) / 2; i++)
                to[i] = (int16_t)(from[i] * volume / 100);
        }
        w = quiet;
    }
    if (w && play)
        play((LPCWSTR)w, NULL, 0x0004 | 0x0001 | 0x0002); /* from memory, without waiting, nothing instead if it fails */
}
