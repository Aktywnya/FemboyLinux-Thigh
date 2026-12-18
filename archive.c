/* ustar pack/extract and file manifest. No tar binary involved. */
#include "thigh.h"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>

typedef struct {
    char name[100]; char mode[8]; char uid[8]; char gid[8];
    char size[12]; char mtime[12]; char chksum[8]; char typeflag;
    char linkname[100]; char magic[6]; char version[2];
    char uname[32]; char gname[32]; char devmajor[8]; char devminor[8];
    char prefix[155]; char pad[12];
} Ustar;

static void octal(char *dst, size_t n, unsigned long v)
{
    /* ustar fields hold up to 11 octal digits; write right-aligned. */
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%lo", v);
    size_t len = strlen(tmp);
    size_t skip = (n - 1) > len ? (n - 1) - len : 0;
    memset(dst, '0', skip);
    memcpy(dst + skip, tmp, len > n - 1 ? n - 1 : len);
    dst[n - 1] = 0;
}

static void header(Ustar *h, const char *name, const struct stat *st,
                   char type, const char *link)
{
    memset(h, 0, sizeof(*h));
    /* ustar splits long paths into prefix + '/' + name. */
    if (strlen(name) >= sizeof(h->name)) {
        const char *slash = NULL;
        for (const char *p = name; *p; p++)
            if (*p == '/' && (size_t)(p - name) < sizeof(h->prefix)
                && strlen(p + 1) < sizeof(h->name)) slash = p;
        if (slash) {
            snprintf(h->prefix, sizeof(h->prefix), "%.*s", (int)(slash - name), name);
            name = slash + 1;
        }
    }
    snprintf(h->name, sizeof(h->name), "%s", name);
    octal(h->mode, sizeof(h->mode), (unsigned long)(st->st_mode & 07777));
    octal(h->uid, sizeof(h->uid), (unsigned long)st->st_uid);
    octal(h->gid, sizeof(h->gid), (unsigned long)st->st_gid);
    octal(h->size, sizeof(h->size), type == '0' ? (unsigned long)st->st_size : 0);
    octal(h->mtime, sizeof(h->mtime), (unsigned long)st->st_mtime);
    h->typeflag = type;
    if (link) snprintf(h->linkname, sizeof(h->linkname), "%s", link);
    memcpy(h->magic, "ustar", 5);
    memcpy(h->version, "00", 2);
    memset(h->chksum, ' ', sizeof(h->chksum));
    unsigned long sum = 0;
    unsigned char *p = (unsigned char *)h;
    for (size_t i = 0; i < sizeof(*h); i++) sum += p[i];
    /* ustar: 6 octal digits, NUL, space. octal(..., 7, ...) writes 6 digits
       and a NUL at position 6; an earlier version overwrote the last digit
       with a space, which made host tar reject our archives. */
    octal(h->chksum, 7, sum);
    h->chksum[7] = ' ';
}

static int write_zeros(FILE *f, size_t n)
{
    char zeros[512] = {0};
    while (n) {
        size_t k = n > 512 ? 512 : n;
        if (fwrite(zeros, 1, k, f) != k) return -1;
        n -= k;
    }
    return 0;
}

static int pack_tree(FILE *out, const char *base, const char *rel)
{
    char *dir = *rel ? path_join(base, rel) : strdup(base);
    DIR *d = opendir(dir);
    if (!d) { free(dir); return -1; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char *child_rel = *rel ? path_join(rel, de->d_name) : strdup(de->d_name);
        char *full = path_join(base, child_rel);
        struct stat st;
        if (lstat(full, &st) != 0) { free(full); free(child_rel); continue; }

        Ustar h;
        char type = '0';
        char link[256] = {0};
        if (S_ISDIR(st.st_mode)) {
            type = '5';
            char *with_slash;
            if (asprintf(&with_slash, "%s/", child_rel) < 0) with_slash = strdup(child_rel);
            header(&h, with_slash, &st, type, NULL);
            free(with_slash);
        } else if (S_ISLNK(st.st_mode)) {
            type = '2';
            ssize_t n = readlink(full, link, sizeof(link) - 1);
            if (n > 0) link[n] = 0;
            header(&h, child_rel, &st, type, link);
        } else if (S_ISREG(st.st_mode)) {
            header(&h, child_rel, &st, type, NULL);
        } else {
            free(full); free(child_rel); continue;
        }
        if (fwrite(&h, sizeof(h), 1, out) != 1) { closedir(d); return -1; }
        if (type == '0') {
            FILE *in = fopen(full, "rb");
            if (!in) { closedir(d); return -1; }
            char buf[8192]; size_t n;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
                if (fwrite(buf, 1, n, out) != n) {
                    fclose(in); closedir(d); return -1;
                }
            }
            if (ferror(in)) { fclose(in); closedir(d); return -1; }
            fclose(in);
            size_t pad = (512 - (size_t)st.st_size % 512) % 512;
            if (write_zeros(out, pad) != 0) { closedir(d); return -1; }
        }
        if (type == '5' && pack_tree(out, base, child_rel) != 0) { closedir(d); return -1; }
        free(full); free(child_rel);
    }
    closedir(d);
    free(dir);
    return 0;
}

