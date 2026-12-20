/* Check src/rt/mem.s against byte loops for all alignments and many lengths. */
#include "swi.h"
void *memcpy(void *d, const void *s, unsigned long n);
void *memset(void *d, int c, unsigned long n);
void *memmove(void *d, const void *s, unsigned long n);

static unsigned char a[600], b[600], src[600];

static void ref_fill(void) { int i; for (i = 0; i < 600; i++) { src[i] = i * 7 + 3; a[i] = b[i] = 0xEE; } }

int main(void) {
    int da, sa, n, i, bad = 0, tests = 0;
    for (da = 0; da < 4; da++)
        for (sa = 0; sa < 4; sa++)
            for (n = 0; n < 140; n++) {
                ref_fill();
                for (i = 0; i < n; i++) b[64 + da + i] = src[64 + sa + i];
                if (memcpy(a + 64 + da, src + 64 + sa, n) != a + 64 + da) bad++;
                for (i = 0; i < 600; i++) if (a[i] != b[i]) { bad++; break; }
                tests++;
            }
    for (da = 0; da < 4; da++)
        for (n = 0; n < 140; n++) {
            ref_fill();
            for (i = 0; i < n; i++) b[64 + da + i] = 0x5A;
            memset(a + 64 + da, 0x5A, n);
            for (i = 0; i < 600; i++) if (a[i] != b[i]) { bad++; break; }
            tests++;
        }
    for (da = -9; da <= 9; da++)                     /* overlapping memmove both ways */
        for (n = 0; n < 100; n++) {
            for (i = 0; i < 600; i++) a[i] = b[i] = i * 5;
            for (i = 0; i < n; i++) b[200 + da + i] = (unsigned char)((200 + i) * 5);
            memmove(a + 200 + da, a + 200, n);
            for (i = 0; i < 600; i++) if (a[i] != b[i]) { bad++; break; }
            tests++;
        }
    os_write0(bad ? "memtest FAILED " : "memtest OK ");
    {
        char buf[12]; int k = 11, v = tests; buf[k] = 0;
        do { buf[--k] = '0' + v % 10; v /= 10; } while (v);
        os_write0(buf + k); os_write0(" tests");
    }
    os_newline();
    return 0;
}
