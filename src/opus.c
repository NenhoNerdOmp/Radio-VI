/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * opus.c - turns sound into the packets the game plays (included by add.c).
 *
 * The long sounds of the game are Opus: 48 kHz, stereo, packets of 20 ms, all of the kind "CELT, whole band" (first byte FC).
 * Windows can play Opus but not make it, so this is a small encoder for just that kind of packet. The format, the tables and
 * the order of the steps are those of RFC 6716 (whose reference code is under the BSD licence); how the choices are made
 * (short blocks, extra bits, slope) follows the same ideas. Only what a decoder must be able to follow has to be exact, to
 * the last bit: everything up to celt_bands().
 */
#include "celt_tables.h"

#define CN 960      /* samples of a packet, for each channel */
#define COVER 120   /* how far it reaches into the next one */
#define CB 21       /* bands */
#define CLM 3       /* 960 = 120 << 3 */
#define C_MAX 639   /* bytes, without the first one */

static int ilog(uint32_t v) { return v ? 32 - __builtin_clz(v) : 0; }
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static float fmin2(float a, float b) { return a < b ? a : b; }
static float fmax2(float a, float b) { return a > b ? a : b; }

/* ---------------------------------------------------------------- the range coder */
typedef struct {
    BYTE *buf;
    uint32_t size, offs, endOffs, window, rng, val, ext;
    int used, total, rem, bad;
} Range;

static void rc_start(Range *r, BYTE *buf, uint32_t size)
{
    memset(r, 0, sizeof *r);
    r->buf = buf;
    r->size = size;
    r->total = 33;
    r->rng = 0x80000000u;
    r->rem = -1;
}
static void rc_byte(Range *r, unsigned v)
{
    if (r->offs + r->endOffs >= r->size)
        r->bad = 1;
    else
        r->buf[r->offs++] = (BYTE)v;
}
static void rc_byte_end(Range *r, unsigned v)
{
    if (r->offs + r->endOffs >= r->size)
        r->bad = 1;
    else
        r->buf[r->size - ++r->endOffs] = (BYTE)v;
}
static void rc_carry(Range *r, int c)
{
    if (c != 255) {
        int carry = c >> 8;
        if (r->rem >= 0)
            rc_byte(r, (unsigned)(r->rem + carry));
        for (; r->ext > 0; r->ext--)
            rc_byte(r, (unsigned)(255 + carry) & 255);
        r->rem = c & 255;
    } else
        r->ext++;
}
static void rc_norm(Range *r)
{
    while (r->rng <= 0x800000u) {
        rc_carry(r, (int)(r->val >> 23));
        r->val = (r->val << 8) & 0x7FFFFFFFu;
        r->rng <<= 8;
        r->total += 8;
    }
}
static void rc_put(Range *r, uint32_t fl, uint32_t fh, uint32_t ft)
{
    uint32_t q = r->rng / ft;
    if (fl > 0) {
        r->val += r->rng - q * (ft - fl);
        r->rng = q * (fh - fl);
    } else
        r->rng -= q * (ft - fh);
    rc_norm(r);
}
static void rc_bit(Range *r, int v, int logp) /* a one has the chance 1 in 2^logp */
{
    uint32_t s = r->rng >> logp, l = r->rng - s;
    if (v)
        r->val += l;
    r->rng = v ? s : l;
    rc_norm(r);
}
static void rc_icdf(Range *r, int s, const BYTE *icdf, int bits)
{
    uint32_t q = r->rng >> bits;
    if (s > 0) {
        r->val += r->rng - q * icdf[s - 1];
        r->rng = q * (uint32_t)(icdf[s - 1] - icdf[s]);
    } else
        r->rng -= q * icdf[s];
    rc_norm(r);
}
static void rc_raw(Range *r, uint32_t v, int bits) /* bits as they are, from the other end of the packet */
{
    if (r->used + bits > 32)
        do {
            rc_byte_end(r, r->window & 255);
            r->window >>= 8;
            r->used -= 8;
        } while (r->used >= 8);
    r->window |= v << r->used;
    r->used += bits;
    r->total += bits;
}
static void rc_uint(Range *r, uint32_t v, uint32_t n) /* one of n equally likely values */
{
    int b = ilog(--n);
    if (b > 8) {
        b -= 8;
        rc_put(r, v >> b, (v >> b) + 1, (n >> b) + 1);
        rc_raw(r, v & ((1u << b) - 1), b);
    } else
        rc_put(r, v, v + 1, n + 1);
}
static int rc_tell(const Range *r) { return r->total - ilog(r->rng); }
static int rc_tell8(const Range *r) /* in eighths of a bit */
{
    static const unsigned k[8] = {35733, 38967, 42495, 46340, 50535, 55109, 60097, 65535};
    int l = ilog(r->rng);
    uint32_t v = r->rng >> (l - 16);
    unsigned b = (v >> 12) - 8;
    b += v > k[b];
    return (r->total << 3) - ((l << 3) + (int)b);
}
static BOOL rc_done(Range *r)
{
    int l = 32 - ilog(r->rng), used = r->used;
    uint32_t mask = 0x7FFFFFFFu >> l, end = (r->val + mask) & ~mask, w = r->window;
    if ((end | mask) >= r->val + r->rng) {
        l++;
        mask >>= 1;
        end = (r->val + mask) & ~mask;
    }
    for (; l > 0; l -= 8) {
        rc_carry(r, (int)(end >> 23));
        end = (end << 8) & 0x7FFFFFFFu;
    }
    if (r->rem >= 0 || r->ext > 0)
        rc_carry(r, 0);
    for (; used >= 8; used -= 8, w >>= 8)
        rc_byte_end(r, w & 255);
    if (r->bad)
        return FALSE;
    memset(r->buf + r->offs, 0, r->size - r->offs - r->endOffs);
    if (used > 0) {
        if (r->endOffs >= r->size)
            return FALSE;
        l = -l;
        if (r->offs + r->endOffs >= r->size && l < used)
            return FALSE;
        r->buf[r->size - r->endOffs - 1] |= (BYTE)w;
    }
    return TRUE;
}

/* ---------------------------------------------------------------- from time to frequency */
typedef struct { float re, im; } Cx;
static Cx g_tw[2][480], g_rot[2][480]; /* [0] = 960, [1] = 120: the FFT and the turn before and after it */
static float g_slope[COVER];
static uint32_t g_pvqU[177][131];

static void celt_start(void)
{
    static BOOL done;
    int z, i, k;
    if (done)
        return;
    for (z = 0; z < 2; z++) {
        int n = z ? 120 : 960, h = n / 2;
        for (i = 0; i < h; i++) {
            double a = -2 * 3.14159265358979323846 * i / h, b = -3.14159265358979323846 * (8 * i + 1) / (8.0 * n);
            g_tw[z][i].re = (float)cos(a);
            g_tw[z][i].im = (float)sin(a);
            g_rot[z][i].re = (float)cos(b);
            g_rot[z][i].im = (float)sin(b);
        }
    }
    for (i = 0; i < COVER; i++) {
        double s = sin(.5 * 3.14159265358979323846 * (i + .5) / COVER);
        g_slope[i] = (float)sin(.5 * 3.14159265358979323846 * s * s);
    }
    for (i = 0; i < 177; i++) /* in how many ways can k pulses be put on n places? */
        for (k = 0; k < 131; k++)
            g_pvqU[i][k] = !i ? !k : !k ? 0 : g_pvqU[i - 1][k] + g_pvqU[i][k - 1] + g_pvqU[i - 1][k - 1];
    done = TRUE;
}

