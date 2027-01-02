/**
 * Auto Modellista - Recompiled Game Entry Point, Linux.
 *
 * The Linux twin of src/main.c: the same boot sequence (XBE, memory layout,
 * APU, USB, kernel, bridge, guest entry), with the Windows-only parts done the
 * POSIX way:
 *   - the run's log: SaveData/logs/automodellista-<date>-<time>.log, written
 *     by a thread of its own; everything still reaches the original stderr
 *   - trapped hardware registers (APU, AC'97, USB OHCI) through SIGSEGV/SIGBUS
 *     and the toolkit's xbox_PosixMmioFault, in place of the vectored handler
 *   - paths with '/', the exe's folder from /proc/self/exe
 *
 * Game folder: [game] dir= in automodellista.ini next to the binary, else a
 * "game" folder next to it, else AM_GAME_DIR (the checkout's game_files).
 * Saves: [game] saves=, else AM_SAVE_DIR, else SaveData next to the binary
 * when that folder is writable, else $XDG_DATA_HOME/automodellista-recomp
 * (~/.local/share/automodellista-recomp).
 */
#define _GNU_SOURCE
#include <windows.h>
#include "../am_version.h"
#undef fopen
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <dirent.h>
#ifndef __ANDROID__
#include <execinfo.h>
#else
#include <dlfcn.h>
#include <sys/system_properties.h>
#include <unwind.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>      /* main is SDL_main here: SDLActivity calls it (android/) */
#endif
#include <sys/select.h>

#include <xbox/xboxrecomp.h>
#include "am_config.h"

int recomp_dispatch_init(void);

extern RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp;
extern RECOMP_TLS uint32_t g_ebx, g_esi, g_edi;
extern ptrdiff_t g_xbox_mem_offset;

#define GAME_ENTRY_POINT 0x0017A750u
#ifndef AM_GAME_DIR
#define AM_GAME_DIR "game"
#endif

static char g_exe_dir[4096];
static char g_game_dir[4096] = AM_GAME_DIR;
static char g_game_xbe[4200] = AM_GAME_DIR "/default.xbe";
static char g_save_dir[4096];
static char g_ini[4200];

extern void xbe_entry_point(void);

typedef struct MCPXAPUState MCPXAPUState;
extern MCPXAPUState *mcpx_apu_init_standalone(uint8_t *ram_ptr);
extern MCPXAPUState *g_apu_state;
extern int xbox_PosixMmioFault(void *ucv, uintptr_t fault);

static int file_exists(const char *p)
{
    struct stat st;
    return !stat(p, &st) && S_ISREG(st.st_mode);
}

static int dir_writable(const char *p)
{
    char t[4200];
    int fd;
    snprintf(t, sizeof t, "%s/.am_write_test", p);
    fd = open(t, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) return 0;
    close(fd);
    unlink(t);
    return 1;
}

static void mkdirs(const char *p)
{
    char b[4096], *c;
    snprintf(b, sizeof b, "%s", p);
    for (c = b + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(b, 0755); *c = '/'; }
    mkdir(b, 0755);
}

static void exe_dir(void)
{
    ssize_t n = readlink("/proc/self/exe", g_exe_dir, sizeof g_exe_dir - 1);
    char *sl;
    const char *root = getenv("AM_ROOT");   /* the install folder when run from elsewhere (the AppImage) */
    if (root && *root) { snprintf(g_exe_dir, sizeof g_exe_dir, "%s", root); }
    else if (n <= 0) { strcpy(g_exe_dir, "."); }
    else {
        g_exe_dir[n] = 0;
        sl = strrchr(g_exe_dir, '/');
        if (sl) *sl = 0;
    }
    snprintf(g_ini, sizeof g_ini, "%s/automodellista.ini", g_exe_dir);
}

