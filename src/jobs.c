/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * jobs.c - what the menu needs and what takes time (included by radiovi.c): looking into folders, reading the names inside a
 * music file, adding, renaming and removing a song. One thread with low priority, one job at a time.
 *
 * The menu asks with job_ask() and looks at g_job.done; it never waits.
 */
enum { JOB_NONE, JOB_FOLDER, JOB_LOOK, JOB_ADD, JOB_RENAME, JOB_REMOVE };
#define PATH_LONG 1024

static struct {
    volatile LONG kind;            /* what is being done; JOB_NONE = free */
    volatile LONG done;            /* what was finished; the menu takes it away */
    volatile LONG percent, cancel;
    int song;                      /* rename, remove: which one. After adding or renaming: the new number */
    wchar_t path[PATH_LONG];
    wchar_t title[NAME_MAX_LETTERS + 1], by[NAME_MAX_LETTERS + 1]; /* in: the names. After JOB_LOOK: what the file says */
    int secs;                      /* after JOB_LOOK: how long the file is, 0 = unknown */
    const char *why;               /* after a failure, for the menu */
} g_job;
static HANDLE g_jobEvent;

/* ---------------------------------------------------------------- a folder, for the menu */
enum { PK_HEAD, PK_FOLDER, PK_DRIVE, PK_SONG };
typedef struct {
    int kind;
    const wchar_t *show, *under, *path; /* what the line says, small text below or NULL, the whole path */
} Pick;
#define PICK_MAX 3000
#define PICK_TEXT (2u * 1024 * 1024) /* letters; Windows only gives memory for what is touched */
typedef struct {
    int n;
    wchar_t *text;
    size_t used;
    Pick e[PICK_MAX];
} Picks;
static Picks g_picks[2]; /* one is shown, the other is being filled; the menu changes over when it takes the result */
static int g_pickShown;

static const wchar_t *pick_text(Picks *k, const wchar_t *s, size_t n)
{
    wchar_t *p;
    if (!k->text || k->used + n + 1 > PICK_TEXT)
        return NULL;
    p = k->text + k->used;
    memcpy(p, s, n * sizeof *s);
    p[n] = 0;
    k->used += n + 1;
    return p;
}

static BOOL pick_add(Picks *k, int kind, const wchar_t *show, size_t n, const wchar_t *under, const wchar_t *path)
{
    Pick *e = &k->e[k->n];
    if (k->n >= PICK_MAX)
        return FALSE;
    e->kind = kind;
    e->show = pick_text(k, show, n);
    e->under = under ? pick_text(k, under, wcslen(under)) : NULL;
    e->path = path ? pick_text(k, path, wcslen(path)) : NULL;
    if (!e->show || (path && !e->path))
        return FALSE;
    k->n++;
    return TRUE;
}

static BOOL is_music(const wchar_t *name)
{
    static const wchar_t *const k_ext[] = {L".mp3", L".m4a", L".flac", L".wav", L".aac", L".wma", L".ogg", L".opus", L".webm", L".mka", L".m4b"};
    const wchar_t *dot = wcsrchr(name, L'.');
    int i;
    for (i = 0; dot && i < (int)(sizeof k_ext / sizeof k_ext[0]); i++)
        if (!_wcsicmp(dot, k_ext[i]))
            return TRUE;
    return FALSE;
}

/* every folder and music file of a folder; calls back with the whole path. FALSE from there = enough */
typedef BOOL (*Each)(void *to, const WIN32_FIND_DATAW *d, const wchar_t *path);
static void folder_walk(const wchar_t *dir, Each each, void *to)
{
    wchar_t p[PATH_LONG];
    WIN32_FIND_DATAW d;
    HANDLE h;
    size_t l = wcslen(dir);
    BOOL go = TRUE;
    if (l + 3 > PATH_LONG)
        return;
    wcscpy(p, dir);
    if (l && p[l - 1] != '\\')
        p[l++] = '\\';
    wcscpy(p + l, L"*");
    h = FindFirstFileExW(p, FindExInfoBasic, &d, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (d.cFileName[0] == '.' || (d.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) || l + wcslen(d.cFileName) + 2 > PATH_LONG)
            continue;
        wcscpy(p + l, d.cFileName);
        if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || is_music(d.cFileName))
            go = each(to, &d, p);
    } while (go && FindNextFileW(h, &d));
    FindClose(h);
}