int tar_pack(const char *dir, const char *out_path)
{
    FILE *out = fopen(out_path, "wb");
    if (!out) return -1;
    int rc = pack_tree(out, dir, "");
    if (write_zeros(out, 1024) != 0) rc = -1;
    fclose(out);
    return rc;
}

static unsigned long octal_val(const char *s)
{
    unsigned long v = 0;
    while (*s == ' ') s++;
    while (*s >= '0' && *s <= '7') { v = v * 8 + (unsigned long)(*s - '0'); s++; }
    return v;
}

static int safe_path(const char *p)
{
    if (!p || !*p || p[0] == '/') return 0;
    char *copy = strdup(p);
    int ok = 1;
    char *tok = strtok(copy, "/");
    while (tok) {
        if (!strcmp(tok, "..")) { ok = 0; break; }
        tok = strtok(NULL, "/");
    }
    free(copy);
    return ok;
}

static void skip_padding(FILE *f, unsigned long size)
{
    size_t pad = (512 - size % 512) % 512;
    if (pad) fseek(f, (long)pad, SEEK_CUR);
}

/* POSIX pax extended headers store long paths as `N path=...\n` records.
   Modern GNU tar emits these even for ustar-compatible magic. */
static void pax_parse(const char *buf, size_t len,
                      char *path_out, char *link_out, size_t out_size)
{
    size_t i = 0;
    while (i < len) {
        size_t n = 0;
        while (i + n < len && buf[i + n] >= '0' && buf[i + n] <= '9') n++;
        if (!n || i + n >= len || buf[i + n] != ' ') break;
        size_t total = (size_t)strtoul(buf + i, NULL, 10);
        i += n + 1;                 /* skip "<length> " */
        /* The pax length counts its own digits and the separating space. */
        size_t rec = total > n + 1 ? total - (n + 1) : 0;
        if (!rec || i + rec > len) break;
        const char *eq = memchr(buf + i, '=', rec);
        if (eq) {
            size_t klen = (size_t)(eq - (buf + i));
            size_t vlen = rec - klen - 1;
            char *dst = NULL;
            if (klen == 4 && !memcmp(buf + i, "path", 4)) dst = path_out;
            else if (klen == 8 && !memcmp(buf + i, "linkpath", 8)) dst = link_out;
            if (dst && vlen < out_size) {
                /* The record length includes the terminating newline. */
                if (vlen && buf[i + klen + vlen] == '\n') vlen--;
                if (vlen && buf[i + klen + vlen] == '\r') vlen--;
                memcpy(dst, buf + i + klen + 1, vlen);
                dst[vlen] = 0;
                if (getenv("THIGH_DEBUG"))
                    fprintf(stderr, "pax total=%zu rec=%zu klen=%zu vlen=%zu last=%d\n",
                            total, rec, klen, vlen,
                            vlen ? (unsigned char)dst[vlen - 1] : -1);
            }
        }
        i += rec;
    }
}

/* Preserve archive timestamps. Without this every extracted file looks
   freshly modified and autotools maintainer rules try to re-run aclocal,
   autoconf etc. - tools a minimal build system does not ship. */
static void restore_mtime(const char *path, const char *field)
{
    time_t t = (time_t)octal_val(field);
    struct timespec ts[2] = {{t, 0}, {t, 0}};
    utimensat(AT_FDCWD, path, ts, AT_SYMLINK_NOFOLLOW);
}

