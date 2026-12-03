/* Mac apps without macOS (experimental): importing, describing and running them through the translation layer. */
#include "henge-tl.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <libkern/OSByteOrder.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <zlib.h>

#include "henge-ios-jit.h"
#include "henge-vm.h"
#include "../../../tl/dmg/tl_dmg.h"
#include "../../../tl/loader/tl_loader.h"

HengeDualMapping *henge_ios_jit_get_mapping(void);
extern _Atomic int henge_tl_ran; /* henge-vm.c: no Mac starts once this is set */

#define TL_REGION (64u << 20) /* the far end of the JIT region, for a program's code */

int henge_tl_used(void) { return atomic_load(&henge_tl_ran); }

static int is_macho(uint32_t magic) {
    return magic == MH_MAGIC_64 || magic == FAT_MAGIC || magic == FAT_CIGAM || magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
}

int henge_tl_import_dmg(const char *dmg, const char *dir, char *err, size_t errlen) {
    TlDisk *disk = tl_disk_open(dmg, err, errlen);
    if (!disk) return -1;
    TlVolume *vol = tl_volume_open(disk, err, errlen);
    if (!vol) {
        tl_disk_close(disk);
        return -1;
    }
    TlNode root;
    if (tl_volume_lookup(vol, "/", &root) != 0) {
        snprintf(err, errlen, "The disk image's volume has no top folder.");
        tl_volume_close(vol), tl_disk_close(disk);
        return -1;
    }
    /* What to copy: names first, as copying while listing would walk the catalog twice at once. */
    __block char **names = NULL;
    __block int count = 0;
    tl_volume_list(vol, &root, ^int(const char *name, const TlNode *node) {
        if (name[0] == '.') return 0;
        size_t len = strlen(name);
        int app = S_ISDIR(node->mode) && len > 4 && !strcasecmp(name + len - 4, ".app");
        int program = 0;
        if (S_ISREG(node->mode) && node->size >= 4) {
            uint32_t magic = 0;
            if (tl_volume_read(vol, node, 0, &magic, 4) == 4) program = is_macho(magic);
        }
        if (!app && !program) return 0;
        char **more = realloc(names, sizeof *names * (size_t)(count + 1));
        if (!more) return 1;
        names = more;
        names[count++] = strdup(name);
        return 0;
    });
    int copied = 0;
    for (int i = 0; i < count; i++) {
        char from[1100], to[2048];
        snprintf(from, sizeof from, "/%s", names[i]);
        snprintf(to, sizeof to, "%s/%s", dir, names[i]);
        char why[512] = "";
        if (tl_volume_extract(vol, from, to, why, sizeof why) == 0) copied++;
        else snprintf(err, errlen, "Could not copy %s: %s", names[i], why);
        free(names[i]);
    }
    free(names);
    tl_volume_close(vol);
    tl_disk_close(disk);
    if (!copied && count) return -1;
    if (!count) snprintf(err, errlen, "The disk image holds no app or program at its top level.");
    return copied;
}

/* ---- .zip and .pkg: unpacked into a hidden folder beside the apps, what is worth keeping moved out, the rest removed ---- */
static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st, (void)flag, (void)ftw;
    remove(path);
    return 0;
}
static void rm_tree(const char *path) { nftw(path, rm_one, 16, FTW_DEPTH | FTW_PHYS); }

typedef struct Found {
    char **paths;
    int count;
    char **nested; /* a .dmg or .pkg inside, for when nothing else is found */
    int nested_count;
} Found;

static void found_add(char ***list, int *count, const char *path) {
    char **more = realloc(*list, sizeof **list * (size_t)(*count + 1));
    if (!more) return;
    *list = more;
    if (((*list)[*count] = strdup(path))) (*count)++;
}

static int ends_with(const char *name, const char *ext) {
    size_t n = strlen(name), e = strlen(ext);
    return n > e && !strcasecmp(name + n - e, ext);
}