static void resolve_game_dir(void)
{
    char cand[4200];
    if (file_exists(g_ini)) {
        char dir[4096], sect[8192], *k;
        GetPrivateProfileStringA("game", "dir", "", dir, sizeof dir, g_ini);
        if (dir[0]) {
            snprintf(cand, sizeof cand, "%s/default.xbe", dir);
            if (file_exists(cand)) {
                snprintf(g_game_dir, sizeof g_game_dir, "%s", dir);
                snprintf(g_game_xbe, sizeof g_game_xbe, "%s", cand);
            } else
                fprintf(stderr, "[CONFIG] %s: no default.xbe in [game] dir=%s\n", g_ini, dir);
        }
        if (GetPrivateProfileSectionA("settings", sect, sizeof sect, g_ini)) {
            for (k = sect; *k; k += strlen(k) + 1) {
                char *eq = strchr(k, '=');
                if (!eq || k[0] == ';') continue;
                *eq = 0;
                if (!getenv(k)) setenv(k, eq + 1, 1);
                *eq = '=';
            }
        }
        if (file_exists(g_game_xbe)) {
            fprintf(stderr, "[CONFIG] game folder: %s (from %s)\n", g_game_dir, g_ini);
            return;
        }
    }
    snprintf(cand, sizeof cand, "%s/game/default.xbe", g_exe_dir);
    if (file_exists(cand)) {
        snprintf(g_game_dir, sizeof g_game_dir, "%s/game", g_exe_dir);
        snprintf(g_game_xbe, sizeof g_game_xbe, "%s", cand);
    }
    fprintf(stderr, "[CONFIG] game folder: %s\n", g_game_dir);
}

static const char *resolve_save_dir(void)
{
    char v[4096];
    const char *e;
    if (g_save_dir[0]) return g_save_dir;
    GetPrivateProfileStringA("game", "saves", "", v, sizeof v, g_ini);
    if (v[0]) {
        if (v[0] == '/') snprintf(g_save_dir, sizeof g_save_dir, "%s", v);
        else snprintf(g_save_dir, sizeof g_save_dir, "%s/%s", g_exe_dir, v);
    } else if ((e = getenv("AM_SAVE_DIR")) && *e) {
        snprintf(g_save_dir, sizeof g_save_dir, "%s", e);
    } else if (dir_writable(g_exe_dir)) {
        snprintf(g_save_dir, sizeof g_save_dir, "%s/SaveData", g_exe_dir);
    } else {
        const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
        if (x && *x) snprintf(g_save_dir, sizeof g_save_dir, "%s/automodellista-recomp", x);
        else snprintf(g_save_dir, sizeof g_save_dir, "%s/.local/share/automodellista-recomp", h ? h : ".");
    }
    mkdirs(g_save_dir);
    return g_save_dir;
}

const char *am_save_dir(void) { return resolve_save_dir(); }

/* hddinfo.txt's "XboxHDKey: .." line: the hard-drive key, 32 hex digits
 * (as main.c; the Identity files are listed there). */
static int hdkey_from(const char *path, char out[33])
{
    FILE *f = fopen(path, "r");
    char line[256];
    int n = 0;
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        const char *q = strstr(line, "XboxHDKey");
        if (!q) continue;
        for (q += 9; *q && n < 32; q++)
            if ((*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'f') || (*q >= 'A' && *q <= 'F'))
                out[n++] = *q;
        break;
    }
    fclose(f);
    out[n] = 0;
    memset(line, 0, sizeof line);
    return n == 32;
}

static void am_net_setup(void)
{
    const char *save = resolve_save_dir();
    char p[4300], v[512], key[33];
    snprintf(p, sizeof p, "%s/Identity", save);
    mkdirs(p);
    snprintf(p, sizeof p, "%s/Identity/hddinfo.txt", save);
    if (!getenv("RECOMP_XBOX_HDKEY") && hdkey_from(p, key)) setenv("RECOMP_XBOX_HDKEY", key, 1);
    memset(key, 0, sizeof key);
    snprintf(p, sizeof p, "%s/Identity/eeprom.bin", save);
    if (!getenv("RECOMP_XBOX_EEPROM") && file_exists(p)) setenv("RECOMP_XBOX_EEPROM", p, 1);
    snprintf(p, sizeof p, "%s/Identity/eepromkey.bin", save);
    if (!getenv("RECOMP_XBOX_EEPROM_KEY") && !getenv("RECOMP_XBOX_EEPROM_KEY_FILE") && file_exists(p))
        setenv("RECOMP_XBOX_EEPROM_KEY_FILE", p, 1);
    snprintf(p, sizeof p, "%s/Identity/titlekeys.bin", save);
    if (!getenv("RECOMP_XBOX_TITLE_KEYS") && file_exists(p)) setenv("RECOMP_XBOX_TITLE_KEYS", p, 1);
    GetPrivateProfileStringA("network", "peers", "", v, sizeof v, g_ini);
    if (v[0] && !getenv("RECOMP_NET_PEERS")) {
        setenv("RECOMP_NET_PEERS", v, 1);
        fprintf(stderr, "[NET] system link peers from automodellista.ini\n");
    }
    GetPrivateProfileStringA("network", "xemu", "", v, sizeof v, g_ini);
    if (v[0] && !getenv("RECOMP_NET_XEMU")) {
        setenv("RECOMP_NET_XEMU", v, 1);
        fprintf(stderr, "[NET] system link with xemu\n");
    }
    if (!getenv("RECOMP_XBOX_LAN_KEY") && GetPrivateProfileIntA("network", "real_xbox", 0, g_ini) == 1) {
        snprintf(p, sizeof p, "%s/Identity/lankey.bin", save);
        if (getenv("RECOMP_XBOX_TITLE_KEYS")) {             /* the LAN key from titlekeys.bin */
            setenv("RECOMP_XBOX_TITLE_LAN_KEY", "1", 1);
            fprintf(stderr, "[NET] system link with xemu and real Xboxes (the real LAN key)\n");
        } else if (file_exists(p)) {
            setenv("RECOMP_XBOX_LAN_KEY", p, 1);
            fprintf(stderr, "[NET] system link with xemu and real Xboxes (the real LAN key)\n");
        } else
            fprintf(stderr, "[NET] real_xbox=1 but no Identity/lankey.bin: run Insignia setup "
                            "with your BIOS; system link stays with other copies of this port\n");
    }
}

