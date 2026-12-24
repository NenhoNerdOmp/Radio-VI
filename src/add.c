/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * add.c - a music file of the player becomes a song of the station (included by radiovi.c).
 *
 * Windows reads the file (Media Foundation: MP3, M4A, FLAC, WAV, WMA...). Here it becomes 48 kHz stereo, loses the silence at
 * both ends, gets the loudness of the station and goes through the encoder (opus.c). The result is
 * RadioVI\added\Title - Artist.rvm; the player's own file is only read. All of it runs on the thread of jobs.c, with low
 * priority, while the game goes on.
 *
 * Everything of Windows that is only needed here is looked up when it is needed: a Windows without media features still has
 * the rest of the mod.
 */
#include "opus.c"
#include <xmmintrin.h>

#define RATE 48000
#define LOUDNESS (-14.0)  /* LUFS: about as loud as the songs of the station */
#define PEAK 0.89f        /* -1 dB */
#define SONG_BITS 160000.0
#define NAME_MAX_LETTERS 60

/* what the menu says when it does not work */
#define NO_READ "This file can't be read. Try MP3, M4A, FLAC or WAV."
#define NO_MEDIA "Windows can't read music files here (Media Feature Pack missing)."
#define NO_MEMORY "Not enough free memory right now."
#define NO_SHORT "This file is too short to be a song."
#define NO_WRITE "The song could not be saved on the disk."
#define NO_TWICE "This song is already on the list."
#define NO_NAME "The name needs letters or numbers."
#define NO_ROOM "The list is full."
#define STOPPED "Cancelled"

/* ---------------------------------------------------------------- the sound */
typedef struct {
    float *pcm;      /* left, right, left... at 48 kHz */
    uint32_t n, cap; /* pairs */
    BOOL cut;        /* the file goes on */
} Sound;

