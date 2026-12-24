/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * celt_tables.c - the program that made celt_tables.h. It is not part of the mod, and is not needed to build it.
 *
 * It works out the tables of the CELT part of Opus (RFC 6716) that the encoder in opus.c needs. To be sure that they are right,
 * it looks for each of them in a program that has a finished Opus decoder (ffmpeg.exe) and writes the file only if all are there.
 *
 * usage: celt_tables <ffmpeg.exe> <celt_tables.h>
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char u8;
static const int16_t eb[22] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 34, 40, 48, 60, 78, 100};
static const u8 logN[21] = {0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 8, 16, 16, 16, 21, 21, 24, 29, 34, 36};
static const u8 alloc[11][21] = {
    {0},
    {90, 80, 75, 69, 63, 56, 49, 40, 34, 29, 20, 18, 10, 0, 0, 0, 0, 0, 0, 0, 0},
    {110, 100, 90, 84, 78, 71, 65, 58, 51, 45, 39, 32, 26, 20, 12, 0, 0, 0, 0, 0, 0},
    {118, 110, 103, 93, 86, 80, 75, 70, 65, 59, 53, 47, 40, 31, 23, 15, 4, 0, 0, 0, 0},
    {126, 119, 112, 104, 95, 89, 83, 78, 72, 66, 60, 54, 47, 39, 32, 25, 17, 12, 1, 0, 0},
    {134, 127, 120, 114, 103, 97, 91, 85, 78, 72, 66, 60, 54, 47, 41, 35, 29, 23, 16, 10, 1},
    {144, 137, 130, 124, 113, 107, 101, 95, 88, 82, 76, 70, 64, 57, 51, 45, 39, 33, 26, 15, 1},
    {152, 145, 138, 132, 123, 117, 111, 105, 98, 92, 86, 80, 74, 67, 61, 55, 49, 43, 36, 20, 1},
    {162, 155, 148, 142, 133, 127, 121, 115, 108, 102, 96, 90, 84, 77, 71, 65, 59, 53, 46, 30, 1},
    {172, 165, 158, 152, 143, 137, 131, 125, 118, 112, 106, 100, 94, 87, 81, 75, 69, 63, 56, 45, 20},
    {200, 200, 200, 200, 200, 200, 200, 200, 198, 193, 188, 183, 178, 173, 168, 163, 158, 153, 148, 129, 104},
};
static const u8 prob[2][42] = { /* 20 ms: with the frame before, without it */
    {42, 121, 96, 66, 108, 43, 111, 40, 117, 44, 123, 32, 120, 36, 119, 33, 127, 33, 134, 34, 139, 21, 147, 23, 152, 20, 158, 25,
     154, 26, 166, 21, 173, 16, 184, 13, 184, 10, 150, 13, 139, 15},
    {22, 178, 63, 114, 74, 82, 84, 83, 92, 82, 103, 62, 96, 72, 96, 67, 101, 73, 107, 72, 113, 55, 118, 52, 125, 52, 118, 52,
     117, 55, 135, 49, 137, 39, 157, 32, 145, 29, 97, 33, 77, 40}};
static const float means[25] = {6.4375f, 6.25f, 5.75f, 5.3125f, 5.0625f, 4.8125f, 4.5f, 4.375f, 4.875f, 4.6875f, 4.5625f, 4.4375f, 4.875f,
                                4.625f, 4.3125f, 4.5f, 4.375f, 4.625f, 4.75f, 4.4375f, 3.75f, 3.75f, 3.75f, 3.75f, 3.75f};
static const u8 frac24[24] = {0, 8, 13, 16, 19, 21, 23, 24, 26, 27, 28, 29, 30, 31, 32, 32, 33, 34, 34, 35, 36, 36, 37, 37};
static const u8 trim[11] = {126, 124, 119, 109, 87, 41, 19, 9, 4, 2, 0};

