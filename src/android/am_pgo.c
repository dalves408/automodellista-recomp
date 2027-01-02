/*
 * The recording build only (cmake/Linux.cmake, AM_PGO=record): writes how often each piece of code ran, every ten
 * seconds, because Android ends the app without running its exit handlers.
 */
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

#define PGO_DIR "/data/data/org.automodellista.recomp/files"

extern int __llvm_profile_write_file(void);
extern void __llvm_profile_set_filename(const char *name);

static void *pgo_writer(void *arg)
{
    (void)arg;
    __llvm_profile_set_filename(PGO_DIR "/pgo.tmp");
    for (;;) {
        sleep(10);
        if (!__llvm_profile_write_file())
            rename(PGO_DIR "/pgo.tmp", PGO_DIR "/pgo.profraw");     /* never a half-written one */
    }
    return NULL;
}

__attribute__((constructor)) static void pgo_start(void)
{
    pthread_t t;
    pthread_create(&t, NULL, pgo_writer, NULL);
}