static void *big_new(size_t n) { return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
static void big_free(void *p)
{
    if (p)
        VirtualFree(p, 0, MEM_RELEASE);
}

/* from any rate to 48 kHz, in pieces: a windowed sinc, 256 places between two samples and a straight line between those */
#define PHASES 256
typedef struct {
    float *tab, *q;    /* the filter; source pairs that are still needed */
    int half, taps;    /* half = 0: nothing to change */
    uint32_t n, cap;
    double step, pos;
} Rate;

static double bessel0(double x)
{
    double s = 1, t = 1;
    int k;
    for (k = 1; k < 60; k++) {
        t *= x * x / (4.0 * k * k);
        s += t;
    }
    return s;
}

static void rate_free(Rate *r)
{
    big_free(r->tab);
    big_free(r->q);
    memset(r, 0, sizeof *r);
}

static BOOL rate_start(Rate *r, int from)
{
    double low = from > RATE ? (double)RATE / from : 1, cut = low * 0.945, whole = bessel0(9);
    int p, i;
    memset(r, 0, sizeof *r);
    if (from == RATE)
        return TRUE;
    if (from < 4000 || from > 400000)
        return FALSE;
    r->half = ((int)(40 / low) + 1) & ~1;
    r->taps = 2 * r->half; /* four at a time */
    r->step = (double)from / RATE;
    r->cap = 16384 + 2 * (uint32_t)r->taps;
    r->tab = big_new((size_t)(PHASES + 1) * r->taps * sizeof(float));
    r->q = big_new((size_t)r->cap * 2 * sizeof(float)); /* begins with silence */
    if (!r->tab || !r->q) {
        rate_free(r);
        return FALSE;
    }
    for (p = 0; p <= PHASES; p++)
        for (i = 0; i < r->taps; i++) {
            double t = i - (r->half - 1) - (double)p / PHASES, x = 3.14159265358979323846 * cut * t, k = t / r->half;
            r->tab[p * r->taps + i] = (float)(cut * (fabs(x) < 1e-9 ? 1 : sin(x) / x) * (fabs(k) < 1 ? bessel0(9 * sqrt(1 - k * k)) / whole : 0));
        }
    r->n = (uint32_t)r->half - 1;
    r->pos = r->half - 1;
    return TRUE;
}

static void sound_put(Sound *s, const float *p, uint32_t n)
{
    if (n > s->cap - s->n) {
        n = s->cap - s->n;
        s->cut = TRUE;
    }
    memcpy(s->pcm + 2 * (size_t)s->n, p, (size_t)n * 8);
    s->n += n;
}

static void rate_put(Rate *r, const float *p, uint32_t n, Sound *s)
{
    float row[2 * 40 * 9 + 8];
    if (!r->half) {
        sound_put(s, p, n);
        return;
    }
    while (n) {
        uint32_t m = n > 16384 ? 16384 : n, at, i, drop;
        memcpy(r->q + 2 * (size_t)r->n, p, (size_t)m * 8);
        r->n += m;
        p += 2 * (size_t)m;
        n -= m;
        while ((at = (uint32_t)r->pos) + (uint32_t)r->half < r->n) {
            double f = (r->pos - at) * PHASES;
            const float *a = r->tab + (int)f * r->taps, *b = a + r->taps, *q = r->q + 2 * (size_t)(at - (uint32_t)(r->half - 1));
            float u = (float)(f - (int)f), out[4];
            __m128 sum = _mm_setzero_ps(), sum2 = sum;
            for (i = 0; i < (uint32_t)r->taps; i++)
                row[i] = a[i] + (b[i] - a[i]) * u;
            for (i = 0; i < (uint32_t)r->taps; i += 4) {
                __m128 c = _mm_loadu_ps(row + i);
                sum = _mm_add_ps(sum, _mm_mul_ps(_mm_unpacklo_ps(c, c), _mm_loadu_ps(q + 2 * i)));
                sum2 = _mm_add_ps(sum2, _mm_mul_ps(_mm_unpackhi_ps(c, c), _mm_loadu_ps(q + 2 * i + 4)));
            }
            _mm_storeu_ps(out, _mm_add_ps(sum, sum2));
            out[0] += out[2];
            out[1] += out[3];
            sound_put(s, out, 1);
            if (s->cut)
                return;
            r->pos += r->step;
        }
        drop = at - (uint32_t)(r->half - 1);
        if (drop > r->n)
            drop = r->n;
        memmove(r->q, r->q + 2 * (size_t)drop, (size_t)(r->n - drop) * 8);
        r->n -= drop;
        r->pos -= drop;
    }
}

/* what still waits in the filter */
static void rate_end(Rate *r, Sound *s)
{
    static const float none[2 * 64];
    int left = r->half;
    for (; left > 0; left -= 64)
        rate_put(r, none, left > 64 ? 64 : (uint32_t)left, s);
}

/* how loud it is to the ear (ITU-R BS.1770, with both gates), in LUFS; -100 = silence */
static double loudness(const float *pcm, uint32_t n)
{
    static const double k[2][5] = {{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585},
                                   {1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621}};
    double z[2][2][2] = {{{0}}}, *step, sum = 0, gate, r = -100;
    uint32_t steps = n / 4800, i, j, used;
    int c, f, round;
    if (steps < 4 || !(step = HeapAlloc(GetProcessHeap(), 0, steps * sizeof *step)))
        return -100;
    for (i = 0; i < steps; i++) {
        for (sum = 0, j = i * 4800; j < (i + 1) * 4800; j++)
            for (c = 0; c < 2; c++) {
                double x = pcm[2 * (size_t)j + c];
                for (f = 0; f < 2; f++) {
                    double y = k[f][0] * x + z[c][f][0];
                    z[c][f][0] = k[f][1] * x - k[f][3] * y + z[c][f][1];
                    z[c][f][1] = k[f][2] * x - k[f][4] * y;
                    x = y;
                }
                sum += x * x;
            }
        step[i] = sum / 4800;
    }
    for (gate = pow(10, (-70 + 0.691) / 10), round = 0; round < 2; round++) {
        for (sum = 0, used = 0, i = 0; i + 4 <= steps; i++) {
            double e = (step[i] + step[i + 1] + step[i + 2] + step[i + 3]) / 4;
            if (e > gate) {
                sum += e;
                used++;
            }
        }
        if (!used)
            break;
        r = -0.691 + 10 * log10(sum / used);
        gate = sum / used / 10;
    }
    HeapFree(GetProcessHeap(), 0, step);
    return used ? r : -100;
}

/* silence at the end off, the loudness of the station, no peak too high; a song that is too long goes out softly */
static BOOL sound_finish(Sound *s)
{
    enum { BLOCK = 64 };
    uint32_t i, n = s->n, blocks;
    double l;
    float gain, *g, peak = 0, up = 1 - expf(-(float)BLOCK / (RATE * 0.12f)), in = 1 - expf(-(float)BLOCK / (RATE * 0.004f));
    if (!s->cut) {
        while (n && fabsf(s->pcm[2 * (size_t)n - 2]) < .001f && fabsf(s->pcm[2 * (size_t)n - 1]) < .001f)
            n--;
        s->n = n + RATE / 2 < s->n ? n + RATE / 2 : s->n;
        for (i = 0; i < RATE / 20 && i < s->n; i++) { /* no click at the end */
            s->pcm[2 * (size_t)(s->n - 1 - i)] *= (float)i / (RATE / 20);
            s->pcm[2 * (size_t)(s->n - 1 - i) + 1] *= (float)i / (RATE / 20);
        }
    } else
        for (i = 0; i < RATE * 6 && i < s->n; i++) {
            float v = .5f - .5f * cosf(3.14159265f * (float)i / (RATE * 6));
            s->pcm[2 * (size_t)(s->n - 1 - i)] *= v;
            s->pcm[2 * (size_t)(s->n - 1 - i) + 1] *= v;
        }
    l = loudness(s->pcm, s->n);
    if (l <= -60 || n < RATE * 5)
        return FALSE;
    l = LOUDNESS - l;
    gain = (float)pow(10, (l > 12 ? 12 : l) / 20);
    blocks = (s->n + BLOCK - 1) / BLOCK;
    g = big_new((blocks + 2) * sizeof *g); /* how much each block must be turned down */
    if (!g)
        return FALSE;
    for (i = 0; i <= blocks; i++)
        g[i] = 1;
    for (i = 0; i < s->n; i++) {
        float v = fmax2(fabsf(s->pcm[2 * (size_t)i]), fabsf(s->pcm[2 * (size_t)i + 1])) * gain;
        uint32_t b = i / BLOCK;
        peak = fmax2(peak, v);
        if (v > PEAK) { /* at the edges on both sides, so that the line between them is low enough */
            g[b] = fmin2(g[b], PEAK / v);
            g[b + 1] = fmin2(g[b + 1], PEAK / v);
        }
    }
    if (peak > PEAK) {
        for (i = 1; i <= blocks; i++) /* back up slowly, down quickly but before it is needed */
            g[i] = fmin2(g[i], g[i - 1] + (1 - g[i - 1]) * up);
        for (i = blocks; i-- > 0;)
            g[i] = fmin2(g[i], g[i + 1] + (1 - g[i + 1]) * in);
    }
    for (i = 0; i < s->n; i++) {
        uint32_t b = i / BLOCK;
        float v = gain * (g[b] + (g[b + 1] - g[b]) * (float)(i % BLOCK) / BLOCK);
        s->pcm[2 * (size_t)i] *= v;
        s->pcm[2 * (size_t)i + 1] *= v;
    }
    big_free(g);
    return TRUE;
}

/* ---------------------------------------------------------------- the file of the player */
static struct {
    int state; /* 0 = not tried, 1 = there, -1 = not */
    HRESULT(WINAPI *start)(ULONG, DWORD);
    HRESULT(WINAPI *stop)(void);
    HRESULT(WINAPI *type)(IMFMediaType **);
    HRESULT(WINAPI *open)(LPCWSTR, IMFAttributes *, IMFSourceReader **);
    HRESULT(WINAPI *coStart)(LPVOID, DWORD);
    void(WINAPI *coFree)(LPVOID);
    HRESULT(WINAPI *clear)(PROPVARIANT *);
    HRESULT(WINAPI *folder)(REFKNOWNFOLDERID, DWORD, HANDLE, PWSTR *);
    HRESULT(WINAPI *props)(PCWSTR, IBindCtx *, GETPROPERTYSTOREFLAGS, REFIID, void **);
} g_win;

static void *win_fn(const wchar_t *dll, const char *name)
{
    HMODULE m = LoadLibraryExW(dll, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return m ? (void *)GetProcAddress(m, name) : NULL;
}

static BOOL win_ready(void)
{
    if (!g_win.state) {
#define FN(field, dll, name) *(void **)&g_win.field = win_fn(dll, name)
        FN(coStart, L"ole32.dll", "CoInitializeEx");
        FN(coFree, L"ole32.dll", "CoTaskMemFree");
        FN(clear, L"ole32.dll", "PropVariantClear");
        FN(folder, L"shell32.dll", "SHGetKnownFolderPath");
        FN(props, L"shell32.dll", "SHGetPropertyStoreFromParsingName");
        FN(start, L"mfplat.dll", "MFStartup");
        FN(stop, L"mfplat.dll", "MFShutdown");
        FN(type, L"mfplat.dll", "MFCreateMediaType");
        FN(open, L"mfreadwrite.dll", "MFCreateSourceReaderFromURL");
#undef FN
        g_win.state = g_win.coStart && g_win.coFree && g_win.clear && g_win.start && g_win.stop && g_win.type && g_win.open ? 1 : -1;
        if (g_win.coStart)
            g_win.coStart(NULL, COINIT_MULTITHREADED); /* only the thread of jobs.c comes here */
    }
    return g_win.state > 0;
}

/* any number of channels -> left and right */
static void to_stereo(const float *in, uint32_t n, int ch, float *out)
{
    uint32_t i;
    for (i = 0; i < n; i++, in += ch) {
        float l = in[0], r = ch > 1 ? in[1] : in[0];
        if (ch == 3 || ch >= 5) {
            l += .707f * in[2];
            r += .707f * in[2];
        }
        if (ch == 4 || ch == 5) {
            l += .707f * in[ch - 2];
            r += .707f * in[ch - 1];
        } else if (ch >= 6) {
            l += .707f * in[4];
            r += .707f * in[5];
        }
        if (ch >= 8) {
            l += .707f * in[6];
            r += .707f * in[7];
        }
        out[2 * i] = l;
        out[2 * i + 1] = r;
    }
}

static BOOL reader_format(IMFSourceReader *r, UINT32 *ch, UINT32 *hz)
{
    IMFMediaType *t = NULL;
    BOOL ok = SUCCEEDED(IMFSourceReader_GetCurrentMediaType(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &t)) &&
              SUCCEEDED(IMFMediaType_GetUINT32(t, &MF_MT_AUDIO_NUM_CHANNELS, ch)) &&
              SUCCEEDED(IMFMediaType_GetUINT32(t, &MF_MT_AUDIO_SAMPLES_PER_SECOND, hz)) && *ch >= 1 && *ch <= 32;
    if (t)
        IMFMediaType_Release(t);
    return ok;
}

/* ---- Opus in an Ogg file (.opus, some .ogg): Windows can decode it but does not open the box. The packets go into a box it
   opens, a small WebM file in the folder for temporary files */
typedef struct { BYTE *p; size_t n, cap; } Box;
static void box_put(Box *b, const void *p, size_t n)
{
    if (b->n + n <= b->cap)
        memcpy(b->p + b->n, p, n);
    b->n += n;
}
static void box_id(Box *b, uint32_t id)
{
    BYTE t[4] = {(BYTE)(id >> 24), (BYTE)(id >> 16), (BYTE)(id >> 8), (BYTE)id};
    int k = id >> 24 ? 0 : id >> 16 ? 1 : id >> 8 ? 2 : 3;
    box_put(b, t + k, (size_t)(4 - k));
}
static void box_bytes(Box *b, uint32_t id, const void *p, uint32_t n)
{
    BYTE t[4] = {(BYTE)(0x10 | n >> 24), (BYTE)(n >> 16), (BYTE)(n >> 8), (BYTE)n};
    box_id(b, id);
    box_put(b, t, 4);
    box_put(b, p, n);
}
static void box_num(Box *b, uint32_t id, uint32_t v)
{
    BYTE t[4] = {(BYTE)(v >> 24), (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v};
    box_bytes(b, id, t, 4);
}
/* how long an Opus packet is, in samples at 48 kHz */
static uint32_t opus_length(const BYTE *p, uint32_t n)
{
    static const uint16_t k_silk[4] = {480, 960, 1920, 2880};
    uint32_t t = p[0] >> 3, one = t < 12 ? k_silk[t & 3] : t < 16 ? (t & 1 ? 960u : 480u) : 120u << (t & 3);
    return one * ((p[0] & 3) == 0 ? 1u : (p[0] & 3) < 3 ? 2u : n > 1 ? (uint32_t)p[1] & 63 : 1u);
}

static BOOL ogg_to_webm(const wchar_t *in, const wchar_t *out)
{
    DWORD size = 0, w = 0;
    BYTE *f = whole_file(in, &size, 256u * 1024 * 1024), *pkt = NULL, head[80], block[4 + 4];
    Box b = {NULL, 0, 0}, parts = {head, 0, sizeof head}, track, group;
    uint32_t o = 0, serial = 0, have = 0, at = 0, start = 0, n, i;
    int stage = 0; /* 0 = looking for OpusHead, 1 = the next one is OpusTags, 2 = sound */
    BOOL ok = FALSE;
    HANDLE h;
    static const BYTE k_open[] = {0x1A, 0x45, 0xDF, 0xA3, 0x9F, 0x42, 0x86, 0x81, 1, 0x42, 0xF7, 0x81, 1, 0x42, 0xF2, 0x81, 4, 0x42, 0xF3, 0x81, 8, 0x42, 0x82, 0x84,
                                  'w', 'e', 'b', 'm', 0x42, 0x87, 0x81, 4, 0x42, 0x85, 0x81, 2, 0x18, 0x53, 0x80, 0x67, 1, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    if (!f || size < 60) {
        big_free(f);
        return FALSE;
    }
    b.cap = (size_t)size + size / 2 + 65536;
    b.p = big_new(b.cap);
    pkt = big_new(65536);
    group.cap = 1024 * 1024;
    group.p = big_new(group.cap);
    group.n = 0;
    while (b.p && pkt && group.p && o + 27 <= size && !memcmp(f + o, "OggS", 4)) {
        uint32_t segs = f[o + 26], d = o + 27 + segs, who;
        memcpy(&who, f + o + 14, 4);
        for (i = 0; i < segs && d <= size; i++) {
            n = f[o + 27 + i];
            if (d + n > size)
                break;
            if (!stage ? (i || memcmp(f + d, "OpusHead", 8) || n < 19) : who != serial) { /* another stream in the same file */
                d += n;
                continue;
            }
            if (have + n <= 65536)
                memcpy(pkt + have, f + d, n);
            have += n;
            d += n;
            if (n == 255)
                continue;
            if (!stage) {
                BYTE audio[32], tr[600];
                Box a = {audio, 0, sizeof audio};
                static const BYTE k_hz[4] = {0x47, 0x3B, 0x80, 0}; /* 48000 as a float */
                uint32_t last = size - 27;
                uint64_t end;
                union { float f; uint32_t u; } ms;
                BYTE dur[4];
                serial = who;
                stage = 1;
                box_put(&b, k_open, sizeof k_open);
                parts.n = 0;
                box_num(&parts, 0x2AD7B1, 1000000);
                box_bytes(&parts, 0x4D80, "RVI", 3);
                box_bytes(&parts, 0x5741, "RVI", 3);
                while (last && memcmp(f + last, "OggS", 4)) /* the last page says how long it is */
                    last--;
                memcpy(&end, f + last + 6, 8);
                ms.f = end < 48000ull * 86400 ? (float)end / 48 : 0;
                for (n = 0; n < 4; n++)
                    dur[n] = (BYTE)(ms.u >> (24 - 8 * n));
                n = 0;
                box_bytes(&parts, 0x4489, dur, 4);
                box_bytes(&b, 0x1549A966, head, (uint32_t)parts.n);
                box_bytes(&a, 0xB5, k_hz, 4);
                box_num(&a, 0x9F, pkt[9]);
                track.p = tr;
                track.n = 0;
                track.cap = sizeof tr;
                box_num(&track, 0xD7, 1);
                box_num(&track, 0x73C5, 1);
                box_num(&track, 0x83, 2);
                box_bytes(&track, 0x86, "A_OPUS", 6);
                box_bytes(&track, 0x63A2, pkt, have < 300 ? have : 300);
                box_num(&track, 0x56BB, 80000000);
                box_bytes(&track, 0xE1, audio, (uint32_t)a.n);
                if (track.n > sizeof tr)
                    break;
                {
                    BYTE all[620];
                    Box one = {all, 0, sizeof all};
                    box_bytes(&one, 0xAE, tr, (uint32_t)track.n);
                    box_bytes(&b, 0x1654AE6B, all, (uint32_t)one.n);
                }
            } else if (stage == 1)
                stage = 2;
            else if (have && have <= 65536) {
                if (group.n + have + 64 > group.cap || (at - start) / 48 > 2000) {
                    box_bytes(&b, 0x1F43B675, group.p, (uint32_t)group.n);
                    group.n = 0;
                }
                if (!group.n) {
                    start = at;
                    box_num(&group, 0xE7, at / 48);
                }
                block[0] = (BYTE)(0x10 | (have + 4) >> 24);
                block[1] = (BYTE)((have + 4) >> 16);
                block[2] = (BYTE)((have + 4) >> 8);
                block[3] = (BYTE)(have + 4);
                block[4] = 0x81;
                block[5] = (BYTE)(((at / 48) - (start / 48)) >> 8);
                block[6] = (BYTE)((at / 48) - (start / 48));
                block[7] = 0x80;
                box_id(&group, 0xA3);
                box_put(&group, block, 8);
                box_put(&group, pkt, have);
                at += opus_length(pkt, have);
            }
            have = 0;
        }
        o = d;
    }
    if (stage == 2 && group.n && at) {
        box_bytes(&b, 0x1F43B675, group.p, (uint32_t)group.n);
        h = b.n <= b.cap ? CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL) : INVALID_HANDLE_VALUE;
        if (h != INVALID_HANDLE_VALUE) {
            ok = WriteFile(h, b.p, (DWORD)b.n, &w, NULL) && w == b.n;
            CloseHandle(h);
        }
    }
    big_free(f);
    big_free(b.p);
    big_free(pkt);
    big_free(group.p);
    return ok;
}

static wchar_t g_tempMusic[MAX_PATH + 40]; /* the WebM file of the reader that is open now */
static void reader_close(IMFSourceReader *r)
{
    if (r)
        IMFSourceReader_Release(r);
    if (g_tempMusic[0])
        DeleteFileW(g_tempMusic);
    g_tempMusic[0] = 0;
}

/* the reader of a music file, set to give floats; NULL = it cannot be read */
static IMFSourceReader *reader_open(const wchar_t *path, double *secs)
{
    IMFSourceReader *r = NULL;
    IMFMediaType *t = NULL;
    PROPVARIANT v;
    BOOL ok;
    if (FAILED(g_win.open(path, NULL, &r)) || !r) {
        wchar_t dir[MAX_PATH + 1];
        if (!GetTempPathW(MAX_PATH, dir))
            return NULL;
        _snwprintf(g_tempMusic, MAX_PATH + 39, L"%lsRadioVI-%lu.webm", dir, GetCurrentProcessId());
        r = NULL;
        if (!ogg_to_webm(path, g_tempMusic) || FAILED(g_win.open(g_tempMusic, NULL, &r)) || !r) {
            reader_close(NULL);
            return NULL;
        }
    }
    ok = SUCCEEDED(IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE)) &&
         SUCCEEDED(IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE)) && SUCCEEDED(g_win.type(&t)) &&
         SUCCEEDED(IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio)) &&
         SUCCEEDED(IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, &MFAudioFormat_Float)) &&
         SUCCEEDED(IMFSourceReader_SetCurrentMediaType(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, t));
    if (t)
        IMFMediaType_Release(t);
    if (!ok) {
        reader_close(r);
        return NULL;
    }
    memset(&v, 0, sizeof v);
    *secs = 0;
    if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(r, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION, &v)) && v.vt == VT_UI8)
        *secs = (double)v.uhVal.QuadPart / 1e7;
    g_win.clear(&v);
    return r;
}