/* ---- the cost of k pulses in n places, in eighths of a bit; and what follows from it */
static double U[180][180];
static int pulses(int i) { return i < 8 ? i : (8 + (i & 7)) << ((i >> 3) - 1); }
static double V(int n, int k) { return U[n][k] + U[n][k + 1]; }
static int log2frac(uint32_t v, int frac) /* rounds up */
{
    int l = 32 - __builtin_clz(v);
    if (v & (v - 1)) {
        if (l > 16) v = ((v - 1) >> (l - 16)) + 1;
        else v <<= 16 - l;
        l = (l - 1) << frac;
        do {
            int b = (int)(v >> 16);
            l += b << frac;
            v = (v + (uint32_t)b) >> b;
            v = (v * v + 0x7FFF) >> 15;
        } while (frac-- > 0);
        return l + (v > 0x8000);
    }
    return (l - 1) << frac;
}
static int16_t idx[5][21];
static u8 bits[600], caps[4][2][21];
static int nbits;

static void work_out(void)
{
    static int en[100], ek[100], ei[100];
    int i, j, k, n, e = 0, c;
    for (n = 0; n < 180; n++)
        for (k = 0; k < 180; k++)
            U[n][k] = !n ? !k : !k ? 0 : U[n - 1][k] + U[n][k - 1] + U[n - 1][k - 1];
    for (i = 0; i <= 4; i++)
        for (j = 0; j < 21; j++) {
            int N = (eb[j + 1] - eb[j]) << i >> 1;
            idx[i][j] = -1;
            for (k = 0; k <= i; k++)
                for (n = 0; n < 21 && (k != i || n < j); n++)
                    if (N == (eb[n + 1] - eb[n]) << k >> 1) { idx[i][j] = idx[k][n]; break; }
            if (idx[i][j] == -1 && N) {
                for (k = 0; k < 40 && V(N, pulses(k + 1)) < 4294967296.0; k++) ;
                en[e] = N; ek[e] = k; idx[i][j] = (int16_t)nbits; ei[e++] = nbits;
                nbits += k + 1;
            }
        }
    for (i = 0; i < e; i++) {
        bits[ei[i]] = (u8)ek[i];
        for (j = 1; j <= ek[i]; j++) bits[ei[i] + j] = (u8)((en[i] == 1 ? 1 << 3 : log2frac((uint32_t)V(en[i], pulses(j)), 3)) - 1);
    }
    for (i = 0; i <= 3; i++)
        for (c = 1; c <= 2; c++)
            for (j = 0; j < 21; j++) {
                int N0 = eb[j + 1] - eb[j], m;
                if (N0 << i == 1) m = c * (1 + 8) << 3;
                else {
                    int lm = 0, N, off, ndof, qb, num, den;
                    const u8 *p;
                    if (N0 > 2) { N0 >>= 1; lm--; }
                    else if (N0 <= 1) { lm = i < 1 ? i : 1; N0 <<= lm; }
                    p = bits + idx[lm + 1][j];
                    m = p[p[0]] + 1;
                    N = N0;
                    for (k = 0; k < i - lm; k++) {
                        m <<= 1;
                        off = ((logN[j] + ((lm + k) * 8)) >> 1) - 4;
                        num = 459 * ((2 * N - 1) * off + m);
                        den = ((2 * N - 1) << 9) - 459;
                        qb = (num + (den >> 1)) / den; if (qb > 57) qb = 57;
                        m += qb;
                        N <<= 1;
                    }
                    if (c == 2) {
                        m <<= 1;
                        off = ((logN[j] + (i << 3)) >> 1) - (N == 2 ? 16 : 4);
                        ndof = 2 * N - 1 - (N == 2);
                        num = (N == 2 ? 512 : 487) * (m + ndof * off);
                        den = (ndof << 9) - (N == 2 ? 512 : 487);
                        qb = (num + (den >> 1)) / den; if (qb > (N == 2 ? 64 : 61)) qb = N == 2 ? 64 : 61;
                        m += qb;
                    }
                    ndof = c * N + (c == 2 && N > 2);
                    off = ((logN[j] + (i << 3)) >> 1) - 21;
                    if (N == 2) off += 1 << 3 >> 2;
                    num = m + ndof * off;
                    den = (ndof - 1) << 3;
                    qb = (num + (den >> 1)) / den; if (qb > 8) qb = 8;
                    m += c * qb << 3;
                }
                caps[i][c - 1][j] = (u8)(4 * m / (c * ((eb[j + 1] - eb[j]) << i)) - 64);
            }
}