/* Same defaults as main.c, less what Linux doesn't have yet. */
static void apply_default_settings(void)
{
    static const char *const defaults[][2] = {
        { "AM_D3D11",                  "1" },      /* the GPU renderer: Vulkan here (src/vk) */
        { "AM_ASPECT",                 "auto" },
        { "RECOMP_STRIP_ALT_WINDING",  "1" },
        { "RECOMP_AC97_READY",         "1" },
        { "RECOMP_VBLANK",             "paced" },
        { "RECOMP_PB_EXEC",            "1" },
        { "RECOMP_TITLE_KEVENTS",      "1" },
        { "RECOMP_USB",                "1" },
        { "RECOMP_CONTIG_AVOID_IMAGE", "1" },
        { "RECOMP_HEAP_RECLAIM",       "1" },
        { "RECOMP_AUDIO_BUF_SAMPLES",  "1024" },
        { "RECOMP_AUDIO_BUF_COUNT",    "6" },
        { "RECOMP_GUEST_CPUS",         "0" },
        { "RECOMP_NET",                "1" },      /* Ethernet: Xbox Live (Insignia) and system link */
        { "RECOMP_KEYBOARD",           "1" },
        { "RECOMP_DISPATCH_GATE",      "1" },
    };
    size_t i;
    for (i = 0; i < sizeof defaults / sizeof defaults[0]; i++)
        if (!getenv(defaults[i][0])) setenv(defaults[i][0], defaults[i][1], 1);
}

/* ---- the run's log ----------------------------------------------------- */

#define LOG_KEEP 5
#define LOG_CAP  (20u << 20)
static int s_log_rd = -1, s_log_fd = -1, s_tee_fd = -1;
static pthread_mutex_t s_log_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_log_path[4400];
static unsigned long long s_log_bytes;
static char s_home[4096], s_user[128];
static size_t s_home_len, s_user_len;
static char s_line[8192];
static size_t s_line_len;

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void prune_logs(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    char *names[256];
    int n = 0, i;
    if (!d) return;
    while ((e = readdir(d)) && n < 256)
        if (!strncmp(e->d_name, "automodellista-", 15) && strstr(e->d_name, ".log"))
            names[n++] = strdup(e->d_name);
    closedir(d);
    qsort(names, (size_t)n, sizeof names[0], by_name);
    for (i = 0; i < n; i++) {
        if (i < n - (LOG_KEEP - 1)) {
            char p[4400];
            snprintf(p, sizeof p, "%s/%s", dir, names[i]);
            unlink(p);
        }
        free(names[i]);
    }
}

static void log_write_raw(const char *s, size_t n)
{
    if (s_log_fd >= 0 && write(s_log_fd, s, n) > 0) s_log_bytes += n;
    if (s_tee_fd >= 0 && write(s_tee_fd, s, n) < 0) {}
}

