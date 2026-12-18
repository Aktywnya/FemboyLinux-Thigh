#include "thigh.h"

#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>

const char *g_root = "";
int g_uwu = 0, g_shy = 0, g_monster = 0, g_force = 0, g_purge = 0;

static void logline(const char *tag, const char *color, const char *fmt, va_list ap)
{
    if (g_shy && strcmp(tag, "ok") != 0 && strcmp(tag, "ERR") != 0)
        return;
    fprintf(stderr, "%s[%s%s%s]\033[0m ", color, tag, "", "");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

void ui_ok(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    if (g_uwu)
        logline("UwU", "\033[35m", fmt, ap);
    else
        logline("OK", "\033[32m", fmt, ap);
    va_end(ap);
}

void ui_info(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    logline("..", "\033[36m", fmt, ap);
    va_end(ap);
}

void ui_warn(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    logline("WARN", "\033[33m", fmt, ap);
    va_end(ap);
}

void ui_err(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    logline("ERR", "\033[31m", fmt, ap);
    va_end(ap);
}

void ui_die(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    logline("ERR", "\033[31m", fmt, ap);
    va_end(ap);
    exit(1);
}

char *path_join(const char *a, const char *b)
{
    if (!a || !*a) return strdup(b);
    size_t la = strlen(a), lb = strlen(b);
    int slash_a = la && a[la - 1] == '/';
    int slash_b = lb && b[0] == '/';
    char *out = malloc(la + lb + 2);
    if (!out) ui_die("out of memory");
    memcpy(out, a, la);
    if (!slash_a && !slash_b) out[la++] = '/';
    if (slash_a && slash_b) la--;
    memcpy(out + la, b, lb + 1);
    return out;
}

char *rooted(const char *path)
{
    if (!g_root || !*g_root) return strdup(path);
    return path_join(g_root, path);
}

void mkdir_p(const char *path)
{
    /* tar entries at the root of a sysroot have an empty parent; creating
       "" (or "/") is a no-op, not an error. */
    if (!path || !*path || !strcmp(path, "/")) return;
    char *tmp = strdup(path);
    if (!tmp) ui_die("out of memory");
    size_t n = strlen(tmp);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            if (mkdir(tmp, 0755) == -1 && errno != EEXIST) {
                if (errno == EACCES || errno == EPERM)
                    ui_die("no root permissions (try sudo): cannot create %s", tmp);
                ui_die("mkdir %s: %s", tmp, strerror(errno));
            }
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, 0755) == -1 && errno != EEXIST) {
        if (errno == EACCES || errno == EPERM)
            ui_die("no root permissions (try sudo): cannot create %s", tmp);
        ui_die("mkdir %s: %s", tmp, strerror(errno));
    }
    free(tmp);
}

char *read_file(const char *path, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    if (len_out) *len_out = got;
    return buf;
}

int write_file(const char *path, const char *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        if (errno == EACCES || errno == EPERM)
            ui_die("no root permissions (try sudo): cannot write %s", path);
        ui_die("cannot write %s: %s", path, strerror(errno));
    }
    size_t w = fwrite(data, 1, len, f);
    if (w != len) {
        fclose(f);
        ui_die("short write to %s: %s", path, strerror(errno));
    }
    if (fclose(f) != 0) ui_die("cannot close %s: %s", path, strerror(errno));
    return 0;
}

int write_file_atomic(const char *path, const char *data, size_t len)
{
    char *tmp;
    if (asprintf(&tmp, "%s.tmp", path) < 0) ui_die("out of memory");
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        if (errno == EACCES || errno == EPERM)
            ui_die("no root permissions (try sudo): cannot write %s", tmp);
        ui_die("cannot write %s: %s", tmp, strerror(errno));
    }
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            int e = errno; close(fd); unlink(tmp);
            ui_die("write %s: %s", tmp, strerror(e));
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) { int e = errno; close(fd); unlink(tmp); ui_die("fsync %s: %s", tmp, strerror(e)); }
    if (close(fd) != 0) { int e = errno; unlink(tmp); ui_die("close %s: %s", tmp, strerror(e)); }
    if (rename(tmp, path) != 0) {
        int e = errno; unlink(tmp);
        ui_die("rename %s -> %s: %s", tmp, path, strerror(e));
    }
    /* fsync directory for durability */
    char *dir = strdup(path);
    if (dir) {
        char *sl = strrchr(dir, '/');
        if (sl) {
            *sl = 0;
            int dfd = open(dir[0] ? dir : "/", O_RDONLY | O_DIRECTORY);
            if (dfd >= 0) { fsync(dfd); close(dfd); }
        }
        free(dir);
    }
    free(tmp);
    return 0;
}

char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
    *e = 0;
    return s;
}

int count_nproc(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}