/* n = 480 or 60 and what is left of them; step = how far apart the inputs are */
static void fft(const Cx *in, Cx *out, int n, int step, const Cx *tw, int total)
{
    int p = n % 4 == 0 ? 4 : n % 2 == 0 ? 2 : n % 3 == 0 ? 3 : n % 5 == 0 ? 5 : 1, m = n / p, i, k, q;
    if (n == 1) {
        out[0] = in[0];
        return;
    }
    for (i = 0; i < p; i++)
        fft(in + i * step, out + i * m, m, step * p, tw, total);
    for (k = 0; k < m; k++) {
        Cx t[5], s[5];
        for (i = 0; i < p; i++) {
            Cx w = tw[(i * k * (total / n)) % total], v = out[k + i * m];
            t[i].re = v.re * w.re - v.im * w.im;
            t[i].im = v.re * w.im + v.im * w.re;
        }
        if (p == 4) {
            float a = t[0].re + t[2].re, b = t[0].im + t[2].im, c = t[0].re - t[2].re, d = t[0].im - t[2].im;
            float e = t[1].re + t[3].re, f = t[1].im + t[3].im, g = t[1].re - t[3].re, h = t[1].im - t[3].im;
            out[k].re = a + e;
            out[k].im = b + f;
            out[k + m].re = c + h;
            out[k + m].im = d - g;
            out[k + 2 * m].re = a - e;
            out[k + 2 * m].im = b - f;
            out[k + 3 * m].re = c - h;
            out[k + 3 * m].im = d + g;
            continue;
        }
        for (q = 0; q < p; q++) {
            s[q] = t[0];
            for (i = 1; i < p; i++) {
                Cx w = tw[(i * q * (total / p)) % total];
                s[q].re += t[i].re * w.re - t[i].im * w.im;
                s[q].im += t[i].re * w.im + t[i].im * w.re;
            }
        }
        for (q = 0; q < p; q++)
            out[k + q * m] = s[q];
    }
}

/* n + 120 samples -> n frequencies, stride apart */
static void mdct(const float *in, float *out, int n, int stride)
{
    float w[2 * CN], v[CN], scale = 2.0f / (float)n;
    Cx a[CN / 2], b[CN / 2];
    int z = n == 120, h = n / 2, i, off = (n - COVER) / 2;
    memset(w, 0, sizeof w[0] * (size_t)(2 * n));
    memcpy(w + off, in, sizeof w[0] * (size_t)(n + COVER));
    for (i = 0; i < COVER; i++) {
        w[off + i] *= g_slope[i];
        w[off + n + COVER - 1 - i] *= g_slope[i];
    }
    for (i = 0; i < h; i++) { /* the two ends folded in */
        v[i] = -w[3 * h - 1 - i] - w[3 * h + i];
        v[h + i] = w[i] - w[n - 1 - i];
    }
    for (i = 0; i < h; i++) {
        float re = v[2 * i], im = v[n - 1 - 2 * i];
        a[i].re = re * g_rot[z][i].re - im * g_rot[z][i].im;
        a[i].im = re * g_rot[z][i].im + im * g_rot[z][i].re;
    }
    fft(a, b, h, 1, g_tw[z], h);
    for (i = 0; i < h; i++) {
        out[2 * i * stride] = scale * (b[i].re * g_rot[z][i].re - b[i].im * g_rot[z][i].im);
        out[(n - 1 - 2 * i) * stride] = -scale * (b[i].re * g_rot[z][i].im + b[i].im * g_rot[z][i].re);
    }
}

/* ---------------------------------------------------------------- one band: the shape */
typedef struct {
    Range *rc;
    int left, band, tf, spread, intensity; /* left: eighths of a bit that remain in the packet */
    BOOL sudden;
    const float (*amp)[CB];
} Bands;

static int pulses_of(int i) { return i < 8 ? i : (8 + (i & 7)) << ((i >> 3) - 1); }
static const BYTE *cache_of(int band, int lm) { return k_cache + k_cacheAt[(lm + 1) * CB + band]; }

static int bits_to_pulses(int band, int lm, int bits)
{
    const BYTE *c = cache_of(band, lm);
    int lo = 0, hi = c[0], i;
    bits--;
    for (i = 0; i < 6; i++) {
        int mid = (lo + hi + 1) >> 1;
        if (c[mid] >= bits)
            hi = mid;
        else
            lo = mid;
    }
    return bits - (lo ? c[lo] : -1) <= c[hi] - bits ? lo : hi;
}
static int pulses_to_bits(int band, int lm, int q) { return q ? cache_of(band, lm)[q] + 1 : 0; }

static void turn1(float *x, int len, int stride, float c, float s)
{
    int i;
    for (i = 0; i < len - stride; i++) {
        float a = x[i], b = x[i + stride];
        x[i + stride] = c * b + s * a;
        x[i] = c * a - s * b;
    }
    for (i = len - 2 * stride - 1; i >= 0; i--) {
        float a = x[i], b = x[i + stride];
        x[i + stride] = c * b + s * a;
        x[i] = c * a - s * b;
    }
}
/* spreads single tones a little, so that few pulses do not sound like whistling; the decoder turns it back */
static void turn(float *x, int len, int stride, int k, int spread)
{
    static const int f[3] = {15, 10, 5};
    float g, th, c, s;
    int i, s2 = 0;
    if (2 * k >= len || !spread)
        return;
    g = (float)len / (float)(len + f[spread - 1] * k);
    th = .5f * g * g;
    c = cosf(1.57079632679f * th);
    s = cosf(1.57079632679f * (1 - th));
    if (len >= 8 * stride)
        for (s2 = 1; (s2 * s2 + s2) * stride + (stride >> 2) < len; s2++)
            ;
    len /= stride;
    for (i = 0; i < stride; i++) {
        turn1(x + i * len, len, 1, c, -s);
        if (s2)
            turn1(x + i * len, len, s2, s, -c);
    }
}

/* the k pulses on n places that point most nearly where x points */
static void pvq_search(float *x, int *iy, int k, int n)
{
    float y[CN / 4], xy = 0, yy = 0, sum = 0;
    int neg[CN / 4], i, j, left = k;
    for (j = 0; j < n; j++) {
        neg[j] = x[j] < 0;
        x[j] = fabsf(x[j]);
        iy[j] = 0;
        y[j] = 0;
    }
    if (k > n >> 1) {
        float r;
        for (j = 0; j < n; j++)
            sum += x[j];
        if (!(sum > 1e-15f && sum < 64)) {
            memset(x, 0, sizeof *x * (size_t)n);
            x[0] = sum = 1;
        }
        r = ((float)k + .8f) / sum;
        for (j = 0; j < n; j++) {
            iy[j] = (int)(r * x[j]);
            y[j] = (float)iy[j];
            yy += y[j] * y[j];
            xy += x[j] * y[j];
            y[j] *= 2;
            left -= iy[j];
        }
    }
    if (left > n + 3) { /* silence */
        yy += (float)left * (float)left + (float)left * y[0];
        iy[0] += left;
        left = 0;
    }
    for (i = 0; i < left; i++) {
        int best = 0;
        float num, den;
        yy += 1;
        num = (xy + x[0]) * (xy + x[0]);
        den = yy + y[0];
        for (j = 1; j < n; j++) {
            float a = (xy + x[j]) * (xy + x[j]), b = yy + y[j];
            if (den * a > b * num) {
                num = a;
                den = b;
                best = j;
            }
        }
        xy += x[best];
        yy += y[best];
        y[best] += 2;
        iy[best]++;
    }
    for (j = 0; j < n; j++)
        if (neg[j])
            iy[j] = -iy[j];
}
static void pvq_put(Range *rc, const int *y, int n, int k)
{
    int j = n - 1, s = abs(y[j]);
    uint32_t i = y[j] < 0;
    do {
        j--;
        i += g_pvqU[n - j][s];
        s += abs(y[j]);
        if (y[j] < 0)
            i += g_pvqU[n - j][s + 1];
    } while (j > 0);
    rc_uint(rc, i, g_pvqU[n][k] + g_pvqU[n][k + 1]);
}