static int by_name(const void *a, const void *b)
{
    const Pick *x = a, *y = b;
    if (x->kind != y->kind)
        return x->kind - y->kind;
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, x->show, -1, y->show, -1, NULL, NULL, 0) - CSTR_EQUAL;
}

/* the length of a file name without its ending */
static size_t bare_length(const wchar_t *name)
{
    const wchar_t *dot = wcsrchr(name, L'.');
    return dot && dot > name ? (size_t)(dot - name) : wcslen(name);
}

static BOOL each_line(void *to, const WIN32_FIND_DATAW *d, const wchar_t *path)
{
    wchar_t kind[32];
    if (d->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return pick_add(to, PK_FOLDER, d->cFileName, wcslen(d->cFileName), NULL, path);
    _snwprintf(kind, 31, L"%ls, %.1f MB", wcsrchr(d->cFileName, L'.') + 1, ((double)d->nFileSizeHigh * 4294967296.0 + d->nFileSizeLow) / 1048576.0);
    kind[31] = 0;
    CharUpperBuffW(kind, (DWORD)wcscspn(kind, L","));
    return pick_add(to, PK_SONG, d->cFileName, bare_length(d->cFileName), kind, path);
}

/* the music files that came to the PC last: what somebody just downloaded should not have to be searched for */
#define NEWEST 5
typedef struct {
    struct { uint64_t when; wchar_t path[PATH_LONG]; } f[NEWEST];
    int n, left, seen;
    ULONGLONG until;
} Newest;

static BOOL each_newest(void *to, const WIN32_FIND_DATAW *d, const wchar_t *path)
{
    Newest *w = to;
    uint64_t a = (uint64_t)d->ftCreationTime.dwHighDateTime << 32 | d->ftCreationTime.dwLowDateTime;
    uint64_t b = (uint64_t)d->ftLastWriteTime.dwHighDateTime << 32 | d->ftLastWriteTime.dwLowDateTime, when = a > b ? a : b;
    int i;
    if (++w->seen > 40000 || GetTickCount64() > w->until)
        return FALSE;
    if (d->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        if (w->left > 0 && !(d->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            w->left--;
            folder_walk(path, each_newest, w);
            w->left++;
        }
        return TRUE;
    }
    if (((uint64_t)d->nFileSizeHigh << 32 | d->nFileSizeLow) < 300 * 1024) /* sounds of programs, not songs */
        return TRUE;
    for (i = 0; i < w->n; i++)
        if (!_wcsicmp(w->f[i].path, path))
            return TRUE;
    for (i = w->n; i > 0 && w->f[i - 1].when < when; i--)
        if (i < NEWEST)
            w->f[i] = w->f[i - 1];
    if (i < NEWEST) {
        w->f[i].when = when;
        wcscpy(w->f[i].path, path);
        if (w->n < NEWEST)
            w->n++;
    }
    return TRUE;
}

/* the first page: the newest music files, the usual folders, the disks */
static void pick_start(Picks *k)
{
    static const struct { const KNOWNFOLDERID *id; const wchar_t *name; int deep; } k_place[] = {
        {&FOLDERID_Downloads, L"Downloads", 2}, {&FOLDERID_Music, L"Music", 4}, {&FOLDERID_Desktop, L"Desktop", 1}, {&FOLDERID_Documents, L"Documents", 0}};
    enum { PLACES = sizeof k_place / sizeof k_place[0] };
    PWSTR at[PLACES] = {NULL};
    Newest *w = big_new(sizeof *w);
    wchar_t drives[120] = L"", name[PATH_LONG], t[PATH_LONG + 20], *p;
    int i;
    win_ready();
    for (i = 0; i < PLACES; i++)
        if (g_win.folder && FAILED(g_win.folder(k_place[i].id, 0, NULL, &at[i])))
            at[i] = NULL;
    if (w) {
        w->until = GetTickCount64() + 1500;
        for (i = 0; i < PLACES; i++)
            if (at[i]) {
                w->left = k_place[i].deep;
                folder_walk(at[i], each_newest, w);
            }
        if (w->n)
            pick_add(k, PK_HEAD, L"Newest music files", 18, NULL, NULL);
        for (i = 0; i < w->n; i++) {
            const wchar_t *file = wcsrchr(w->f[i].path, L'\\') + 1, *up = file - 1;
            while (up > w->f[i].path && up[-1] != '\\')
                up--;
            wcsncpy(name, up, (size_t)(file - 1 - up));
            name[file - 1 - up] = 0;
            _snwprintf(t, PATH_LONG + 19, L"in %ls", name);
            t[PATH_LONG + 19] = 0;
            pick_add(k, PK_SONG, file, bare_length(file), t, w->f[i].path);
        }
        big_free(w);
    }
    pick_add(k, PK_HEAD, L"Folders", 7, NULL, NULL);
    for (i = 0; i < PLACES; i++)
        if (at[i]) {
            pick_add(k, PK_FOLDER, k_place[i].name, wcslen(k_place[i].name), NULL, at[i]);
            g_win.coFree(at[i]);
        }
    GetLogicalDriveStringsW(119, drives);
    for (p = drives; *p; p += wcslen(p) + 1) {
        UINT kind = GetDriveTypeW(p);
        if ((kind != DRIVE_FIXED && kind != DRIVE_REMOVABLE) || !GetVolumeInformationW(p, name, MAX_PATH, NULL, NULL, NULL, NULL, 0))
            continue;
        _snwprintf(t, PATH_LONG + 19, L"%ls (%c:)", name[0] ? name : kind == DRIVE_FIXED ? L"Disk" : L"USB drive", p[0]);
        t[PATH_LONG + 19] = 0;
        pick_add(k, PK_DRIVE, t, wcslen(t), NULL, p);
    }
}

/* fills the list that is not shown with a folder ("" = the first page) */
static void pick_read(const wchar_t *dir)
{
    Picks *k = &g_picks[!g_pickShown];
    if (!k->text)
        k->text = big_new(PICK_TEXT * sizeof(wchar_t));
    k->n = 0;
    k->used = 0;
    if (!dir[0])
        pick_start(k);
    else {
        folder_walk(dir, each_line, k);
        qsort(k->e, (size_t)k->n, sizeof k->e[0], by_name);
    }
}

/* ---------------------------------------------------------------- the names of a song, from its file */
static BOOL word_in(const wchar_t *w, size_t n, const wchar_t *const *list)
{
    for (; *list; list++)
        if (wcslen(*list) == n && !_wcsnicmp(*list, w, n))
            return TRUE;
    return FALSE;
}

/* "(Official Video)", "[Lyrics]", "[dQw4w9WgXcQ]" say nothing about the song; "(Remix)" and "(feat. X)" do */
static BOOL is_noise(const wchar_t *s, size_t n, BOOL square)
{
    static const wchar_t *const k_noise[] = {L"official", L"oficial", L"video", L"v\u00eddeo", L"videoclipe", L"clipe", L"clip", L"audio", L"\u00e1udio", L"lyric", L"lyrics",
                                             L"letra", L"legendado", L"visualizer", L"visualiser", L"hd", L"hq", L"4k", L"1080p", L"720p", L"mv", L"explicit", L"kbps", NULL};
    static const wchar_t *const k_keep[] = {L"remix", L"mix", L"live", L"vivo", L"acoustic", L"feat", L"ft", L"cover", L"version", L"edit", L"instrumental", L"demo", NULL};
    BOOL noise = FALSE;
    size_t i, k;
    int odd = 0;
    if (square && n == 11) { /* the mark of a video, as some programs leave it in the name */
        for (i = 0; i < n && (iswalnum(s[i]) || s[i] == '_' || s[i] == '-') && s[i] < 128; i++)
            odd += (s[i] >= '0' && s[i] <= '9') || s[i] == '_' || s[i] == '-' || (i && s[i] >= 'A' && s[i] <= 'Z' && s[i - 1] >= 'a' && s[i - 1] <= 'z');
        if (i == n && odd)
            return TRUE;
    }
    for (i = 0; i < n; i = k + 1) {
        for (k = i; k < n && IsCharAlphaNumericW(s[k]); k++)
            ;
        if (word_in(s + i, k - i, k_keep))
            return FALSE;
        noise |= word_in(s + i, k - i, k_noise);
    }
    return noise;
}

static void no_noise(wchar_t *s)
{
    int i, k;
    for (i = 0; s[i]; i++) {
        wchar_t end = s[i] == '(' ? ')' : s[i] == '[' ? ']' : 0;
        const wchar_t *e = end ? wcschr(s + i, end) : NULL;
        if (e && is_noise(s + i + 1, (size_t)(e - s) - (size_t)i - 1, end == ']')) {
            for (k = i; (s[k] = s[k + (e - s) - i + 1]) != 0; k++)
                ;
            i--;
        }
    }
}

/* "Artist - Title (Official Video)", "03. Title", "Artist_-_Title" */
static void names_guess(const wchar_t *file, size_t n, wchar_t *title, wchar_t *by)
{
    wchar_t t[300], *p, *dash = NULL;
    size_t i;
    if (n > 299)
        n = 299;
    memcpy(t, file, n * sizeof *t);
    t[n] = 0;
    for (p = t; *p; p++)
        if (*p == '_')
            *p = ' ';
    no_noise(t);
    for (p = t; *p; p++)
        if (*p == 0x2013 || *p == 0x2014)
            *p = '-';
    for (i = 0; t[i] >= '0' && t[i] <= '9'; i++)
        ;
    p = t;
    if (i && i < 4 && (t[i] == '.' || t[i] == ')' || (t[0] == '0' && (t[i] == ' ' || t[i] == '-')) || (!wcsncmp(t + i, L" - ", 3) && wcsstr(t + i + 3, L" - ")))) {
        p = t + i; /* the number of the track */
        p += wcsspn(p, L" .)-");
        if (!*p)
            p = t;
    }
    dash = wcsstr(p, L" - ");
    by[0] = 0;
    if (dash) {
        *dash = 0;
        wcsncpy(by, p, NAME_MAX_LETTERS);
        by[NAME_MAX_LETTERS] = 0;
        p = dash + 3;
    }
    wcsncpy(title, p, NAME_MAX_LETTERS);
    title[NAME_MAX_LETTERS] = 0;
    name_clean(title);
    name_clean(by);
}

/* one text of the file's own notes (ID3 and the like); several artists with commas between them */
static void tag_text(IPropertyStore *s, const PROPERTYKEY *key, wchar_t *out)
{
    PROPVARIANT v;
    ULONG i;
    memset(&v, 0, sizeof v);
    out[0] = 0;
    if (FAILED(IPropertyStore_GetValue(s, key, &v)))
        return;
    if (v.vt == VT_LPWSTR && v.pwszVal)
        wcsncpy(out, v.pwszVal, 299);
    else if (v.vt == (VT_VECTOR | VT_LPWSTR))
        for (i = 0; i < v.calpwstr.cElems && i < 5; i++) {
            if (i)
                wcsncat(out, L", ", 299 - wcslen(out));
            wcsncat(out, v.calpwstr.pElems[i], 299 - wcslen(out));
        }
    out[299] = 0;
    g_win.clear(&v);
}

static BOOL same_name(const wchar_t *a, const wchar_t *b)
{
    wchar_t x[300], y[300];
    fold(a, x, 300, 0);
    fold(b, y, 300, 0);
    return x[0] && !wcscmp(x, y);
}

/* what is it called, who sings, how long is it? Why not, if Windows cannot read it */
static const char *look_inside(const wchar_t *path, wchar_t *title, wchar_t *by, int *secs)
{
    static const PROPERTYKEY k_title = {{0xF29F85E0, 0x4FF9, 0x1068, {0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9}}, 2};
    static const PROPERTYKEY k_artist = {{0x56A3372E, 0xCE9C, 0x11D2, {0x9F, 0x0E, 0x00, 0x60, 0x97, 0xC6, 0x86, 0xF6}}, 2};
    static const GUID k_store = {0x886D8EEB, 0x8CF2, 0x4446, {0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99}};
    const wchar_t *file = wcsrchr(path, L'\\');
    IPropertyStore *s = NULL;
    IMFSourceReader *r;
    wchar_t t[300], a[300], *dash;
    double d = 0;
    title[0] = by[0] = 0;
    *secs = 0;
    if (!win_ready() || FAILED(g_win.start(MF_VERSION, MFSTARTUP_NOSOCKET)))
        return NO_MEDIA;
    r = reader_open(path, &d);
    if (r)
        reader_close(r);
    g_win.stop();
    if (!r)
        return NO_READ;
    *secs = (int)(d + 0.5);
    file = file ? file + 1 : path;
    names_guess(file, bare_length(file), title, by);
    if (g_win.props && SUCCEEDED(g_win.props(path, NULL, GPS_DEFAULT, &k_store, (void **)&s)) && s) {
        tag_text(s, &k_title, t);
        tag_text(s, &k_artist, a);
        IPropertyStore_Release(s);
        no_noise(t);
        if (t[0] && (dash = wcsstr(t, L" - ")) != NULL && dash > t) { /* "Artist - Title" in the title: from a video */
            wchar_t left[300];
            wcsncpy(left, t, (size_t)(dash - t));
            left[dash - t] = 0;
            if (!a[0] || same_name(left, a) || same_name(left, by)) {
                wcscpy(a, left);
                memmove(t, dash + 3, (wcslen(dash + 3) + 1) * sizeof *t);
            }
        }
        name_clean(t);
        name_clean(a);
        if (t[0])
            wcscpy(title, t);
        if (a[0])
            wcscpy(by, a);
    }
    return NULL;
}

/* ---------------------------------------------------------------- the thread */
static DWORD WINAPI job_thread(LPVOID unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        LONG k;
        WaitForSingleObject(g_jobEvent, INFINITE);
        k = g_job.kind;
        if (!k)
            continue;
        g_job.why = NULL;
        if (k == JOB_FOLDER)
            pick_read(g_job.path);
        else if (k == JOB_LOOK)
            g_job.why = look_inside(g_job.path, g_job.title, g_job.by, &g_job.secs);
        else if (k == JOB_ADD)
            g_job.song = song_add(g_job.path, g_job.title, g_job.by, &g_job.percent, &g_job.cancel, &g_job.why);
        else if (k == JOB_RENAME)
            g_job.song = song_rename(g_job.song, g_job.title, g_job.by, &g_job.why);
        else if (k == JOB_REMOVE)
            song_remove(g_job.song);
        MemoryBarrier();
        InterlockedExchange(&g_job.done, k);
        InterlockedExchange(&g_job.kind, JOB_NONE);
        if (g_menuEvent)
            SetEvent(g_menuEvent);
    }
    return 0;
}

/* only the menu's own thread asks; FALSE = still busy, ask again */
static BOOL job_ask(int kind, const wchar_t *path, const wchar_t *title, const wchar_t *by, int song)
{
    HANDLE t;
    if (g_job.kind || g_job.done)
        return FALSE;
    if (!g_jobEvent) {
        g_jobEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        t = g_jobEvent ? CreateThread(NULL, 0, job_thread, NULL, 0, NULL) : NULL;
        if (!t)
            return FALSE;
        CloseHandle(t);
    }
    if (path)
        wcsncpy(g_job.path, path, PATH_LONG - 1);
    if (title)
        wcsncpy(g_job.title, title, NAME_MAX_LETTERS);
    if (by)
        wcsncpy(g_job.by, by, NAME_MAX_LETTERS);
    g_job.song = song;
    g_job.percent = g_job.cancel = 0;
    MemoryBarrier();
    g_job.kind = kind;
    SetEvent(g_jobEvent);
    return TRUE;
}
