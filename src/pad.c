/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * pad.c - the filter between the controller and the game (included by radiovi.c), so that the buttons used in the
 * menu do not also move the character. Same method as Uber VI.
 *
 * The game reads the controller through SDL3.dll. The entry of the real SDL_GetGamepadButton is redirected here, in
 * memory only. If Uber VI is installed, it hooks the same entry and expects to find it untouched: this mod lets it go
 * first and then goes in front of it. Stremio VI swaps SDL's pointers to the function, which is above both.
 * Only buttons are touched, and only while the menu is open; the rest of the time SDL's answer goes through as it is.
 */
#define B_UP 0x0001
#define B_DOWN 0x0002
#define B_LEFT 0x0004
#define B_RIGHT 0x0008
#define B_START 0x0010
#define B_BACK 0x0020
#define B_L3 0x0040
#define B_R3 0x0080
#define B_LB 0x0100
#define B_RB 0x0200
#define B_A 0x1000
#define B_B 0x2000
#define B_X 0x4000
#define B_Y 0x8000
#define B_DPAD (B_UP | B_DOWN | B_LEFT | B_RIGHT)

static WORD menu_pad(WORD raw, WORD pressed, ULONGLONG now); /* menu.c: says which buttons the game must not see */

/* SDL_GamepadButton: SOUTH(A) EAST(B) WEST(X) NORTH(Y) BACK GUIDE START L3 R3 LB RB up down left right */
static const WORD k_sdlBit[15] = {B_A,  B_B,  B_X,  B_Y,    B_BACK, 0,       B_START, B_L3,
                                  B_R3, B_LB, B_RB, B_UP,   B_DOWN, B_LEFT,  B_RIGHT};

/* SDL 3.4.20 */
#define SDL_BTN_RVA 0xAA150u
#define SDL_BTN_PRINT 0x89dbb3599ba5e3a0ull /* fingerprint of its first 14 bytes */

typedef unsigned char (*SdlBtn_t)(void *, int);
static SdlBtn_t o_sdlBtn;
static LONGLONG g_qpf;
static volatile LONG g_padState; /* 0 = still looking for SDL3, 1 = the filter is in, -1 = it cannot be */

typedef struct {
    void *gp;
    ULONGLONG used;
    LONGLONG at; /* QueryPerformanceCounter of the last sample */
    WORD raw, hide;
} Pad;
static Pad g_pad[4];
static SRWLOCK g_padLock = SRWLOCK_INIT;

/* reads the whole controller when the last reading is older than 3 ms, or when button b has changed since then */
static int pad_look(void *gp, WORD b, int down, WORD *hide)
{
    ULONGLONG now = GetTickCount64();
    LARGE_INTEGER q;
    Pad *p = NULL;
    int i;
    QueryPerformanceCounter(&q);
    AcquireSRWLockExclusive(&g_padLock);
    for (i = 0; i < 4 && !p; i++)
        if (g_pad[i].gp == gp)
            p = &g_pad[i];
    for (i = 0; i < 4 && !p; i++)
        if (!g_pad[i].gp || now - g_pad[i].used > 5000) {
            p = &g_pad[i];
            memset(p, 0, sizeof *p);
            p->gp = gp;
        }
    if (!p) {
        ReleaseSRWLockExclusive(&g_padLock);
        return 0;
    }
    p->used = now;
    if (q.QuadPart - p->at > g_qpf * 3 / 1000 || ((p->raw & b) != 0) != down) {
        WORD raw = 0, h;
        int k;
        for (k = 0; k < 15; k++)
            if (k_sdlBit[k] && o_sdlBtn(gp, k))
                raw |= k_sdlBit[k];
        h = menu_pad(raw, raw & (WORD)~p->raw, now);
        p->hide = (WORD)((p->hide | h) & raw); /* a hidden button stays hidden until it is released */
        p->raw = raw;
        p->at = q.QuadPart;
    }
    *hide = p->hide;
    ReleaseSRWLockExclusive(&g_padLock);
    return 1;
}

static unsigned char hk_sdlBtn(void *gp, int button)
{
    unsigned char v = o_sdlBtn(gp, button);
    WORD hide = 0, b;
    if (!gp || button < 0 || button > 14 || (b = k_sdlBit[button]) == 0 || !pad_look(gp, b, v != 0, &hide))
        return v;
    return (hide & b) ? 0 : v;
}