/* zip: lone programs only near the top; pkg: programs only in bin folders (a package installs many helpers). */
static void gather(const char *path, int depth, int pkg, int in_bin, Found *found) {
    if (depth > 32) return;
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        const char *name = e->d_name;
        if (name[0] == '.' || !strcmp(name, "__MACOSX")) continue;
        char full[4096];
        if (snprintf(full, sizeof full, "%s/%s", path, name) >= (int)sizeof full) continue;
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (ends_with(name, ".app")) found_add(&found->paths, &found->count, full);
            else gather(full, depth + 1, pkg, !strcmp(name, "bin") || !strcmp(name, "sbin"), found);
        } else if (S_ISREG(st.st_mode)) {
            if (depth <= 1 && (ends_with(name, ".dmg") || ends_with(name, ".pkg")))
                found_add(&found->nested, &found->nested_count, full);
            else if (st.st_size >= 4 && (pkg ? in_bin : depth <= 1)) {
                int fd = open(full, O_RDONLY | O_NOFOLLOW);
                uint32_t magic = 0;
                if (fd >= 0) {
                    if (read(fd, &magic, 4) == 4 && is_macho(magic)) found_add(&found->paths, &found->count, full);
                    close(fd);
                }
            }
        }
    }
    closedir(d);
}

static int import_unpacked(const char *archive, const char *dir, int pkg, char *err, size_t errlen) {
    char tmp[2048];
    if (snprintf(tmp, sizeof tmp, "%s/.import-XXXXXX", dir) >= (int)sizeof tmp || !mkdtemp(tmp)) {
        snprintf(err, errlen, "Could not make a folder to unpack into: %s", strerror(errno));
        return -1;
    }
    int n = pkg ? tl_pkg_unpack(archive, tmp, err, errlen) : tl_zip_unpack(archive, tmp, err, errlen);
    if (n < 0) {
        rm_tree(tmp);
        return -1;
    }
    Found found = {0};
    gather(tmp, 0, pkg, 0, &found);
    int copied = 0;
    for (int i = 0; i < found.count; i++) {
        const char *base = strrchr(found.paths[i], '/') + 1;
        char to[4096];
        snprintf(to, sizeof to, "%s/%s", dir, base);
        struct stat st;
        if (lstat(to, &st) == 0) rm_tree(to);
        if (rename(found.paths[i], to) == 0) copied++;
        else snprintf(err, errlen, "Could not move %s into place: %s", base, strerror(errno));
    }
    /* Nothing found but a disk image or package inside (as a .zip of a .dmg often is): import that. */
    if (!found.count) {
        for (int i = 0; i < found.nested_count; i++) {
            char why[512] = "";
            int got = ends_with(found.nested[i], ".dmg") ? henge_tl_import_dmg(found.nested[i], dir, why, sizeof why)
                                                         : import_unpacked(found.nested[i], dir, 1, why, sizeof why);
            if (got > 0) copied += got;
            else if (why[0]) snprintf(err, errlen, "%s", why);
        }
    }
    for (int i = 0; i < found.count; i++) free(found.paths[i]);
    for (int i = 0; i < found.nested_count; i++) free(found.nested[i]);
    free(found.paths), free(found.nested);
    rm_tree(tmp);
    if (!copied && (found.count || found.nested_count)) {
        if (!err[0]) snprintf(err, errlen, "Nothing in it could be imported.");
        return -1;
    }
    if (!copied) snprintf(err, errlen, pkg ? "The package installs no app or command-line program." : "The archive holds no app or program.");
    return copied;
}

int henge_tl_import_zip(const char *zip, const char *dir, char *err, size_t errlen) {
    if (errlen) err[0] = 0;
    return import_unpacked(zip, dir, 0, err, errlen);
}
int henge_tl_import_pkg(const char *pkg, const char *dir, char *err, size_t errlen) {
    if (errlen) err[0] = 0;
    return import_unpacked(pkg, dir, 1, err, errlen);
}