static const char *sound_read(IMFSourceReader *r, double secs, Sound *s, volatile LONG *percent, volatile LONG *cancel)
{
    static float two[2 * 4096];
    UINT32 ch = 0, hz = 0, ch2, hz2;
    Rate rate;
    const char *bad = NULL;
    BOOL began = FALSE;
    int empty = 0;
    if (!reader_format(r, &ch, &hz) || !rate_start(&rate, (int)hz))
        return NO_READ;
    while (!bad && !s->cut) {
        IMFSample *sample = NULL;
        IMFMediaBuffer *buf = NULL;
        DWORD flags = 0, bytes = 0;
        BYTE *p = NULL;
        HRESULT hr = IMFSourceReader_ReadSample(r, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, NULL, &flags, NULL, &sample);
        if (*cancel)
            bad = STOPPED;
        else if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR))
            bad = s->n > RATE * 5 ? "" : NO_READ; /* broken near the end: what was read is still a song */
        else if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            if (!reader_format(r, &ch2, &hz2))
                bad = NO_READ;
            else {
                if (hz2 != hz) {
                    rate_end(&rate, s);
                    rate_free(&rate);
                    if (!rate_start(&rate, (int)hz2))
                        bad = NO_READ;
                }
                ch = ch2;
                hz = hz2;
            }
        }
        if (!bad && sample && SUCCEEDED(IMFSample_ConvertToContiguousBuffer(sample, &buf)) && SUCCEEDED(IMFMediaBuffer_Lock(buf, &p, NULL, &bytes))) {
            uint32_t n = bytes / (4 * ch), at = 0, i, m;
            for (; at < n && !s->cut; at += m) {
                m = n - at > 4096 ? 4096 : n - at;
                to_stereo((const float *)p + (size_t)at * ch, m, (int)ch, two);
                for (i = 0; i < 2 * m; i++) /* broken files can hold anything */
                    if (!(two[i] > -8 && two[i] < 8))
                        two[i] = 0;
                i = 0;
                if (!began) { /* the silence before the song */
                    while (i < m && fabsf(two[2 * i]) < .002f && fabsf(two[2 * i + 1]) < .002f)
                        i++;
                    if (i == m)
                        continue;
                    began = TRUE;
                    i = i > 512 ? i - 512 : 0;
                }
                rate_put(&rate, two + 2 * i, m - i, s);
            }
            IMFMediaBuffer_Unlock(buf);
            empty = 0;
        } else if (++empty > 2000)
            bad = NO_READ;
        if (buf)
            IMFMediaBuffer_Release(buf);
        if (sample)
            IMFSample_Release(sample);
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
        if (secs > 1)
            *percent = (LONG)fmin2(55, 55 * (float)(s->n / (double)RATE / (secs < s->cap / (double)RATE ? secs : s->cap / (double)RATE)));
    }
    if (!bad || !*bad)
        rate_end(&rate, s);
    rate_free(&rate);
    return bad && *bad ? bad : NULL;
}