int tar_extract(const char *tar_path, const char *dest)
{
    const char *root = dest && *dest ? dest : "/";
    FILE *f = fopen(tar_path, "rb");
    if (!f) return -1;
    Ustar h;
    int rc = 0;
    char long_name[4096] = {0}, long_link[4096] = {0};
    char pax_path[4096] = {0}, pax_link[4096] = {0};
    while (fread(&h, sizeof(h), 1, f) == 1) {
        if (!memcmp(&h, "\0\0\0\0\0\0\0\0", 8)) break;
        /* GNU tar emits plain v7 headers (zero magic) for simple trees;
           prefix/link fields only apply to ustar, so tolerate both. */
        int v7 = 1;
        for (size_t i = 0; i < 6; i++) if (h.magic[i]) { v7 = 0; break; }
        if (!v7 && memcmp(h.magic, "ustar", 5) != 0) {
            if (getenv("THIGH_DEBUG")) fprintf(stderr, "bad magic\n");
            rc = -1; break;
        }
        /* Only POSIX ustar\0/00 has a prefix field. GNU tar reuses those
           bytes for atime/ctime - treating them as a path corrupts names. */
        int posix = !v7 && !memcmp(h.magic, "ustar\0", 6)
                    && h.version[0] == '0' && h.version[1] == '0';
        unsigned long size = octal_val(h.size);

        /* POSIX pax extended headers carry sub-second timestamps and long
           names. We don't need them; treating them as files creates a
           bogus PaxHeaders/ directory in the extracted tree. */
        if (h.typeflag == 'x' || h.typeflag == 'g') {
            if (size) {
                char *pax = malloc(size);
                if (!pax || fread(pax, 1, size, f) != size) {
                    free(pax);
                    rc = -1;
                    break;
                }
                pax_parse(pax, size, pax_path, pax_link, sizeof(pax_path));
                free(pax);
            }
            skip_padding(f, size);
            continue;
        }

        /* GNU tar encodes paths >100 chars in @LongLink pseudo-entries. */
        if (h.typeflag == 'L' || h.typeflag == 'K') {
            char *slot = h.typeflag == 'L' ? long_name : long_link;
            size_t want = size > sizeof(long_name) - 1 ? sizeof(long_name) - 1 : (size_t)size;
            if (fread(slot, 1, want, f) != want) {
                if (getenv("THIGH_DEBUG")) fprintf(stderr, "longname read failed\n");
                rc = -1;
            }
            slot[want] = 0;
            skip_padding(f, size);
            continue;
        }

        char name[4096];
        if (pax_path[0]) snprintf(name, sizeof(name), "%s", pax_path);
        else if (long_name[0]) snprintf(name, sizeof(name), "%s", long_name);
        else if (posix && h.prefix[0])
            snprintf(name, sizeof(name), "%.*s/%.*s",
                     (int)sizeof(h.prefix), h.prefix, (int)sizeof(h.name), h.name);
        else snprintf(name, sizeof(name), "%.*s", (int)sizeof(h.name), h.name);
        long_name[0] = 0;
        pax_path[0] = 0;
        size_t nl = strlen(name);
        if (nl && name[nl - 1] == '/') name[nl - 1] = 0;
        if (getenv("THIGH_DEBUG"))
            fprintf(stderr, "tar type=%c size=%lu name=%s\n", h.typeflag, size, name);
        if (!safe_path(name)) {
            if (getenv("THIGH_DEBUG")) fprintf(stderr, "unsafe path: %s\n", name);
            rc = -1; break;
        }
        char *full = path_join(root, name);
        char *parent = strdup(full);
        char *slash = strrchr(parent, '/');
        if (slash) *slash = 0;
        mkdir_p(parent);
        free(parent);
        mode_t mode = (mode_t)octal_val(h.mode);

        if (h.typeflag == '5') {
            mkdir(full, mode ? mode : 0755);
        } else if (h.typeflag == '2') {
            unlink(full);
            const char *target = pax_link[0] ? pax_link
                               : (long_link[0] ? long_link : h.linkname);
            if (symlink(target, full) != 0) {
                if (getenv("THIGH_DEBUG"))
                    fprintf(stderr, "symlink failed: %s -> %s\n", full, target);
                rc = -1;
            }
            long_link[0] = 0;
            pax_link[0] = 0;
        } else {
            /* Files left by a previous install may be read-only (e.g.
               libext2fs.a is 0444) or symlinks. Without unlink(), fopen
               fails with EACCES and the whole rebuild breaks. */
            unlink(full);
            FILE *o = fopen(full, "wb");
            if (!o) {
                if (getenv("THIGH_DEBUG")) fprintf(stderr, "fopen failed: %s\n", full);
                rc = -1; free(full); break;
            }
            unsigned long left = size;
            char buf[8192];
            while (left) {
                size_t want = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
                size_t got = fread(buf, 1, want, f);
                if (!got) {
                    if (getenv("THIGH_DEBUG")) fprintf(stderr, "short read: %s\n", name);
                    rc = -1; break;
                }
                if (fwrite(buf, 1, got, o) != got) {
                    if (getenv("THIGH_DEBUG")) fprintf(stderr, "short write: %s\n", name);
                    rc = -1; break;
                }
                left -= got;
            }
            if (fclose(o) != 0) rc = -1;
            chmod(full, mode ? mode : 0644);
        }
        restore_mtime(full, h.mtime);
        pax_link[0] = 0;
        skip_padding(f, size);
        free(full);
    }
    fclose(f);
    return rc;
}

