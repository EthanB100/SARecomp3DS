/* Host runner: on/off switches from the environment. A switch is on when it
 * is set to anything but "0": SA_NO_RECOMP=1 turns the recompiler off,
 * SA_NO_RECOMP=0 and an unset SA_NO_RECOMP leave it on. Switches that carry
 * a value (a path, a number, a list) read it with getenv as before. */
#ifndef SA_HOST_ENV_H
#define SA_HOST_ENV_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline int env_on(const char *name) {
    const char *v = getenv(name);
    return v != NULL && strcmp(v, "0") != 0;
}

/* realloc that stops the runner with a message when memory runs out (instead of writing through NULL) */
static inline void *host_realloc(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q && n) {
        fprintf(stderr, "host runner: out of memory (%llu bytes)\n", (unsigned long long)n);
        exit(1);
    }
    return q;
}

#endif