/* ---------------------------------------------------------------- the file of the mod */
/* RadioVI\added\Title - Artist.rvm, without what a file name cannot hold; a second one with the same name gets a number */
static void added_path(wchar_t *out, const wchar_t *title, const wchar_t *by)
{
    wchar_t name[140];
    int i, k, room = MAX_PATH - 12 - (int)wcslen(g_appDir) - 8;
    _snwprintf(out, MAX_PATH - 1, L"%ls\\added", g_appDir);
    CreateDirectoryW(out, NULL);
    _snwprintf(name, 139, L"%ls - %ls", title, by);
    name[room < 20 ? 20 : room > 139 ? 139 : room] = 0;
    for (i = 0; name[i]; i++)
        if (name[i] < 32 || wcschr(L"<>:\"/\\|?*", name[i]))
            name[i] = '_';
    while (i > 0 && (name[i - 1] == ' ' || name[i - 1] == '.'))
        name[--i] = 0;
    for (k = 1; k < 100; k++) {
        if (k == 1)
            _snwprintf(out, MAX_PATH - 1, L"%ls\\added\\%ls.rvm", g_appDir, name);
        else
            _snwprintf(out, MAX_PATH - 1, L"%ls\\added\\%ls (%d).rvm", g_appDir, name, k);
        out[MAX_PATH - 1] = 0;
        if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES)
            break;
    }
}

