/* What the 3DS files that tests/run.sh builds on the PC need of libctru's header (log_full_check.c, first_start_check.c): the
 * types and values; the calls are models of the checks. Not libctru: only names, written for these checks. */
#ifndef FAKE_3DS_H
#define FAKE_3DS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef s32 Result;
typedef u32 Handle;
#define R_SUCCEEDED(r) ((r) >= 0)
#define R_FAILED(r) ((r) < 0)
#define SYSCLOCK_ARM11 268111856u
#define OS_VRAM_VADDR 0x1F000000u
#define OS_VRAM_SIZE 0x00600000u

/* the kernel, threads, locks */
typedef struct { int held; } LightLock;
typedef struct { volatile int state; } LightEvent;
typedef struct FakeThread *Thread;
#define RESET_ONESHOT 0
#define CUR_THREAD_HANDLE 0xFFFF8000u
void LightLock_Init(LightLock *l);
void LightLock_Lock(LightLock *l);
int LightLock_TryLock(LightLock *l);
void LightLock_Unlock(LightLock *l);
void LightEvent_Init(LightEvent *e, int type);
void LightEvent_Signal(LightEvent *e);
int LightEvent_WaitTimeout(LightEvent *e, s64 ns);
Thread threadCreate(void (*fn)(void *), void *arg, size_t stack, int prio, int core, bool detached);
Result threadJoin(Thread t, u64 ns);
void threadFree(Thread t);
u64 svcGetSystemTick(void);
void svcSleepThread(s64 ns);
s32 svcGetProcessorID(void);
Result svcGetThreadId(u32 *id, Handle h);
Result svcGetThreadPriority(s32 *prio, Handle h);
Result APT_GetAppCpuTimeLimit(u32 *pct);
Result APT_SetAppCpuTimeLimit(u32 pct);

/* the SD card */
typedef u64 FS_Archive;
typedef struct { const char *text; } FS_Path;
typedef struct { u16 name[262]; u32 attributes; } FS_DirectoryEntry;
enum { PATH_EMPTY, PATH_ASCII };
enum { ARCHIVE_SDMC = 9 };
enum { FS_OPEN_READ = 1, FS_OPEN_WRITE = 2, FS_OPEN_CREATE = 4 };
enum { FS_WRITE_FLUSH = 1, FS_ATTRIBUTE_DIRECTORY = 1 };
static inline FS_Path fsMakePath(int type, const char *text) { FS_Path p = {text}; (void)type; return p; }
Result FSUSER_OpenArchive(FS_Archive *a, int id, FS_Path p);
Result FSUSER_OpenFile(Handle *h, FS_Archive a, FS_Path p, u32 flags, u32 attributes);
Result FSUSER_DeleteFile(FS_Archive a, FS_Path p);
Result FSUSER_RenameFile(FS_Archive a, FS_Path p, FS_Archive b, FS_Path q);
Result FSUSER_CreateDirectory(FS_Archive a, FS_Path p, u32 attributes);
Result FSUSER_OpenDirectory(Handle *h, FS_Archive a, FS_Path p);
Result FSDIR_Read(Handle h, u32 *got, u32 n, FS_DirectoryEntry *e);
Result FSDIR_Close(Handle h);
Result FSFILE_Write(Handle h, u32 *wrote, u64 off, const void *p, u32 n, u32 flags);
Result FSFILE_Read(Handle h, u32 *got, u64 off, void *p, u32 n);
Result FSFILE_GetSize(Handle h, u64 *size);
Result FSFILE_SetSize(Handle h, u64 size);
Result FSFILE_Close(Handle h);
#endif