/* The arm64 slice's load commands: which libraries it links and what platform it was built for. */
static void scan_slice(int fd, uint64_t off, HengeTlInfo *info, int *appkit, int *swiftui, int *catalyst) {
    struct mach_header_64 mh;
    if (pread(fd, &mh, sizeof mh, (off_t)off) != sizeof mh || mh.magic != MH_MAGIC_64 || mh.sizeofcmds > (1u << 24)) return;
    uint8_t *cmds = malloc(mh.sizeofcmds);
    if (!cmds || pread(fd, cmds, mh.sizeofcmds, (off_t)(off + sizeof mh)) != (ssize_t)mh.sizeofcmds) {
        free(cmds);
        return;
    }
    for (uint32_t i = 0, at = 0; i < mh.ncmds && at + sizeof(struct load_command) <= mh.sizeofcmds; i++) {
        const struct load_command *lc = (const void *)(cmds + at);
        if (!lc->cmdsize || at + lc->cmdsize > mh.sizeofcmds) break;
        if (lc->cmd == LC_LOAD_DYLIB || lc->cmd == LC_LOAD_WEAK_DYLIB || lc->cmd == LC_REEXPORT_DYLIB ||
            lc->cmd == LC_LAZY_LOAD_DYLIB || lc->cmd == LC_LOAD_UPWARD_DYLIB) {
            const struct dylib_command *d = (const void *)lc;
            if (d->dylib.name.offset < lc->cmdsize) {
                const char *name = (const char *)lc + d->dylib.name.offset;
                size_t room = lc->cmdsize - d->dylib.name.offset;
                if (memchr(name, 0, room)) {
                    info->libraries++;
                    if (strstr(name, "/AppKit.framework/") || strstr(name, "/Cocoa.framework/")) *appkit = 1;
                    if (strstr(name, "/SwiftUI.framework/")) *swiftui = 1;
                    if (strstr(name, "/System/iOSSupport/") || strstr(name, "/UIKit.framework/")) *catalyst = 1;
                }
            }
        } else if (lc->cmd == LC_BUILD_VERSION && ((const struct build_version_command *)lc)->platform == PLATFORM_MACCATALYST) {
            *catalyst = 1;
        }
        at += lc->cmdsize;
    }
    free(cmds);
}

/* One Mach-O file's arm64 code (the whole file, or its slice of a universal one): see scan_slice. */
static void scan_file(const char *path, HengeTlInfo *info, int *appkit, int *swiftui, int *catalyst) {
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        uint32_t magic = 0;
        if (pread(fd, &magic, 4, 0) == 4) {
            if (magic == MH_MAGIC_64) scan_slice(fd, 0, info, appkit, swiftui, catalyst);
            else if (magic == FAT_CIGAM || magic == FAT_CIGAM_64) { /* universal: big-endian table */
                struct fat_header fh;
                if (pread(fd, &fh, sizeof fh, 0) == sizeof fh) {
                    uint32_t n = OSSwapBigToHostInt32(fh.nfat_arch);
                    int wide = magic == FAT_CIGAM_64;
                    for (uint32_t i = 0; i < n && i < 16; i++) {
                        uint64_t off = 0;
                        int32_t cpu = 0;
                        if (wide) {
                            struct fat_arch_64 a;
                            if (pread(fd, &a, sizeof a, (off_t)(sizeof fh + i * sizeof a)) != sizeof a) break;
                            cpu = (int32_t)OSSwapBigToHostInt32((uint32_t)a.cputype), off = OSSwapBigToHostInt64(a.offset);
                        } else {
                            struct fat_arch a;
                            if (pread(fd, &a, sizeof a, (off_t)(sizeof fh + i * sizeof a)) != sizeof a) break;
                            cpu = (int32_t)OSSwapBigToHostInt32((uint32_t)a.cputype), off = OSSwapBigToHostInt32(a.offset);
                        }
                        if (cpu == CPU_TYPE_ARM64) {
                            scan_slice(fd, off, info, appkit, swiftui, catalyst);
                            break;
                        }
                    }
                }
            }
        }
        close(fd);
    }
}

/* An app's own frameworks and libraries (Contents/Frameworks): a Chromium or Electron app's program links only
   libSystem and loads its framework, which is where AppKit shows. */
