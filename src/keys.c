/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * keys.c - writing in the menu (included by menu.c): a small keyboard for the controller, and the real one of the PC.
 *
 * While a text is being written, and only then, a hook of Windows gives the real keyboard to the menu, so that the letters do
 * not also move the character. Keys with Ctrl, Alt or Windows, and F1 to F12, always go their usual way.
 */

/* ---------------------------------------------------------------- a text that is being written */
static BOOL second_half(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; } /* of a letter that needs two */

static void field_set(Field *f, const wchar_t *s)
{
    memset(f, 0, sizeof *f);
    wcsncpy(f->s, s, NAME_MAX_LETTERS);
    f->n = f->at = (int)wcslen(f->s);
}

static BOOL field_type(Field *f, wchar_t c)
{
    if (f->n >= NAME_MAX_LETTERS || c < 32 || c == 127 || (c == ' ' && (!f->at || f->s[f->at - 1] == ' ')))
        return FALSE;
    memmove(f->s + f->at + 1, f->s + f->at, (size_t)(f->n - f->at + 1) * sizeof *f->s);
    f->s[f->at++] = c;
    f->n++;
    return TRUE;
}

static BOOL field_delete(Field *f)
{
    int k = f->at > 1 && second_half(f->s[f->at - 1]) ? 2 : 1;
    if (!f->at)
        return FALSE;
    memmove(f->s + f->at - k, f->s + f->at, (size_t)(f->n - f->at + 1) * sizeof *f->s);
    f->at -= k;
    f->n -= k;
    return TRUE;
}

static void field_move(Field *f, int d)
{
    f->at += d;
    if (f->at > 0 && f->at < f->n && second_half(f->s[f->at]))
        f->at += d;
    f->at = f->at < 0 ? 0 : f->at > f->n ? f->n : f->at;
}

/* no spaces too many */
static void field_clean(Field *f)
{
    wchar_t t[NAME_MAX_LETTERS + 1];
    wcscpy(t, f->s);
    name_clean(t);
    field_set(f, t);
}

/* ---------------------------------------------------------------- the small keyboard */
#define KB_ROWS 5
static const wchar_t *const k_letters[2][4] = {
    {L"1234567890", L"qwertyuiop", L"asdfghjkl'", L"zxcvbnm.-&"},
    {L"1234567890", L"()!?,:;/+\"", L"@#$%*=_~\u00B0'", L"\u00E7\u00F1\u00DF\u00F8\u00E6\u00E5\u0153.-&"},
};
enum { K_SHIFT, K_SIGNS, K_ACCENT, K_SPACE, K_DELETE, K_DONE, K_LOW };
static const BYTE k_low[K_LOW + 1] = {0, 13, 26, 39, 70, 83, 100}; /* where the keys of the last row begin, in hundredths of its width */

static int kb_low(int x)
{
    int i;
    for (i = K_LOW - 1; i > 0 && x < k_low[i]; i--)
        ;
    return i;
}

/* the same letter with the next accent: a, \u00E1, \u00E0, \u00E2, \u00E3, \u00E4, a...; 0 = there is none */
static wchar_t next_accent(wchar_t c)
{
    static const wchar_t *const k_same[] = {
        L"a\u00E1\u00E0\u00E2\u00E3\u00E4\u00E5", L"e\u00E9\u00E8\u00EA\u00EB", L"i\u00ED\u00EC\u00EE\u00EF", L"o\u00F3\u00F2\u00F4\u00F5\u00F6",
        L"u\u00FA\u00F9\u00FB\u00FC", L"c\u00E7", L"n\u00F1", L"y\u00FD\u00FF",
    };
    wchar_t low = (wchar_t)(ULONG_PTR)CharLowerW((LPWSTR)(ULONG_PTR)c), r;
    const wchar_t *p;
    int i;
    for (i = 0; low && i < (int)(sizeof k_same / sizeof k_same[0]); i++)
        if ((p = wcschr(k_same[i], low)) != NULL) {
            r = p[1] ? p[1] : k_same[i][0];
            return low == c ? r : (wchar_t)(ULONG_PTR)CharUpperW((LPWSTR)(ULONG_PTR)r);
        }
    return 0;
}

/* names have a capital at the start of each word; the key changes it for one letter, twice for all of them */
static void kb_caps(Menu *m)
{
    const Field *f = &m->text[m->kb.which];
    if (m->kb.caps == 2)
        return;
    m->kb.caps = !f->at || f->s[f->at - 1] == ' ' || f->s[f->at - 1] == '(' || f->s[f->at - 1] == '"' || f->s[f->at - 1] == '/';
    m->kb.byHand = 0;
}

static void kb_open(Menu *m, int which)
{
    memset(&m->kb, 0, sizeof m->kb);
    m->kb.open = 1;
    m->kb.which = which;
    m->kb.row = 2;
    m->kb.x = 45;
    m->text[which].at = m->text[which].n;
    kb_caps(m);
    menu_see(m);
}

