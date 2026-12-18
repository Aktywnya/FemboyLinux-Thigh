/* Installed-package database: plain files, no SQLite, no external tools. */
#include "thigh.h"

#include <dirent.h>
#include <ftw.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>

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

static char *state_path(void)
{
    return rooted("/var/lib/thigh/state");
}

void txn_begin(const Txn *t)
{
    char buf[4096];
    int n = snprintf(buf, sizeof(buf),
        "op=%s\nname=%s\nversion=%s\nstage=%s\npkg=%s\n",
        t->op, t->name, t->version, t->stage, t->pkg[0] ? t->pkg : "");
    if (n < 0 || (size_t)n >= sizeof(buf)) ui_die("transaction state too large");
    char *p = state_path();
    write_file_atomic(p, buf, (size_t)n);
    free(p);
}

void txn_set_stage(const char *stage)
{
    char *p = state_path();
    size_t len = 0;
    char *txt = read_file(p, &len);
    if (!txt) { free(p); return; }
    /* replace/add stage= line */
    char out[4096]; size_t o = 0;
    int found = 0;
    char *cur = txt;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        size_t ll = nl ? (size_t)(nl - cur) : strlen(cur);
        if (ll >= 6 && strncmp(cur, "stage=", 6) == 0) {
            o += (size_t)snprintf(out + o, sizeof(out) - o, "stage=%s\n", stage);
            found = 1;
        } else if (ll > 0) {
            if (o + ll + 2 < sizeof(out)) { memcpy(out + o, cur, ll); o += ll; out[o++] = '\n'; }
        }
        if (!nl) break;
        cur = nl + 1;
    }
    if (!found) o += (size_t)snprintf(out + o, sizeof(out) - o, "stage=%s\n", stage);
    free(txt);
    write_file_atomic(p, out, o);
    free(p);
}

void txn_clear(void)
{
    char *p = state_path();
    unlink(p);
    free(p);
}

int txn_read(Txn *t)
{
    memset(t, 0, sizeof(*t));
    char *p = state_path();
    size_t len = 0;
    char *txt = read_file(p, &len);
    free(p);
    if (!txt) return 0;
    char *cur = txt;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = 0;
        char *eq = strchr(cur, '=');
        if (eq) {
            *eq = 0;
            char *k = cur; char *v = eq + 1;
            if (!strcmp(k, "op")) snprintf(t->op, sizeof(t->op), "%s", v);
            else if (!strcmp(k, "name")) snprintf(t->name, sizeof(t->name), "%s", v);
            else if (!strcmp(k, "version")) snprintf(t->version, sizeof(t->version), "%s", v);
            else if (!strcmp(k, "stage")) snprintf(t->stage, sizeof(t->stage), "%s", v);
            else if (!strcmp(k, "pkg")) snprintf(t->pkg, sizeof(t->pkg), "%s", v);
        }
        if (!nl) break;
        cur = nl + 1;
    }
    free(txt);
    return t->op[0] != 0;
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

    p = pkgfile(name, "version"); write_file_atomic(p, r->version, strlen(r->version)); free(p);
    p = pkgfile(name, "deps"); write_file_atomic(p, r->deps, strlen(r->deps)); free(p);
    p = pkgfile(name, "configs"); write_file_atomic(p, r->configs, strlen(r->configs)); free(p);

    /* manifest written atomically (before parsing/mutating a copy) */
    p = pkgfile(name, "manifest"); write_file_atomic(p, manifest, strlen(manifest)); free(p);

    /* files = second column of the manifest */
    char *files = NULL;
    size_t fn = 0, cap = 0;
    char *mut = strdup(manifest ? manifest : "");
    if (!mut) ui_die("out of memory");
    char *cur = mut;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = 0;
        char *sp = strchr(cur, ' ');
        if (sp && sp - cur == 64 && sp[1]) {
            char *path = trim(sp + 1);
            if (fn + strlen(path) + 2 > cap) {
                cap = fn + strlen(path) + 4096;
                char *nf = realloc(files, cap);
                if (!nf) { free(files); free(mut); ui_die("out of memory"); }
                files = nf;
            }
            fn += (size_t)sprintf(files + fn, "%s\n", path);
        }
        if (!nl) break;
        cur = nl + 1;
    }
    free(mut);
    p = pkgfile(name, "files"); write_file_atomic(p, files ? files : "", fn); free(p);
    free(files);

    char tbuf[32];
    snprintf(tbuf, sizeof(tbuf), "%lld", (long long)time(NULL));
    p = pkgfile(name, "buildtime"); write_file_atomic(p, tbuf, strlen(tbuf)); free(p);
    /* preserve existing pin if present; only create empty when missing */
    char *pinp = pkgfile(name, "pinned");
    struct stat st;
    if (stat(pinp, &st) != 0) write_file_atomic(pinp, "", 0);
    free(pinp);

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