static void haar(float *x, int n, int stride)
{
    int i, j;
    n >>= 1;
    for (i = 0; i < stride; i++)
        for (j = 0; j < n; j++) {
            float a = .70710678f * x[stride * 2 * j + i], b = .70710678f * x[stride * (2 * j + 1) + i];
            x[stride * 2 * j + i] = a + b;
            x[stride * (2 * j + 1) + i] = a - b;
        }
}
static void by_time(float *x, int n0, int stride, BOOL hadamard)
{
    static const BYTE k_order[] = {1, 0, 3, 0, 2, 1, 7, 0, 4, 3, 6, 1, 5, 2, 15, 0, 8, 7, 12, 3, 11, 4, 14, 1, 9, 6, 13, 2, 10, 5};
    float t[CN / 4];
    int i, j;
    for (i = 0; i < stride; i++)
        for (j = 0; j < n0; j++)
            t[(hadamard ? k_order[stride - 2 + i] : i) * n0 + j] = x[j * stride + i];
    memcpy(x, t, sizeof *x * (size_t)(n0 * stride));
}

static int fmul16(int a, int b) { return (16384 + (int)(int16_t)a * (int16_t)b) >> 15; }
static int exact_cos(int x)
{
    int t = (4096 + x * x) >> 13;
    return 1 + (32767 - t) + fmul16(t, -7651 + fmul16(t, 8277 + fmul16(-626, t)));
}
static int exact_log2tan(int s, int c)
{
    int lc = ilog((uint32_t)c), ls = ilog((uint32_t)s);
    c <<= 15 - lc;
    s <<= 15 - ls;
    return (ls - lc) * (1 << 11) + fmul16(s, fmul16(s, -2597) + 7932) - fmul16(c, fmul16(c, -2597) + 7932);
}
static int sdiv(int a, int b) { return a / b; }

static int theta_steps(int n, int b, int offset, int cap, BOOL stereo)
{
    static const int e[8] = {16384, 17866, 19483, 21247, 23170, 25267, 27554, 30048};
    int n2 = 2 * n - 1 - (stereo && n == 2), q = imin(b - cap - (4 << 3), sdiv(b + n2 * offset, n2));
    q = imin(8 << 3, q);
    return q < 4 ? 1 : ((e[q & 7] >> (14 - (q >> 3))) + 1) >> 1 << 1;
}

typedef struct { int delta, theta, cost; } Split;

/* how the strength is shared between two halves (or between middle and side) */
static void split_put(Bands *c, Split *s, float *x, float *y, int n, int *b, int blocks0, int lm, BOOL stereo)
{
    Range *rc = c->rc;
    int cap = k_logN[c->band] + lm * 8, qn, th, tell, i;
    double em = 1e-15, es = 1e-15;
    qn = theta_steps(n, *b, (cap >> 1) - (stereo && n == 2 ? 16 : 4), cap, stereo);
    if (stereo && c->band >= c->intensity)
        qn = 1;
    for (i = 0; i < n; i++)
        if (stereo) {
            em += (double)(x[i] + y[i]) * (x[i] + y[i]);
            es += (double)(x[i] - y[i]) * (x[i] - y[i]);
        } else {
            em += (double)x[i] * x[i];
            es += (double)y[i] * y[i];
        }
    th = (int)floor(.5 + 16384 * 0.63661977236758 * atan2(sqrt(es), sqrt(em)));
    tell = rc_tell8(rc);
    if (qn != 1) {
        th = (th * qn + 8192) >> 14;
        if (!stereo && c->sudden && !c->band && th > 0 && th < qn) { /* no noise in the lowest tones before a drum */
            int u = th * 16384 / qn, d = fmul16((n - 1) << 7, exact_log2tan(exact_cos(16384 - u), exact_cos(u)));
            if (d > *b)
                th = qn;
            else if (d < -*b)
                th = 0;
        }
        if (stereo && n > 2) {
            int p0 = 3, h = qn / 2, ft = p0 * (h + 1) + h;
            rc_put(rc, (uint32_t)(th <= h ? p0 * th : (th - 1 - h) + (h + 1) * p0), (uint32_t)(th <= h ? p0 * (th + 1) : (th - h) + (h + 1) * p0), (uint32_t)ft);
        } else if (blocks0 > 1 || stereo)
            rc_uint(rc, (uint32_t)th, (uint32_t)qn + 1);
        else {
            int h = qn >> 1, ft = (h + 1) * (h + 1), fs = th <= h ? th + 1 : qn + 1 - th;
            int fl = th <= h ? th * (th + 1) >> 1 : ft - ((qn + 1 - th) * (qn + 2 - th) >> 1);
            rc_put(rc, (uint32_t)fl, (uint32_t)(fl + fs), (uint32_t)ft);
        }
        th = th * 16384 / qn;
        if (stereo) {
            if (!th) { /* only the middle: weighted by the strength of both sides */
                float l = c->amp[0][c->band], r = c->amp[1][c->band], g = 1e-15f + sqrtf(1e-15f + l * l + r * r);
                for (i = 0; i < n; i++)
                    x[i] = (l * x[i] + r * y[i]) / g;
            } else
                for (i = 0; i < n; i++) {
                    float l = .70710678f * x[i], r = .70710678f * y[i];
                    x[i] = l + r;
                    y[i] = r - l;
                }
        }
    } else if (stereo) {
        int inv = th > 8192;
        float l = c->amp[0][c->band], r = c->amp[1][c->band], g = 1e-15f + sqrtf(1e-15f + l * l + r * r);
        for (i = 0; i < n; i++)
            x[i] = (l * x[i] + r * (inv ? -y[i] : y[i])) / g;
        if (*b > 2 << 3 && c->left > 2 << 3)
            rc_bit(rc, inv, 2);
        th = 0;
    }
    s->cost = rc_tell8(rc) - tell;
    *b -= s->cost;
    s->theta = th;
    s->delta = !th ? -16384 : th == 16384 ? 16384 : fmul16((n - 1) << 7, exact_log2tan(exact_cos(16384 - th), exact_cos(th)));
}

static void part_put(Bands *c, float *x, int n, int b, int blocks, int lm)
{
    const BYTE *cache = cache_of(c->band, lm);
    if (lm != -1 && b > cache[cache[0]] + 12 && n > 2) { /* more bits than one shape can take: two halves */
        int blocks0 = blocks, mb, sb, before;
        float *y = x + (n >>= 1);
        Split s;
        lm--;
        blocks = (blocks + 1) >> 1;
        split_put(c, &s, x, y, n, &b, blocks0, lm, FALSE);
        if (blocks0 > 1 && (s.theta & 0x3FFF)) {
            if (s.theta > 8192)
                s.delta -= s.delta >> (4 - lm);
            else
                s.delta = imin(0, s.delta + (n << 3 >> (5 - lm)));
        }
        mb = imax(0, imin(b, (b - s.delta) / 2));
        sb = b - mb;
        c->left -= s.cost;
        before = c->left;
        if (mb >= sb) {
            part_put(c, x, n, mb, blocks, lm);
            before = mb - (before - c->left);
            if (before > 3 << 3 && s.theta)
                sb += before - (3 << 3);
            part_put(c, y, n, sb, blocks, lm);
        } else {
            part_put(c, y, n, sb, blocks, lm);
            before = sb - (before - c->left);
            if (before > 3 << 3 && s.theta != 16384)
                mb += before - (3 << 3);
            part_put(c, x, n, mb, blocks, lm);
        }
    } else {
        int q = bits_to_pulses(c->band, lm, b), cost = pulses_to_bits(c->band, lm, q);
        c->left -= cost;
        while (c->left < 0 && q > 0) {
            c->left += cost;
            cost = pulses_to_bits(c->band, lm, --q);
            c->left -= cost;
        }
        if (q) {
            int iy[CN / 4], k = pulses_of(q);
            turn(x, n, blocks, k, c->spread);
            pvq_search(x, iy, k, n);
            pvq_put(c->rc, iy, n, k);
        }
    }
}

