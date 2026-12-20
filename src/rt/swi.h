#ifndef SWI_H
#define SWI_H
/* RISC OS SWI calls for the ARM250 runtime.
 *
 * swix(num, r) calls the X form of SWI `num` (a compile-time constant) with
 * r[0..5] as R0-R5 in and out. Returns 0, or a pointer to the RISC OS error
 * block if the SWI failed (V set).
 */
typedef struct { int errnum; char errmess[252]; } os_error;

#define XOS_Bit 0x20000

#define swix(num, r) __extension__ ({                                           \
    register int _r0 __asm__("r0") = (r)[0];                                    \
    register int _r1 __asm__("r1") = (r)[1];                                    \
    register int _r2 __asm__("r2") = (r)[2];                                    \
    register int _r3 __asm__("r3") = (r)[3];                                    \
    register int _r4 __asm__("r4") = (r)[4];                                    \
    register int _r5 __asm__("r5") = (r)[5];                                    \
    register int _e  __asm__("r6");                                             \
    __asm__ volatile("swi %[n]\n\tmovvs r6, r0\n\tmovvc r6, #0"                 \
        : "+r"(_r0), "+r"(_r1), "+r"(_r2), "+r"(_r3), "+r"(_r4), "+r"(_r5),    \
          "=r"(_e)                                                              \
        : [n] "i"((num) | XOS_Bit)                                              \
        : "r14", "cc", "memory");                                               \
    (r)[0] = _r0; (r)[1] = _r1; (r)[2] = _r2; (r)[3] = _r3;                     \
    (r)[4] = _r4; (r)[5] = _r5;                                                 \
    (os_error *)_e; })

#define OS_WriteC            0x00
#define OS_Write0            0x02
#define OS_NewLine           0x03
#define OS_ReadC             0x04
#define OS_Byte              0x06
#define OS_File              0x08
#define OS_GetEnv            0x10
#define OS_ReadVduVariables  0x31
#define OS_WriteN            0x46

static inline void os_write0(const char *s) { int r[6] = { (int)s }; swix(OS_Write0, r); }
static inline void os_newline(void) { int r[6] = { 0 }; swix(OS_NewLine, r); }
static inline void os_writec(int c) { int r[6] = { c }; swix(OS_WriteC, r); }
static inline void os_writen(const void *p, int n) { int r[6] = { (int)p, n }; swix(OS_WriteN, r); }
static inline int os_readc(void) { int r[6] = { 0 }; swix(OS_ReadC, r); return r[0]; }
static inline int os_byte(int a, int x, int y) { int r[6] = { a, x, y }; swix(OS_Byte, r); return r[1] | (r[2] << 8); }
#endif
