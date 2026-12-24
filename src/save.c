/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * save.c - writes the frequencies chosen in the menu into RadioVI.ini (included by radiovi.c).
 *
 * The file belongs to the player: only the numbers that changed are rewritten, the rest stays as it is. The headings that
 * grouped the songs by frequency ("; --- ... ---") go away, because the groups would no longer be right.
 */
static BOOL same_weight(float a, float b) { return a - b < 0.0005f && b - a < 0.0005f; }

typedef struct { char *p; size_t n, cap; BOOL full; } Out;
static void out_put(Out *o, const char *s, size_t n)
{
    if (o->n + n + 1 > o->cap) {
        o->full = TRUE;
        return;
    }
    memcpy(o->p + o->n, s, n);
    o->n += n;
    o->p[o->n] = 0;
}

static void out_missing(Out *o, const float *w, const BYTE *seen, const char *eol)
{
    int i;
    char b[700];
    if (o->n && o->p[o->n - 1] != '\n')
        out_put(o, eol, strlen(eol));
    for (i = 0; i < SONGS; i++)
        if (!seen[i] && !g_song[i].gone && !same_weight(w[i], 1.0f)) {
            /* a name that starts like a comment or a heading: the quote in front makes it a name again, and does not count */
            snprintf(b, sizeof b, "%s%s = %g%s", strchr("#;[", g_song[i].label[0]) ? "\"" : "", g_song[i].label, (double)w[i], eol);
            out_put(o, b, strlen(b));
        }
}

/* in = the file as it is, w = what each song must have; returns the length of the new text, or 0 if it does not fit */
static size_t ini_edit(const char *in, const float *w, char *out, size_t cap)
{
    const char *t = in, *eol = strstr(in, "\r\n") || !strchr(in, '\n') ? "\r\n" : "\n";
    BYTE seen[SONG_MAX] = {0};
    int sec = 0, had = 0;
    Out o = {out, 0, cap, FALSE};
    out[0] = 0;
    if (!strncmp(t, "\xEF\xBB\xBF", 3)) {
        out_put(&o, t, 3);
        t += 3;
    }
    while (*t) {
        size_t n = strcspn(t, "\r\n"), whole = n;
        const char *p = t, *eq = NULL, *q;
        char k[40];
        whole += t[whole] == '\r';
        whole += t[whole] == '\n';
        while (*p == ' ' || *p == '\t')
            p++;
        for (q = p; q < t + n; q++)
            if (*q == '=')
                eq = q;
        if (*p == '[') {
            if (sec == 2)
                out_missing(&o, w, seen, eol);
            plain(p, (size_t)(t + n - p), k, sizeof k);
            sec = !strcmp(k, "flashfm") || !strcmp(k, "songs") ? 2 : 1;
            had |= sec == 2;
            out_put(&o, t, whole);
        } else if (sec == 2 && !strncmp(p, "; ---", 5)) {
            /* the heading of a group */
        } else if (sec == 2 && n && *p != ';' && *p != '#' && eq) {
            int i = song_by_name(p, (size_t)(eq - p));
            float v = number(eq + 1);
            if (i >= 0 && (v < 0 || !same_weight(v, w[i]))) {
                char b[32];
                const char *rest = eq + 1;
                while (rest < t + n && (*rest == ' ' || *rest == '\t'))
                    rest++;
                while (rest < t + n && ((*rest >= '0' && *rest <= '9') || *rest == '.' || *rest == ','))
                    rest++;
                snprintf(b, sizeof b, " %g", (double)w[i]);
                out_put(&o, t, (size_t)(eq + 1 - t));
                out_put(&o, b, strlen(b));
                out_put(&o, rest, (size_t)(t + whole - rest));
            } else
                out_put(&o, t, whole);
            if (i >= 0)
                seen[i] = 1;
        } else
            out_put(&o, t, whole);
        t += whole;
    }
    if (!had) {
        if (o.n > 3)
            out_put(&o, eol, strlen(eol));
        out_put(&o, "[Songs]", 7);
        out_put(&o, eol, strlen(eol));
        sec = 2;
    }
    if (sec == 2)
        out_missing(&o, w, seen, eol);
    return o.full ? 0 : o.n;
}

