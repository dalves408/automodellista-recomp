/*
 * Linux: the Win32 calls the game's own sources make that the toolkit's
 * POSIX layer doesn't provide. See include/windows.h.
 */
#include <windows.h>
#undef fopen
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void norm(char *dst, size_t n, const char *src)
{
    snprintf(dst, n, "%s", src ? src : "");
    for (; *dst; dst++) if (*dst == '\\') *dst = '/';
}

FILE *am_fopen(const char *path, const char *mode)
{
    char p[4096];
    norm(p, sizeof p, path);
    return fopen(p, mode);
}

int fopen_s(FILE **f, const char *path, const char *mode)
{
    *f = am_fopen(path, mode);
    return *f ? 0 : errno;
}

DWORD GetModuleFileNameA(HMODULE m, LPSTR buf, DWORD size)
{
    char p[4096];
    ssize_t n;
    char *c;
    (void)m;
    if (!buf || !size) return 0;
    n = readlink("/proc/self/exe", p, sizeof p - 1);
    if (n <= 0) { buf[0] = 0; return 0; }
    p[n] = 0;
    {
        /* AM_ROOT: the install folder, when the programs run from elsewhere (the AppImage: a read-only mount).
         * Everything found beside the program (settings, saves, textures, music, logs) is then found there. */
        const char *root = getenv("AM_ROOT");
        if (root && *root) {
            const char *base = strrchr(p, '/');
            char q[4096];
            snprintf(q, sizeof q, "%s/%s", root, base ? base + 1 : p);
            snprintf(p, sizeof p, "%s", q);
        }
    }
    for (c = p; *c; c++) if (*c == '/') *c = '\\';   /* see windows.h */
    snprintf(buf, size, "%s", p);
    return (DWORD)strlen(buf);
}

DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD size)
{
    const char *v = getenv(name);
    size_t n;
    if (!v) return 0;
    n = strlen(v);
    if (!buf || n + 1 > size) return (DWORD)(n + 1);
    memcpy(buf, v, n + 1);
    return (DWORD)n;
}

int _putenv_s(const char *name, const char *value)
{
    return setenv(name, value ? value : "", 1) ? errno : 0;
}

/* ---- ini files ---------------------------------------------------------
 * The whole file is read for every call: they are few (settings at start,
 * the menu's changes). Names compare without case, as Windows does. */

static char *slurp(const char *file, size_t *len)
{
    FILE *f = am_fopen(file, "rb");
    char *b;
    long n;
    *len = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = (char *)malloc((size_t)(n > 0 ? n : 0) + 1);
    if (!b) { fclose(f); return NULL; }
    *len = n > 0 ? fread(b, 1, (size_t)n, f) : 0;
    b[*len] = 0;
    fclose(f);
    return b;
}

static void trim(char **s, char **e)
{
    while (*s < *e && isspace((unsigned char)**s)) (*s)++;
    while (*e > *s && isspace((unsigned char)(*e)[-1])) (*e)--;
}

/* Walks the file: calls fn for every key=value line of section sect (NULL:
 * every section), with its line's span. Stops when fn returns nonzero. */
typedef int (*IniFn)(void *u, const char *k, size_t kl, const char *v, size_t vl,
                     const char *line, const char *line_end);

static int ini_walk(const char *buf, const char *sect, IniFn fn, void *u,
                    const char **sect_end)
{
    const char *p = buf;
    int in = 0;
    if (sect_end) *sect_end = NULL;
    while (p && *p) {
        const char *ln = p, *nl = strchr(p, '\n');
        char *s = (char *)ln, *e = (char *)(nl ? nl : p + strlen(p));
        const char *line_end = nl ? nl + 1 : e;
        p = nl ? nl + 1 : NULL;
        trim(&s, &e);
        if (s < e && *s == '[') {
            char *r = memchr(s, ']', (size_t)(e - s));
            if (in && sect_end) *sect_end = ln;
            if (in && sect) return 0;
            in = r && strlen(sect) == (size_t)(r - s - 1) && !strncasecmp(s + 1, sect, (size_t)(r - s - 1));
            if (in && sect_end) *sect_end = line_end;
            continue;
        }
        if (!in || s == e || *s == ';' || *s == '#') {
            if (in && sect_end && s != e) *sect_end = line_end;
            continue;
        }
        {
            char *eq = memchr(s, '=', (size_t)(e - s));
            char *ke, *vs;
            if (!eq) continue;
            ke = eq; vs = eq + 1;
            { char *ks = s; trim(&ks, &ke); s = ks; }
            trim(&vs, &e);
            if (sect_end) *sect_end = line_end;
            if (fn && fn(u, s, (size_t)(ke - s), vs, (size_t)(e - vs), ln, line_end)) return 1;
        }
    }
    return 0;
}