static void one_put(Bands *c, float *x, float *y) /* a band of one frequency has only a sign */
{
    int z;
    for (z = 0; z < (y ? 2 : 1); z++)
        if (c->left >= 8) {
            rc_raw(c->rc, (z ? y : x)[0] < 0, 1);
            c->left -= 8;
        }
}

static void band_put(Bands *c, float *x, int n, int b, int blocks)
{
    int each = n / blocks, tf = c->tf, join = tf > 0 ? tf : 0, k;
    BOOL lng = blocks == 1;
    if (n == 1) {
        one_put(c, x, NULL);
        return;
    }
    for (k = 0; k < join; k++)
        haar(x, n >> k, 1 << k);
    blocks >>= join;
    each <<= join;
    while (!(each & 1) && tf < 0) {
        haar(x, each, blocks);
        blocks <<= 1;
        each >>= 1;
        tf++;
    }
    if (blocks > 1)
        by_time(x, each >> join, blocks << join, lng);
    part_put(c, x, n, b, blocks, CLM);
}

static void pair_put(Bands *c, float *x, float *y, int n, int b, int blocks)
{
    Split s;
    int mb, sb, before;
    if (n == 1) {
        one_put(c, x, y);
        return;
    }
    split_put(c, &s, x, y, n, &b, blocks, CLM, TRUE);
    if (n == 2) { /* the side is at a right angle to the middle: one bit says on which side */
        BOOL swap = s.theta > 8192;
        float *p = swap ? y : x, *q = swap ? x : y;
        sb = s.theta && s.theta != 16384 ? 8 : 0;
        c->left -= s.cost + sb;
        if (sb)
            rc_raw(c->rc, p[0] * q[1] - p[1] * q[0] < 0, 1);
        band_put(c, p, n, b - sb, blocks);
        return;
    }
    mb = imax(0, imin(b, (b - s.delta) / 2));
    sb = b - mb;
    c->left -= s.cost;
    before = c->left;
    if (mb >= sb) {
        band_put(c, x, n, mb, blocks);
        before = mb - (before - c->left);
        if (before > 3 << 3 && s.theta)
            sb += before - (3 << 3);
        band_put(c, y, n, sb, blocks);
    } else {
        band_put(c, y, n, sb, blocks);
        before = sb - (before - c->left);
        if (before > 3 << 3 && s.theta != 16384)
            mb += before - (3 << 3);
        band_put(c, x, n, mb, blocks);
    }
}

/* ---------------------------------------------------------------- how many bits each band gets */
static int celt_bits(const int *boost, const int *cap, int trim, int *intensity, int *dual, int total, int *balance, int *pulses, int *fine,
                     int *prio, Range *rc, int before, int top)
{
    int thresh[CB], tilt[CB], b1[CB], b2[CB], lo = 1, hi = 10, i, j, skipStart = 0, skipBit, intBits, dualBit = 0, coded, psum, done, left, per, bal;
    total = imax(total, 0);
    skipBit = total >= 8 ? 8 : 0;
    total -= skipBit;
    intBits = k_logFrac[CB];
    if (intBits > total)
        intBits = 0;
    else {
        total -= intBits;
        dualBit = total >= 8 ? 8 : 0;
        total -= dualBit;
    }
    for (j = 0; j < CB; j++) {
        int w = k_band[j + 1] - k_band[j];
        thresh[j] = imax(2 << 3, (3 * w << CLM << 3) >> 4);
        tilt[j] = 2 * w * (trim - 5 - CLM) * (CB - j - 1) * (1 << (CLM + 3)) >> 6;
    }
    do {
        int mid = (lo + hi) >> 1;
        for (done = psum = 0, j = CB; j-- > 0;) {
            int v = 2 * (k_band[j + 1] - k_band[j]) * k_alloc[mid * CB + j] << CLM >> 2;
            if (v > 0)
                v = imax(0, v + tilt[j]);
            v += boost[j];
            if (v >= thresh[j] || done) {
                done = 1;
                psum += imin(v, cap[j]);
            } else if (v >= 2 << 3)
                psum += 2 << 3;
        }
        if (psum > total)
            hi = mid - 1;
        else
            lo = mid + 1;
    } while (lo <= hi);
    hi = lo--;
    for (j = 0; j < CB; j++) {
        int w = 2 * (k_band[j + 1] - k_band[j]), a = w * k_alloc[lo * CB + j] << CLM >> 2, b = hi >= 11 ? cap[j] : w * k_alloc[hi * CB + j] << CLM >> 2;
        if (a > 0)
            a = imax(0, a + tilt[j]);
        if (b > 0)
            b = imax(0, b + tilt[j]);
        if (lo > 0)
            a += boost[j];
        b += boost[j];
        if (boost[j] > 0)
            skipStart = j;
        b1[j] = a;
        b2[j] = imax(0, b - a);
    }

    for (lo = 0, hi = 64, i = 0; i < 6; i++) { /* between the two nearest rows of the table */
        int mid = (lo + hi) >> 1;
        for (done = psum = 0, j = CB; j-- > 0;) {
            int v = b1[j] + (mid * b2[j] >> 6);
            if (v >= thresh[j] || done) {
                done = 1;
                psum += imin(v, cap[j]);
            } else if (v >= 2 << 3)
                psum += 2 << 3;
        }
        if (psum > total)
            hi = mid;
        else
            lo = mid;
    }
    for (done = psum = 0, j = CB; j-- > 0;) {
        int v = b1[j] + (lo * b2[j] >> 6);
        if (v < thresh[j] && !done)
            v = v >= 2 << 3 ? 2 << 3 : 0;
        else
            done = 1;
        pulses[j] = v = imin(v, cap[j]);
        psum += v;
    }
    for (coded = CB;; coded--) { /* the highest bands may be left to the decoder's noise */
        int w, bits, rem;
        j = coded - 1;
        if (j <= skipStart) {
            total += skipBit;
            break;
        }
        left = total - psum;
        per = (int)((uint32_t)left / (uint32_t)k_band[coded]);
        left -= k_band[coded] * per;
        rem = imax(left - k_band[j], 0);
        w = k_band[coded] - k_band[j];
        bits = pulses[j] + per * w + rem;
        if (bits >= imax(thresh[j], (2 << 3) + 8)) {
            int depth = coded > 17 ? (j < before ? 7 : 9) : 0;
            if (coded <= 2 || (bits > (depth * w << CLM << 3) >> 4 && j <= top)) {
                rc_bit(rc, 1, 1);
                break;
            }
            rc_bit(rc, 0, 1);
            psum += 8;
            bits -= 8;
        }
        psum -= pulses[j] + intBits;
        if (intBits > 0)
            intBits = k_logFrac[j];
        psum += intBits;
        if (bits >= 2 << 3) {
            psum += 2 << 3;
            pulses[j] = 2 << 3;
        } else
            pulses[j] = 0;
    }
    if (intBits > 0) {
        *intensity = imin(*intensity, coded);
        rc_uint(rc, (uint32_t)*intensity, (uint32_t)coded + 1);
    } else
        *intensity = 0;
    if (*intensity <= 0) {
        total += dualBit;
        dualBit = 0;
    }
    if (dualBit > 0)
        rc_bit(rc, *dual, 1);
    else
        *dual = 0;

    left = total - psum;
    per = (int)((uint32_t)left / (uint32_t)k_band[coded]);
    left -= k_band[coded] * per;
    for (j = 0; j < coded; j++)
        pulses[j] += per * (k_band[j + 1] - k_band[j]);
    for (j = 0; j < coded; j++) {
        int t = imin(left, k_band[j + 1] - k_band[j]);
        pulses[j] += t;
        left -= t;
    }
    for (bal = 0, j = 0; j < coded; j++) { /* of those, how many for the strength and how many for the shape */
        int n = (k_band[j + 1] - k_band[j]) << CLM, bit = pulses[j] + bal, excess, den, nlog, off;
        excess = imax(bit - cap[j], 0); /* no band is a single frequency at 20 ms */
        pulses[j] = bit - excess;
        den = 2 * n + (n > 2 && !*dual && j < *intensity);
        nlog = den * (k_logN[j] + (CLM << 3));
        off = (nlog >> 1) - den * 21;
        if (n == 2)
            off += den << 3 >> 2;
        if (pulses[j] + off < den * 2 << 3)
            off += nlog >> 2;
        else if (pulses[j] + off < den * 3 << 3)
            off += nlog >> 3;
        fine[j] = (int)((uint32_t)imax(0, pulses[j] + off + (den << 2)) / (uint32_t)den) >> 3;
        if (2 * fine[j] > pulses[j] >> 3)
            fine[j] = pulses[j] >> 1 >> 3;
        fine[j] = imin(fine[j], 8);
        prio[j] = fine[j] * (den << 3) >= pulses[j] + off;
        pulses[j] -= 2 * fine[j] << 3;
        if (excess > 0) {
            int more = imin(excess >> 4, 8 - fine[j]), bits = more * 2 << 3;
            fine[j] += more;
            prio[j] = bits >= excess - bal;
            excess -= bits;
        }
        bal = excess;
    }
    *balance = bal;
    for (; j < CB; j++) {
        fine[j] = pulses[j] >> 1 >> 3;
        pulses[j] = 0;
        prio[j] = fine[j] < 1;
    }
    return coded;
}