static void scan_frameworks(const char *app, int *appkit, int *swiftui, int *catalyst) {
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/Contents/Frameworks", app);
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t n = strlen(e->d_name);
        char bin[2400];
        HengeTlInfo scratch;
        memset(&scratch, 0, sizeof scratch);
        if (n > 10 && !strcmp(e->d_name + n - 10, ".framework")) {
            snprintf(bin, sizeof bin, "%s/%s/%.*s", dir, e->d_name, (int)(n - 10), e->d_name);
            struct stat st;
            if (stat(bin, &st) != 0) snprintf(bin, sizeof bin, "%s/%s/Versions/Current/%.*s", dir, e->d_name, (int)(n - 10), e->d_name);
        } else if (n > 6 && !strcmp(e->d_name + n - 6, ".dylib")) {
            snprintf(bin, sizeof bin, "%s/%s", dir, e->d_name);
        } else continue;
        scan_file(bin, &scratch, appkit, swiftui, catalyst);
    }
    closedir(d);
}

int henge_tl_info(const char *path, HengeTlInfo *info, char *err, size_t errlen) {
    memset(info, 0, sizeof *info);
    TlAppInfo ai;
    if (tl_app_info(path, &ai, err, errlen) != 0) return -1;
    struct stat st;
    if (stat(path, &st) != 0) return snprintf(err, errlen, "%s", strerror(errno)), -1;
    if (S_ISDIR(st.st_mode)) snprintf(info->executable, sizeof info->executable, "%s/Contents/MacOS/%s", path, ai.executable);
    else snprintf(info->executable, sizeof info->executable, "%s", path);
    const char *base = strrchr(path, '/');
    snprintf(info->name, sizeof info->name, "%s", ai.name[0] ? ai.name : base ? base + 1 : path);
    snprintf(info->identifier, sizeof info->identifier, "%s", ai.identifier);
    snprintf(info->min_macos, sizeof info->min_macos, "%s", ai.min_macos[0] ? ai.min_macos : ai.build_min_macos);
    info->arm64 = ai.has_arm64 || ai.has_arm64e;
    info->x86_64 = ai.has_x86_64;
    int appkit = 0, swiftui = 0, catalyst = 0;
    scan_file(info->executable, info, &appkit, &swiftui, &catalyst);
    if (S_ISDIR(st.st_mode)) scan_frameworks(path, &appkit, &swiftui, &catalyst);
    info->kind = !info->arm64 ? HENGE_TL_INTEL : catalyst ? HENGE_TL_CATALYST : appkit ? HENGE_TL_APPKIT
               : swiftui ? HENGE_TL_SWIFTUI : HENGE_TL_PROGRAM;
    return 0;
}

/* ---- running ---- */

static _Atomic int exit_code;

/* The program's exit() ends its own thread, not Henge. */
static void guest_exit(int code) {
    fflush(NULL);
    atomic_store(&exit_code, code);
    pthread_exit(NULL);
}

static void *shim_lookup(const char *install_name, const char *symbol) {
    if (!strstr(install_name, "libSystem")) return NULL;
    if (!strcmp(symbol, "_exit") || !strcmp(symbol, "__exit") || !strcmp(symbol, "__Exit")) return (void *)guest_exit;
    return NULL;
}

static void log_line(const char *line) { fprintf(stderr, "%s\n", line); }

typedef struct RunArgs {
    TlImage *exe;
    const char *path;
} RunArgs;

static void *run_thread(void *opaque) {
    RunArgs *a = opaque;
    const char *argv[] = {a->path, NULL};
    static char home[1100];
    const char *tmp = getenv("TMPDIR");
    snprintf(home, sizeof home, "HOME=%s", tmp && *tmp ? tmp : "/tmp"); /* the app's own temporary folder on iOS */
    const char *envp[] = {home, NULL};
    atomic_store(&exit_code, tl_run_main(a->exe, 1, argv, envp));
    fflush(NULL);
    return NULL;
}

/* One program per launch: the loader has no unloading, and the Objective-C and Swift runtimes keep pointing at what
   a program registered, so a second one cannot reuse the region (nor, with the same classes, share the runtimes). */
static _Atomic int runs;
int henge_tl_ran_program(void) { return atomic_load(&runs); }
void henge_tl_mark_ran(void) { atomic_store(&runs, 1); }

