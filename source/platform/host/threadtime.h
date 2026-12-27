/* threadtime.h: the processor time that the calling thread has had, in milliseconds: the clock of the fast runtime's
 * watchdog on the PC (main.c; core/fast/fast.h g_fast_clock_ms). It makes a line for a field that is too much work, a
 * loop that does not end. By the wall clock it also made one whenever other programs had the processor, and the gates,
 * which allow no line, failed on a full PC for a field of a few milliseconds. The apps keep the wall clock: there a long
 * field is a still picture whatever its cause. Windows counts in steps of about 16 ms. */
#ifndef THREADTIME_H
#define THREADTIME_H

__declspec(dllimport) void *__stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall GetThreadTimes(void *h, void *creation, void *exit, void *kernel, void *user);

static unsigned long long thread_ms(void) {
    unsigned long long t[4] = {0, 0, 0, 0}; /* FILETIMEs in 100 ns: creation, exit, kernel, user */
    GetThreadTimes(GetCurrentThread(), &t[0], &t[1], &t[2], &t[3]);
    return (t[2] + t[3]) / 10000u + 1; /* never 0: that is "no stamp" in fast.c */
}

#endif
