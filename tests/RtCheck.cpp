// A library linked by the test program whose functions replace those of the system in every loaded image,
// so calls made inside child plugins are seen too.
#include "RtCheck.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

static __thread bool armed;
static __thread int count;
extern "C" void rtEnter() { count = 0; armed = true; }
extern "C" int rtLeave() { armed = false; return count; }
static inline void hit() { if (armed) ++count; }

#if defined(__APPLE__)
static void* xMalloc(size_t n) { hit(); return malloc(n); }
static void* xCalloc(size_t a, size_t b) { hit(); return calloc(a, b); }
static void* xRealloc(void* p, size_t n) { hit(); return realloc(p, n); }
static void xFree(void* p) { if (p) hit(); free(p); }
static int xLock(pthread_mutex_t* m) { hit(); return pthread_mutex_lock(m); }
static int xOpen(const char* p, int f, ...) { hit(); va_list a; va_start(a, f); int m = va_arg(a, int); va_end(a); return open(p, f, m); }
static FILE* xFopen(const char* p, const char* m) { hit(); return fopen(p, m); }
static ssize_t xWrite(int fd, const void* b, size_t n) { hit(); return write(fd, b, n); }
static ssize_t xRead(int fd, void* b, size_t n) { hit(); return read(fd, b, n); }
static int xUsleep(useconds_t t) { hit(); return usleep(t); }

struct Pair { const void* ours; const void* theirs; };
#define PAIR(a, b) {(const void*)(a), (const void*)(b)}
__attribute__((used, section("__DATA,__interpose"))) static const Pair pairs[] = {
    PAIR(xMalloc, malloc), PAIR(xCalloc, calloc), PAIR(xRealloc, realloc), PAIR(xFree, free),
    PAIR(xLock, pthread_mutex_lock), PAIR(xOpen, open), PAIR(xFopen, fopen),
    PAIR(xWrite, write), PAIR(xRead, read), PAIR(xUsleep, usleep)};
#else
#include <dlfcn.h>
extern "C" {
void* __libc_malloc(size_t); void* __libc_calloc(size_t, size_t); void* __libc_realloc(void*, size_t); void __libc_free(void*);
void* malloc(size_t n) { hit(); return __libc_malloc(n); }
void* calloc(size_t a, size_t b) { hit(); return __libc_calloc(a, b); }
void* realloc(void* p, size_t n) { hit(); return __libc_realloc(p, n); }
void free(void* p) { if (p) hit(); __libc_free(p); }
}
#define NEXT(name) static const auto next = reinterpret_cast<decltype(&name)>(dlsym(RTLD_NEXT, #name)); hit()
extern "C" {
int pthread_mutex_lock(pthread_mutex_t* m) noexcept { NEXT(pthread_mutex_lock); return next(m); }
int open(const char* p, int f, ...) { NEXT(open); va_list a; va_start(a, f); int m = va_arg(a, int); va_end(a); return next(p, f, m); }
FILE* fopen(const char* p, const char* m) { NEXT(fopen); return next(p, m); }
ssize_t write(int fd, const void* b, size_t n) { NEXT(write); return next(fd, b, n); }
ssize_t read(int fd, void* b, size_t n) { NEXT(read); return next(fd, b, n); }
int usleep(useconds_t t) { NEXT(usleep); return next(t); }
}
#endif