/* A whole line: the home folder and user name hidden, the size cap kept. */
static void log_emit_line(const char *s, size_t n)
{
    char out[sizeof s_line + 512];
    size_t i = 0, o = 0;
    if (s_log_bytes > LOG_CAP && !(n > 6 && (!strncmp(s, "[CRASH", 6) || !strncmp(s, "[EXIT]", 6)))) return;
    while (i < n && o + 16 < sizeof out) {
        if (s_home_len && n - i >= s_home_len && !strncmp(s + i, s_home, s_home_len)) {
            memcpy(out + o, "~", 1); o += 1; i += s_home_len;
        } else if (s_user_len && n - i >= s_user_len && !strncmp(s + i, s_user, s_user_len)) {
            memcpy(out + o, "$USER", 5); o += 5; i += s_user_len;
        } else out[o++] = s[i++];
    }
    log_write_raw(out, o);
}

static int log_copy_some(int block)
{
    char buf[4096];
    ssize_t n, i;
    if (!block) {
        int fl = fcntl(s_log_rd, F_GETFL);
        fcntl(s_log_rd, F_SETFL, fl | O_NONBLOCK);
        n = read(s_log_rd, buf, sizeof buf);
        fcntl(s_log_rd, F_SETFL, fl);
    } else n = read(s_log_rd, buf, sizeof buf);
    if (n <= 0) return 0;
    for (i = 0; i < n; i++) {
        s_line[s_line_len++] = buf[i];
        if (buf[i] == '\n' || s_line_len == sizeof s_line) { log_emit_line(s_line, s_line_len); s_line_len = 0; }
    }
    return 1;
}

static void *log_writer(void *u)
{
    (void)u;
    for (;;) {
        {   /* wait for data without holding the lock */
            fd_set fs;
            FD_ZERO(&fs);
            FD_SET(s_log_rd, &fs);
            if (select(s_log_rd + 1, &fs, NULL, NULL, NULL) <= 0) continue;
        }
        pthread_mutex_lock(&s_log_lock);
        while (log_copy_some(0)) {}
        pthread_mutex_unlock(&s_log_lock);
    }
    return NULL;
}

void am_log_drain(void)
{
    fflush(stdout);
    fflush(stderr);
    if (s_log_rd < 0) return;
    if (!pthread_mutex_trylock(&s_log_lock)) {
        while (log_copy_some(0)) {}
        if (s_line_len) { log_emit_line(s_line, s_line_len); s_line_len = 0; }
        pthread_mutex_unlock(&s_log_lock);
    } else usleep(100000);
    if (s_log_fd >= 0) fsync(s_log_fd);
}

static void log_build_line(void)
{
    struct utsname u;
    char cpu[128] = "?", line[512], os[160] = "Linux";
    long mem_kb = 0;
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (f) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "model name", 10)) {
                char *c = strchr(line, ':');
                if (c) { snprintf(cpu, sizeof cpu, "%s", c + 2); cpu[strcspn(cpu, "\n")] = 0; }
                break;
            }
        fclose(f);
    }
    if ((f = fopen("/proc/meminfo", "r"))) {
        if (fgets(line, sizeof line, f)) sscanf(line, "MemTotal: %ld", &mem_kb);
        fclose(f);
    }
    if ((f = fopen("/etc/os-release", "r"))) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "PRETTY_NAME=", 12)) {
                char *v = line + 12;
                v[strcspn(v, "\n")] = 0;
                if (*v == '"') { v++; v[strcspn(v, "\"")] = 0; }
                snprintf(os, sizeof os, "%s", v);
            }
        fclose(f);
    }
#ifdef __ANDROID__
    {
        char rel[PROP_VALUE_MAX] = "?", mk[PROP_VALUE_MAX] = "", md[PROP_VALUE_MAX] = "", soc[PROP_VALUE_MAX] = "?";
        __system_property_get("ro.build.version.release", rel);
        __system_property_get("ro.product.manufacturer", mk);
        __system_property_get("ro.product.model", md);
        __system_property_get("ro.board.platform", soc);
        snprintf(os, sizeof os, "Android %.20s, %.50s %.50s", rel, mk, md);
        snprintf(cpu, sizeof cpu, "%s", soc);
    }
#define AM_OS_NAME "Android"
#else
#define AM_OS_NAME "Linux"
#endif
    uname(&u);
    fprintf(stderr, "[BUILD] Auto Modellista Recomp %s (" AM_OS_NAME ") | %s, kernel %s | %s, %ld logical CPUs | %ld GB%s\n",
            AM_VERSION_STR, os, u.release, cpu, sysconf(_SC_NPROCESSORS_ONLN), (mem_kb + (1 << 19)) >> 20,
            getenv("SteamDeck") ? " | Steam Deck" : "");
}