/* packets: each with its length in front. The file appears under its name only when it is complete */
static BOOL rvm_write(const wchar_t *path, const wchar_t *title, const wchar_t *by, uint32_t n, const BYTE *packets, uint32_t bytes)
{
    char *t = keep_utf8(title), *b = keep_utf8(by);
    wchar_t tmp[MAX_PATH + 8];
    uint32_t h[8] = {RVM2, 1, 2, n, 0, bytes, 0, 0};
    DWORD w[4] = {0};
    BOOL ok = FALSE;
    HANDLE f;
    _snwprintf(tmp, MAX_PATH + 7, L"%ls.new", path);
    tmp[MAX_PATH + 7] = 0;
    if (t && b && (f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL)) != INVALID_HANDLE_VALUE) {
        DWORD lt = (DWORD)strlen(t) + 1, lb = (DWORD)strlen(b) + 1;
        h[4] = lt + lb;
        h[6] = (uint32_t)fingerprint(packets, bytes);
        ok = WriteFile(f, h, 32, &w[0], NULL) && WriteFile(f, t, lt, &w[1], NULL) && WriteFile(f, b, lb, &w[2], NULL) &&
             WriteFile(f, packets, bytes, &w[3], NULL) && w[0] + w[1] + w[2] + w[3] == 32 + lt + lb + bytes;
        CloseHandle(f);
        ok = ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
        if (!ok)
            DeleteFileW(tmp);
    }
    if (t)
        HeapFree(GetProcessHeap(), 0, t);
    if (b)
        HeapFree(GetProcessHeap(), 0, b);
    return ok;
}

