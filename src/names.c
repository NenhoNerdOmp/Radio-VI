/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * names.c - the name on the screen while one of ours plays (included by guest.c).
 *
 * The game asks for two codes, the title and the artist of the song that is playing, and then looks up the text of each code
 * in the dictionary of the language. A text that was read stays as it is for as long as anything holds it, and whoever asks for
 * the same code gets that same text: if all of ours used the two codes of the host, one could show the artist of another.
 * So each has two codes of its own: the game gets those, and the lookup finds our text behind them. Nothing of the game's
 * dictionary is changed.
 */
#define RVA_TITLE 0x04C0BC70u       /* void title(uint32_t *code, track) */
#define RVA_TITLE_CALL 0x04C0BC56u  /* the only call to it */
#define RVA_ARTIST 0x04C0BDA0u      /* the same for the artist */
#define RVA_ARTIST_CALL 0x04C0BD86u
#define RVA_FIND 0x037580D0u        /* Text *find(block, code, code as it is?, handle) */
#define RVA_FIND_CALL 0x00C3F5FBu   /* to show a text */
#define RVA_KNOWN_CALL 0x0375D28Cu  /* to ask whether there is one; there is no third call */
#define RVA_PLAIN 0x06501A20u       /* the methods of a text of the dictionary */
#define RVA_PLAIN_GET 0x03756770u   /* the second of them hands out the characters */

typedef struct { ULONG_PTR methods; const char *text; } Text;
typedef void (*CodeFn)(uint32_t *code, BYTE *track);
typedef Text *(*FindFn)(BYTE *block, uint32_t code, BYTE asIs, BYTE *handle);
static CodeFn o_title, o_artist;
static FindFn o_find, o_known;

static const uint32_t k_hostCode[2] = {0xB0FAC81Eu, 0x0B917D2Au}; /* title, artist */
static Text g_text[OWN_MAX][2];
static volatile LONG g_named = -1; /* the last one the screen asked for: 0 = the host as itself, 1... = one of ours */

/* the codes of one of ours (1...): the mark of the song for the title, the same with all bits turned around for the artist */
static uint32_t own_code(int who, int z)
{
    uint32_t h = g_song[g_ownSong[who - 1]].hash;
    return z ? ~h : h;
}

/* where the text of a code is: number of the song * 2 + 1 for the title, + 2 for the artist; 0 = nothing here */
#define CODE_SLOTS 2048u
static volatile uint16_t g_codeSlot[CODE_SLOTS];
#define CODE_AT(code) (((code) * 2654435761u) >> 21)

static void name_add(int who)
{
    int z;
    if (!g_text[who - 1][0].methods)
        for (z = 0; z < 2; z++) {
            uint32_t i = CODE_AT(own_code(who, z));
            g_text[who - 1][z].text = g_own[who - 1].screen[z];
            g_text[who - 1][z].methods = g_game + RVA_PLAIN;
            while (g_codeSlot[i])
                i = (i + 1) % CODE_SLOTS;
            MemoryBarrier();
            g_codeSlot[i] = (uint16_t)(who * 2 - 1 + z);
        }
}

static Text *name_of(uint32_t code)
{
    uint32_t i = CODE_AT(code), v;
    for (; (v = g_codeSlot[i]) != 0; i = (i + 1) % CODE_SLOTS)
        if (own_code((int)(v + 1) / 2, (int)(v + 1) % 2) == code)
            return &g_text[(v - 1) / 2][(v - 1) % 2];
    return NULL;
}

static void name_code(uint32_t *code, int z)
{
    LONG who;
    if (*code != k_hostCode[z])
        return;
    who = air_who();
    if (who < 0) /* not in the queue at this moment: as a moment ago; without the queue, what was drawn */
        who = g_queueOn && o_current ? (g_named > 0 ? g_named : 0) : g_guestOn;
    if (who < 0 || who > g_owns)
        return;
    if (who && g_text[who - 1][z].methods)
        *code = own_code(who, z);
    g_named = who;
}
static void hk_title(uint32_t *code, BYTE *track) { o_title(code, track); name_code(code, 0); }
static void hk_artist(uint32_t *code, BYTE *track) { o_artist(code, track); name_code(code, 1); }

/* for one of our codes the game looks for the host's, which keeps its dictionary loaded as for any text, and gets ours */
static Text *name_find(FindFn find, BYTE *block, uint32_t code, BYTE asIs, BYTE *handle)
{
    Text *mine = name_of(code), *t;
    if (!mine)
        return find(block, code, asIs, handle);
    t = find(block, k_hostCode[(mine - g_text[0]) & 1], asIs, handle);
    return t && t->methods == mine->methods ? mine : t;
}
static Text *hk_find(BYTE *block, uint32_t code, BYTE asIs, BYTE *handle) { return name_find(o_find, block, code, asIs, handle); }
static Text *hk_known(BYTE *block, uint32_t code, BYTE asIs, BYTE *handle) { return name_find(o_known, block, code, asIs, handle); }

static volatile LONG g_namesOn;

static BOOL names_install(void)
{
    ULONG_PTR get;
    int i;
    if (!rd(g_game + RVA_PLAIN + 8, &get, 8) || get != g_game + RVA_PLAIN_GET) {
        splog("names: the texts are not the expected ones; ours play under the name of the host song");
        return FALSE;
    }
    for (i = 1; i <= g_owns; i++)
        name_add(i);
    g_namesOn = 1; /* from here on own_new does it for a new one */
    /* the lookup first: a code of ours must not reach the screen before its text can be found */
    return hook_call(g_game + RVA_FIND_CALL, g_game + RVA_FIND, (const void *)hk_find, (void **)&o_find, "text") &&
           hook_call(g_game + RVA_KNOWN_CALL, g_game + RVA_FIND, (const void *)hk_known, (void **)&o_known, "text known") &&
           hook_call(g_game + RVA_TITLE_CALL, g_game + RVA_TITLE, (const void *)hk_title, (void **)&o_title, "song title") &&
           hook_call(g_game + RVA_ARTIST_CALL, g_game + RVA_ARTIST, (const void *)hk_artist, (void **)&o_artist, "song artist");
}

/* called by the mod's own thread, a few times a second: only for the log */
static void names_tick(void)
{
    static LONG said = -1;
    LONG who = g_named;
    if (who == said)
        return;
    said = who;
    splog("names: on the screen: %s", who ? g_song[own_index((int)who)].label : "the host song as itself");
}