/* ---------------------------------------------------------------- the strength of each band */
static void laplace_put(Range *rc, int *value, unsigned fs, int decay)
{
    unsigned fl = 0;
    int v = *value;
    if (v) {
        int s = -(v < 0), i;
        v = (v + s) ^ s;
        fl = fs;
        fs = (32768 - 32 - fs) * (unsigned)(16384 - decay) >> 15;
        for (i = 1; fs > 0 && i < v; i++) {
            fs *= 2;
            fl += fs + 2;
            fs = fs * (unsigned)decay >> 15;
        }
        if (!fs) {
            int max = ((int)(32768 - fl) - s) >> 1, di = imin(v - i, max - 1);
            fl += (unsigned)(2 * di + 1 + s);
            fs = (unsigned)imin(1, (int)(32768 - fl));
            *value = (i + di + s) ^ s;
        } else {
            fs += 1;
            fl += s ? 0 : fs;
        }
    }
    {   /* of 2^15 */
        uint32_t q = rc->rng >> 15;
        if (fl > 0) {
            rc->val += rc->rng - q * (32768 - fl);
            rc->rng = q * fs;
        } else
            rc->rng -= q * (32768 - fs);
        rc_norm(rc);
    }
}

static int coarse_put(Range *rc, const float e[2][CB], float old[2][CB], float err[2][CB], BOOL alone, float maxDecay)
{
    float prev[2] = {0, 0}, coef = alone ? 0 : .5f, beta = alone ? 4915 / 32768.f : 6554 / 32768.f;
    int budget = (int)rc->size * 8, i, c, bad = 0;
    rc_bit(rc, alone, 3);
    for (i = 0; i < CB; i++)
        for (c = 0; c < 2; c++) {
            float x = e[c][i], oldE = fmax2(-9, old[c][i]), f = x - coef * oldE - prev[c], bound = fmax2(-28, old[c][i]) - maxDecay;
            int q = (int)floorf(.5f + f), q0, left = budget - rc_tell(rc) - 6 * (CB - i);
            if (q < 0 && x < bound) {
                q += (int)(bound - x);
                if (q > 0)
                    q = 0;
            }
            q0 = q;
            if (i && left < 30) {
                if (left < 24)
                    q = imin(1, q);
                if (left < 16)
                    q = imax(-1, q);
            }
            laplace_put(rc, &q, (unsigned)k_energy[alone * 42 + 2 * i] << 7, k_energy[alone * 42 + 2 * i + 1] << 6);
            err[c][i] = f - (float)q;
            bad += abs(q0 - q);
            old[c][i] = coef * oldE + prev[c] + (float)q;
            prev[c] += (float)q - beta * (float)q;
        }
    return bad;
}

/* ---------------------------------------------------------------- choices */
typedef struct {
    float in[2][COVER + CN]; /* what is left of the packet before, and this one; high tones lifted */
    float lift[2];
    float old[2][CB], err[2][CB]; /* the strengths as the decoder has them */
    int shortRow, coded, spread, spreadAvg, top, first;
    float saving;            /* how alike left and right are */
    double rate;             /* bits per second */
} Celt;

static void celt_reset(Celt *e, double rate)
{
    int c, i;
    memset(e, 0, sizeof *e);
    for (c = 0; c < 2; c++)
        for (i = 0; i < CB; i++)
            e->old[c][i] = -28;
    e->first = 1;
    e->spread = 2;
    e->spreadAvg = 256;
    e->top = CB - 1;
    e->rate = rate;
}

/* a sudden beginning (a drum)? then eight short blocks instead of a long one, so that nothing is heard before it */
static BOOL is_sudden(float in[2][COVER + CN], float *amount, int *chan)
{
    static const BYTE inv[128] = {
        255, 255, 156, 110, 86, 70, 59, 51, 45, 40, 37, 33, 31, 28, 26, 25, 23, 22, 21, 20, 19, 18, 17, 16, 16, 15, 15, 14, 13, 13, 12, 12,
        12, 12, 11, 11, 11, 10, 10, 10, 9, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6,
        6, 6, 6, 6, 6, 6, 6, 6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4,
        4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3};
    int len = COVER + CN, half = len / 2, c, i, best = 0;
    float t[COVER + CN], tf;
    *chan = 0;
    for (c = 0; c < 2; c++) {
        float m0 = 0, m1 = 0, mean = 0, top = 0, norm;
        int sum = 0;
        for (i = 0; i < len; i++) {
            float x = in[c][i], y = m0 + x;
            m0 = m1 + y - 2 * x;
            m1 = x - .5f * y;
            t[i] = y;
        }
        memset(t, 0, 12 * sizeof t[0]);
        for (m0 = 0, i = 0; i < half; i++) {
            float x2 = t[2 * i] * t[2 * i] + t[2 * i + 1] * t[2 * i + 1];
            mean += x2;
            m0 += .0625f * (x2 - m0);
            t[i] = m0;
        }
        for (m0 = 0, i = half - 1; i >= 0; i--) {
            m0 += .125f * (t[i] - m0);
            t[i] = m0;
            top = fmax2(top, m0);
        }
        mean = sqrtf(mean * top * .5f * (float)half);
        norm = (float)half / (1e-15f + mean);
        for (i = 12; i < half - 5; i += 4)
            sum += inv[(int)fmax2(0, fmin2(127, floorf(64 * norm * (t[i] + 1e-15f))))];
        sum = 64 * sum * 4 / (6 * (half - 17));
        if (sum > best) {
            best = sum;
            *chan = c;
        }
    }
    tf = fmax2(0, sqrtf(27 * (float)best) - 42);
    *amount = sqrtf(fmax2(0, .0069f * fmin2(163, tf) - .139f));
    return best > 200;
}