/* ---------------------------------------------------------------- a new song of the list */
/* what was typed or read: no line breaks, no double spaces, nothing at the ends, not too long */
static void name_clean(wchar_t *s)
{
    int i, k = 0;
    for (i = 0; s[i]; i++) {
        wchar_t c = s[i] < 32 || s[i] == 0xA0 || s[i] == 0x7F ? ' ' : s[i];
        if (c == ' ' && (!k || s[k - 1] == ' '))
            continue;
        if (k >= NAME_MAX_LETTERS)
            break;
        s[k++] = c;
    }
    if (k && s[k - 1] >= 0xD800 && s[k - 1] < 0xDC00) /* half of a letter */
        k--;
    while (k && s[k - 1] == ' ')
        k--;
    s[k] = 0;
}

/* may a song have this name? except: the song that is being renamed, or -1 */
static const char *name_allowed(const wchar_t *title, const wchar_t *by, int except)
{
    wchar_t t[2 * NAME_MAX_LETTERS + 8];
    char *label, bare[600];
    const char *bad = NULL;
    int i;
    _snwprintf(t, 2 * NAME_MAX_LETTERS + 7, L"%ls - %ls", title, by);
    t[2 * NAME_MAX_LETTERS + 7] = 0;
    if (!(label = keep_utf8(t)))
        return NO_MEMORY;
    plain(label, 9999, bare, sizeof bare);
    if (!title[0] || !by[0] || !bare[0])
        bad = NO_NAME;
    else if ((i = song_by_name(label, 9999)) >= 0 && i != except)
        bad = NO_TWICE;
    HeapFree(GetProcessHeap(), 0, label);
    return bad;
}

