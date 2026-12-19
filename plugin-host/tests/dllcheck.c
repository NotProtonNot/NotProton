#define NP_PATCHCHECK
#include "../plugin_host.c"
#include "check.h"

#include <sys/mman.h>

static void ok(const char *what, int cond) {
    expect(what, cond ? 0 : 1, "", 0, NULL, 0);
}

static void wr16(unsigned char *p, uint16_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void wr32(unsigned char *p, uint32_t v) { wr16(p, (uint16_t)v); wr16(p + 2, (uint16_t)(v >> 16)); }

static long to16(const char *s, uint16_t *out, size_t cap) { return utf8_to_16(s, strlen(s), out, cap, 1); }

static int same16(const uint16_t *a, const uint16_t *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

static void check_utf8(void) {
    uint16_t w[16];
    ok("ASCII converts, '/' becomes '\\'", to16("a/b", w, 16) == 3 && same16(w, u"a\\b"));
    ok("2, 3 and 4-byte characters convert", to16("\xc3\xa9\xe5\xad\x97\xf0\x9f\x98\x80", w, 16) == 4
       && same16(w, u"é字\U0001F600"));
    ok("an overlong 2-byte form is refused", to16("\xc0\x80", w, 16) < 0);
    ok("an overlong 3-byte form is refused", to16("\xe0\x80\x80", w, 16) < 0);
    ok("an overlong 4-byte form is refused", to16("\xf0\x80\x80\x80", w, 16) < 0);
    ok("a surrogate is refused", to16("\xed\xa0\x80", w, 16) < 0);
    ok("past U+10FFFF is refused", to16("\xf4\x90\x80\x80", w, 16) < 0);
    ok("a truncated sequence is refused", to16("a\xe5\xad", w, 16) < 0);
    ok("a bad continuation byte is refused", to16("\xc3(", w, 16) < 0);
    ok("a string that fills the buffer with its NUL fits", to16("abc", w, 4) == 3);
    ok("one character more doesn't", to16("abcd", w, 4) < 0);
    ok("a pair needs room for both halves and the NUL", to16("\xf0\x9f\x98\x80", w, 2) < 0
       && to16("\xf0\x9f\x98\x80", w, 3) == 2);
    uint16_t keep[4];
    ok("process names keep their slashes", utf8_to_16("a/b", 3, keep, 4, 0) == 3 && keep[1] == '/');

    char s[16];
    utf16_to_8(u"é字\U0001F600", 4, s, sizeof(s));
    ok("UTF-16 converts back for the log", strcmp(s, "\xc3\xa9\xe5\xad\x97\xf0\x9f\x98\x80") == 0);
    utf16_to_8(u"a\xd800z", 3, s, sizeof(s));
    ok("a lone surrogate logs as '?'", strcmp(s, "a?z") == 0);
    utf16_to_8(u"ab字", 3, s, 4);
    ok("a character that doesn't fit is left off whole", strcmp(s, "ab") == 0);
}

static void check_procs(void) {
    ok("ASCII compares case-insensitively", proc_listed(u"Game.exe", u"GAME.EXE", 8));
    ok("non-ASCII has to match exactly", !proc_listed(u"hôst.exe", u"HÔST.EXE", 8)
       && proc_listed(u"hôst.exe", u"HôST.EXE", 8));
    ok("any name in the list matches", proc_listed(u"a.exe,b.exe,c.exe", u"b.exe", 5));
    ok("a prefix of a name doesn't", !proc_listed(u"game.exe", u"game.ex", 7)
       && !proc_listed(u"game", u"game.exe", 8));
    ok("an empty item in the list matches nothing", !proc_listed(u",a.exe,", u"", 0)
       && proc_listed(u",a.exe,", u"a.exe", 5));
    ok("an empty list matches nothing", !proc_listed(u"", u"a.exe", 5));
}

static char g_dir[PATH_MAX];

static void write_pe(const char *name, uint16_t machine) {
    unsigned char h[0x200] = { 'M', 'Z' };
    wr32(h + 0x3c, 0x80);
    memcpy(h + 0x80, "PE\0\0", 4);
    wr16(h + 0x84, machine);
    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(h, 1, sizeof(h), f); fclose(f); }
}

static void write_file(const char *name, const void *b, size_t n) {
    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(b, 1, n, f); fclose(f); }
}

