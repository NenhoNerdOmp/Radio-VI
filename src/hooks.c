/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Stremio VI contributors */
/*
 * hooks.c - redirects a few functions of the running process to our code (included by radiovi.c).
 * Same method as Stremio VI: only in memory, only where the code is exactly the expected one.
 */

/* fingerprint of a piece of code: FNV-1a, 64 bits. There is no code of the game in here, only such numbers to know it by */
static uint64_t code_print(const BYTE *p, int n)
{
    uint64_t h = 0xcbf29ce484222325ull;
    while (n-- > 0)
        h = (h ^ *p++) * 0x100000001b3ull;
    return h;
}

/* are the n bytes at this address the expected ones? */
static BOOL code_is(ULONG_PTR at, int n, uint64_t print)
{
    BYTE b[32];
    return n <= (int)sizeof b && rd(at, b, (SIZE_T)n) && code_print(b, n) == print;
}

/* ------------------------------------------------- memory close to the game */
#define STUBS_SIZE 0x10000
static BYTE *g_stubs;
static SIZE_T g_stubUsed;

/* free memory within reach of a 32-bit relative jump from the game's code */
static BYTE *alloc_near(ULONG_PTR target, ULONG_PTR imageSize, SIZE_T size)
{
    SYSTEM_INFO si;
    ULONG_PTR gran, p, lo, hi;
    GetSystemInfo(&si);
    gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    lo = target > 0x70000000ull + gran ? target - 0x70000000ull : gran;
    p = target & ~(gran - 1);
    while (p > lo + gran) {
        MEMORY_BASIC_INFORMATION mbi;
        p -= gran;
        if (!VirtualQuery((LPCVOID)p, &mbi, sizeof mbi))
            continue;
        if (mbi.State == MEM_FREE) {
            void *r = VirtualAlloc((LPVOID)p, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (r)
                return (BYTE *)r;
        } else if ((ULONG_PTR)mbi.AllocationBase && (ULONG_PTR)mbi.AllocationBase < p) {
            p = ((ULONG_PTR)mbi.AllocationBase + gran - 1) & ~(gran - 1);
        }
    }
    hi = target + 0x70000000ull;
    p = (target + imageSize + gran - 1) & ~(gran - 1);
    while (p < hi) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)p, &mbi, sizeof mbi))
            break;
        if (mbi.State == MEM_FREE) {
            void *r = VirtualAlloc((LPVOID)p, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (r)
                return (BYTE *)r;
            p += gran;
        } else {
            ULONG_PTR end = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;
            p = (end + gran - 1) & ~(gran - 1);
        }
    }
    return NULL;
}

static BOOL stubs_ready(ULONG_PTR game, ULONG_PTR imageSize)
{
    if (!g_stubs)
        g_stubs = alloc_near(game, imageSize, STUBS_SIZE);
    return g_stubs != NULL;
}

static BYTE *stub_take(SIZE_T n)
{
    BYTE *p;
    if (!g_stubs || g_stubUsed + n > STUBS_SIZE)
        return NULL;
    p = g_stubs + g_stubUsed;
    g_stubUsed += (n + 15) & ~(SIZE_T)15;
    return p;
}

/* FF 25 00000000 <address>: a 14-byte absolute jump */
static BYTE *stub_absjmp(const void *to)
{
    BYTE *s = stub_take(14);
    ULONG_PTR a = (ULONG_PTR)to;
    if (!s)
        return NULL;
    s[0] = 0xFF;
    s[1] = 0x25;
    memset(s + 2, 0, 4);
    memcpy(s + 6, &a, 8);
    return s;
}

static BOOL rel32_to(ULONG_PTR nextIp, ULONG_PTR to, LONG *out)
{
    LONG_PTR d = (LONG_PTR)to - (LONG_PTR)nextIp;
    if (d < -(LONG_PTR)0x7FFFFFF0 || d > (LONG_PTR)0x7FFFFFF0)
        return FALSE;
    *out = (LONG)d;
    return TRUE;
}

static BOOL make_writable(ULONG_PTR a, SIZE_T n, DWORD *old)
{
    if (VirtualProtect((LPVOID)a, n, PAGE_EXECUTE_READWRITE, old))
        return TRUE;
    return VirtualProtect((LPVOID)a, n, PAGE_EXECUTE_WRITECOPY, old);
}

/* Hook on a "call rel32": only the destination of the call changes (4 bytes, one atomic write). If
   another mod already changed it, its function becomes "the original". */
static BOOL hook_call(ULONG_PTR site, ULONG_PTR expectTarget, const void *fn, void **orig, const char *what)
{
    BYTE cur[5], probe[4], *j;
    LONG rel, nrel;
    DWORD old;
    ULONG_PTR to;
    if (!rd(site, cur, 5) || cur[0] != 0xE8) {
        splog("hook %s: there is no call at the expected place; off", what);
        return FALSE;
    }
    memcpy(&rel, cur + 1, 4);
    to = site + 5 + (ULONG_PTR)(LONG_PTR)rel;
    if (to != expectTarget) {
        if (!rd(to, probe, 4)) {
            splog("hook %s: the call goes somewhere else; off", what);
            return FALSE;
        }
        splog("hook %s: another mod is already there (%p); it runs after this one", what, (void *)to);
    }
    j = stub_absjmp(fn);
    if (!j || !rel32_to(site + 5, (ULONG_PTR)j, &nrel)) {
        splog("hook %s: no memory close to the game; off", what);
        return FALSE;
    }
    FlushInstructionCache(GetCurrentProcess(), g_stubs, STUBS_SIZE);
    *orig = (void *)to;
    MemoryBarrier();
    if (!make_writable(site + 1, 4, &old)) {
        splog("hook %s: VirtualProtect failed (%lu); off", what, GetLastError());
        return FALSE;
    }
    InterlockedExchange((volatile LONG *)(site + 1), nrel);
    VirtualProtect((LPVOID)(site + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (LPCVOID)site, 5);
    splog("hook %s installed at %p", what, (void *)site);
    return TRUE;
}