static float l1_of(const float *x, int n, int lm, float bias)
{
    float s = 0;
    int i;
    for (i = 0; i < n; i++)
        s += fabsf(x[i]);
    return s + (float)lm * bias * s;
}

static const signed char k_tf[2][4] = {{0, -2, 0, -3}, {3, 0, 1, -1}}; /* [short blocks][2 * select + the band's own bit] */

/* for each band: rather a finer view of time or of tone? */
static int tf_choose(const float *x, BOOL sudden, int *res, int lambda, float amount, const int *weight)
{
    int metric[CB], path[2][CB], sel, best = 0, cost[2], z, i, k;
    float t[CN / 4], t1[CN / 4], bias = .04f * fmax2(-.25f, .5f - amount);
    for (i = 0; i < CB; i++) {
        int w = k_band[i + 1] - k_band[i], n = w << CLM, level = 0;
        BOOL narrow = w == 1;
        float l1, low;
        memcpy(t, x + (k_band[i] << CLM), sizeof t[0] * (size_t)n);
        low = l1_of(t, n, sudden ? CLM : 0, bias);
        if (sudden && !narrow) {
            memcpy(t1, t, sizeof t[0] * (size_t)n);
            haar(t1, n >> CLM, 1 << CLM);
            l1 = l1_of(t1, n, CLM + 1, bias);
            if (l1 < low) {
                low = l1;
                level = -1;
            }
        }
        for (k = 0; k < CLM + !(sudden || narrow); k++) {
            haar(t, n >> k, 1 << k);
            l1 = l1_of(t, n, sudden ? CLM - k - 1 : k + 1, bias);
            if (l1 < low) {
                low = l1;
                level = k + 1;
            }
        }
        metric[i] = sudden ? 2 * level : -2 * level;
        if (narrow && (!metric[i] || metric[i] == -2 * CLM))
            metric[i]--;
    }
    for (z = 0; z < (sudden ? 3 : 1); z++) { /* rounds 0 and 1 only compare the two tables, then once more with the better one */
        int c0, c1;
        sel = z == 2 ? best : z;
        c0 = weight[0] * abs(metric[0] - 2 * k_tf[sudden][2 * sel]);
        c1 = weight[0] * abs(metric[0] - 2 * k_tf[sudden][2 * sel + 1]) + (sudden ? 0 : lambda);
        for (i = 1; i < CB; i++) {
            int a0 = c0, a1 = c1 + lambda, b0 = c0 + lambda, b1 = c1;
            path[0][i] = a0 >= a1;
            path[1][i] = b0 >= b1;
            c0 = imin(a0, a1) + weight[i] * abs(metric[i] - 2 * k_tf[sudden][2 * sel]);
            c1 = imin(b0, b1) + weight[i] * abs(metric[i] - 2 * k_tf[sudden][2 * sel + 1]);
        }
        if (z < 2)
            cost[z] = imin(c0, c1);
        if (z == 1)
            best = cost[1] < cost[0];
        res[CB - 1] = c0 < c1 ? 0 : 1;
    }
    for (i = CB - 2; i >= 0; i--)
        res[i] = path[res[i + 1]][i + 1];
    return best;
}

static float mid3(float a, float b, float c) { return fmax2(fmin2(a, b), fmin2(fmax2(a, b), c)); }
static float mid5(const float *x)
{
    float v[5];
    int i, j;
    memcpy(v, x, sizeof v);
    for (i = 1; i < 5; i++)
        for (j = i; j > 0 && v[j - 1] > v[j]; j--) {
            float s = v[j];
            v[j] = v[j - 1];
            v[j - 1] = s;
        }
    return v[2];
}

/* bands that stick out of their neighbours get more bits. Returns how deep the sound reaches above the noise of 16 bits */
static float boost_choose(const float e[2][CB], const float e2[2][CB], int *boost, int *weight, int *spreadWeight, int *total, int *top)
{
    float f[2][CB], floorE[CB], depth = -31.9f, mask[CB], sig[CB], peak = -31.9f;
    int c, i;
    for (i = 0; i < CB; i++) {
        floorE[i] = .0625f * (float)k_logN[i] + .5f + (9 - 16) - k_mean[i] + .0062f * (float)((i + 5) * (i + 5));
        sig[i] = fmax2(e[0][i], e[1][i]) - floorE[i];
        mask[i] = sig[i];
        depth = fmax2(depth, sig[i]);
        peak = fmax2(peak, fmax2(e[0][i], e[1][i]) + k_mean[i]);
    }
    for (*top = i = 0; i < CB; i++) /* an MP3 often has nothing above 16 kHz: no bits for that */
        if (sig[i] > 0 && fmax2(e[0][i], e[1][i]) + k_mean[i] > peak - 14)
            *top = i;
    for (i = 1; i < CB; i++)
        mask[i] = fmax2(mask[i], mask[i - 1] - 2);
    for (i = CB - 2; i >= 0; i--)
        mask[i] = fmax2(mask[i], mask[i + 1] - 3);
    for (i = 0; i < CB; i++) {
        float smr = sig[i] - fmax2(fmax2(0, depth - 12), mask[i]);
        spreadWeight[i] = 32 >> (int)floorf(.5f - fmax2(-5, fmin2(0, smr)));
    }
    for (c = 0; c < 2; c++) {
        const float *x = e2[c];
        int last = 0;
        float t;
        f[c][0] = x[0];
        for (i = 1; i < CB; i++) {
            if (x[i] > x[i - 1] + .5f)
                last = i;
            f[c][i] = fmin2(f[c][i - 1] + 1.5f, x[i]);
        }
        for (i = last - 1; i >= 0; i--)
            f[c][i] = fmin2(f[c][i], fmin2(f[c][i + 1] + 2, x[i]));
        for (i = 2; i < CB - 2; i++)
            f[c][i] = fmax2(f[c][i], mid5(x + i - 2) - 1);
        t = mid3(x[0], x[1], x[2]) - 1;
        f[c][0] = fmax2(f[c][0], t);
        f[c][1] = fmax2(f[c][1], t);
        t = mid3(x[CB - 3], x[CB - 2], x[CB - 1]) - 1;
        f[c][CB - 2] = fmax2(f[c][CB - 2], t);
        f[c][CB - 1] = fmax2(f[c][CB - 1], t);
        for (i = 0; i < CB; i++)
            f[c][i] = fmax2(f[c][i], floorE[i]);
    }
    for (*total = i = 0; i < CB; i++) {
        int w = 2 * (k_band[i + 1] - k_band[i]) << CLM, n, bits;
        float v;
        f[1][i] = fmax2(f[1][i], f[0][i] - 4);
        f[0][i] = fmax2(f[0][i], f[1][i] - 4);
        v = .5f * (fmax2(0, e[0][i] - f[0][i]) + fmax2(0, e[1][i] - f[1][i]));
        weight[i] = (int)floorf(.5f + 13 * exp2f(fmin2(v, 4)));
        v *= i < 8 ? 2 : i >= 12 ? .5f : 1;
        v = fmin2(v, 4);
        if (w > 48) {
            n = (int)(v * 8);
            bits = (n * w << 3) / 8;
        } else {
            n = (int)(v * (float)w / 6);
            bits = n * 6 << 3;
        }
        boost[i] = n;
        *total += bits;
    }
    return depth;
}