/* the same for the line that says if the notice of the menu is shown: the number changes, or the line is added */
static size_t ini_edit_notice(const char *in, int on, char *out, size_t cap)
{
    const char *t = in, *eol = strstr(in, "\r\n") || !strchr(in, '\n') ? "\r\n" : "\n", *num = NULL, *head = NULL, *rest;
    int sec = 0;
    char b[200];
    Out o = {out, 0, cap, FALSE};
    out[0] = 0;
    if (!strncmp(t, "\xEF\xBB\xBF", 3))
        t += 3;
    while (*t) {
        size_t n = strcspn(t, "\r\n"), whole = n;
        const char *p = t, *eq = NULL, *q;
        char k[40];
        whole += t[whole] == '\r';
        whole += t[whole] == '\n';
        while (*p == ' ' || *p == '\t')
            p++;
        for (q = p; q < t + n; q++)
            if (*q == '=')
                eq = q;
        if (*p == '[') {
            plain(p, (size_t)(t + n - p), k, sizeof k);
            sec = !strcmp(k, "geral") || !strcmp(k, "settings");
            if (sec && !head)
                head = t + whole;
        } else if (sec && *p != ';' && *p != '#' && eq) {
            plain(p, (size_t)(eq - p), k, sizeof k);
            if (notice_key(k))
                num = eq + 1;
        }
        t += whole;
    }
    if (num) {
        for (rest = num; *rest == ' ' || *rest == '\t'; rest++)
            ;
        while ((*rest >= '0' && *rest <= '9') || *rest == '.' || *rest == ',')
            rest++;
        snprintf(b, sizeof b, " %d", on);
        out_put(&o, in, (size_t)(num - in));
    } else {
        rest = head ? head : t;
        out_put(&o, in, (size_t)(rest - in));
        if (o.n && o.p[o.n - 1] != '\n')
            out_put(&o, eol, strlen(eol));
        if (!head) {
            out_put(&o, "[Settings]", 10);
            out_put(&o, eol, strlen(eol));
        }
        snprintf(b, sizeof b, "; the notice after saving in the menu: 1 = shown, 0 = never again%sSave notice = %d%s", eol, on, eol);
    }
    out_put(&o, b, strlen(b));
    out_put(&o, rest, strlen(rest));
    return o.full ? 0 : o.n;
}

/* only the menu's own thread saves; w = the frequencies, or NULL to change only the line of the notice */
static BOOL ini_update(const wchar_t *path, const float *w, int notice)
{
    static char in[192 * 1024], out[256 * 1024], again[256 * 1024];
    static Cfg c, was;
    wchar_t tmp[MAX_PATH + 8];
    DWORD n = 0, done = 0;
    size_t len;
    int i, songs, before;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        BOOL ok = GetFileSize(f, NULL) < sizeof in && ReadFile(f, in, sizeof in - 1, &n, NULL);
        CloseHandle(f);
        if (!ok)
            return FALSE;
    }
    in[n] = 0;
    len = w ? ini_edit(in, w, out, sizeof out) : ini_edit_notice(in, notice, out, sizeof out);
    if (!len || len >= sizeof in)
        return FALSE;
    memcpy(again, out, len + 1); /* read it back before it takes the place of the old one */
    cfg_parse(again, &c, &songs);
    cfg_parse(in, &was, &before);
    for (i = 0; i < SONGS; i++)
        if (!g_song[i].gone && !same_weight(c.weight[i], w ? w[i] : was.weight[i]))
            return FALSE;
    if (c.on != was.on || c.gap != was.gap || c.theme != was.theme || c.volume != was.volume || c.notice != (w ? was.notice : notice))
        return FALSE;
    _snwprintf(tmp, MAX_PATH + 7, L"%ls.new", path);
    tmp[MAX_PATH + 7] = 0;
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return FALSE;
    i = WriteFile(f, out, (DWORD)len, &done, NULL) && done == len;
    CloseHandle(f);
    if (i && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING))
        return TRUE;
    DeleteFileW(tmp);
    return FALSE;
}

static BOOL ini_save(const wchar_t *path, const float *w) { return ini_update(path, w, 0); }