static int parsed(const char *fmt, ...) {
    char spec[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(spec, sizeof(spec), fmt, ap);
    va_end(ap);
    g_ndlls = 0;
    parse_dlls(spec);
    return g_ndlls;
}

static void check_files(void) {
    char path[PATH_MAX + 32];
    write_pe("x64.dll", 0x8664);
    write_pe("x86.dll", 0x14c);
    write_pe("arm.dll", 0xaa64);
    write_file("text.dll", "hello, not a DLL at all, but longer than sixty-four bytes so it gets read", 72);
    unsigned char nope[0x80] = { 'M', 'Z' };
    wr32(nope + 0x3c, 0x7e);
    write_file("cut.dll", nope, sizeof(nope));
    snprintf(path, sizeof(path), "%s/x64.dll", g_dir);
    ok("an x86_64 DLL reads as one", file_machine(path) == 0x8664);
    snprintf(path, sizeof(path), "%s/text.dll", g_dir);
    ok("a text file is no DLL", file_machine(path) == 0);
    snprintf(path, sizeof(path), "%s/cut.dll", g_dir);
    ok("a PE header past the file's end is no DLL", file_machine(path) == 0);
    snprintf(path, sizeof(path), "%s/missing.dll", g_dir);
    ok("a missing file is no DLL", file_machine(path) == 0);

    ok("an entry is read", parsed("P\tGame.exe\t%s/x64.dll", g_dir) == 1 && strcmp(g_dlls[0].plugin, "P") == 0
       && g_dlls[0].machine == 0x8664 && same16(g_dlls[0].procs, u"Game.exe"));
    uint16_t want[PATH_MAX + 32];
    snprintf(path, sizeof(path), "\\\\?\\unix%s/x64.dll", g_dir);
    utf8_to_16(path, strlen(path), want, PATH_MAX + 32, 1);
    ok("its path is the unix one under \\\\?\\unix", same16(g_dlls[0].path, want));
    ok("i386 DLLs are read too, entries split on '|'",
       parsed("A\ta.exe\t%s/x64.dll|B\tb.exe\t%s/x86.dll", g_dir, g_dir) == 2 && g_dlls[1].machine == 0x14c);
    ok("an arm64 DLL is skipped", parsed("P\tg.exe\t%s/arm.dll", g_dir) == 0);
    ok("a file that is no DLL is skipped", parsed("P\tg.exe\t%s/text.dll", g_dir) == 0);
    ok("an entry without its second tab is skipped", parsed("P\t%s/x64.dll", g_dir) == 0);
    ok("an entry with no plugin is skipped", parsed("\tg.exe\t%s/x64.dll", g_dir) == 0);
    ok("an entry with no processes is skipped", parsed("P\t\t%s/x64.dll", g_dir) == 0);
    ok("a relative path is skipped", parsed("P\tg.exe\tx64.dll") == 0);
    ok("a process list that isn't UTF-8 is skipped", parsed("P\tg\xc3.exe\t%s/x64.dll", g_dir) == 0);
    ok("a bad entry doesn't take the next with it",
       parsed("\tg.exe\t%s/x64.dll|P\tg.exe\t%s/x64.dll", g_dir, g_dir) == 1 && strcmp(g_dlls[0].plugin, "P") == 0);
    ok("a trailing '|' adds nothing", parsed("P\tg.exe\t%s/x64.dll|", g_dir) == 1);
    char spec[8192] = "";
    for (int i = 0; i < DLLS_MAX + 2; i++) {
        size_t n = strlen(spec);
        snprintf(spec + n, sizeof(spec) - n, "%sP%d\tg.exe\t%s/x64.dll", i ? "|" : "", i, g_dir);
    }
    ok("past the table's size the rest are skipped", parsed("%s", spec) == DLLS_MAX
       && strcmp(g_dlls[DLLS_MAX - 1].plugin, "P15") == 0);
}

static int path_is(int i, const char *want) {
    uint16_t w[PATH_MAX + 32];
    utf8_to_16(want, strlen(want), w, PATH_MAX + 32, 1);
    return same16(g_dlls[i].path, w);
}

static void check_dos_paths(void) {
    char pfx[PATH_MAX + 32], p[PATH_MAX + 64], want[PATH_MAX + 64];
    snprintf(pfx, sizeof(pfx), "%s/pfx", g_dir);
    snprintf(p, sizeof(p), "%s/dosdevices", pfx);
    mkdir(pfx, 0755);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/drive_c", pfx);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/dosdevices/c:", pfx);
    symlink("../drive_c", p);
    snprintf(p, sizeof(p), "%s/dosdevices/z:", pfx);
    symlink("/", p);
    snprintf(p, sizeof(p), "%s/dosdevices/c::", pfx);
    symlink("/dev/null", p);
    write_pe("pfx/drive_c/in_c.dll", 0x8664);
    setenv("WINEPREFIX", pfx, 1);

    ok("a DLL outside the prefix gets a Z: path", parsed("P\tg.exe\t%s/x64.dll", g_dir) == 1
       && (snprintf(want, sizeof(want), "Z:%s/x64.dll", g_dir), path_is(0, want)));
    ok("one in drive_c gets C:, not Z:",
       parsed("P\tg.exe\t%s/pfx/drive_c/in_c.dll", g_dir) == 1 && path_is(0, "C:/in_c.dll"));
    ok("a path through a symlink gets the drive it points into",
       parsed("P\tg.exe\t%s/pfx/dosdevices/c:/in_c.dll", g_dir) == 1 && path_is(0, "C:/in_c.dll"));
    snprintf(p, sizeof(p), "%s/drive_c/games", pfx);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/dosdevices/d:", pfx);
    symlink("../drive_c/games", p);
    write_pe("pfx/drive_c/games/in_d.dll", 0x8664);
    ok("a drive inside another drive's folder wins, so D: beats C:",
       parsed("P\tg.exe\t%s/pfx/drive_c/games/in_d.dll", g_dir) == 1 && path_is(0, "D:/in_d.dll"));

    // too long once \\?\unix goes in front
    unsetenv("WINEPREFIX");
    char rel[PATH_MAX];
    size_t base = strlen(g_dir) + 1, at = 0;
    while (base + at + 200 < DLL_PATH_LEN - 5) {
        memset(rel + at, 'a', 199);
        rel[at + 199] = 0;
        snprintf(p, sizeof(p), "%s/%s", g_dir, rel);
        mkdir(p, 0755);
        rel[at + 199] = '/';
        at += 200;
    }
    memset(rel + at, 'b', DLL_PATH_LEN - 5 - base - at - 4);
    snprintf(rel + DLL_PATH_LEN - 5 - base - 4, 5, ".dll");
    write_pe(rel, 0x8664);
    ok("a path with no room for \\\\?\\unix is skipped, not cut short",
       strlen(g_dir) + 1 + strlen(rel) == DLL_PATH_LEN - 5 && parsed("P\tg.exe\t%s/%s", g_dir, rel) == 0);
    setenv("WINEPREFIX", pfx, 1);

    static const char *const odd[] = { "dot.", "space ", "colon:", "ask?", "back\\slash" };
    for (size_t i = 0; i < sizeof(odd) / sizeof(*odd); i++) {
        snprintf(p, sizeof(p), "%s/%s", g_dir, odd[i]);
        mkdir(p, 0755);
        snprintf(p, sizeof(p), "%s/x.dll", odd[i]);
        write_pe(p, 0x8664);
        snprintf(want, sizeof(want), "\\\\?\\unix%s/%s/x.dll", g_dir, odd[i]);
        snprintf(p, sizeof(p), "a folder named \"%s\" keeps the \\\\?\\unix path", odd[i]);
        ok(p, parsed("P\tg.exe\t%s/%s/x.dll", g_dir, odd[i]) == 1 && path_is(0, want));
    }
    static const char *const devices[] = { "nul.dll", "COM1.dll", "aux" };
    for (size_t i = 0; i < sizeof(devices) / sizeof(*devices); i++) {
        write_pe(devices[i], 0x8664);
        snprintf(want, sizeof(want), "\\\\?\\unix%s/%s", g_dir, devices[i]);
        snprintf(p, sizeof(p), "a DLL named %s keeps the \\\\?\\unix path", devices[i]);
        ok(p, parsed("P\tg.exe\t%s/%s", g_dir, devices[i]) == 1 && path_is(0, want));
    }
    write_pe("com0.dll", 0x8664);
    snprintf(want, sizeof(want), "Z:%s/com0.dll", g_dir);
    ok("but com0.dll is a normal name", parsed("P\tg.exe\t%s/com0.dll", g_dir) == 1 && path_is(0, want));
    write_pe("end.dll.", 0x8664);
    snprintf(want, sizeof(want), "\\\\?\\unix%s/end.dll.", g_dir);
    ok("and so does a file name ending in a dot", parsed("P\tg.exe\t%s/end.dll.", g_dir) == 1 && path_is(0, want));

    // one short of MAX_PATH
    char real[PATH_MAX], name[300];
    if (!realpath(g_dir, real)) real[0] = 0;
    size_t fill = 259 - 2 - strlen(real) - strlen("/x.dll") - 1;
    memset(name, 'n', fill);
    name[fill] = 0;
    snprintf(p, sizeof(p), "%s/%s", g_dir, name);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/x.dll", name);
    write_pe(p, 0x8664);
    snprintf(want, sizeof(want), "Z:%s/%s/x.dll", real, name);
    ok("a path one short of MAX_PATH still gets its drive letter",
       strlen(want) == 259 && parsed("P\tg.exe\t%s/%s/x.dll", g_dir, name) == 1 && path_is(0, want));
    name[fill] = 'n';
    name[fill + 1] = 0;
    snprintf(p, sizeof(p), "%s/%s", g_dir, name);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/x.dll", name);
    write_pe(p, 0x8664);
    snprintf(want, sizeof(want), "\\\\?\\unix%s/%s/x.dll", g_dir, name);
    ok("and one at MAX_PATH keeps the \\\\?\\unix path",
       parsed("P\tg.exe\t%s/%s/x.dll", g_dir, name) == 1 && path_is(0, want));

    snprintf(p, sizeof(p), "%s/dosdevices/z:", pfx);
    unlink(p);
    ok("with no drive that fits, it keeps the \\\\?\\unix path", parsed("P\tg.exe\t%s/x64.dll", g_dir) == 1
       && (snprintf(want, sizeof(want), "\\\\?\\unix%s/x64.dll", g_dir), path_is(0, want)));
    unsetenv("WINEPREFIX");
}

