/* ScarmmVM installer: copies <floppy>.$.Install.* to a destination directory, disk after disk.
 *
 *   Installer [destination]      default ADFS::4.$.!Monkey
 *
 * Each install floppy holds Install.<tree> plus a file "Next" if another disk follows
 * (its contents name that disk). Files keep their load/exec addresses (filetype, date).
 */
#include "swi.h"

#define OS_GBPB 0x0C

static char dest[256] = "ADFS::4.$.!Monkey";
static unsigned char buffer[400 * 1024];
static int files_copied;

static void puts_(const char *s) { os_write0(s); }
static void nl(void) { os_newline(); }

static char *cat(char *d, const char *s) { while ((*d = *s++)) d++; return d; }

static void put_int(int v) {
    char b[12]; int k = 11; b[k] = 0;
    do { b[--k] = '0' + v % 10; v /= 10; } while (v);
    puts_(b + k);
}

static int fail(os_error *e, const char *what, const char *path) {
    puts_("Error "); puts_(what); puts_(" "); puts_(path); puts_(": ");
    puts_(e ? e->errmess : "?"); nl();
    return -1;
}

/* object type: 0 none, 1 file, 2 directory */
static int object_type(const char *path) {
    int r[6] = { 17, (int)path };
    if (swix(OS_File, r)) return 0;
    return r[0];
}

static int make_dir(const char *path) {
    int r[6] = { 8, (int)path, 0, 0, 0, 0 };
    os_error *e;
    if (object_type(path) == 2) return 0;
    {   /* create missing parents first: "SCSI::4.$.Games.!Monkey" needs "SCSI::4.$.Games" */
        char parent[256], *p = parent, *last = 0;
        const char *s = path;
        while (*s && p < parent + sizeof parent - 1) { if (*s == '.') last = p; *p++ = *s++; }
        *p = 0;
        if (last && last > parent && last[-1] != '$' && last[-1] != ':') {
            *last = 0;
            if (make_dir(parent)) return -1;
        }
    }
    r[0] = 8; r[1] = (int)path; r[2] = r[3] = r[4] = r[5] = 0;
    e = swix(OS_File, r);
    return e ? fail(e, "creating", path) : 0;
}

static int copy_file(const char *from, const char *to) {
    int r[6] = { 17, (int)from };
    int load, exec, len;
    os_error *e;
    if ((e = swix(OS_File, r))) return fail(e, "reading", from);
    load = r[2]; exec = r[3]; len = r[4];
    if (len > (int)sizeof buffer) { puts_("File too big: "); puts_(from); nl(); return -1; }
    r[0] = 16; r[1] = (int)from; r[2] = (int)buffer; r[3] = 0;     /* load at our buffer */
    if ((e = swix(OS_File, r))) return fail(e, "loading", from);
    r[0] = 0; r[1] = (int)to; r[2] = load; r[3] = exec; r[4] = (int)buffer; r[5] = (int)buffer + len;
    if ((e = swix(OS_File, r))) return fail(e, "saving", to);
    files_copied++;
    return 0;
}

/* Copy the contents of directory `from` into `to`, recursively. */
static int copy_tree(const char *from, const char *to) {
    char name[64], src[256], dst[256];
    int offset = 0;
    if (make_dir(to)) return -1;
    for (;;) {
        int r[6];
        os_error *e;
        r[0] = 9; r[1] = (int)from; r[2] = (int)name; r[3] = 1; r[4] = offset; r[5] = sizeof name;
        if ((e = swix(OS_GBPB, r))) return fail(e, "listing", from);
        offset = r[4];
        if (r[3] == 1) {
            char *p = cat(src, from); p = cat(p, "."); cat(p, name);
            p = cat(dst, to); p = cat(p, "."); cat(p, name);
            if (object_type(src) == 2) {
                if (copy_tree(src, dst)) return -1;
            } else {
                puts_("  "); puts_(name); nl();
                if (copy_file(src, dst)) return -1;
            }
        }
        if (offset == -1) return 0;
    }
}

static int read_line_file(const char *path, char *out, int max) {
    int r[6] = { 17, (int)path }, len, i;
    if (swix(OS_File, r) || r[0] != 1 || r[4] >= max) return -1;
    len = r[4];
    r[0] = 16; r[1] = (int)path; r[2] = (int)out; r[3] = 0;
    if (swix(OS_File, r)) return -1;
    for (i = 0; i < len && out[i] >= ' '; i++) ;
    out[i] = 0;
    return i;
}

int main(void) {
    int r[6] = { 0 }, disk = 1;
    const char *tail;
    char next[64];
    swix(OS_GetEnv, r);
    tail = (const char *)r[0];
    while (*tail > ' ') tail++;
    while (*tail == ' ') tail++;
    if (*tail > ' ') { char *d = dest; while (*tail > ' ' && d < dest + sizeof dest - 1) *d++ = *tail++; *d = 0; }

    puts_("Monkey Island (ScarmmVM) installer"); nl();
    puts_("Installing to "); puts_(dest); nl(); nl();
    for (;;) {
        puts_("Disk "); put_int(disk); nl();
        if (copy_tree("ADFS::0.$.Install", dest)) { puts_("Installation stopped."); nl(); return 1; }
        if (read_line_file("ADFS::0.$.Next", next, sizeof next) <= 0) break;
        for (;;) {
            nl(); puts_("Insert disk '"); puts_(next); puts_("' in drive 0 and press a key (Escape quits)."); nl();
            if (os_readc() == 27) { puts_("Installation stopped."); nl(); return 1; }
            {
                /* make sure the right disc is in: it has Install and is not the one we just did */
                char here[64];
                if (object_type("ADFS::0.$.Install") == 2 &&
                    (read_line_file("ADFS::0.$.Disk", here, sizeof here) > 0)) {
                    int i = 0;
                    while (here[i] && here[i] == next[i]) i++;
                    if (!here[i] && !next[i]) break;
                }
                puts_("That is not the right disk.");
            }
        }
        disk++;
    }
    nl(); puts_("Done: "); put_int(files_copied); puts_(" files. Double-click !Monkey to play."); nl();
    return 0;
}
