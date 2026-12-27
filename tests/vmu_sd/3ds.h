/* A stand-in for libctru's <3ds.h>, for tests/vmu_sd_check.c only: the names that source/platform/3ds/vmu_sd.c and hw.h
 * use. The functions are the check's (a made-up SD card). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef volatile u32 vu32;
typedef u32 Handle;
typedef s32 Result;
typedef u64 FS_Archive;
typedef struct { int type; u32 size; const void *data; } FS_Path;
typedef struct {
    u16 name[0x106];
    char shortName[0xA], shortExt[4];
    u8 valid, reserved;
    u32 attributes;
    u64 fileSize;
} FS_DirectoryEntry;

enum { PATH_EMPTY = 1, PATH_ASCII = 3, ARCHIVE_SDMC = 9 };
enum { FS_OPEN_READ = 1, FS_OPEN_WRITE = 2, FS_OPEN_CREATE = 4, FS_WRITE_FLUSH = 1 };
enum { RM_FS = 17, RS_NOTFOUND = 4 };
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)
#define R_SUMMARY(r) (((r) >> 21) & 0x3F)
#define R_MODULE(r) (((r) >> 10) & 0xFF)
#define CUR_THREAD_HANDLE 0xFFFF8000
#define SYSCLOCK_ARM11 268111856
#define OS_VRAM_VADDR 0x1F000000u
#define OS_VRAM_SIZE 0x600000u

FS_Path fsMakePath(int type, const void *path);
Result FSUSER_OpenArchive(FS_Archive *a, int id, FS_Path p);
Result FSUSER_OpenDirectory(Handle *h, FS_Archive a, FS_Path p);
Result FSDIR_Read(Handle h, u32 *n, u32 max, FS_DirectoryEntry *e);
Result FSDIR_Close(Handle h);
Result FSUSER_OpenFile(Handle *h, FS_Archive a, FS_Path p, u32 flags, u32 attributes);
Result FSUSER_DeleteFile(FS_Archive a, FS_Path p);
Result FSUSER_RenameFile(FS_Archive a, FS_Path from, FS_Archive b, FS_Path to);
Result FSFILE_GetSize(Handle h, u64 *size);
Result FSFILE_Read(Handle h, u32 *got, u64 offset, void *buf, u32 n);
Result FSFILE_Write(Handle h, u32 *written, u64 offset, const void *buf, u32 n, u32 flags);
Result FSFILE_Close(Handle h);
u64 svcGetSystemTick(void);
Result svcGetThreadId(u32 *id, Handle h);