int henge_tl_run(const char *path, const char *out_path, char *err, size_t errlen) {
    if (atomic_load(&runs)) return snprintf(err, errlen, "One program per launch: quit Henge (swipe it away) and open it again to run another."), -1;
    int vm = henge_vm_state();
    if (vm == 1 || vm == 3 || vm == 4) return snprintf(err, errlen, "Stop the Mac first: a Mac app and a Mac cannot run at once."), -1;
    HengeDualMapping *jit = henge_ios_jit_get_mapping();
    if (!jit || !jit->rw_addr || !jit->rx_addr) return snprintf(err, errlen, "Turn on JIT first."), -1;
    if (jit->size < 4 * (size_t)TL_REGION) return snprintf(err, errlen, "The JIT region is too small."), -1;
    TlHost host;
    memset(&host, 0, sizeof host);
    size_t at = jit->size - TL_REGION;
    tl_host_init_region(&host, jit->rx_addr + at, jit->rw_addr + at, TL_REGION);
    host.map_install_name = tl_ios_map_install_name;
    host.shim_lookup = shim_lookup;
    host.log = log_line;
    /* From here part of the JIT region may be remapped for the program's data: no Mac in this launch. */
    atomic_store(&henge_tl_ran, 1);
    atomic_store(&runs, 1);
    fprintf(stderr, "henge: tl: loading %s\n", path);
    TlImage *exe = tl_load(&host, path, err, errlen);
    if (!exe) {
        fprintf(stderr, "henge: tl: %s\n", err);
        return -1;
    }
    fprintf(stderr, "henge: tl: loaded at %p, %zu bytes, %d missing symbols\n", tl_image_base(exe), tl_image_size(exe), tl_missing_count());
    /* Not tl_adopt_main_bundle: it hands the whole process's main bundle to the program, and Henge reads its own
       (resources, its build) for the rest of the launch. A program without windows gets by without; an app with
       windows will need it, with Henge's own reads kept apart first. */
    int out = open(out_path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    fflush(NULL);
    int saved1 = dup(1), saved2 = dup(2);
    if (out >= 0) dup2(out, 1), dup2(out, 2);
    atomic_store(&exit_code, -1);
    RunArgs a = {exe, path};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8u << 20);
    pthread_t t;
    int started = pthread_create(&t, &attr, run_thread, &a) == 0;
    pthread_attr_destroy(&attr);
    if (started) pthread_join(t, NULL);
    fflush(NULL);
    if (saved1 >= 0) dup2(saved1, 1), close(saved1);
    if (saved2 >= 0) dup2(saved2, 2), close(saved2);
    if (out >= 0) close(out);
    if (!started) return snprintf(err, errlen, "No thread for the program."), -1;
    int code = atomic_load(&exit_code);
    fprintf(stderr, "henge: tl: %s returned %d\n", path, code);
    return code;
}