typedef struct { const char *key; const char *v; size_t vl; const char *ls, *le; } Find;

static int find_fn(void *u, const char *k, size_t kl, const char *v, size_t vl, const char *ls, const char *le)
{
    Find *f = (Find *)u;
    if (strlen(f->key) != kl || strncasecmp(k, f->key, kl)) return 0;
    f->v = v; f->vl = vl; f->ls = ls; f->le = le;
    return 1;
}

DWORD GetPrivateProfileStringA(LPCSTR sect, LPCSTR key, LPCSTR def, LPSTR out, DWORD size, LPCSTR file)
{
    size_t len;
    char *b = slurp(file, &len);
    Find f;
    const char *v = def ? def : "";
    size_t vl = strlen(v);
    if (!out || !size) { free(b); return 0; }
    memset(&f, 0, sizeof f);
    f.key = key;
    if (b && key && ini_walk(b, sect, find_fn, &f, NULL)) {
        v = f.v; vl = f.vl;
        if (vl >= 2 && (v[0] == '"' || v[0] == '\'') && v[vl - 1] == v[0]) { v++; vl -= 2; }
    }
    if (vl >= size) vl = size - 1;
    memcpy(out, v, vl);
    out[vl] = 0;
    free(b);
    return (DWORD)vl;
}

UINT GetPrivateProfileIntA(LPCSTR sect, LPCSTR key, int def, LPCSTR file)
{
    char v[64];
    if (!GetPrivateProfileStringA(sect, key, "", v, sizeof v, file)) return (UINT)def;
    return (UINT)strtol(v, NULL, 0);
}

typedef struct { char *out; DWORD size, n; } Sect;

static int sect_fn(void *u, const char *k, size_t kl, const char *v, size_t vl, const char *ls, const char *le)
{
    Sect *s = (Sect *)u;
    (void)ls; (void)le;
    if (s->n + kl + vl + 3 > s->size) return 1;
    memcpy(s->out + s->n, k, kl); s->n += (DWORD)kl;
    s->out[s->n++] = '=';
    memcpy(s->out + s->n, v, vl); s->n += (DWORD)vl;
    s->out[s->n++] = 0;
    return 0;
}

DWORD GetPrivateProfileSectionA(LPCSTR sect, LPSTR out, DWORD size, LPCSTR file)
{
    size_t len;
    char *b = slurp(file, &len);
    Sect s;
    if (!out || size < 2) { free(b); return 0; }
    s.out = out; s.size = size; s.n = 0;
    if (b) ini_walk(b, sect, sect_fn, &s, NULL);
    out[s.n] = 0;
    if (s.n) out[s.n + 1 < size ? s.n + 1 : s.n] = 0;
    free(b);
    return s.n;
}

