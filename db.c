/* Installed-package database: plain files, no SQLite, no external tools. */
#include "thigh.h"

#include <dirent.h>
#include <ftw.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

static int unlink_cb(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st; (void)ftw;
    if (type == FTW_DP) rmdir(path);
    else unlink(path);
    return 0;
}

static void rm_rf(const char *path)
{
    nftw(path, unlink_cb, 16, FTW_DEPTH | FTW_PHYS);
}

void db_init(void)
{
    char *p = rooted("/var/lib/thigh/installed");
    mkdir_p(p);
    free(p);
    p = rooted("/var/cache/thigh/src");
    mkdir_p(p);
    free(p);
    p = rooted("/var/cache/thigh/pkg");
    mkdir_p(p);
    free(p);
    p = rooted("/var/lib/thigh/repo");
    mkdir_p(p);
    free(p);
}

char *db_pkgdir(const char *name)
{
    char *base = rooted("/var/lib/thigh/installed");
    char *p = path_join(base, name);
    free(base);
    return p;
}

static char *pkgfile(const char *name, const char *field)
{
    char *dir = db_pkgdir(name);
    char *p = path_join(dir, field);
    free(dir);
    return p;
}

static char *read_field(const char *name, const char *field)
{
    char *p = pkgfile(name, field);
    char *v = read_file(p, NULL);
    free(p);
    if (v) trim(v);
    return v;
}

int db_get(const char *name, Pkg *p)
{
    memset(p, 0, sizeof(*p));
    char *dir = db_pkgdir(name);
    struct stat st;
    if (stat(dir, &st) != 0) { free(dir); return 0; }
    free(dir);
    snprintf(p->name, sizeof(p->name), "%s", name);
    char *v;
    if ((v = read_field(name, "version"))) { snprintf(p->version, sizeof(p->version), "%s", v); free(v); }
    if ((v = read_field(name, "deps"))) { snprintf(p->deps, sizeof(p->deps), "%s", v); free(v); }
    if ((v = read_field(name, "configs"))) { snprintf(p->configs, sizeof(p->configs), "%s", v); free(v); }
    if ((v = read_field(name, "pinned"))) { snprintf(p->pinned, sizeof(p->pinned), "%s", v); free(v); }
    if ((v = read_field(name, "buildtime"))) { snprintf(p->buildtime, sizeof(p->buildtime), "%s", v); free(v); }

    char *fl = pkgfile(name, "files");
    size_t n = 0;
    char *txt = read_file(fl, &n);
    free(fl);
    if (txt) {
        char *cur = txt;
        while (*cur) {
            char *nl = strchr(cur, '\n');
            if (nl) *nl = 0;
            char *line = trim(cur);
            if (*line) {
                p->files = realloc(p->files, (p->nfiles + 1) * sizeof(char *));
                p->files[p->nfiles++] = strdup(line);
            }
            if (!nl) break;
            cur = nl + 1;
        }
        free(txt);
    }
    return 1;
}

void db_put(const char *name, const Recipe *r, const char *manifest)
{
    char *dir = db_pkgdir(name);
    mkdir_p(dir);
    char *p;

    p = pkgfile(name, "version"); write_file(p, r->version, strlen(r->version)); free(p);
    p = pkgfile(name, "deps"); write_file(p, r->deps, strlen(r->deps)); free(p);
    p = pkgfile(name, "configs"); write_file(p, r->configs, strlen(r->configs)); free(p);
    p = pkgfile(name, "manifest"); write_file(p, manifest, strlen(manifest)); free(p);

    /* files = second column of the manifest */
    char *files = NULL;
    size_t fn = 0, cap = 0;
    char *cur = (char *)manifest;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = 0;
        char *sp = strchr(cur, ' ');
        if (sp && sp - cur == 64 && sp[1]) {
            char *path = sp + 1;
            if (fn + strlen(path) + 2 > cap) {
                cap = fn + strlen(path) + 4096;
                files = realloc(files, cap);
            }
            fn += (size_t)sprintf(files + fn, "%s\n", path);
        }
        if (!nl) break;
        cur = nl + 1;
    }
    p = pkgfile(name, "files"); write_file(p, files ? files : "", fn); free(p);
    free(files);

    char tbuf[32];
    snprintf(tbuf, sizeof(tbuf), "%lld", (long long)time(NULL));
    p = pkgfile(name, "buildtime"); write_file(p, tbuf, strlen(tbuf)); free(p);
    p = pkgfile(name, "pinned"); write_file(p, "", 0); free(p);

    free(dir);
}

void db_remove_entry(const char *name)
{
    char *dir = db_pkgdir(name);
    rm_rf(dir);
    free(dir);
}

int db_is_installed(const char *name)
{
    char *dir = db_pkgdir(name);
    struct stat st;
    int r = stat(dir, &st) == 0;
    free(dir);
    return r;
}

void db_list_names(char ***names_out, size_t *n_out)
{
    char *dir = rooted("/var/lib/thigh/installed");
    DIR *d = opendir(dir);
    free(dir);
    char **names = NULL;
    size_t n = 0;
    if (!d) { *names_out = NULL; *n_out = 0; return; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        names = realloc(names, (n + 1) * sizeof(char *));
        names[n++] = strdup(de->d_name);
    }
    closedir(d);
    *names_out = names; *n_out = n;
}

void db_set_pin(const char *name, const char *ver)
{
    char *p = pkgfile(name, "pinned");
    write_file(p, ver, strlen(ver));
    free(p);
}