static void log_start(void)
{
    char dir[4300];
    int p[2];
    time_t now = time(NULL);
    struct tm tm;
    const char *h = getenv("HOME"), *u = getenv("USER");
    const char *ub = getenv("RECOMP_LOG_UNBUFFERED"), *as = getenv("AM_LOG_ASYNC");

    snprintf(s_home, sizeof s_home, "%s", h ? h : "");
    snprintf(s_user, sizeof s_user, "%s", u ? u : "");
    s_home_len = strlen(s_home) >= 4 ? strlen(s_home) : 0;
    s_user_len = strlen(s_user) >= 3 ? strlen(s_user) : 0;

    snprintf(dir, sizeof dir, "%s/logs", resolve_save_dir());
    mkdirs(dir);
    prune_logs(dir);
    localtime_r(&now, &tm);
    snprintf(s_log_path, sizeof s_log_path, "%s/automodellista-%04d%02d%02d-%02d%02d%02d.log", dir,
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    if ((ub && ub[0] == '1') || (as && as[0] == '0')) {
        if (freopen(s_log_path, "w", stderr)) { setvbuf(stderr, NULL, _IONBF, 0); }
        return;
    }
    s_log_fd = open(s_log_path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    s_tee_fd = dup(STDERR_FILENO);
    if (pipe(p)) return;
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETPIPE_SZ, 1 << 20);
    s_log_rd = p[0];
    fflush(stdout);
    fflush(stderr);
    dup2(p[1], STDERR_FILENO);
    dup2(p[1], STDOUT_FILENO);
    close(p[1]);
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    setvbuf(stderr, NULL, _IOFBF, 1 << 20);
    {
        extern void (*volatile xbox_exit_hook)(void);
        pthread_t t;
        xbox_exit_hook = am_log_drain;
        pthread_create(&t, NULL, log_writer, NULL);
        pthread_detach(t);
    }
}

static void log_settings_line(void)
{
    static const char *const keys[] = { "AM_RENDER_SCALE", "AM_RENDER_SCALE_LIMIT", "AM_ASPECT", "AM_BORDER", "AM_HUD", "AM_AA", "AM_ANISO",
        "AM_TEX_PACK", "AM_PRESENT_FILTER", "AM_FULLSCREEN", "AM_VSYNC", "RECOMP_KEYBOARD", "RECOMP_NET",
        "AM_UNCAPPED", "AM_UNLOCK_ALL", "AM_VK_API", "AM_VK_DEVICE" };
    char line[1024];
    int n = snprintf(line, sizeof line, "[SETTINGS]"), i;
    for (i = 0; i < (int)(sizeof keys / sizeof keys[0]) && n < (int)sizeof line - 64; i++) {
        const char *v = getenv(keys[i]);
        if (v && *v) n += snprintf(line + n, sizeof line - n, " %s=%s", keys[i], v);
    }
    fprintf(stderr, "%s\n[CONFIG] log: %s\n", line, s_log_path);
}

static void *log_flusher(void *u)
{
    (void)u;
    for (;;) { usleep(250000); fflush(stderr); fflush(stdout); }
    return NULL;
}

/* ---- faults -------------------------------------------------------------- */

static struct sigaction s_prev_segv, s_prev_bus;

#if defined(__aarch64__)
#define CTX_PC(uc) ((unsigned long long)(uc)->uc_mcontext.pc)
#define PC_NAME "PC"
#else
#define CTX_PC(uc) ((unsigned long long)(uc)->uc_mcontext.gregs[REG_RIP])
#define PC_NAME "RIP"
#endif

#ifdef __ANDROID__
/* bionic's backtrace() needs API 33. */
struct bt_state { int n; };
static _Unwind_Reason_Code bt_frame(struct _Unwind_Context *c, void *arg)
{
    struct bt_state *s = (struct bt_state *)arg;
    uintptr_t pc = _Unwind_GetIP(c);
    Dl_info di;
    if (!pc || s->n >= 32) return _URC_END_OF_STACK;
    if (dladdr((void *)pc, &di) && di.dli_fname) {
        const char *b = strrchr(di.dli_fname, '/');
        fprintf(stderr, "    #%02d %s+0x%llx (%s)\n", s->n, b ? b + 1 : di.dli_fname,
                (unsigned long long)(pc - (uintptr_t)di.dli_fbase), di.dli_sname ? di.dli_sname : "?");
    } else
        fprintf(stderr, "    #%02d 0x%llx\n", s->n, (unsigned long long)pc);
    s->n++;
    return _URC_NO_REASON;
}
#endif

static void fault_handler(int sig, siginfo_t *si, void *ucv)
{
    uintptr_t fault = (uintptr_t)si->si_addr;
    ucontext_t *uc = (ucontext_t *)ucv;
    static volatile int in_crash;
    if (xbox_PosixMmioFault(ucv, fault)) return;
    if (in_crash++) _exit(128 + sig);
    fprintf(stderr, "[CRASH] %s at " PC_NAME "=0x%llX, fault addr=0x%llX\n", sig == SIGBUS ? "SIGBUS" : "SIGSEGV",
            CTX_PC(uc), (unsigned long long)fault);
    fprintf(stderr, "  Xbox regs: eax=0x%08X ecx=0x%08X edx=0x%08X esp=0x%08X\n", g_eax, g_ecx, g_edx, g_esp);
    fprintf(stderr, "  Xbox regs: ebx=0x%08X esi=0x%08X edi=0x%08X\n", g_ebx, g_esi, g_edi);
    fprintf(stderr, "  Xbox VA of fault: 0x%08X\n", (uint32_t)(fault - (uintptr_t)g_xbox_mem_offset));
#ifdef __ANDROID__
    {
        struct bt_state s = { 0 };
        _Unwind_Backtrace(bt_frame, &s);
        fflush(stderr);
    }
#else
    {
        void *bt[32];
        int n = backtrace(bt, 32);
        fflush(stderr);
        backtrace_symbols_fd(bt, n, STDERR_FILENO);
    }
#endif
    if (g_xbox_mem_offset && g_esp) {
        const uint32_t *sp = (const uint32_t *)((uintptr_t)g_xbox_mem_offset + g_esp);
        int i, shown = 0;
        fprintf(stderr, "  guest stack (return addresses, innermost first):\n");
        for (i = 0; i < 256 && shown < 24; i++)
            if (sp[i] > g_xbox_code_lo && sp[i] < g_xbox_code_hi) {
                fprintf(stderr, "    [esp+%-4d] 0x%08X\n", i * 4, sp[i]);
                shown++;
            }
    }
    am_log_drain();
    {
        struct sigaction *prev = sig == SIGBUS ? &s_prev_bus : &s_prev_segv;
        sigaction(sig, prev, NULL);
    }
    raise(sig);
}

static void install_fault_handler(void)
{
    struct sigaction sa;
    static char alt[1 << 16];
    stack_t ss;
    ss.ss_sp = alt; ss.ss_size = sizeof alt; ss.ss_flags = 0;
    sigaltstack(&ss, NULL);
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = fault_handler;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &s_prev_segv);
    sigaction(SIGBUS, &sa, &s_prev_bus);
}

