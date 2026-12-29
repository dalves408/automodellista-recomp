/*
 * am_texjob.c -- see am_texjob.h.
 */
#include "am_texjob.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static CRITICAL_SECTION s_lock;
static HANDLE s_proc, s_thread;
static wchar_t s_stop_file[MAX_PATH];
#define LOCK() EnterCriticalSection(&s_lock)
#define UNLOCK() LeaveCriticalSection(&s_lock)
#else
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
static pthread_mutex_t s_lock_m = PTHREAD_MUTEX_INITIALIZER;
#ifndef __ANDROID__
static pid_t s_pid;
#endif
#define LOCK() pthread_mutex_lock(&s_lock_m)
#define UNLOCK() pthread_mutex_unlock(&s_lock_m)
#endif

static AmTexInfo s_info;          /* what the page shows */
static int s_running;             /* a helper is running (check or install) */
static int s_installing;          /* ... and it is the install */
static int s_got_error;
static int s_stopped;             /* the install was stopped (what came is kept) */
static int s_after;               /* the check after an install that did not finish: 1 stopped, 2 failed */

void (*am_texjob_installed)(void);

static int start(int install);

static void fmt_bytes(char *out, size_t n, unsigned long long b)
{
    if (b >= 1000000000ULL) snprintf(out, n, "%.1f GB", b / 1e9);
    else if (b >= 1000000ULL) snprintf(out, n, "%llu MB", (b + 500000ULL) / 1000000ULL);
    else if (b) snprintf(out, n, "%llu KB", (b + 999ULL) / 1000ULL);
    else out[0] = 0;
}

/* One line from the helper. */
static void on_line(char *line)
{
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\r' || line[len - 1] == '\n' || line[len - 1] == ' ')) line[--len] = 0;
    LOCK();
    if (!strncmp(line, "state ", 6)) {
        char what[16] = "", rev[16] = "";
        unsigned long long bytes = 0;
        sscanf(line + 6, "%15s %llu %15s", what, &bytes, rev);
        int st = !strcmp(what, "current") ? AM_TEX_CURRENT : !strcmp(what, "older") ? AM_TEX_OLDER : AM_TEX_NONE;
        if (st == AM_TEX_CURRENT || (!s_installing && s_after != 2)) {   /* a failure stays on the page */
            s_info.state = st;
            if (st == AM_TEX_CURRENT || !s_after) s_info.text[0] = 0;     /* "stopped" stays as the note */
        }
        fmt_bytes(s_info.download, sizeof s_info.download, bytes);
        snprintf(s_info.revision, sizeof s_info.revision, "%s", rev);
    } else if (!strncmp(line, "progress ", 9)) {
        char *end;
        long pm = strtol(line + 9, &end, 10);
        if (*end == ' ') end++;
        s_info.state = AM_TEX_BUSY;
        s_info.permille = (int)pm;
        snprintf(s_info.text, sizeof s_info.text, "%s", end);
    } else if (!strncmp(line, "error ", 6)) {
        s_info.state = AM_TEX_FAILED;
        snprintf(s_info.text, sizeof s_info.text, "%s", line + 6);
        s_got_error = 1;
    } else if (!strcmp(line, "stopped")) {
        s_info.state = AM_TEX_NONE;
        snprintf(s_info.text, sizeof s_info.text, "%s", "Stopped. What was downloaded is kept: download goes on from there.");
        s_got_error = s_stopped = 1;
    }
    UNLOCK();
}

/* The helper ended (its output closed). An install that did not finish is followed by a check, for what is left
 * to download. */
static void on_end(int ok)
{
    int recheck;
    if (ok && s_installing && am_texjob_installed) am_texjob_installed();   /* before the page says it is there */
    LOCK();
    recheck = s_installing && !ok;
    if (recheck) s_after = s_stopped ? 1 : 2;
    if (!ok && !s_got_error) {
        if (s_installing) {
            s_info.state = AM_TEX_FAILED;
            snprintf(s_info.text, sizeof s_info.text, "%s", "The texture installer stopped without saying why.");
        } else if (s_info.state == AM_TEX_CHECKING)
            s_info.state = AM_TEX_UNAVAILABLE;
    } else if (s_info.state == AM_TEX_BUSY)
        s_info.state = AM_TEX_NONE;
    s_running = s_installing = 0;
    UNLOCK();
    if (recheck) start(0);
}