static void kb_type(Menu *m, wchar_t c)
{
    if (field_type(&m->text[m->kb.which], c)) {
        kb_caps(m);
        menu_typed(m);
    }
}

static void kb_delete(Menu *m)
{
    if (field_delete(&m->text[m->kb.which])) {
        kb_caps(m);
        menu_typed(m);
    }
}

static void kb_accent(Menu *m)
{
    Field *f = &m->text[m->kb.which];
    wchar_t c = f->at ? next_accent(f->s[f->at - 1]) : 0;
    if (c) {
        f->s[f->at - 1] = c;
        menu_typed(m);
    }
}

/* A on the key that is selected */
static void kb_press(Menu *m)
{
    if (m->kb.row < KB_ROWS - 1) {
        wchar_t c = k_letters[m->kb.signs][m->kb.row][m->kb.x / 10];
        kb_type(m, m->kb.caps ? (wchar_t)(ULONG_PTR)CharUpperW((LPWSTR)(ULONG_PTR)c) : c);
        return;
    }
    switch (kb_low(m->kb.x)) {
    case K_SHIFT:
        m->kb.caps = m->kb.caps == 2 ? 0 : !m->kb.caps ? 1 : m->kb.byHand ? 2 : 0;
        m->kb.byHand = 1;
        break;
    case K_SIGNS:
        m->kb.signs = !m->kb.signs;
        break;
    case K_ACCENT:
        kb_accent(m);
        break;
    case K_SPACE:
        kb_type(m, ' ');
        break;
    case K_DELETE:
        kb_delete(m);
        break;
    default:
        menu_written(m, TRUE);
    }
}

static void kb_do(Menu *m, WORD b)
{
    int d = b == B_LEFT || b == B_UP ? -1 : 1, k;
    if (b == B_LEFT || b == B_RIGHT) {
        if (m->kb.row < KB_ROWS - 1)
            m->kb.x = (m->kb.x / 10 + 10 + d) % 10 * 10 + 5;
        else {
            k = (kb_low(m->kb.x) + K_LOW + d) % K_LOW;
            m->kb.x = (k_low[k] + k_low[k + 1]) / 2;
        }
    } else if (b == B_UP || b == B_DOWN)
        m->kb.row = (m->kb.row + KB_ROWS + d) % KB_ROWS;
    else if (b == B_A)
        kb_press(m);
    else if (b == B_X)
        kb_delete(m);
    else if (b == B_Y)
        kb_type(m, ' ');
    else if (b == B_LB || b == B_RB)
        field_move(&m->text[m->kb.which], b == B_LB ? -1 : 1);
    else if (b == B_B || b == B_START)
        menu_written(m, b == B_START);
}

/* ---------------------------------------------------------------- the real keyboard */
static volatile LONG g_typing; /* a text is being written and the game is in front */
static HANDLE g_typeEvent;
static BYTE g_typeDown[256];   /* 1 = went down here: its release belongs here too; 2 = was already down before */
static wchar_t g_typeDead;     /* an accent that waits for its letter */

/* the letter with the accent that was typed before it, as one letter; 0 = they do not go together */
static wchar_t with_accent(wchar_t accent, wchar_t c)
{
    static const wchar_t k[][2] = {{0x00B4, 0x0301}, {0x0060, 0x0300}, {0x005E, 0x0302}, {0x007E, 0x0303}, {0x00A8, 0x0308}, {0x0027, 0x0301}, {0x0022, 0x0308}, {0x00B0, 0x030A}};
    wchar_t two[3] = {c, 0, 0}, one[8] = {0};
    int i;
    if (accent == '\'' && (c == 'c' || c == 'C')) /* the international keyboard of the USA */
        return c == 'c' ? 0x00E7 : 0x00C7;
    for (i = 0; i < (int)(sizeof k / sizeof k[0]); i++)
        if (k[i][0] == accent)
            two[1] = k[i][1];
    return two[1] && FoldStringW(MAP_PRECOMPOSED, two, -1, one, 8) == 2 ? one[0] : 0;
}

/* a key of the real keyboard, with g_menuLock taken; letters = what it writes (n of them; n < 0: an accent that waits) */
static void type_key(Menu *m, DWORD vk, const wchar_t *letters, int n)
{
    Field *f = &m->text[m->kb.which];
    int i;
    m->keys = 1;
    if (vk == VK_BACK) {
        if (g_typeDead)
            g_typeDead = 0;
        else
            kb_delete(m);
    } else if (vk == VK_RETURN || vk == VK_TAB)
        menu_written(m, TRUE);
    else if (vk == VK_ESCAPE)
        menu_written(m, FALSE);
    else if (vk == VK_LEFT || vk == VK_RIGHT)
        field_move(f, vk == VK_LEFT ? -1 : 1);
    else if (vk == VK_HOME || vk == VK_END)
        f->at = vk == VK_HOME ? 0 : f->n;
    else if (vk == VK_DELETE) {
        if (f->at < f->n) {
            field_move(f, 1);
            kb_delete(m);
        }
    } else if (n < 0) {
        if (g_typeDead)
            kb_type(m, g_typeDead);
        g_typeDead = letters[0];
    } else
        for (i = 0; i < n; i++) {
            wchar_t c = letters[i];
            if (g_typeDead) {
                wchar_t one = with_accent(g_typeDead, c);
                if (!one)
                    kb_type(m, g_typeDead);
                if (one || c == ' ')
                    c = one;
                g_typeDead = 0;
            }
            if (c >= 32)
                kb_type(m, c);
        }
}