/* ---- quit signals -------------------------------------------------------- */

/* SIGTERM (Steam's "Exit game", a session ending, kill), SIGINT (Ctrl+C) and SIGHUP (its terminal closed) end the
 * game as closing its window does. SDL would make them a quit event, but the toolkit's pad reader turns SDL's
 * signal handlers off (SDL_HINT_NO_SIGNAL_HANDLERS), so they ended the process on the spot. The handler only notes
 * the signal: the window's event pump (d3d11_backend.c, every frame and under the menu) quits with the log written.
 * If it is not reached within 5 s (a long load, a hang) SIGALRM's default action ends the process, and a second
 * signal ends it at once. */
static volatile sig_atomic_t s_quit_signal;

int am_quit_signal(void)
{
    return (int)s_quit_signal;
}

static void quit_signal(int sig)
{
    if (s_quit_signal) _exit(128 + sig);
    s_quit_signal = sig;
    alarm(5);
}

static void install_quit_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = quit_signal;
    sa.sa_flags = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
}

static int load_xbe(const char *path, void **out, size_t *size)
{
    FILE *f = fopen(path, "rb");
    long n;
    void *d;
    if (!f) { fprintf(stderr, "Cannot open XBE: %s\n", path); return 0; }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || !(d = malloc((size_t)n))) { fclose(f); return 0; }
    if (fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); fclose(f); return 0; }
    fclose(f);
    *out = d;
    *size = (size_t)n;
    return 1;
}

