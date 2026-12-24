/*
 * Android: what has to be set before the Linux entry (src/linux/main_linux.c) runs. SDLActivity calls main (SDL_main)
 * in libmain.so on its own thread, with no working folder, no command line and no program path to go by.
 *
 *   AM_ROOT   the app's folder: game/ (the disc's files), SaveData/, textures/, music/, automodellista.ini. The app's
 *             own storage on the device, or its folder on shared storage (Android/data/<package>/files) when the game
 *             files are there instead.
 *   env.txt   there: NAME=value lines, the settings a PC would take from the environment (tests).
 */
#ifdef __ANDROID__
#include <SDL3/SDL.h>
#include <jni.h>
#include <android/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#define ALOG(...) __android_log_print(ANDROID_LOG_INFO, "automodellista", __VA_ARGS__)

static int have_game(const char *root)
{
    char p[1200];
    struct stat st;
    snprintf(p, sizeof p, "%s/game/default.xbe", root);
    return !stat(p, &st) && S_ISREG(st.st_mode);
}

static void read_env_file(const char *root)
{
    char p[1200], line[512];
    FILE *f;
    snprintf(p, sizeof p, "%s/env.txt", root);
    if (!(f = fopen(p, "r"))) return;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        line[strcspn(line, "\r\n")] = 0;
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        setenv(line, eq + 1, 1);
        ALOG("env.txt: %s=%s", line, eq + 1);
    }
    fclose(f);
}

/* The game's threads share one core, as on the Xbox (RECOMP_GUEST_CPUS). On a PC any core will do; a phone's core 0 is
 * one of the slow ones, so: the last of the fastest. */
static void pick_game_core(void)
{
    long best = -1;
    int core = -1, i, n = (int)sysconf(_SC_NPROCESSORS_CONF);
    char p[96], v[16];
    for (i = 0; i < n; i++) {
        long khz = 0;
        FILE *f;
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
        if (!(f = fopen(p, "r"))) continue;
        if (fscanf(f, "%ld", &khz) == 1 && khz >= best) { best = khz; core = i; }
        fclose(f);
    }
    if (core < 0) core = n - 1;
    snprintf(v, sizeof v, "%d", core);
    setenv("RECOMP_GUEST_CPUS", v, 0);
    ALOG("game core: cpu %d of %d (%ld MHz)", core, n, best / 1000);
}

/* The network address the game shows other players' games. Without a console's own (Setup Insignia) the toolkit makes
 * one from the computer's name, and every Android device is called "localhost". So: three random bytes, kept. */
static void own_mac(const char *root)
{
    char p[1200], mac[32] = "";
    unsigned v[6];
    FILE *f;
    snprintf(p, sizeof p, "%s/SaveData", root);
    mkdir(p, 0700);
    snprintf(p, sizeof p, "%s/SaveData/net_mac.txt", root);
    if ((f = fopen(p, "r"))) {
        if (!fgets(mac, sizeof mac, f)) mac[0] = 0;
        fclose(f);
        mac[strcspn(mac, "\r\n")] = 0;
    }
    if (sscanf(mac, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        Uint32 r = SDL_rand_bits();
        snprintf(mac, sizeof mac, "00:50:F2:%02X:%02X:%02X", (r >> 24) & 255, (r >> 16) & 255, (r >> 8) & 255);
        if ((f = fopen(p, "w"))) { fprintf(f, "%s\n", mac); fclose(f); }
    }
    setenv("RECOMP_XBOX_MAC", mac, 0);
}

/* A method of GameActivity: (Z)V with arg 0 or 1, ()V with -1. */
static void activity_call(const char *name, int arg)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    jclass cls;
    jmethodID m;
    if (!env || !act) return;
    cls = (*env)->GetObjectClass(env, act);
    m = (*env)->GetMethodID(env, cls, name, arg < 0 ? "()V" : "(Z)V");
    if (m && arg < 0) (*env)->CallVoidMethod(env, act, m);
    else if (m) (*env)->CallVoidMethod(env, act, m, (jboolean)arg);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
}

void am_android_link_play(int on) { activity_call("setLinkPlay", on != 0); }
void am_android_restart(void) { activity_call("restartSoon", -1); }
void am_android_quit(void) { activity_call("quitApp", -1); }

void am_android_boot(void)
{
    const char *in = SDL_GetAndroidInternalStoragePath(), *ext = SDL_GetAndroidExternalStoragePath();
    const char *root = in && have_game(in) ? in : ext && have_game(ext) ? ext : in ? in : ext;
    char p[1200];
    if (!root) root = ".";
    setenv("AM_ROOT", root, 1);
    setenv("HOME", root, 1);
    snprintf(p, sizeof p, "%s/tmp", root);
    mkdir(p, 0700);
    setenv("TMPDIR", p, 1);
    if (chdir(root)) {}
    read_env_file(root);
    setenv("RECOMP_GPU_IDLE_US", "150", 0);     /* the GPU's thread sleeps between looks at an idle queue: battery */
    snprintf(p, sizeof p, "%s/SaveData/Identity/eeprom.bin", root);
    if (access(p, R_OK)) own_mac(root);         /* else the console's own */
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "1");   /* off the screen: the event thread and the sound stop, after am_overlay_background has paused the game */
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    pick_game_core();
    ALOG("folder %s", root);
}
#endif

/* The game's wait for the graphics chip's flush bit (cmake/Linux.cmake puts the call in): the executor clears it, but
 * holds it back while a finished frame waits for its vblank. A short spin for the quick answers, then sleeps. */
void am_flush_wait(void)
{
    extern volatile uint32_t *xbox_Nv2aRegPtr(uint32_t offset);
    extern volatile int g_xbox_vblank_hold;         /* LONG */
    volatile uint32_t *r = xbox_Nv2aRegPtr(0x100410u);
    int i;
    if (!r) return;
    for (i = 0; i < 2000; i++) {
        if (!(*r & 0x10000u)) return;
        __asm__ volatile("yield");
    }
    while (*r & 0x10000u) {
        struct timespec t = { 0, g_xbox_vblank_hold ? 4000000 : 60000 };
        nanosleep(&t, NULL);
    }
}
