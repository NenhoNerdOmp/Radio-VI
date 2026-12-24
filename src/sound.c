/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * sound.c - stands where the game hands its music to the sound decoder (included by radiovi.c).
 *
 * Long sounds are Opus: packets of 20 ms, each with a 2-byte length in front. The game passes them one by one through a
 * single call (RVA_SUBMIT_CALL). A fingerprint of 8 bytes tells which packet it is, so the exact place of a song is known
 * from any of them; guest.c then says which packet plays instead. No sound of the game is stored or changed.
 */
#define RVA_SUBMIT 0x04E64710u      /* bool submit(decoder, bytes with the length in front, frames) */
#define RVA_SUBMIT_CALL 0x04E6438Au /* the only call to it */
#define RVA_INIT 0x04EE9920u        /* bool init(decoder, format, channels, rate) */
#define RVA_INIT_CALL 0x04EE965Du

/* the decoder: which of its two buffers is being read, where the next packet is, what it plays */
#define DEC_TURN 0xF4
#define DEC_BUF(i) (0x10 + (i) * 0x60)
#define BUF_NEXT 0x10
#define DEC_RATE 0xDC
#define DEC_CHANNELS 0xE0

typedef BOOL (*SubmitFn)(BYTE *dec, uint64_t bytes, int frames);
typedef BOOL (*InitFn)(BYTE *dec, int format, uint32_t channels, uint32_t rate);
static SubmitFn o_submit;
static InitFn o_init;

static uint64_t fingerprint(const BYTE *p, uint32_t n)
{
    uint64_t h = 0xCBF29CE484222325ull ^ n;
    for (; n >= 8; n -= 8, p += 8) {
        uint64_t v;
        memcpy(&v, p, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    for (; n; n--, p++)
        h = (h ^ *p) * 0x100000001B3ull;
    return h ^ h >> 29;
}

#include "guest.c"

static BOOL hk_submit(BYTE *dec, uint64_t bytes, int frames)
{
    static volatile LONG faults;
    const BYTE **next = NULL, *mine = NULL, *p = NULL;
    uint32_t size = 0;
    BOOL ok;
    if (g_guestReady && faults < 3 && bytes > 2 && bytes <= 0x282 && frames == 1) {
        __try {
            uint32_t turn = *(uint32_t *)(dec + DEC_TURN);
            if (turn < 2 && *(uint32_t *)(dec + DEC_CHANNELS) == 2 && *(uint32_t *)(dec + DEC_RATE) == 48000) { /* only music is like this */
                next = (const BYTE **)(dec + DEC_BUF(turn) + BUF_NEXT);
                p = *next;
                if (p)
                    mine = guest_packet(dec, p, fingerprint(p + 2, (uint32_t)bytes - 2), (uint32_t)bytes - 2, GetTickCount(), &size);
            }
        } __except (only_faults(GetExceptionCode())) {
            InterlockedIncrement(&faults);
            mine = NULL;
        }
    }
    if (!mine)
        return o_submit(dec, bytes, frames);
    *next = mine; /* the function only takes note of the address; the game then moves on by the host's own length */
    ok = o_submit(dec, size, frames);
    *next = p;
    return ok;
}

static BOOL hk_init(BYTE *dec, int format, uint32_t channels, uint32_t rate)
{
    guest_reset(dec);
    return o_init(dec, format, channels, rate);
}

#ifndef RADIO_TEST
static DWORD WINAPI guest_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        guest_tick();
        Sleep(200);
    }
    return 0;
}
#endif

static BOOL sound_install(void)
{
    if (!code_is(g_game + RVA_SUBMIT_CALL - 11, 12, 0xbc7f18592e855c75ull) || !code_is(g_game + RVA_SUBMIT_CALL + 5, 15, 0xfe153909e8d14b3cull) ||
        !code_is(g_game + RVA_INIT_CALL - 14, 15, 0xebd22bf387a17babull)) {
        splog("sound: the code is not the expected one; nothing was changed there, and no song can be added");
        return FALSE;
    }
    return hook_call(g_game + RVA_INIT_CALL, g_game + RVA_INIT, (const void *)hk_init, (void **)&o_init, "sound start") &&
           hook_call(g_game + RVA_SUBMIT_CALL, g_game + RVA_SUBMIT, (const void *)hk_submit, (void **)&o_submit, "sound packet");
}