int henge_tl_extract_tgz_file(const char *tgz_path, const char *out_path, char *err, size_t errlen) {
    gzFile gz = gzopen(tgz_path, "rb");
    if (!gz) { snprintf(err, errlen, "Could not open %s.", tgz_path); return -1; }
    unsigned char hdr[512];
    int extracted = 0;
    while (gzread(gz, hdr, 512) == 512) {
        int zero = 1;
        for (int i = 0; i < 512; i++) if (hdr[i]) { zero = 0; break; }
        if (zero) break;
        unsigned long long size = 0;
        for (int i = 124; i < 136 && hdr[i]; i++) {
            if (hdr[i] >= '0' && hdr[i] <= '7') size = size * 8 + (unsigned)(hdr[i] - '0');
        }
        char type = (char)hdr[156];
        if (type == '0' || type == '\0') {
            int out = open(out_path, O_CREAT | O_TRUNC | O_WRONLY, 0755);
            if (out < 0) { snprintf(err, errlen, "Could not write %s: %s", out_path, strerror(errno)); gzclose(gz); return -1; }
            char buf[65536];
            unsigned long long rem = size;
            while (rem > 0) {
                unsigned chunk = rem > sizeof buf ? (unsigned)sizeof buf : (unsigned)rem;
                int n = gzread(gz, buf, chunk);
                if (n <= 0) { close(out); remove(out_path); snprintf(err, errlen, "Truncated archive."); gzclose(gz); return -1; }
                ssize_t off = 0;
                while (off < n) {
                    ssize_t w = write(out, buf + off, (size_t)(n - off));
                    if (w <= 0) { close(out); remove(out_path); snprintf(err, errlen, "Write failed: %s", strerror(errno)); gzclose(gz); return -1; }
                    off += w;
                }
                rem -= (unsigned long long)n;
            }
            close(out);
            chmod(out_path, 0755);
            extracted = 1;
            break;
        }
        unsigned long long skip = ((size + 511ULL) / 512ULL) * 512ULL;
        char scratch[4096];
        while (skip > 0) {
            unsigned chunk = skip > sizeof scratch ? (unsigned)sizeof scratch : (unsigned)skip;
            if (gzread(gz, scratch, chunk) != (int)chunk) break;
            skip -= chunk;
        }
    }
    gzclose(gz);
    if (!extracted) { snprintf(err, errlen, "Archive contained no file."); return -1; }
    return 0;
}