/* its mark: always the same for the same name, and like no other mark or code */
static uint32_t own_mark(const char *label)
{
    uint32_t h = 2166136261u;
    int i;
    char bare[600];
    plain(label, 9999, bare, sizeof bare);
    for (i = 0; bare[i]; i++)
        h = (h ^ (BYTE)bare[i]) * 16777619u;
    for (;; h = h * 16777619u + 1) {
        if (!h || !~h || h == HOST_HASH || ~h == HOST_HASH)
            continue;
        for (i = 0; i < SONGS && g_song[i].hash != h && g_song[i].hash != ~h; i++)
            ;
        if (i == SONGS)
            return h;
    }
}

/* a file in RadioVI\added becomes a song; its number, or -1 */
static int own_new(const wchar_t *path, uint32_t packets, const wchar_t *title, const wchar_t *by)
{
    wchar_t up[NAME_MAX_LETTERS + 8];
    SongEnt e;
    const char *t, *a;
    int i;
    memset(&e, 0, sizeof e);
    e.own = e.added = 1;
    if (!song_texts(&e, title, by, NULL))
        return -1;
    e.hash = own_mark(e.label);
    wcsncpy(up, by, NAME_MAX_LETTERS + 7);
    up[NAME_MAX_LETTERS + 7] = 0;
    CharUpperBuffW(up, (DWORD)wcslen(up)); /* like the game writes its own on the screen */
    t = keep_utf8(title);
    a = keep_utf8(up);
    if (!t || !a || (i = song_put(&e)) < 0)
        return -1;
    own_set(g_song[i].own, path, packets, t, a);
    if (g_namesOn)
        name_add(g_song[i].own);
    g_cfgAgain = 1; /* the ini may already have a line for it */
    return i;
}

/* the songs that were added before: every file of RadioVI\added, the oldest first */
static void added_load(void)
{
    typedef struct { uint64_t when; wchar_t name[160]; } Found;
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW d;
    Found *f = big_new(OWN_MAX * sizeof *f), swap;
    HANDLE h;
    int n = 0, i, k, there = 0;
    if (!f)
        return;
    _snwprintf(p, MAX_PATH - 1, L"%ls\\added\\*.rvm", g_appDir);
    p[MAX_PATH - 1] = 0;
    h = FindFirstFileW(p, &d);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            size_t l = wcslen(d.cFileName);
            if (n < OWN_MAX && l < 160 && l > 4 && !_wcsicmp(d.cFileName + l - 4, L".rvm")) {
                f[n].when = (uint64_t)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime;
                wcscpy(f[n++].name, d.cFileName);
            }
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    for (i = 1; i < n; i++)
        for (k = i; k > 0 && f[k - 1].when > f[k].when; k--) {
            swap = f[k];
            f[k] = f[k - 1];
            f[k - 1] = swap;
        }
    for (i = 0; i < n; i++) {
        BYTE head[32 + 4096 + 1];
        wchar_t title[600], by[600];
        uint32_t packets = 0, text = 0, start;
        DWORD got = 0, size;
        const char *bad = "the file is not understood";
        _snwprintf(p, MAX_PATH - 1, L"%ls\\added\\%ls", g_appDir, f[i].name);
        p[MAX_PATH - 1] = 0;
        h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        size = GetFileSize(h, NULL);
        if (ReadFile(h, head, sizeof head - 1, &got, NULL) && rvm_head(head, got, size, &packets, &text, &start) && text && start <= got &&
            g_hFirst + packets <= g_hTotal) {
            const char *a = (const char *)head + 32, *b;
            head[start] = 0;
            b = a + strlen(a) + 1;
            if (b < (const char *)head + start) {
                wide(a, strlen(a) > 590 ? 590 : strlen(a), title, 600);
                wide(b, strlen(b) > 590 ? 590 : strlen(b), by, 600);
                name_clean(title);
                name_clean(by);
                if (!(bad = name_allowed(title, by, -1)) && own_new(p, packets, title, by) < 0)
                    bad = NO_ROOM;
            }
        }
        CloseHandle(h);
        if (bad)
            splog("added: a file is left out: %s", bad);
        else
            there++;
    }
    if (n)
        splog("added: %d of %d songs of the player are there", there, n);
    big_free(f);
}

