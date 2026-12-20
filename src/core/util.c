#include <stdarg.h>
#include "util.h"
#include "plat.h"

void scumm_fatal_context(void);

#ifdef SCARM_FREESTANDING
/* memcpy, memset and memmove are in src/rt/mem.s (LDM/STM block moves). */
int memcmp(const void *a, const void *b, unsigned long n) {
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
unsigned long strlen(const char *s) { const char *p = s; while (*p) p++; return p - s; }
#endif

static int vfmt(char *buf, int size, const char *f, va_list ap) {
    int n = 0;
#define PUT(c) do { if (n < size - 1) buf[n] = (c); n++; } while (0)
    for (; *f; f++) {
        char tmp[16];
        int width = 0, zero = 0, len = 0, i;
        unsigned u;
        if (*f != '%') { PUT(*f); continue; }
        f++;
        if (*f == '0') { zero = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        switch (*f) {
        case 'd': {
            int v = va_arg(ap, int);
            u = v < 0 ? -(unsigned)v : (unsigned)v;
            do { tmp[len++] = '0' + u % 10; u /= 10; } while (u);
            if (v < 0) tmp[len++] = '-';
            break;
        }
        case 'u':
            u = va_arg(ap, unsigned);
            do { tmp[len++] = '0' + u % 10; u /= 10; } while (u);
            break;
        case 'x':
            u = va_arg(ap, unsigned);
            do { tmp[len++] = "0123456789abcdef"[u & 15]; u >>= 4; } while (u);
            break;
        case 'c':
            tmp[len++] = (char)va_arg(ap, int);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            for (i = strlen(s); i < width; i++) PUT(' ');
            while (*s) PUT(*s++);
            continue;
        }
        default:
            PUT('%'); PUT(*f);
            continue;
        }
        for (i = len; i < width; i++) PUT(zero ? '0' : ' ');
        while (len) PUT(tmp[--len]);
    }
    if (size) buf[n < size ? n : size - 1] = 0;
    return n;
#undef PUT
}

int fmt(char *buf, int size, const char *f, ...) {
    va_list ap; int n;
    va_start(ap, f); n = vfmt(buf, size, f, ap); va_end(ap);
    return n;
}

void logf_(const char *f, ...) {
    char buf[256]; va_list ap;
    va_start(ap, f); vfmt(buf, sizeof buf, f, ap); va_end(ap);
    plat_log(buf);
}

void fatalf(const char *f, ...) {
    char buf[256]; va_list ap;
    va_start(ap, f); vfmt(buf, sizeof buf, f, ap); va_end(ap);
    scumm_fatal_context();
    plat_fatal(buf);
}
