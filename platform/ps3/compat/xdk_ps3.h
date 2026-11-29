// LAIKA 64 PS3 - la parte di Win32 / XDK che il codice della 360 usa (tipi, thread, sincronizzazione,
// memoria), sopra il livello di piattaforma (platform.h: thread lv2 sul PS3, pthread su PC).
#ifndef LAIKA_XDK_PS3_H
#define LAIKA_XDK_PS3_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>

#include "../../../core/common/h64_types.h"
#include "../platform.h"

typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef unsigned int UINT;
typedef int INT;
typedef int BOOL;
typedef float FLOAT;
typedef void *LPVOID;
typedef const void *LPCVOID;
typedef char CHAR;
typedef uintptr_t ULONG_PTR;
typedef uintptr_t SIZE_T;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef union { struct { DWORD LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#define WINAPI
#define INFINITE 0xFFFFFFFFu
#define MAXULONG_PTR (~(uintptr_t)0)
#define PAGE_READWRITE 0x04
#define PAGE_WRITECOMBINE 0x400
#define PAGE_NOCACHE 0x200
#define MEM_LARGE_PAGES 0x20000000
#define MEM_16MB_PAGES 0x80000000
#define CREATE_SUSPENDED 0x00000004
#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 258

// ---- handle: thread, semaforo, evento
struct Ps3Handle;
typedef Ps3Handle *HANDLE;
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);

HANDLE CreateThread(void *attr, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD flags, DWORD *id);
DWORD ResumeThread(HANDLE h);
static inline DWORD XSetThreadProcessor(HANDLE h, DWORD hw) { (void)h; (void)hw; return 0; }
static inline BOOL SetThreadPriority(HANDLE h, int p) { (void)h; (void)p; return TRUE; }
HANDLE CreateSemaphore(void *attr, LONG initial, LONG max, const char *name);
BOOL ReleaseSemaphore(HANDLE h, LONG count, LONG *prev);
HANDLE CreateEvent(void *attr, BOOL manualReset, BOOL initial, const char *name);
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
BOOL CloseHandle(HANDLE h);

struct CRITICAL_SECTION { plat_mutex_t m; int init; };
static inline void InitializeCriticalSection(CRITICAL_SECTION *c) { plat_mutex_init(&c->m); c->init = 1; }
static inline void DeleteCriticalSection(CRITICAL_SECTION *c) { if (c->init) plat_mutex_destroy(&c->m); c->init = 0; }
static inline void EnterCriticalSection(CRITICAL_SECTION *c) { plat_mutex_lock(&c->m); }
static inline void LeaveCriticalSection(CRITICAL_SECTION *c) { plat_mutex_unlock(&c->m); }

static inline LONG InterlockedExchange(volatile LONG *p, LONG v) { return __sync_lock_test_and_set(p, v); }
static inline LONG InterlockedIncrement(volatile LONG *p) { return __sync_add_and_fetch(p, 1); }
static inline LONG InterlockedDecrement(volatile LONG *p) { return __sync_sub_and_fetch(p, 1); }
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG cmp) { return __sync_val_compare_and_swap(p, cmp, v); }

static inline void Sleep(DWORD ms) { plat_sleep_ms((int)ms); }
static inline DWORD GetTickCount(void) { return (DWORD)plat_ticks_ms(); }
static inline BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000; return TRUE; }
static inline BOOL QueryPerformanceCounter(LARGE_INTEGER *c) { c->QuadPart = (LONGLONG)plat_ticks_us(); return TRUE; }

// ---- barriere della memoria (intrinseci XDK)
#if defined(__PPU__) || defined(__powerpc__) || defined(__powerpc64__)
#ifndef __sync
#define __sync() __asm__ __volatile__("sync" ::: "memory")
#endif
#ifndef __lwsync
#define __lwsync() __asm__ __volatile__("lwsync" ::: "memory")
#endif
#ifndef __eieio
#define __eieio() __asm__ __volatile__("eieio" ::: "memory")
#endif
#define __dcbf(off, base) __asm__ __volatile__("dcbf %0,%1" : : "b"((long)(off)), "r"(base) : "memory")
#define __dcbst(off, base) __asm__ __volatile__("dcbst %0,%1" : : "b"((long)(off)), "r"(base) : "memory")
#else
#define __dcbf(off, base) ((void)(off), (void)(base))
#define __dcbst(off, base) ((void)(off), (void)(base))
#define __sync() __sync_synchronize()
#define __lwsync() __sync_synchronize()
#define __eieio() __sync_synchronize()
#endif

// ---- memoria fisica (per la GPU): sul PS3 dalla memoria video
void *XPhysicalAlloc(SIZE_T bytes, ULONG_PTR maxAddr, ULONG_PTR align, DWORD protect);
void XPhysicalFree(void *p);

// ---- funzioni "sicure" di MSVC
static inline int sprintf_s(char *buf, size_t n, const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    if (n) buf[n - 1] = 0;
    return r;
}
static inline int vsprintf_s(char *buf, size_t n, const char *fmt, va_list ap)
{
    int r = vsnprintf(buf, n, fmt, ap);
    if (n) buf[n - 1] = 0;
    return r;
}
static inline int strcpy_s(char *d, size_t n, const char *s)
{
    if (!n) return 1;
    strncpy(d, s, n - 1);
    d[n - 1] = 0;
    return 0;
}
static inline int strcat_s(char *d, size_t n, const char *s)
{
    size_t l = strlen(d);
    if (l + 1 >= n) return 1;
    strncpy(d + l, s, n - l - 1);
    d[n - 1] = 0;
    return 0;
}
#ifndef _snprintf
#define _snprintf snprintf
#endif
#ifndef _vsnprintf
#define _vsnprintf vsnprintf
#endif
#ifndef _stricmp
#define _stricmp strcasecmp
#endif
#ifndef _strnicmp
#define _strnicmp strncasecmp
#endif

#endif
