#include "swi.h"

static char buf[16];
static volatile int counter;            /* in .bss: checks crt0 zeroing */
static volatile int initialised = 1234; /* in .data */

static void putnum(int v) {
    char *p = buf + sizeof buf - 1; int neg = v < 0; unsigned u = neg ? -v : v;
    *p = 0;
    do { *--p = '0' + u % 10; u /= 10; } while (u);
    if (neg) *--p = '-';
    os_write0(p);
}

int main(void) {
    os_write0("ScarmmVM toolchain OK on ARM250"); os_newline();
    os_write0("-1234/7 = "); putnum(-1234 / 7);
    os_write0("  rem "); putnum(-1234 % 7);
    os_write0("  (expect -176 rem -2)"); os_newline();
    os_write0("bss="); putnum(counter); os_write0(" data="); putnum(initialised);
    os_write0("  (expect 0 and 1234)"); os_newline();
    os_write0("Press a key"); os_readc(); os_newline();
    return 0;
}