static void tgz_mkdir_p(const char *path) {
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = '\0'; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

static int tgz_read_exact(gzFile gz, void *dst, size_t len) {
    char *p = dst;
    size_t off = 0;
    while (off < len) {
        int n = gzread(gz, p + off, (unsigned)(len - off > 65536 ? 65536 : len - off));
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int tgz_skip_exact(gzFile gz, unsigned long long len) {
    char scratch[4096];
    while (len > 0) {
        unsigned chunk = len > sizeof scratch ? (unsigned)sizeof scratch : (unsigned)len;
        if (tgz_read_exact(gz, scratch, chunk) != 0) return -1;
        len -= chunk;
    }
    return 0;
}

int henge_tl_extract_tgz_dir(const char *tgz_path, const char *out_dir, char *err, size_t errlen) {
    gzFile gz = gzopen(tgz_path, "rb");
    if (!gz) { snprintf(err, errlen, "Could not open %s.", tgz_path); return -1; }
    tgz_mkdir_p(out_dir);
    unsigned char hdr[512];
    char pax_path[4096] = "", pax_link[4096] = "";
    while (gzread(gz, hdr, 512) == 512) {
        int zero = 1;
        for (int i = 0; i < 512; i++) if (hdr[i]) { zero = 0; break; }
        if (zero) break;
        unsigned long long size = 0;
        for (int i = 124; i < 136 && hdr[i]; i++) {
            if (hdr[i] >= '0' && hdr[i] <= '7') size = size * 8 + (unsigned)(hdr[i] - '0');
        }
        unsigned mode = 0;
        for (int i = 100; i < 108 && hdr[i]; i++) {
            if (hdr[i] >= '0' && hdr[i] <= '7') mode = mode * 8 + (unsigned)(hdr[i] - '0');
        }
        char type = (char)hdr[156];
        unsigned long long pad = (512ULL - (size % 512ULL)) % 512ULL;
        if (type == 'x' || type == 'g') {
            if (size < 65536) {
                char *buf = malloc((size_t)size + 1);
                if (buf && tgz_read_exact(gz, buf, (size_t)size) == 0) {
                    buf[size] = '\0';
                    char *cur = buf, *end = buf + size;
                    while (cur < end) {
                        char *sp = memchr(cur, ' ', (size_t)(end - cur));
                        if (!sp) break;
                        long rec_len = strtol(cur, NULL, 10);
                        if (rec_len <= 0 || cur + rec_len > end) break;
                        char *kv = sp + 1;
                        size_t kv_len = (size_t)(cur + rec_len - kv);
                        if (kv_len > 0 && kv[kv_len - 1] == '\n') kv_len--;
                        if (kv_len > 5 && !strncmp(kv, "path=", 5)) {
                            size_t n = kv_len - 5 < sizeof pax_path - 1 ? kv_len - 5 : sizeof pax_path - 1;
                            memcpy(pax_path, kv + 5, n); pax_path[n] = '\0';
                        } else if (kv_len > 9 && !strncmp(kv, "linkpath=", 9)) {
                            size_t n = kv_len - 9 < sizeof pax_link - 1 ? kv_len - 9 : sizeof pax_link - 1;
                            memcpy(pax_link, kv + 9, n); pax_link[n] = '\0';
                        }
                        cur += rec_len;
                    }
                }
                free(buf);
                if (tgz_skip_exact(gz, pad) != 0) break;
            } else {
                if (tgz_skip_exact(gz, size + pad) != 0) break;
            }
            continue;
        }
        char rel[4096];
        if (pax_path[0]) {
            snprintf(rel, sizeof rel, "%s", pax_path);
        } else {
            char name[101], prefix[156];
            memcpy(name, hdr, 100); name[100] = '\0';
            memcpy(prefix, hdr + 345, 155); prefix[155] = '\0';
            if (prefix[0]) snprintf(rel, sizeof rel, "%s/%s", prefix, name);
            else snprintf(rel, sizeof rel, "%s", name);
        }
        char linkname[4096];
        if (pax_link[0]) {
            snprintf(linkname, sizeof linkname, "%s", pax_link);
        } else {
            memcpy(linkname, hdr + 157, 100); linkname[100] = '\0';
        }
        pax_path[0] = '\0';
        pax_link[0] = '\0';

        const char *rp = rel;
        while (*rp == '.' && rp[1] == '/') rp += 2;
        while (*rp == '/') rp++;
        size_t rlen = strlen(rp);
        int bad_rel = !*rp || !strcmp(rp, ".") || !strcmp(rp, "..") || !strncmp(rp, "../", 3) ||
                      strstr(rp, "/../") != NULL || (rlen >= 3 && !strcmp(rp + rlen - 3, "/.."));
        if (bad_rel) {
            if (type == '0' || type == '\0') tgz_skip_exact(gz, size + pad);
            continue;
        }
        char dst[4096];
        snprintf(dst, sizeof dst, "%s/%s", out_dir, rp);
        char parent[4096];
        snprintf(parent, sizeof parent, "%s", dst);
        char *sl = strrchr(parent, '/');
        if (sl) { *sl = '\0'; tgz_mkdir_p(parent); }

        if (type == '5') {
            tgz_mkdir_p(dst);
        } else if (type == '2') {
            unlink(dst);
            symlink(linkname, dst);
        } else if (type == '1') {
            char target[4096];
            const char *lp = linkname;
            while (*lp == '.' && lp[1] == '/') lp += 2;
            while (*lp == '/') lp++;
            snprintf(target, sizeof target, "%s/%s", out_dir, lp);
            unlink(dst);
            link(target, dst);
        } else if (type == '0' || type == '\0') {
            unlink(dst);
            int out = open(dst, O_CREAT | O_TRUNC | O_WRONLY, mode ? mode : 0644);
            if (out < 0) {
                snprintf(err, errlen, "Could not write %s: %s", dst, strerror(errno));
                gzclose(gz);
                return -1;
            }
            char buf[65536];
            unsigned long long rem = size;
            while (rem > 0) {
                unsigned chunk = rem > sizeof buf ? (unsigned)sizeof buf : (unsigned)rem;
                int n = gzread(gz, buf, chunk);
                if (n <= 0) { close(out); snprintf(err, errlen, "Truncated archive."); gzclose(gz); return -1; }
                ssize_t off = 0;
                while (off < n) {
                    ssize_t w = write(out, buf + off, (size_t)(n - off));
                    if (w <= 0) { close(out); snprintf(err, errlen, "Write failed: %s", strerror(errno)); gzclose(gz); return -1; }
                    off += w;
                }
                rem -= (unsigned long long)n;
            }
            close(out);
            if (mode) chmod(dst, mode);
            if (tgz_skip_exact(gz, pad) != 0) break;
        } else {
            if (size + pad > 0 && tgz_skip_exact(gz, size + pad) != 0) break;
        }
    }
    gzclose(gz);
    return 0;
}