/* The recompiled game, on the thread xbox_HostWindowMain gives it (the main
 * thread keeps the SDL window and its events). g_esp is per thread. */
static int guest_main(void)
{
    stack_t ss;
    memset(&ss, 0, sizeof ss);
    ss.ss_size = 1 << 16;
    ss.ss_sp = malloc(ss.ss_size);
    if (ss.ss_sp) sigaltstack(&ss, NULL);
    g_esp = XBOX_STACK_TOP;
    xbe_entry_point();
    return 0;
}

int main(int argc, char **argv)
{
    void *xbe = NULL;
    size_t xbe_size = 0;
    (void)argc; (void)argv;

#ifdef __ANDROID__
    { extern void am_android_boot(void); am_android_boot(); }   /* src/android: the app's folder, the game's core */
#endif
    exe_dir();
    log_start();
    {
        pthread_t t;
        pthread_create(&t, NULL, log_flusher, NULL);
        pthread_detach(t);
    }
    log_build_line();
    resolve_game_dir();
    apply_default_settings();
    am_language_env(am_opt_get(OPT_LANGUAGE, 1));
    log_settings_line();
#ifdef AM_HAVE_RENDERER
    {   /* racing wheels into the first controller (am_wheel.c), as on Windows */
        extern void am_wheel_install(void);
        am_wheel_install();
    }
#endif

    printf("=== Auto Modellista - Static Recompilation (" AM_OS_NAME ") ===\n");
    install_fault_handler();
    install_quit_signals();

    if (!load_xbe(g_game_xbe, &xbe, &xbe_size)) {
        fprintf(stderr, "[BOOT] no default.xbe. Put the game files in a 'game' folder next to this program,\n"
                        "       or set [game] dir= in automodellista.ini.\n");
        am_log_drain();
        return 1;
    }
    printf("XBE loaded: %zu bytes\n", xbe_size);
    if (!xbox_MemoryLayoutInit(xbe, xbe_size)) {
        fprintf(stderr, "[BOOT] Xbox memory layout failed: the address range may be unavailable\n");
        am_log_drain();
        free(xbe);
        return 1;
    }
    g_xbox_mem_offset = xbox_GetMemoryOffset();
    xbox_Nv2aMirrorFence(0x0021DBC8u, 0x2C, 0x30);
    printf("Xbox memory mapped. Offset: 0x%llX\n", (unsigned long long)g_xbox_mem_offset);

    if (getenv("RECOMP_AC97_READY")) {
        g_apu_state = mcpx_apu_init_standalone((uint8_t *)xbox_GetMemoryBase());
        fprintf(stderr, "[BOOT] emulated APU %s\n", g_apu_state ? "up" : "FAILED to initialise");
    }
    { extern void xbox_OhciInit(void); xbox_OhciInit(); }
    am_net_setup();
    { extern void xbox_NvnetInit(void); xbox_NvnetInit(); }

    if (getenv("AM_D3D11") && getenv("AM_D3D11")[0] == '1') {
        extern void am_d3d11_register(void);
        am_d3d11_register();
    }

    xbox_kernel_init();
    {
        extern void xbox_path_init(const char *game_dir, const char *save_dir);
        xbox_path_init(g_game_dir, resolve_save_dir());
    }
    { extern void am_music_init(const char *game_dir, const char *save_dir); am_music_init(g_game_dir, resolve_save_dir()); }
    xbox_kernel_bridge_init();
    if (!recomp_dispatch_init())
        fprintf(stderr, "[BOOT] flat dispatch unavailable; indirect calls will use the binary search\n");
    xbox_WatchdogStart();
    if (am_language() == AM_LANG_PT) {
        extern void am_lang_game_install(void);
        am_lang_game_install();
    }
    printf("\nStarting game...\n");
    fflush(stdout);
    {
        /* The CPU renderer shows its frames in the toolkit's SDL window. */
        extern void am_linux_threads_init(void);
        extern int xbox_HostWindowMain(int (*guest)(void));
        am_linux_threads_init();
        if (!getenv("RECOMP_FB_WINDOW") && !(getenv("AM_D3D11") && getenv("AM_D3D11")[0] == '1'))
            setenv("RECOMP_FB_WINDOW", "1", 0);
        xbox_HostWindowMain(guest_main);
    }

    xbox_kernel_shutdown();
    xbox_MemoryLayoutShutdown();
    free(xbe);
    return 0;
}