#ifdef _WIN32
/* ---- Windows: am_texture_download.exe beside Config.exe -------------------------------------------------------- */

static wchar_t s_dir[MAX_PATH];

static DWORD WINAPI reader(void *pipe)
{
    char buf[4096], line[1024];
    size_t used = 0;
    DWORD got, code = 1;
    HANDLE proc;
    while (ReadFile((HANDLE)pipe, buf, sizeof buf, &got, NULL) && got) {
        DWORD i;
        for (i = 0; i < got; i++) {
            if (buf[i] == '\n') { line[used] = 0; on_line(line); used = 0; }
            else if (used < sizeof line - 1) line[used++] = buf[i];
        }
    }
    CloseHandle((HANDLE)pipe);
    LOCK();
    proc = s_proc;
    UNLOCK();
    if (proc) {
        WaitForSingleObject(proc, 5000);
        GetExitCodeProcess(proc, &code);
    }
    on_end(code == 0);
    return 0;
}

static int start(int install)
{
    wchar_t exe[MAX_PATH], cmd[3 * MAX_PATH + 96];
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr, nul;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    swprintf(exe, MAX_PATH, L"%ls\\am_texture_download.exe", s_dir);
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return 0;
    if (install) {
        wchar_t tmp[MAX_PATH];
        if (!GetTempPathW(MAX_PATH, tmp)) wcscpy(tmp, L".\\");
        swprintf(s_stop_file, MAX_PATH, L"%lsam-texture-stop-%lu", tmp, GetCurrentProcessId());
        DeleteFileW(s_stop_file);
        swprintf(cmd, sizeof cmd / sizeof cmd[0], L"\"%ls\" --install \"%ls\" --parent %lu --stop \"%ls\"", exe, s_dir,
                 GetCurrentProcessId(), s_stop_file);
    } else
        swprintf(cmd, sizeof cmd / sizeof cmd[0], L"\"%ls\" --check \"%ls\"", exe, s_dir);
    if (!CreatePipe(&rd, &wr, &sa, 0)) return 0;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = wr;
    if (!CreateProcessW(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, s_dir, &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        return 0;
    }
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    CloseHandle(pi.hThread);
    LOCK();
    if (s_proc) CloseHandle(s_proc);
    s_proc = pi.hProcess;
    s_running = 1;
    s_installing = install;
    s_got_error = 0;
    UNLOCK();
    if (s_thread) CloseHandle(s_thread);
    s_thread = CreateThread(NULL, 0, reader, rd, 0, NULL);
    return 1;
}

static void stop(void)
{
    if (s_stop_file[0]) {
        HANDLE h = CreateFileW(s_stop_file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
}

void am_texjob_init(void)
{
    wchar_t *slash;
    InitializeCriticalSection(&s_lock);
    GetModuleFileNameW(NULL, s_dir, MAX_PATH);
    slash = wcsrchr(s_dir, L'\\');
    if (slash) *slash = 0;
    s_info.state = AM_TEX_CHECKING;
    if (!start(0)) s_info.state = AM_TEX_UNAVAILABLE;
}

void am_texjob_shutdown(void)
{
    int busy;
    LOCK();
    busy = s_running && s_installing;
    UNLOCK();
    if (!busy) return;
    stop();
    if (s_thread) WaitForSingleObject(s_thread, 8000);   /* it cleans up its staging folder */
}

#elif defined(__ANDROID__)
/* ---- Android: TextureJob.java, a thread of the app ------------------------------------------------------------- */

int am_android_textures(int what);         /* am_android.c: 0 look, 1 install, -1 stop */

void am_texjob_line(char *line) { on_line(line); }
void am_texjob_end(int ok) { on_end(ok); }

static int start(int install)
{
    LOCK();
    s_running = 1;
    s_installing = install;
    s_got_error = 0;
    UNLOCK();
    if (am_android_textures(install)) return 1;
    LOCK();
    s_running = s_installing = 0;
    UNLOCK();
    return 0;
}

static void stop(void) { am_android_textures(-1); }

void am_texjob_init(void)
{
    s_info.state = AM_TEX_CHECKING;
    if (!start(0)) s_info.state = AM_TEX_UNAVAILABLE;
}

void am_texjob_shutdown(void) { if (am_texjob_busy()) stop(); }

#else
/* ---- Linux: the AppImage's Setup (AM_APPRUN --get-textures) ----------------------------------------------------- */

static char s_dir[PATH_MAX];

static void *reader(void *arg)
{
    int fd = (int)(long)arg, status = 0, ok;
    char buf[4096], line[1024];
    size_t used = 0;
    ssize_t got;
    pid_t pid;
    while ((got = read(fd, buf, sizeof buf)) > 0 || (got < 0 && errno == EINTR)) {
        ssize_t i;
        for (i = 0; i < got; i++) {
            if (buf[i] == '\n') { line[used] = 0; on_line(line); used = 0; }
            else if (used < sizeof line - 1) line[used++] = buf[i];
        }
    }
    close(fd);
    LOCK();
    pid = s_pid;
    UNLOCK();
    ok = pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    LOCK();
    s_pid = 0;
    UNLOCK();
    on_end(ok);
    return NULL;
}

static int start(int install)
{
    const char *run = getenv("AM_APPRUN");
    int fds[2];
    pid_t pid;
    pthread_t t;
    if (!run || !*run || !s_dir[0] || pipe(fds) != 0) return 0;
    pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return 0; }
    if (pid == 0) {
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        setpgid(0, 0);
        if (install) prctl(PR_SET_PDEATHSIG, SIGTERM);     /* the game quits, or crashes: this stops too */
        { int f; for (f = 3; f < 1024; f++) close(f); }    /* the game's sockets and devices are not the installer's */
        if (install) execl(run, run, "--get-textures", s_dir, (char *)NULL);
        else execl(run, run, "--get-textures", s_dir, "--check", (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    LOCK();
    s_pid = pid;
    s_running = 1;
    s_installing = install;
    s_got_error = 0;
    UNLOCK();
    if (pthread_create(&t, NULL, reader, (void *)(long)fds[0]) != 0) {
        close(fds[0]);
        return 1;
    }
    pthread_detach(t);
    return 1;
}

static void stop(void)
{
    pid_t pid;
    LOCK();
    pid = s_pid;
    UNLOCK();
    if (pid > 0) kill(-pid, SIGTERM);     /* its group: Setup and the 7-Zip it runs */
}

void am_texjob_init(void)
{
    const char *root = getenv("AM_ROOT");
    signal(SIGPIPE, SIG_IGN);
    if (root && *root) snprintf(s_dir, sizeof s_dir, "%s", root);
    s_info.state = AM_TEX_CHECKING;
    if (!start(0)) s_info.state = AM_TEX_UNAVAILABLE;
}

void am_texjob_shutdown(void)
{
    int i, busy;
    LOCK();
    busy = s_running && s_installing;
    UNLOCK();
    if (!busy) return;
    stop();
    for (i = 0; i < 80 && am_texjob_busy(); i++) usleep(100000);   /* it cleans up what it was unpacking */
}
#endif

/* ---- both ------------------------------------------------------------------------------------------------------ */

void am_texjob_info(AmTexInfo *t)
{
    LOCK();
    *t = s_info;
    UNLOCK();
}

int am_texjob_busy(void)
{
    int r;
    LOCK();
    r = s_running;
    UNLOCK();
    return r;
}

void am_texjob_go(void)
{
    int running, installing;
    LOCK();
    running = s_running;
    installing = s_installing;
    UNLOCK();
    if (running) {
        if (installing) stop();
        return;
    }
    LOCK();
    s_after = s_stopped = 0;
    s_info.state = AM_TEX_BUSY;
    s_info.permille = -1;
    snprintf(s_info.text, sizeof s_info.text, "%s", "Starting...");
    UNLOCK();
    if (!start(1)) {
        LOCK();
        s_info.state = AM_TEX_FAILED;
        snprintf(s_info.text, sizeof s_info.text, "%s", "The texture installer could not be started.");
        UNLOCK();
    }
}
