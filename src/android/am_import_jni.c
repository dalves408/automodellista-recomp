/* Android: the disc importer (tools/installer/am_import_posix.c) as a library for the setup screen
 * (SetupActivity.java). The disc image is the file the player picked, as a descriptor: Android lets the app read
 * that descriptor, but not open the file again by its /proc/self/fd name. */
#include <sys/stat.h>
#include <unistd.h>
static int s_src = -1;
#define AM_SOURCE_OPEN(p)       ((void)(p), dup(s_src))
#define AM_SOURCE_STAT(p, st)   ((void)(p), fstat(s_src, st))
#define main am_import_main
#include "../../tools/installer/am_import_posix.c"
#undef main
#include <jni.h>

JNIEXPORT jint JNICALL Java_org_automodellista_recomp_SetupActivity_nativeImport(JNIEnv *env, jclass c, jint fd, jstring dest)
{
    const char *d = (*env)->GetStringUTFChars(env, dest, NULL);
    int rc;
    (void)c;
    s_src = (int)fd;
    g_done = g_total = 0;
    g_why[0] = 0;
    rc = sdk_prepare("disc image", d);
    s_src = -1;
    (*env)->ReleaseStringUTFChars(env, dest, d);
    return rc;
}

/* 0..1000, for the progress bar */
JNIEXPORT jint JNICALL Java_org_automodellista_recomp_SetupActivity_nativeProgress(JNIEnv *env, jclass c)
{
    unsigned long long d = g_done, t = g_total;
    (void)env; (void)c;
    return t ? (jint)(d * 1000u / t) : 0;
}

JNIEXPORT jstring JNICALL Java_org_automodellista_recomp_SetupActivity_nativeWhy(JNIEnv *env, jclass c)
{
    (void)c;
    return (*env)->NewStringUTF(env, g_why);
}