static int trim_choose(const float *l, const float *r, const float e[2][CB], float *saving, float amount)
{
    float trim = 5, sum = 0, least, log1, log2, diff = 0;
    int i, j, c;
    for (i = 0; i < 8; i++)
        for (j = k_band[i] << CLM; j < k_band[i + 1] << CLM; j++)
            sum += l[j] * r[j];
    least = sum = fmin2(1, fabsf(sum / 8));
    for (; i < CB; i++) {
        float s = 0;
        for (j = k_band[i] << CLM; j < k_band[i + 1] << CLM; j++)
            s += l[j] * r[j];
        least = fmin2(least, fabsf(s));
    }
    log1 = log2f(1.001f - sum * sum);
    log2 = fmax2(.5f * log1, log2f(1.001f - least * least));
    trim += fmax2(-4, .75f * log1);
    *saving = fmin2(*saving + .25f, -.5f * log2);
    for (c = 0; c < 2; c++)
        for (i = 0; i < CB - 1; i++)
            diff += e[c][i] * (float)(2 + 2 * i - CB);
    diff /= 2 * (CB - 1);
    trim -= fmax2(-2, fmin2(2, (diff + 1) / 6));
    trim -= 2 * amount;
    return imax(0, imin(10, (int)floorf(.5f + trim)));
}

/* left and right by themselves, or middle and side? */
static BOOL apart_choose(const float *l, const float *r)
{
    float lr = 1e-15f, ms = 1e-15f;
    int j, n = k_band[13] << CLM;
    for (j = 0; j < n; j++) {
        lr += fabsf(l[j]) + fabsf(r[j]);
        ms += fabsf(l[j] + r[j]) + fabsf(l[j] - r[j]);
    }
    return (float)(2 * n + 13) * .707107f * ms > (float)(2 * n) * lr;
}

static int spread_choose(Celt *e, float x[2][CN], const int *weight)
{
    int sum = 0, n = 0, c, i, j;
    for (c = 0; c < 2; c++)
        for (i = 0; i < CB; i++) {
            int w = (k_band[i + 1] - k_band[i]) << CLM, t[3] = {0, 0, 0};
            const float *p = x[c] + (k_band[i] << CLM);
            if (w <= 8)
                continue;
            for (j = 0; j < w; j++) {
                float v = p[j] * p[j] * (float)w;
                t[0] += v < .25f;
                t[1] += v < .0625f;
                t[2] += v < .015625f;
            }
            sum += ((2 * t[2] >= w) + (2 * t[1] >= w) + (2 * t[0] >= w)) * weight[i];
            n += weight[i];
        }
    sum = (sum << 8) / imax(n, 1);
    e->spreadAvg = sum = (sum + e->spreadAvg) >> 1;
    sum = (3 * sum + (((3 - e->spread) << 7) + 64) + 2) >> 2;
    return sum < 80 ? 3 : sum < 256 ? 2 : sum < 384 ? 1 : 0;
}

static void strengths(float x[2][CN], float amp[2][CB], float e[2][CB])
{
    int c, i, j;
    for (c = 0; c < 2; c++)
        for (i = 0; i < CB; i++) {
            float s = 1e-27f;
            for (j = k_band[i] << CLM; j < k_band[i + 1] << CLM; j++)
                s += x[c][j] * x[c][j];
            amp[c][i] = sqrtf(s);
            e[c][i] = log2f(amp[c][i]) - k_mean[i];
        }
}
static void to_tones(float in[2][COVER + CN], float x[2][CN], BOOL sudden)
{
    int c, b;
    for (c = 0; c < 2; c++) {
        if (!sudden)
            mdct(in[c], x[c], CN, 1);
        for (b = 0; sudden && b < 8; b++)
            mdct(in[c] + 120 * b, x[c] + b, 120, 8);
    }
}
/* much more in many bands than a moment ago: a beginning that is_sudden did not see */
static BOOL much_more(const float e[2][CB], const float old[2][CB])
{
    float s[CB], sum = 0;
    int c, i;
    for (i = 0; i < CB; i++)
        s[i] = fmax2(i ? s[i - 1] - 1 : -99, fmax2(old[0][i], old[1][i]));
    for (i = CB - 2; i >= 0; i--)
        s[i] = fmax2(s[i], s[i + 1] - 1);
    for (c = 0; c < 2; c++)
        for (i = 2; i < CB - 1; i++)
            sum += fmax2(0, fmax2(0, e[c][i]) - fmax2(0, s[i]));
    return sum / (2 * (CB - 3)) > 1;
}