/* ---------------------------------------------------------------- the whole way */
/* path = the player's file. The number of the new song, or -1 and why */
static int song_add(const wchar_t *path, const wchar_t *title, const wchar_t *by, volatile LONG *percent, volatile LONG *cancel, const char **why)
{
    IMFSourceReader *r;
    Sound s;
    Celt *e = NULL;
    BYTE *out = NULL;
    float *pcm;
    double secs = 0;
    uint32_t packets, i, bytes = 0;
    wchar_t to[MAX_PATH];
    LARGE_INTEGER t0, t1, f;
    int song = -1;
    *percent = 0;
    memset(&s, 0, sizeof s);
    if ((*why = name_allowed(title, by, -1)) != NULL)
        return -1;
    *why = NO_MEDIA;
    if (!win_ready() || FAILED(g_win.start(MF_VERSION, MFSTARTUP_NOSOCKET)))
        return -1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    s.cap = (g_hTotal - g_hFirst) * CN;
    s.pcm = big_new((size_t)s.cap * 8);
    out = big_new((size_t)(g_hTotal - g_hFirst + 1) * (C_MAX + 3));
    e = big_new(sizeof *e);
    *why = NO_MEMORY;
    if (s.pcm && out && e) {
        *why = NO_READ;
        if ((r = reader_open(path, &secs)) != NULL) {
            *why = sound_read(r, secs, &s, percent, cancel);
            reader_close(r);
            if (!*why && !sound_finish(&s))
                *why = NO_SHORT;
        }
    }
    g_win.stop();
    if (!*why) {
        celt_start();
        celt_reset(e, SONG_BITS);
        packets = (s.n + CN - 1) / CN;
        if (packets > g_hTotal - g_hFirst)
            packets = g_hTotal - g_hFirst;
        for (i = 0; i < packets && !*why; i++) {
            float last[2 * CN] = {0};
            uint16_t len;
            pcm = s.pcm + 2 * (size_t)i * CN;
            if ((i + 1) * CN > s.n) {
                memcpy(last, pcm, (size_t)(s.n - i * CN) * 8);
                pcm = last;
            }
            len = (uint16_t)celt_packet(e, pcm, out + bytes + 2);
            if (!len) { /* never seen; a hundredth of a second of silence is better than no song */
                memcpy(out + bytes + 2, k_silence + 2, 3);
                len = 3;
            }
            memcpy(out + bytes, &len, 2);
            bytes += 2u + len;
            if (!(i & 63)) {
                *percent = (LONG)(56 + 43 * i / packets);
                if (*cancel)
                    *why = STOPPED;
            }
        }
        if (!*why) {
            added_path(to, title, by);
            if (!rvm_write(to, title, by, packets, out, bytes))
                *why = NO_WRITE;
            else if ((song = own_new(to, packets, title, by)) < 0) {
                *why = NO_ROOM;
                DeleteFileW(to);
            } else {
                QueryPerformanceCounter(&t1);
                *percent = 100;
                splog("added: %s, %.1f s%s, %.1f MB, ready in %.1f s", g_song[song].label, packets * 0.02, s.cut ? " (cut: the file is longer)" : "",
                      bytes / 1048576.0, (double)(t1.QuadPart - t0.QuadPart) / (double)f.QuadPart);
            }
        }
    }
    if (*why)
        splog("added: nothing: %s", *why);
    big_free(s.pcm);
    big_free(out);
    big_free(e);
    return song;
}

/* takes an added song out of the list. If it is on the air, it is in memory and plays to its end */
static void song_out(int i, const char *how)
{
    g_song[i].gone = 1;
    ask_drop(i);
    splog("added: %s %s", g_song[i].label, how);
}

/* the same, and its file off the disk; the player's own music file is not touched */
static void song_remove(int i)
{
    if (!g_song[i].added || g_song[i].gone)
        return;
    song_out(i, "was taken out");
    if (g_own[g_song[i].own - 1].path)
        DeleteFileW(g_own[g_song[i].own - 1].path);
}

/*
 * A file of RadioVI\added may also be deleted by hand while the game is open: its song leaves the list as well. Called once a
 * second, for some of the files at a time. It is believed the second time: a file that is being replaced is away for a moment.
 */
static volatile LONG g_listGen; /* counts the songs that went this way, for the menu */

static BOOL file_missing(const wchar_t *path)
{
    DWORD why;
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        return FALSE;
    why = GetLastError();
    return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND;
}

static void added_look(void)
{
    static BYTE missing[OWN_MAX];
    static int at;
    int n, owns = g_owns;
    for (n = 0; n < owns && n < 50; n++) {
        int k = at = (at + 1) % owns, i = g_ownSong[k];
        if (!g_song[i].added || g_song[i].gone || !g_own[k].path || !file_missing(g_own[k].path))
            missing[k] = 0;
        else if (++missing[k] > 1) {
            song_out(i, "has no file any more: out of the list");
            InterlockedIncrement(&g_listGen);
        }
    }
}

/* the same sound under another name: a new song, and the old one goes. The new number, or -1 and why */
static int song_rename(int i, const wchar_t *title, const wchar_t *by, const char **why)
{
    const wchar_t *from = g_own[g_song[i].own - 1].path;
    wchar_t to[MAX_PATH];
    uint32_t *at = NULL, n = 0, start = 0, h[8];
    const char *said = NULL;
    BYTE *a;
    int song = -1;
    if ((*why = name_allowed(title, by, i)) != NULL)
        return -1;
    *why = NO_WRITE;
    if (!g_song[i].added || g_song[i].gone || !from || (a = rvm_read(from, &at, &n, &start, &said)) == NULL)
        return -1;
    memcpy(h, a, sizeof h);
    added_path(to, title, by);
    if (rvm_write(to, title, by, n, a + start, h[5])) {
        song = own_new(to, n, title, by);
        if (song < 0) {
            *why = NO_ROOM;
            DeleteFileW(to);
        } else {
            *why = NULL;
            splog("added: %s is now %s", g_song[i].label, g_song[song].label);
            ask_move(i, song);
            song_remove(i);
        }
    }
    HeapFree(GetProcessHeap(), 0, at);
    VirtualFree(a, 0, MEM_RELEASE);
    return song;
}