BOOL WritePrivateProfileStringA(LPCSTR sect, LPCSTR key, LPCSTR value, LPCSTR file)
{
    size_t len;
    char *b = slurp(file, &len), path[4096], tmp[4200];
    FILE *f;
    Find fd;
    const char *end = NULL;
    if (!sect || !key) { free(b); return FALSE; }
    norm(path, sizeof path, file);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f) { free(b); return FALSE; }
    memset(&fd, 0, sizeof fd);
    fd.key = key;
    if (b && ini_walk(b, sect, find_fn, &fd, NULL)) {          /* replace the line */
        fwrite(b, 1, (size_t)(fd.ls - b), f);
        if (value) fprintf(f, "%s=%s\n", key, value);
        fputs(fd.le, f);
    } else if (!value) {
        if (b) fputs(b, f);
    } else if (b && (ini_walk(b, sect, NULL, NULL, &end), end)) {   /* append to the section */
        fwrite(b, 1, (size_t)(end - b), f);
        if (end > b && end[-1] != '\n') fputc('\n', f);
        fprintf(f, "%s=%s\n", key, value);
        fputs(end, f);
    } else {                                                    /* a new section */
        if (b && len) { fputs(b, f); if (b[len - 1] != '\n') fputc('\n', f); }
        fprintf(f, "[%s]\n%s=%s\n", sect, key, value);
    }
    free(b);
    if (fclose(f) != 0 || rename(tmp, path) != 0) { unlink(tmp); return FALSE; }
    return TRUE;
}

/* ---- FindFirstFileA ---------------------------------------------------- */

typedef struct { DIR *d; char dir[4096]; char pat[256]; } Finder;

static BOOL find_next(Finder *fi, WIN32_FIND_DATAA *fd)
{
    struct dirent *e;
    while ((e = readdir(fi->d)) != NULL) {
        char full[4400];
        struct stat st;
        if (fnmatch(fi->pat, e->d_name, FNM_CASEFOLD)) continue;
        memset(fd, 0, sizeof *fd);
        snprintf(fd->cFileName, sizeof fd->cFileName, "%s", e->d_name);
        snprintf(full, sizeof full, "%s/%s", fi->dir, e->d_name);
        if (!stat(full, &st)) {
            fd->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            fd->nFileSizeLow = (DWORD)st.st_size;
            fd->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
        }
        return TRUE;
    }
    return FALSE;
}

HANDLE FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA *fd)
{
    Finder *fi = (Finder *)calloc(1, sizeof *fi);
    char p[4096], *sl;
    if (!fi) return INVALID_HANDLE_VALUE;
    norm(p, sizeof p, pattern);
    sl = strrchr(p, '/');
    if (sl) { *sl = 0; snprintf(fi->dir, sizeof fi->dir, "%s", p[0] ? p : "/"); snprintf(fi->pat, sizeof fi->pat, "%s", sl + 1); }
    else { strcpy(fi->dir, "."); snprintf(fi->pat, sizeof fi->pat, "%s", p); }
    fi->d = opendir(fi->dir);
    if (!fi->d || !find_next(fi, fd)) {
        if (fi->d) closedir(fi->d);
        free(fi);
        return INVALID_HANDLE_VALUE;
    }
    return (HANDLE)fi;
}

BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA *fd)
{
    return h && h != INVALID_HANDLE_VALUE && find_next((Finder *)h, fd);
}

BOOL FindClose(HANDLE h)
{
    Finder *fi = (Finder *)h;
    if (!fi || h == INVALID_HANDLE_VALUE) return FALSE;
    closedir(fi->d);
    free(fi);
    return TRUE;
}

BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags)
{
    char a[4096], b[4096];
    (void)flags;
    norm(a, sizeof a, from);
    norm(b, sizeof b, to);
    return rename(a, b) == 0;
}

BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists)
{
    char a[4096], b[4096], buf[65536];
    FILE *in, *out;
    size_t n;
    int ok = 1;
    norm(a, sizeof a, from);
    norm(b, sizeof b, to);
    if (fail_if_exists && access(b, F_OK) == 0) return FALSE;
    if (!(in = fopen(a, "rb"))) return FALSE;
    if (!(out = fopen(b, "wb"))) { fclose(in); return FALSE; }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
    fclose(in);
    if (fclose(out) != 0) ok = 0;
    return ok;
}

/* ---- CRT extras ---------------------------------------------------------- */
#include <sys/random.h>
int rand_s(unsigned int *v)
{
    if (!v) return EINVAL;
    if (getrandom(v, sizeof *v, 0) != (ssize_t)sizeof *v) *v = (unsigned int)random();
    return 0;
}

unsigned long long _strtoui64(const char *s, char **end, int base)
{
    return strtoull(s, end, base);
}