/* ---- is it in the program? */
static u8 *g_f;
static size_t g_n;
static int g_miss;
static void look(const char *what, const void *p, size_t n)
{
    size_t i;
    int hits = 0;
    long first = -1;
    for (i = 0; i + n <= g_n; i++)
        if (g_f[i] == *(const u8 *)p && !memcmp(g_f + i, p, n)) { if (!hits++) first = (long)i; }
    printf("%-34s %4zu bytes: %s", what, n, hits ? "there" : "NOT FOUND");
    if (hits) printf(" (%d time(s), the first at %lX)", hits, first);
    printf("\n");
    g_miss += !hits;
}
static void out(FILE *f, const char *decl, const void *p, int n, int wide)
{
    int i;
    fprintf(f, "static const %s = {", decl);
    for (i = 0; i < n; i++) fprintf(f, "%s%d%s", i % 24 ? " " : "\n    ", wide ? ((const int16_t *)p)[i] : ((const u8 *)p)[i], i + 1 < n ? "," : "");
    fprintf(f, "\n};\n");
}

int main(int c, char **v)
{
    FILE *f;
    int i;
    if (c < 3 || !(f = fopen(v[1], "rb"))) return 2;
    _fseeki64(f, 0, SEEK_END);
    g_n = (size_t)_ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    g_f = malloc(g_n);
    if (!g_f || fread(g_f, 1, g_n, f) != g_n) return 2;
    fclose(f);
    work_out();
    look("edges of the bands", eb, sizeof eb);
    look("how the bits are shared out", alloc, sizeof alloc);
    look("energy, with the frame before", prob[0], 42);
    look("energy, without it", prob[1], 42);
    look("mean energy", means, sizeof means);
    look("where each part of the cache is", idx, sizeof idx);
    look("cache of the pulses", bits, (size_t)nbits);
    for (i = 0; i < 4; i++) { char t[40]; snprintf(t, 40, "most a band can use, size %d", i); look(t, caps[i], 42); }
    look("log2 in eighths", frac24, 24);
    look("slope", trim, 11);
    if (g_miss) { puts("something is missing: nothing was written"); return 1; }
    f = fopen(v[2], "wb");
    if (!f) return 2;
    fprintf(f, "/* SPDX-License-Identifier: BSD-3-Clause */\n/* celt_tables.h - made by celt_tables.c: tables of the CELT part of Opus, from RFC 6716 (see THIRD-PARTY.txt), for 20 ms at 48 kHz. */\n");
    out(f, "short k_band[22]", eb, 22, 1);
    out(f, "unsigned char k_logN[21]", logN, 21, 0);
    out(f, "unsigned char k_alloc[11 * 21]", alloc, 231, 0);
    out(f, "unsigned char k_energy[2 * 42]", prob, 84, 0);
    fprintf(f, "static const float k_mean[21] = {");
    for (i = 0; i < 21; i++) fprintf(f, "%s%gf%s", i ? " " : "", means[i], i < 20 ? "," : "};\n");
    out(f, "short k_cacheAt[5 * 21]", idx, 105, 1);
    { char t[60]; snprintf(t, 60, "unsigned char k_cache[%d]", nbits); out(f, t, bits, nbits, 0); }
    out(f, "unsigned char k_cap[21]", caps[3][1], 21, 0);
    out(f, "unsigned char k_logFrac[24]", frac24, 24, 0);
    fclose(f);
    puts("all of them are there; written");
    return 0;
}
