/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * RadioVI.dll - changes how often each song of one radio station (Flash FM) plays, plays the songs the player asks for and
 * puts the player's own music on it.
 *
 *   songs.c   the list of songs                         queue.c  what plays next, songs asked for
 *   draw.c    the draw, with the weights of the ini     sound.c  the packets of sound; guest.c the added songs in them
 *   names.c   title and artist on the game's screen     menu.c   the menu (RB + D-pad left, or F3)
 *   add.c     a music file of the player becomes a song of the station (opus.c); jobs.c does it in the background
 *   toast.c   the notices at the top of the screen, and when the story opens a song; theme.c colours, chime.c sounds
 *
 * A file RadioVI\next.txt with the name of a song makes it the next one; with several lines, one after the other.
 * The mod takes a line out when its song plays, and deletes the file after the last.
 *
 * Everything happens in memory while the game is running; no game file is read or changed.
 * To remove it: delete RadioVI.dll and the RadioVI folder.
 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propsys.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#include <wctype.h>
#undef near /* leftovers of 16-bit Windows */
#undef far

#define RV_VERSION "1.0.0"
#ifndef RV_OWN
#define RV_OWN 0 /* 1 = a build that brings songs of its own, see songs.c */
#endif
#define GAME_SIZE 0x0b06d000u

static HMODULE g_self;
static wchar_t g_modsDir[MAX_PATH], g_appDir[MAX_PATH], g_iniPath[MAX_PATH], g_logPath[MAX_PATH];
static CRITICAL_SECTION g_logcs;
static BOOL g_logReady;
static ULONG_PTR g_game;

/* -------------------------------------------------------------------- log */
static void splog(const char *fmt, ...)
{
    char buf[1000];
    SYSTEMTIME st;
    va_list ap;
    int n, m;
    HANDLE f;
    if (!g_logReady)
        return;
    GetLocalTime(&st);
    n = snprintf(buf, sizeof buf, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_start(ap, fmt);
    m = vsnprintf(buf + n, sizeof buf - (size_t)n - 3, fmt, ap);
    va_end(ap);
    n += m < 0 ? 0 : m;
    if (n > (int)sizeof buf - 3)
        n = (int)sizeof buf - 3;
    buf[n++] = '\r';
    buf[n++] = '\n';
    EnterCriticalSection(&g_logcs);
    f = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(f, buf, (DWORD)n, &w, NULL);
        CloseHandle(f);
    }
    LeaveCriticalSection(&g_logcs);
}

/* ------------------------------------------------------------- helpers */
#ifndef RV_PROCESS
#define RV_PROCESS GetCurrentProcess()
#endif
static BOOL rd(ULONG_PTR addr, void *out, SIZE_T n)
{
    SIZE_T got = 0;
    if (addr < 0x10000)
        return FALSE;
    return ReadProcessMemory(RV_PROCESS, (LPCVOID)addr, out, n, &got) && got == n;
}

static LONG only_faults(DWORD code) { return (code >> 28) == 0xC ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH; }

#define FLASH_FM 0x89290E4Eu
#define CAT_MUSIC 0x2BE42A81u
#define HOST_HASH 0x55A29287u /* Green Light: the song of the station whose place the added songs take */
#define KEEP 64               /* how many past songs are looked at */

#include "songs_gen.h"
#include "hooks.c"
#include "songs.c"

/* ------------------------------------------------------------ the settings */
typedef struct {
    int on, gap;             /* gap: songs that play before one may come back */
    int notice;              /* the menu tells, after saving, that a few songs were already picked */
    int theme;               /* the colours: 0 = by the date, see theme.c */
    int volume;              /* of the sounds of the notices, 0 to 100 */
    float weight[SONG_MAX];
} Cfg;
static Cfg g_cfg;
static SRWLOCK g_cfgLock = SRWLOCK_INIT;
static volatile LONG g_cfgAgain; /* read the file again, although it did not change */
static volatile LONG g_cfgGen;   /* counts how often it was read */
static volatile LONG g_radioOn;  /* the game was recognised and the draw is ours */

static void cfg_default(Cfg *c)
{
    int i;
    c->on = 1;
    c->gap = 40;
    c->notice = 1;
    c->theme = 0;
    c->volume = 100;
    for (i = 0; i < SONG_MAX; i++)
        c->weight[i] = 1.0f;
}