static int remove_files_from_manifest_text(const char *txt)
{
    if (!txt) return 0;
    /* pass 1: remove files/symlinks */
    char *copy = strdup(txt);
    if (!copy) return -1;
    char *cur = copy;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = 0;
        char *line = cur;
        if (line[0] == '@') {
            char *arrow = strstr(line, " -> ");
            if (arrow) *arrow = 0;
            char *full = rooted(trim(line + 1));
            unlink(full); free(full);
        } else if (line[0] == 'd') {
            /* defer */
        } else {
            char *sp = strchr(line, ' ');
            if (sp) { char *full = rooted(trim(sp + 1)); unlink(full); free(full); }
        }
        if (!nl) break;
        cur = nl + 1;
    }
    free(copy);

    /* pass 2: collect dirs then remove deepest-first (reverse order) */
    copy = strdup(txt);
    if (!copy) return -1;
    size_t n = 0, cap = 0; char **dirs = NULL;
    cur = copy;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = 0;
        char *line = trim(cur);
        if (*line == 'd') {
            if (n + 1 > cap) { cap = cap ? cap * 2 : 64; dirs = realloc(dirs, cap * sizeof(char*)); }
            dirs[n++] = strdup(trim(line + 1));
        }
        if (!nl) break;
        cur = nl + 1;
    }
    free(copy);
    for (ssize_t i = (ssize_t)n - 1; i >= 0; i--) {
        char *full = rooted(dirs[i]);
        rmdir(full);
        free(full); free(dirs[i]);
    }
    free(dirs);
    return 0;
}

int txn_recover(void)
{
    Txn t;
    if (!txn_read(&t)) return 0;
    ui_warn("incomplete transaction detected: op=%s name=%s ver=%s stage=%s", t.op, t.name, t.version, t.stage);

    if (!strcmp(t.op, "remove")) {
        /* Removal interrupted: finish removing files (idempotent), then remove db entry. */
        char *mpath = pkgfile(t.name, "manifest");
        size_t len = 0; char *txt = read_file(mpath, &len);
        free(mpath);
        if (txt) {
            ui_info("recover: finishing removal of %s", t.name);
            remove_files_from_manifest_text(txt);
            free(txt);
        }
        if (db_is_installed(t.name)) db_remove_entry(t.name);
        txn_clear();
        ui_ok("recovered interrupted removal of %s", t.name);
        return 1;
    }

    if (!strcmp(t.op, "install")) {
        /* Install interrupted mid-way. The safest recovery is to re-apply the
           cached package tar (idempotent overwrites) so files match a complete
           package, then leave DB as-is for a clean reinstall/upgrade to finish.
           If no cached tar exists, just clear state and warn. */
        if (t.pkg[0]) {
            struct stat st;
            if (stat(t.pkg, &st) == 0) {
                ui_info("recover: re-applying cached package %s", t.pkg);
                const char *target = g_root && *g_root ? g_root : "/";
                if (tar_extract(t.pkg, target) == 0) {
                    ui_info("recover: package files restored from cache");
                    /* if we got as far as db stage, db_put was atomic per-file;
                       best effort: ensure manifest exists => keep, else warn */
                } else {
                    ui_warn("recover: could not re-apply %s; reinstall the package", t.pkg);
                }
            } else {
                ui_warn("recover: cached package missing (%s); reinstall the package", t.pkg);
            }
        } else {
            ui_warn("recover: no cached package recorded; reinstall %s", t.name);
        }
        txn_clear();
        ui_ok("recovered interrupted install of %s", t.name);
        return 1;
    }

    ui_warn("recover: unknown transaction op '%s', clearing state", t.op);
    txn_clear();
    return 1;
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
    write_file_atomic(p, ver, strlen(ver));
    free(p);
}