/* TRUE = the key was for the menu; nobody else gets it */
static BOOL type_event(DWORD vk, DWORD scan, BOOL down)
{
    BYTE st[256] = {0};
    wchar_t t[8] = {0};
    BOOL ctrl, alt;
    int n;
    if (vk > 254 || (vk >= VK_F1 && vk <= VK_F24) || vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || (vk >= VK_LSHIFT && vk <= VK_RMENU) ||
        vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_SNAPSHOT || vk == VK_PAUSE ||
        (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2))
        return FALSE;
    if (!down) {
        BOOL ours = g_typeDown[vk] == 1;
        g_typeDown[vk] = 0;
        return ours;
    }
    if (g_typeDown[vk] == 2) /* the key that opened the text is still held */
        return g_typing;
    if (!g_typing) /* the one that ended it is still held: it must not press something in the menu as well */
        return g_typeDown[vk] == 1;
    ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    if ((ctrl && !alt) || (alt && !ctrl) || (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) /* both = AltGr */
        return FALSE;
    st[VK_SHIFT] = GetAsyncKeyState(VK_SHIFT) & 0x8000 ? 0x80 : 0;
    st[VK_CONTROL] = ctrl ? 0x80 : 0;
    st[VK_MENU] = alt ? 0x80 : 0;
    st[VK_CAPITAL] = (BYTE)(GetKeyState(VK_CAPITAL) & 1);
    st[VK_NUMLOCK] = (BYTE)(GetKeyState(VK_NUMLOCK) & 1);
    if (vk == VK_PACKET) { /* written by a program, like the keyboard of a phone that shows this PC */
        t[0] = (wchar_t)scan;
        n = 1;
    } else
        n = ToUnicodeEx(vk, scan, st, t, 7, 4, GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), NULL)));
    g_typeDown[vk] = 1;
    AcquireSRWLockExclusive(&g_menuLock);
    if (g_menu.open && g_menu.kb.open)
        type_key(&g_menu, vk, t, n);
    ReleaseSRWLockExclusive(&g_menuLock);
    if (g_menuEvent)
        SetEvent(g_menuEvent);
    return TRUE;
}

static LRESULT CALLBACK type_proc(int code, WPARAM w, LPARAM l)
{
    const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)l;
    if (code == HC_ACTION && type_event(k->vkCode, k->scanCode, w == WM_KEYDOWN || w == WM_SYSKEYDOWN))
        return 1;
    return CallNextHookEx(NULL, code, w, l);
}

static BOOL type_held(void)
{
    int i;
    for (i = 0; i < 256 && g_typeDown[i] != 1; i++)
        ;
    return i < 256;
}

static DWORD WINAPI type_thread(LPVOID unused)
{
    MSG msg;
    int i;
    ULONGLONG until = 0;
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); /* the keyboard of the whole PC waits for it */
    for (;;) {
        HHOOK h;
        WaitForSingleObject(g_typeEvent, INFINITE);
        if (!g_typing)
            continue;
        for (i = 0; i < 256; i++)
            g_typeDown[i] = i > 7 && (GetAsyncKeyState(i) & 0x8000) ? 2 : 0;
        g_typeDead = 0;
        h = SetWindowsHookExW(WH_KEYBOARD_LL, type_proc, GetModuleHandleW(NULL), 0);
        if (!h)
            splog("menu: the real keyboard cannot write here (%lu)", GetLastError());
        while (h && (g_typing || (type_held() && GetTickCount64() < until))) {
            if (g_typing)
                until = GetTickCount64() + 3000;
            MsgWaitForMultipleObjects(1, &g_typeEvent, FALSE, g_typing ? 1000 : 30, QS_ALLINPUT);
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                ;
        }
        if (h)
            UnhookWindowsHookEx(h);
    }
    return 0;
}

/* called by the menu's own thread whenever it looks */
static void type_switch(BOOL on)
{
    HANDLE t;
    if ((g_typing != 0) == (on != 0))
        return;
    if (!g_typeEvent) {
        g_typeEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        t = g_typeEvent ? CreateThread(NULL, 0, type_thread, NULL, 0, NULL) : NULL;
        if (!t)
            return;
        CloseHandle(t);
    }
    InterlockedExchange(&g_typing, on != 0);
    SetEvent(g_typeEvent);
}
