/* The panic handler, run: ../check.sh builds the library a second time with the feature `probe`, which gives it a
 * panic that can be called, links this program to it and holds what it writes and how it ends. The library's panic
 * writes one line to the standard error, gives the same line to android_set_abort_message (on Android bionic's, for
 * the crash's record; with the probe it is asked for on every machine, and here is one that prints what it got),
 * and aborts: this program catches the abort, says so, and ends with a status of its own, so that the machine
 * records no crash and a return from the panic would be seen. */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

void atlas_transit_probe_panic(void);

void android_set_abort_message(const char *text);

void android_set_abort_message(const char *text) {
    fprintf(stderr, "the abort message: %s\n", text);
}

static void aborted(int sig) {
    (void)sig;
    if (write(2, "aborted\n", 8) != 8) _exit(43);
    _exit(42);
}

int main(void) {
    signal(SIGABRT, aborted);
    atlas_transit_probe_panic();
    fprintf(stderr, "the panic returned\n");
    return 0;
}
