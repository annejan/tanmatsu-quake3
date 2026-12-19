// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The badge's engine on a PC, without a window or sound: the same sources,
// patches and port files as the app, for a 32-bit processor, so that its
// memory use is the badge's. usage: q3badge <folder with baseq3> <args>.
#include <unistd.h>
#include <pthread.h>
#include <string.h>
#include <sys/resource.h>
#include "badge_stub.h"
#include "q3_port.h"

char q3_base[512];
void q3_leave(void) {
    fflush(stdout);
    _exit(0);
}
void q3_fatal(const char* text) {
    printf("FATAL: %s\n", text);
    fflush(stdout);
    _exit(3);
}
bool q3_wifi_start(void) { return true; }
void IN_Init(void* w) { (void)w; }
void IN_Frame(void) {}
void IN_Shutdown(void) {}
void IN_Restart(void) {}

// Takes sound at the codec's pace, so that the mixer works as on the badge.
static void (*audio_fill)(int16_t*, int);
static void* audio(void* arg) {
    (void)arg;
    static int16_t out[512 * 2];
    for (;;) {
        audio_fill(out, 512);
        usleep(512 * 1000000LL / 22050);
    }
    return NULL;
}
int tpk_audio_start(void (*fill)(int16_t*, int)) {
    pthread_t t;
    audio_fill = fill;
    pthread_create(&t, NULL, audio, NULL);
    return 0;
}

int main(int argc, char** argv) {
    static char line[1000];
    if (argc < 2) return 1;
    snprintf(q3_base, sizeof q3_base, "%s", argv[1]);
    for (int i = 2; i < argc; i++) strcat(strcat(line, argv[i]), " ");
    setvbuf(stdout, NULL, _IOLBF, 0);
    q3_run(line);
}

// port/q3_fastread.c is for the card only.
ssize_t __real_read(int fd, void *buf, size_t count);
ssize_t __wrap_read(int fd, void *buf, size_t count) {
    return __real_read(fd, buf, count);
}