static unsigned char *fake_image(uint16_t machine) {
    static union { unsigned char b[0x1000]; uint64_t align; } img;
    unsigned char *m = img.b;
    memset(m, 0, sizeof(img.b));
    m[0] = 'M'; m[1] = 'Z';
    wr32(m + 0x3c, 0x80);
    memcpy(m + 0x80, "PE\0\0", 4);
    wr16(m + 0x84, machine);
    int is32 = machine == 0x14c;
    wr16(m + 0x98, is32 ? 0x10b : 0x20b);
    unsigned char *dir = m + 0x98 + (is32 ? 96 : 112);
    wr32(dir, 0x200);
    wr32(dir + 4, 0x100);
    unsigned char *e = m + 0x200;
    wr32(e + 12, 0x280);
    wr32(e + 24, 2);
    wr32(e + 28, 0x2a0);
    wr32(e + 32, 0x2b0);
    wr32(e + 36, 0x2c0);
    strcpy((char *)m + 0x280, "KERNEL32.dll");
    wr32(m + 0x2a0, 0x800);
    wr32(m + 0x2a4, 0x2e0);
    wr32(m + 0x2b0, 0x2d0);
    wr32(m + 0x2b4, 0x2f0);
    wr16(m + 0x2c0, 0);
    wr16(m + 0x2c2, 1);
    strcpy((char *)m + 0x2d0, "LoadLibraryW");
    strcpy((char *)m + 0x2f0, "Forwarded");
    return m;
}