static int manifest_tree(FILE *m, const char *base, const char *rel)
{
    char *dir = *rel ? path_join(base, rel) : strdup(base);
    DIR *d = opendir(dir);
    if (!d) { free(dir); return -1; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char *child_rel = *rel ? path_join(rel, de->d_name) : strdup(de->d_name);
        char *full = path_join(base, child_rel);
        struct stat st;
        if (lstat(full, &st) != 0) { free(full); free(child_rel); continue; }
        if (S_ISDIR(st.st_mode)) {
            fprintf(m, "d /%s\n", child_rel);
            if (manifest_tree(m, base, child_rel) != 0) { closedir(d); return -1; }
        } else if (S_ISLNK(st.st_mode)) {
            char target[512] = {0};
            ssize_t n = readlink(full, target, sizeof(target) - 1);
            if (n > 0) target[n] = 0;
            fprintf(m, "@ /%s -> %s\n", child_rel, target);
        } else if (S_ISREG(st.st_mode)) {
            char sum[65];
            sha256_file(full, sum);
            fprintf(m, "%s  /%s\n", sum, child_rel);
        }
        free(full); free(child_rel);
    }
    closedir(d);
    free(dir);
    return 0;
}

int manifest_write(const char *dest, const char *manifest_path)
{
    FILE *m = fopen(manifest_path, "wb");
    if (!m) return -1;
    int rc = manifest_tree(m, dest, "");
    fclose(m);
    return rc;
}

int manifest_check(const char *root, const char *manifest_path, int verbose)
{
    (void)root; /* checksums use g_root via rooted(); sysroot is global. */
    size_t len = 0;
    char *txt = read_file(manifest_path, &len);
    if (!txt) { ui_err("no manifest at %s", manifest_path); return -1; }
    int bad = 0, checked = 0;
    char *cur = txt;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = 0;
        char *line = cur;
        if (line[0] == 'd') {
            char *p = trim(line + 1);
            char *full = rooted(p);
            struct stat st;
            if (stat(full, &st) != 0 || !S_ISDIR(st.st_mode)) { ui_err("missing dir %s", p); bad++; }
            free(full);
        } else if (line[0] == '@') {
            char *arrow = strstr(line, " -> ");
            if (!arrow) { bad++; goto next; }
            *arrow = 0;
            char *p = trim(line + 1);
            char *want = trim(arrow + 4);
            char *full = rooted(p);
            char got[1024] = {0};
            ssize_t n = readlink(full, got, sizeof(got) - 1);
            struct stat lst;
            /* readlink() succeeds for dangling links too, so also verify the
               target exists. */
            if (n < 0 || strcmp(got, want) || stat(full, &lst) != 0) {
                ui_err("broken link %s", p); bad++;
            }
            free(full);
        } else {
            char *sp = strchr(line, ' ');
            if (!sp) goto next;
            *sp = 0;
            char *want = line;
            char *p = trim(sp + 1);
            char *full = rooted(p);
            char got[65];
            sha256_file(full, got);
            if (strcmp(got, want)) { ui_err("checksum mismatch: %s", p); bad++; }
            free(full);
        }
        checked++;
    next:
        if (!nl) break;
        cur = nl + 1;
    }
    free(txt);
    if (verbose) ui_ok("checked %d paths, %d problem(s)", checked, bad);
    return bad;
}