/* only letters and digits count, so "HOT TO GO!" and "hot to go" are the same song; other alphabets stay as they are */
static void plain(const char *s, size_t n, char *out, size_t cap)
{
    size_t k = 0;
    for (; n && *s; s++, n--) {
        char c = *s;
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + 32);
        if (n >= 3 && (BYTE)c == 0xE2 && ((BYTE)s[1] == 0x80 || (BYTE)s[1] == 0x81)) { /* curly quotes, long dashes */
            s += 2;
            n -= 2;
            continue;
        }
        if (((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (BYTE)c >= 0x80) && k + 1 < cap)
            out[k++] = c;
    }
    out[k] = 0;
}

static int song_by_name(const char *s, size_t n)
{
    char want[600], have[600];
    int i, hit = -1;
    plain(s, n, want, sizeof want);
    if (!want[0])
        return -1;
    for (i = 0; i < SONGS; i++) {
        if (g_song[i].gone)
            continue;
        plain(g_song[i].label, 999, have, sizeof have);
        if (!strcmp(want, have))
            return i;
    }
    for (i = 0; i < SONGS; i++) { /* the name alone will do */
        const char *e = strstr(g_song[i].label, " - ");
        plain(g_song[i].label, e ? (size_t)(e - g_song[i].label) : 999, have, sizeof have);
        if (!strcmp(want, have) && !g_song[i].gone) {
            if (hit >= 0 && (!g_song[i].added || g_song[hit].added))
                return -1;
            if (hit < 0) /* the station's own come first in the list: one that the player adds later does not take their line */
                hit = i;
        }
    }
    return hit;
}

static float number(const char *s)
{
    char b[32];
    int k = 0;
    double v;
    while (*s == ' ' || *s == '\t')
        s++;
    for (; *s && k < 31 && ((*s >= '0' && *s <= '9') || *s == '.' || *s == ','); s++)
        b[k++] = *s == ',' ? '.' : *s;
    b[k] = 0;
    if (!k)
        return -1.0f;
    v = strtod(b, NULL);
    return v < 0 ? 0.0f : v > 1000 ? 1000.0f : (float)v;
}

static BOOL notice_key(const char *k) { return !strcmp(k, "avisoaosalvar") || !strcmp(k, "savenotice"); }

/* "auto", "normal", "christmas" (or "natal"), "halloween" */
static int theme_word(const char *s, size_t n)
{
    char k[20];
    plain(s, n, k, sizeof k);
    return !strcmp(k, "normal") ? 1 : !strcmp(k, "christmas") || !strcmp(k, "natal") ? 2 : !strcmp(k, "halloween") ? 3 : 0;
}

/* the words of the file may be English or Portuguese ([Geral], Ligado, Tema...) */
static void cfg_parse(char *t, Cfg *c, int *songs)
{
    int sec = 0;
    cfg_default(c);
    *songs = 0;
    if (!strncmp(t, "\xEF\xBB\xBF", 3))
        t += 3;
    while (*t) {
        char *end = t + strcspn(t, "\r\n"), *eq, *p = t, save = *end;
        *end = 0;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '[') {
            char s[40];
            plain(p, 60, s, sizeof s);
            sec = !strcmp(s, "geral") || !strcmp(s, "settings") ? 1 : !strcmp(s, "flashfm") || !strcmp(s, "songs") ? 2 : 0;
        } else if (*p && *p != ';' && *p != '#' && (eq = strrchr(p, '=')) != NULL) {
            float v = number(eq + 1);
            char k[40];
            plain(p, (size_t)(eq - p), k, sizeof k);
            if (sec == 1 && (!strcmp(k, "tema") || !strcmp(k, "theme")))
                c->theme = theme_word(eq + 1, (size_t)(end - eq - 1));
            else if (v < 0)
                splog("settings: no number in '%.80s'", p);
            else if (sec == 1 && (!strcmp(k, "ligado") || !strcmp(k, "on")))
                c->on = v != 0;
            else if (sec == 1 && (!strcmp(k, "esperapararepetir") || !strcmp(k, "songsbeforerepeat")))
                c->gap = v > 60 ? 60 : (int)v;
            else if (sec == 1 && notice_key(k))
                c->notice = v != 0;
            else if (sec == 1 && (!strcmp(k, "volumedosavisos") || !strcmp(k, "noticevolume")))
                c->volume = v > 100 ? 100 : (int)v;
            else if (sec == 2) {
                int i = song_by_name(p, (size_t)(eq - p));
                if (i < 0)
                    splog("settings: unknown song '%.80s'", p);
                else {
                    c->weight[i] = v;
                    ++*songs;
                }
            }
        }
        if (!save)
            break;
        t = end + 1;
    }
}