static void check_arch(void) {
    size_t size = 0x8000;
    unsigned char *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m == MAP_FAILED) { ok("the test image maps", 0); return; }
    m[0] = 'M'; m[1] = 'Z';
    wr32(m + 0x3c, 0x80);
    memcpy(m + 0x80, "PE\0\0", 4);
    wr16(m + 0x84, 0x8664);
    wr16(m + 0x86, 2);
    wr16(m + 0x94, 120);
    unsigned char *opt = m + 0x98, *sec = opt + 120;
    wr16(opt, 0x20b);
    wr32(opt + 56, (uint32_t)size);
    wr32(sec + 8, 0x1000);
    wr32(sec + 12, 0x4000);
    wr32(sec + 36, 0x60000020);
    wr16(sec + 40 + 32, 0x400);
    wr32(sec + 40 + 36, 0x40000040);
    wr32(m + 0x400, 0xd0);
    wr32(m + 0x400 + 0xc8, 1);
    mprotect(m, size, PROT_READ | PROT_EXEC);
    struct image img;
    ok("an image with few data directories keeps its machine", pe_image((uintptr_t)m, NULL, &img)
       && img.arch == ARCH_X86_64);
    munmap(m, size);
}

static void check_exports(void) {
    uintptr_t b = (uintptr_t)fake_image(0x8664);
    ok("an export is found by name", pe_export(b, 0x8664, "KERNEL32.dll", "LoadLibraryW") == b + 0x800);
    ok("the DLL's name compares case-insensitively", pe_export(b, 0x8664, "kernel32.dll", "LoadLibraryW") == b + 0x800);
    ok("another DLL's image gives nothing", pe_export(b, 0x8664, "wow64.dll", "LoadLibraryW") == 0);
    ok("another machine's image gives nothing", pe_export(b, 0x14c, "KERNEL32.dll", "LoadLibraryW") == 0);
    ok("a name it doesn't export gives nothing", pe_export(b, 0x8664, "KERNEL32.dll", "LoadLibraryA") == 0);
    ok("a prefix of an export gives nothing", pe_export(b, 0x8664, "KERNEL32.dll", "LoadLibrary") == 0);
    ok("a forwarded export gives nothing", pe_export(b, 0x8664, "KERNEL32.dll", "Forwarded") == 0);
    b = (uintptr_t)fake_image(0x14c);
    ok("a 32-bit image's directory is read at its own offset",
       pe_export(b, 0x14c, "KERNEL32.dll", "LoadLibraryW") == b + 0x800);
    unsigned char *m = fake_image(0x8664);
    wr32(m + 0x3c, 0x3f0);
    ok("a PE header out of reach gives nothing", pe_export((uintptr_t)m, 0x8664, "KERNEL32.dll", "LoadLibraryW") == 0);
    m = fake_image(0x8664);
    wr16(m + 0x98, 0x10b);
    ok("an optional header that doesn't fit the machine gives nothing",
       pe_export((uintptr_t)m, 0x8664, "KERNEL32.dll", "LoadLibraryW") == 0);
}

int main(int argc, char **argv) {
    (void)run;
    if (argc != 2) { fprintf(stderr, "usage: dllcheck <scratch dir>\n"); return 2; }
    char abs[PATH_MAX];
    if (!realpath(argv[1], abs)) return 2;
    snprintf(g_dir, sizeof(g_dir), "%s/dllcheck-files", abs);
    mkdir(g_dir, 0755);
    if (!freopen("/dev/null", "w", stderr)) return 2;
    check_utf8();
    check_procs();
    unsetenv("WINEPREFIX");
    check_files();
    check_dos_paths();
    check_exports();
    check_arch();
    return finish("dllcheck", "Windows DLL entries, names and exports read as plugin-host reads them");
}