/*
 * The swap at the entry is one atomic 8-byte write (the function is aligned to 8). Either the first 8 bytes (whole
 * instructions) move to a trampoline, or, if another mod already jumps from there, its function becomes "the original".
 */
static BOOL pad_hook(ULONG_PTR site, ULONG_PTR imageSize, const void *fn, SdlBtn_t *orig)
{
    BYTE cur[14], nw[8], *mem, *tramp, *jump;
    ULONG_PTR a;
    LONG rel;
    LONG64 v;
    DWORD old;
    BOOL chained;
    if ((site & 7) || !rd(site, cur, sizeof cur))
        return FALSE;
    chained = cur[0] == 0xE9;
    if (!chained && code_print(cur, sizeof cur) != SDL_BTN_PRINT)
        return FALSE;
    mem = alloc_near(site, imageSize, 0x1000);
    if (!mem || !rel32_to(site + 5, (ULONG_PTR)mem, &rel))
        return FALSE;
    jump = mem;
    tramp = mem + 32;
    memcpy(jump, "\xFF\x25\0\0\0\0", 6);
    a = (ULONG_PTR)fn;
    memcpy(jump + 6, &a, 8);
    memcpy(nw, cur, 8);
    if (chained) {
        LONG there;
        memcpy(&there, cur + 1, 4);
        *orig = (SdlBtn_t)(site + 5 + (ULONG_PTR)(LONG_PTR)there);
    } else {
        memcpy(tramp, cur, 8);
        memcpy(tramp + 8, "\xFF\x25\0\0\0\0", 6);
        a = site + 8;
        memcpy(tramp + 14, &a, 8);
        *orig = (SdlBtn_t)(void *)tramp;
        nw[5] = nw[6] = nw[7] = 0x90;
    }
    nw[0] = 0xE9;
    memcpy(nw + 1, &rel, 4);
    FlushInstructionCache(GetCurrentProcess(), mem, 0x1000);
    MemoryBarrier();
    if (!make_writable(site, 8, &old))
        return FALSE;
    memcpy(&v, nw, 8);
    InterlockedExchange64((volatile LONG64 *)site, v);
    VirtualProtect((LPVOID)site, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (LPCVOID)site, 8);
    splog("controller: the menu's filter is in%s", chained ? ", in front of another mod's" : "");
    return TRUE;
}

/* is there a file like this in the mods folder? */
static BOOL mod_there(const wchar_t *like)
{
    wchar_t p[MAX_PATH + 32];
    WIN32_FIND_DATAW d;
    HANDLE h;
    _snwprintf(p, MAX_PATH + 31, L"%ls\\%ls", g_modsDir, like);
    p[MAX_PATH + 31] = 0;
    h = FindFirstFileW(p, &d);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    FindClose(h);
    return TRUE;
}

/* called once a second by the mod's own thread */
static void pad_tick(void)
{
    static ULONGLONG since, begun;
    ULONGLONG now = GetTickCount64();
    LARGE_INTEGER f;
    BYTE *m, first = 0;
    IMAGE_NT_HEADERS *nt;
    if (g_padState)
        return;
    if (!begun)
        begun = now;
    m = (BYTE *)GetModuleHandleW(L"SDL3.dll");
    if (!m) {
        if (now - begun > 90000) {
            splog("controller: the game does not use SDL3.dll; the menu reads the controller by itself");
            g_padState = -1;
        }
        return;
    }
    if (!since)
        since = now;
    nt = (IMAGE_NT_HEADERS *)(m + ((IMAGE_DOS_HEADER *)m)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage >= SDL_BTN_RVA + 64)
        rd((ULONG_PTR)m + SDL_BTN_RVA, &first, 1);
    /* Uber VI needs the untouched function: wait for it to pass (it does so as soon as SDL3 is there) */
    if (first != 0xE9 && now - since < 60000 && mod_there(L"Uber*.dll"))
        return;
    QueryPerformanceFrequency(&f);
    g_qpf = f.QuadPart;
    if (first && pad_hook((ULONG_PTR)m + SDL_BTN_RVA, nt->OptionalHeader.SizeOfImage, (const void *)hk_sdlBtn, &o_sdlBtn))
        g_padState = 1;
    else {
        splog("controller: this SDL3.dll is another version; the menu reads the controller by itself");
        g_padState = -1;
    }
}