static BOOL cfg_load(const wchar_t *path)
{
    static char buf[192 * 1024];
    static Cfg c; /* only the mod's own thread loads */
    DWORD n = 0;
    int songs, i, up = 0, down = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return FALSE;
    if (!ReadFile(f, buf, sizeof buf - 1, &n, NULL))
        n = 0;
    CloseHandle(f);
    if (!n)
        return FALSE; /* being saved right now: the next look gets it */
    buf[n] = 0;
    cfg_parse(buf, &c, &songs);
    AcquireSRWLockExclusive(&g_cfgLock);
    g_cfg = c;
    ReleaseSRWLockExclusive(&g_cfgLock);
    InterlockedIncrement(&g_cfgGen);
    for (i = 0; i < SONGS; i++) {
        up += c.weight[i] > 1;
        down += c.weight[i] < 1;
    }
    splog("settings: %s; %d of %d songs listed, %d play more, %d play less, %d others before a repeat", c.on ? "on" : "OFF",
          songs, SONGS, up, down, c.gap);
    return TRUE;
}

#include "queue.c"
#include "draw.c"
#include "sound.c"
static HANDLE g_menuEvent; /* wakes the menu (menu.c) */
#include "add.c"
#include "jobs.c"
#include "canvas.c"
#include "theme.c"
#include "chime.c"
#include "toast.c"
#include "save.c"
#include "pad.c"
#include "menu.c"

/* ---------------------------------------------------------- finding the game */
static BOOL find_game(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    MODULEENTRY32W me;
    BOOL ok;
    ULONG_PTR found = 0, a;
    MEMORY_BASIC_INFORMATION mbi;
    if (snap != INVALID_HANDLE_VALUE) {
        me.dwSize = sizeof me;
        for (ok = Module32FirstW(snap, &me); ok && !found; ok = Module32NextW(snap, &me))
            if (me.modBaseSize == GAME_SIZE)
                found = (ULONG_PTR)me.modBaseAddr;
        CloseHandle(snap);
    }
    /* mapped by hand? look for a program image with the size of the game */
    for (a = 0x10000; !found && a < 0x7FFFFFFF0000ull && VirtualQuery((LPCVOID)a, &mbi, sizeof mbi);
         a = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize) {
        BYTE hdr[0x400];
        LONG lfa;
        if (mbi.State != MEM_COMMIT || mbi.BaseAddress != mbi.AllocationBase || mbi.RegionSize < 0x1000 ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !rd((ULONG_PTR)mbi.BaseAddress, hdr, sizeof hdr) ||
            hdr[0] != 'M' || hdr[1] != 'Z')
            continue;
        memcpy(&lfa, hdr + 0x3c, 4);
        if (lfa > 0 && lfa < 0x300) {
            IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(hdr + lfa);
            if (nt->Signature == IMAGE_NT_SIGNATURE && nt->OptionalHeader.SizeOfImage == GAME_SIZE)
                found = (ULONG_PTR)mbi.BaseAddress;
        }
    }
    if (!found)
        return FALSE;
    g_game = found;
    splog("game image at %p", (void *)found);
    return TRUE;
}

#ifndef RADIO_TEST
static uint64_t file_stamp(const wchar_t *p)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p, GetFileExInfoStandard, &a))
        return 0;
    return ((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime) ^ a.nFileSizeLow;
}

/* next.txt: the names of the songs that should come next, one per line. The first one played: take it out, if it is still that one */
static void force_next(const wchar_t *path, int song)
{
    char t[1000], *p = t;
    DWORD n = 0, w;
    HANDLE f = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    if (!ReadFile(f, t, sizeof t - 1, &n, NULL))
        n = 0;
    t[n] = 0;
    p += strspn(p, "\xEF\xBB\xBF\r\n ");
    if (song_by_name(p, strcspn(p, "\r\n")) != song) {
        CloseHandle(f);
        return;
    }
    p += strcspn(p, "\r\n");
    p += strspn(p, "\r\n ");
    if (*p) {
        SetFilePointer(f, 0, NULL, FILE_BEGIN);
        WriteFile(f, p, (DWORD)strlen(p), &w, NULL);
        SetEndOfFile(f);
    }
    CloseHandle(f);
    if (!*p)
        DeleteFileW(path);
}

