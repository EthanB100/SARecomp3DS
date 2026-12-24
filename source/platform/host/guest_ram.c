/* -DSA_GUEST_RAM (core/hw/mem.h): the PC runner's main RAM at 0x0C000000, as on the 3DS. */
#include "core/hw/mem.h"

#if MEM_RAM_AT_GUEST
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

int mem_host_map(void) {
    static int done;
    void *const at = (void *)(uintptr_t)MEM_RAM_ADDR_3DS;
    const size_t n = RAM_SIZE + 0x10000u; /* the pad after it (RAM_PAD), a whole step of the PC's page map */
    if (done) return 1;
#ifdef _WIN32
    void *const got = VirtualAlloc(at, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *const got = mmap(at, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); /* a wish: checked below */
#endif
    done = got == at;
    dc_log(done ? "mem: main RAM at %08X, reached as on the 3DS\n" : "mem: the PC does not give the place %08X: run again\n", (unsigned)MEM_RAM_ADDR_3DS);
    return done;
}
#else
typedef int guest_ram_unused; /* an empty file is not C */
#endif