/* ---------------------------------------------------------------- one packet */
/* pcm: 960 samples of left and right, one after the other, -1..1. out: at least 640 bytes. Returns the size, first byte included */
static int celt_packet(Celt *e, const float *pcm, BYTE *out)
{
    static const BYTE k_spread[4] = {25, 23, 2, 0}, k_trim[11] = {126, 124, 119, 109, 87, 41, 19, 9, 4, 2, 0};
    float x[2][CN], amp[2][CB], le[2][CB], le2[2][CB], amount, depth, peak = 0;
    int c, i, j, chan, tf[CB], sel, boost[CB], weight[CB], sweight[CB], more, top, bytes, base, target, cap[CB], pulses[CB], fine[CB], prio[CB];
    int logp, curr, changed, left, trim, dual, intensity = CB, balance = 0, bits, anti, coded, totalBits, used;
    BOOL sudden;
    Range rc;
    Bands b;
    BYTE *buf = out + 1;
    for (c = 0; c < 2; c++) {
        memmove(e->in[c], e->in[c] + CN, COVER * sizeof(float));
        for (i = 0; i < CN; i++) {
            float v = pcm[2 * i + c] * 32768;
            e->in[c][COVER + i] = v - e->lift[c];
            e->lift[c] = .8500061035f * v;
        }
        for (i = 0; i < COVER + CN; i++)
            peak = fmax2(peak, fabsf(e->in[c][i]));
    }
    out[0] = 0xFC;
    if (peak < .1f) { /* nothing at all: the shortest packet there is */
        for (c = 0; c < 2; c++)
            for (i = 0; i < CB; i++) {
                e->old[c][i] = -28;
                e->err[c][i] = 0;
            }
        e->shortRow = 0;
        out[1] = 0xFF;
        out[2] = 0xFE;
        return 3;
    }

    sudden = is_sudden(e->in, &amount, &chan);
    to_tones(e->in, x, FALSE);
    strengths(x, amp, le2);
    if (!sudden && !e->first && much_more(le2, e->old)) {
        sudden = TRUE;
        amount = .2f;
    }
    if (sudden) {
        to_tones(e->in, x, TRUE);
        strengths(x, amp, le);
        for (c = 0; c < 2; c++)
            for (i = 0; i < CB; i++)
                le2[c][i] += .5f * CLM;
    } else
        memcpy(le, le2, sizeof le);
    for (c = 0; c < 2; c++)
        for (i = 0; i < CB; i++)
            for (j = k_band[i] << CLM; j < k_band[i + 1] << CLM; j++)
                x[c][j] /= 1e-27f + amp[c][i];
    depth = boost_choose(le, le2, boost, weight, sweight, &more, &top);
    e->top = imax(top, e->top - 1); /* down only slowly */
    trim = trim_choose(x[0], x[1], le, &e->saving, amount);
    dual = apart_choose(x[0], x[1]);

    /* how big will this one be? */
    base = (int)(e->rate / 50 * 8) - (100 << 3);
    target = base;
    {
        int bins = 2 * k_band[e->coded ? e->coded : CB] << CLM, dof = (k_band[e->coded ? e->coded : CB] << CLM) - (e->coded ? e->coded : CB), deep;
        target -= (int)fmin2(.8f * (float)dof / (float)bins * (float)target, (fmin2(e->saving, 1) - .1f) * (float)(dof << 3));
        target += more - (19 << CLM);
        target += (int)(2 * (amount - .044f) * (float)target);
        deep = (int)((float)(2 * (k_band[CB - 2] << CLM) << 3) * depth);
        target = imin(target, imax(deep, target >> 2));
        target = imin(2 * base, target);
    }
    bytes = imax(imax(40, (more >> 6) + 40), imin(C_MAX, (target + (100 << 3) + 32) >> 6));
    bytes = imin(bytes, C_MAX);
    more = 0;

    rc_start(&rc, buf, (uint32_t)bytes);
    totalBits = bytes * 8;
    rc_bit(&rc, 0, 15);          /* not silence */
    rc_bit(&rc, 0, 1);           /* no filter afterwards */
    rc_bit(&rc, sudden, 3);
    for (c = 0; c < 2; c++) /* a steady sound: rather the same strength as before than one that trembles */
        for (i = 0; i < CB; i++)
            if (fabsf(le[c][i] - e->old[c][i]) < 2)
                le[c][i] -= .25f * e->err[c][i];
    {   /* with the strengths of the packet before, or without them? What is shorter */
        BYTE tmp[C_MAX];
        Range r1 = rc;
        float old1[2][CB], err1[2][CB], decay = fmin2(16, .125f * (float)bytes);
        int bad1, bad0;
        memcpy(old1, e->old, sizeof old1);
        r1.buf = tmp;
        memcpy(tmp, buf, 16);
        bad1 = coarse_put(&r1, le, old1, err1, TRUE, decay);
        if (e->first) {
            rc = r1;
            rc.buf = buf;
            memcpy(buf, tmp, rc.offs);
            memcpy(e->old, old1, sizeof old1);
            memcpy(e->err, err1, sizeof err1);
        } else {
            Range r0 = rc;
            bad0 = coarse_put(&r0, le, e->old, e->err, FALSE, decay);
            if (bad1 < bad0 || (bad1 == bad0 && rc_tell8(&r1) < rc_tell8(&r0))) {
                rc = r1;
                rc.buf = buf;
                memcpy(buf, tmp, rc.offs);
                memcpy(e->old, old1, sizeof old1);
                memcpy(e->err, err1, sizeof err1);
            } else
                rc = r0;
        }
    }

    sel = tf_choose(x[chan], sudden, tf, imax(80, 20480 / bytes + 2), amount, weight);
    logp = sudden ? 2 : 4;
    left = totalBits;
    j = rc_tell(&rc) + logp + 1 <= left; /* room for sel */
    left -= j;
    for (curr = changed = i = 0; i < CB; i++) {
        if (rc_tell(&rc) + logp <= left) {
            rc_bit(&rc, tf[i] ^ curr, logp);
            curr = tf[i];
            changed |= curr;
        } else
            tf[i] = curr;
        logp = sudden ? 4 : 5;
    }
    if (j && k_tf[sudden][changed] != k_tf[sudden][2 + changed])
        rc_bit(&rc, sel, 1);
    else
        sel = 0;
    for (i = 0; i < CB; i++)
        tf[i] = k_tf[sudden][2 * sel + tf[i]];

    e->spread = sudden ? 2 : spread_choose(e, x, sweight);
    if (rc_tell(&rc) + 4 <= totalBits)
        rc_icdf(&rc, e->spread, k_spread, 5);
    else
        e->spread = 2;

    for (i = 0; i < CB; i++)
        cap[i] = (k_cap[i] + 64) * 2 * ((k_band[i + 1] - k_band[i]) << CLM) >> 2;
    for (logp = 6, used = rc_tell8(&rc), i = 0; i < CB; i++) {
        int w = 2 * (k_band[i + 1] - k_band[i]) << CLM, quanta = imin(w << 3, imax(6 << 3, w)), l = logp, n = 0;
        for (j = 0; used + (l << 3) < (totalBits << 3) - more && n < cap[i]; j++) {
            BOOL yes = j < boost[i];
            rc_bit(&rc, yes, l);
            used = rc_tell8(&rc);
            if (!yes)
                break;
            n += quanta;
            more += quanta;
            l = 1;
        }
        if (j)
            logp = imax(2, logp - 1);
        boost[i] = n;
    }
    if (used + (6 << 3) <= (totalBits << 3) - more)
        rc_icdf(&rc, trim, k_trim, 7);
    else
        trim = 5;

    bits = (totalBits << 3) - rc_tell8(&rc) - 1;
    anti = sudden && bits >= (CLM + 2) << 3 ? 8 : 0;
    bits -= anti;
    coded = celt_bits(boost, cap, trim, &intensity, &dual, bits, &balance, pulses, fine, prio, &rc, e->coded, e->top);
    e->coded = e->coded ? imin(e->coded + 1, imax(e->coded - 1, coded)) : coded;

    for (i = 0; i < CB; i++) /* the strengths, finer */
        for (c = 0; fine[i] > 0 && c < 2; c++) {
            int frac = 1 << fine[i], q = imax(0, imin(frac - 1, (int)floorf((e->err[c][i] + .5f) * (float)frac)));
            float off = ((float)q + .5f) * (float)(1 << (14 - fine[i])) / 16384 - .5f;
            rc_raw(&rc, (uint32_t)q, fine[i]);
            e->old[c][i] += off;
            e->err[c][i] -= off;
        }

    b.rc = &rc;
    b.spread = e->spread;
    b.intensity = intensity;
    b.sudden = sudden;
    b.amp = (const float (*)[CB])amp;
    for (i = 0; i < CB; i++) {
        float *l = x[0] + (k_band[i] << CLM), *r = x[1] + (k_band[i] << CLM);
        int n = (k_band[i + 1] - k_band[i]) << CLM, tell = rc_tell8(&rc), bb = 0;
        if (i)
            balance -= tell;
        b.left = (totalBits << 3) - anti - tell - 1;
        if (i < coded)
            bb = imax(0, imin(16383, imin(b.left + 1, pulses[i] + sdiv(balance, imin(3, coded - i)))));
        b.band = i;
        b.tf = tf[i];
        if (dual && i == intensity)
            dual = 0;
        if (dual) {
            band_put(&b, l, n, bb / 2, sudden ? 8 : 1);
            band_put(&b, r, n, bb / 2, sudden ? 8 : 1);
        } else
            pair_put(&b, l, r, n, bb, sudden ? 8 : 1);
        balance += pulses[i] + tell;
    }
    if (anti)
        rc_raw(&rc, e->shortRow < 2, 1);
    left = totalBits - rc_tell(&rc);
    for (j = 0; j < 2; j++) /* what is left over: one more bit for some strengths */
        for (i = 0; i < CB && left >= 2; i++)
            for (c = 0; fine[i] < 8 && prio[i] == j && c < 2; c++, left--) {
                int q = e->err[c][i] >= 0;
                float off = ((float)q - .5f) * (float)(1 << (14 - fine[i] - 1)) / 16384;
                rc_raw(&rc, (uint32_t)q, 1);
                e->old[c][i] += off;
                e->err[c][i] -= off;
            }
    for (c = 0; c < 2; c++)
        for (i = 0; i < CB; i++)
            e->err[c][i] = fmax2(-.5f, fmin2(.5f, e->err[c][i]));
    e->shortRow = sudden ? e->shortRow + 1 : 0;
    e->first = 0;
    return rc_done(&rc) ? bytes + 1 : 0;
}