static void force_look(void)
{
    static uint64_t seen;
    static int mine = -1; /* the song of the first line, while it waits */
    wchar_t path[MAX_PATH + 16];
    uint64_t now;
    LONG played = InterlockedExchange(&g_askPlayed, -1);
    _snwprintf(path, MAX_PATH + 15, L"%ls\\next.txt", g_appDir);
    path[MAX_PATH + 15] = 0;
    if (mine >= 0 && played == mine) {
        force_next(path, mine);
        mine = -1;
    }
    now = file_stamp(path);
    if (mine >= 0 && !now) { /* the file was taken away */
        ask_drop(mine);
        mine = -1;
    }
    if (now && now != seen) {
        char t[1000], *p = t;
        DWORD n = 0;
        int s;
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE)
            return;
        if (!ReadFile(f, t, sizeof t - 1, &n, NULL))
            n = 0;
        CloseHandle(f);
        if (!n)
            return;
        t[n] = 0;
        if (!strncmp(t, "\xEF\xBB\xBF", 3))
            p += 3;
        p += strspn(p, "\r\n ");
        s = song_by_name(p, strcspn(p, "\r\n"));
        if (mine >= 0 && mine != s)
            ask_drop(mine);
        mine = s >= 0 && ask_add(s) ? s : -1;
        if (s < 0)
            splog("asked for in the file: a song that is not in the list");
    }
    seen = now;
}

static DWORD WINAPI main_thread(LPVOID unused)
{
    wchar_t buf[MAX_PATH + 32], *slash;
    uint64_t seen = 0;
    LARGE_INTEGER q;
    int hooked = 0, menu = 0, looked = 0;
    BOOL host;
    (void)unused;
    GetModuleFileNameW(g_self, g_modsDir, MAX_PATH);
    slash = wcsrchr(g_modsDir, L'\\');
    if (slash)
        *slash = 0;
    _snwprintf(g_appDir, MAX_PATH - 1, L"%ls\\RadioVI", g_modsDir);
    if (GetFileAttributesW(g_appDir) == INVALID_FILE_ATTRIBUTES)
        return 0; /* the mod's folder is missing: do nothing */
    _snwprintf(g_iniPath, MAX_PATH - 1, L"%ls\\RadioVI.ini", g_appDir);
    _snwprintf(buf, MAX_PATH - 1, L"%ls\\logs", g_appDir);
    CreateDirectoryW(buf, NULL);
    _snwprintf(g_logPath, MAX_PATH - 1, L"%ls\\radio.log", buf);
    _snwprintf(buf, MAX_PATH + 31, L"%ls.old", g_logPath);
    buf[MAX_PATH + 31] = 0;
    MoveFileExW(g_logPath, buf, MOVEFILE_REPLACE_EXISTING);
    g_logReady = TRUE;
    splog("RadioVI %s in process %lu", RV_VERSION, GetCurrentProcessId());
    QueryPerformanceCounter(&q);
    g_rng ^= (uint64_t)q.QuadPart * 0x9E3779B97F4A7C15ull ^ GetCurrentProcessId();
    if (!g_rng)
        g_rng = 1;
    cfg_default(&g_cfg);
    songs_start();
    host = guest_load();
    if (host)
        added_load();
    for (;;) {
        uint64_t now = file_stamp(g_iniPath);
        if (now && (now != seen || InterlockedExchange(&g_cfgAgain, 0)) && cfg_load(g_iniPath)) /* saved while playing: it counts from the next song */
            seen = now;
        force_look();
        if (host)
            added_look();
        if (!g_menuEvent && !menu)
            menu_start();
        menu = 1;
        pad_tick();
        if (!hooked && find_game()) {
            if (radio_install()) {
                HANDLE t;
                queue_install();
                if (host && sound_install()) {
                    names_install();
                    g_guestReady = 1;
                    t = CreateThread(NULL, 0, guest_thread, NULL, 0, NULL);
                    if (t)
                        CloseHandle(t);
                }
                g_radioOn = 1;
            }
            hooked = 1; /* one attempt: if the game is another version, stay out */
        } else if (!hooked && ++looked == 120)
            splog("the game was not recognised: this mod was made for another version of it; nothing was changed");
        if (g_radioOn)
            locks_tick();
        Sleep(1000);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        HANDLE t;
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_logcs);
        t = CreateThread(NULL, 0, main_thread, NULL, 0, NULL);
        if (t)
            CloseHandle(t);
    }
    return TRUE;
}
#endif