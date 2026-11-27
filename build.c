/* Package build, install and maintenance commands. */
#include "thigh.h"

#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <time.h>
#include <ftw.h>

/* Private build trees can hold gigabytes of kernel sources. Always remove
   them - also when ui_die() exits early via atexit(). */
static char *g_build_tmp = NULL;

static int repo_sync_from(const char *from);
static int repo_refresh(void);

static int unlink_cb(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st; (void)ftw;
    if (type == FTW_DP) rmdir(path);
    else unlink(path);
    return 0;
}

static void build_tmp_cleanup(void)
{
    if (!g_build_tmp) return;
    nftw(g_build_tmp, unlink_cb, 16, FTW_DEPTH | FTW_PHYS);
    free(g_build_tmp);
    g_build_tmp = NULL;
}

static char *cache_dir(const char *sub)
{
    char *p = rooted("/var/cache/thigh");
    char *r = path_join(p, sub);
    free(p);
    mkdir_p(r);
    return r;
}

static char *source_ext(const char *url)
{
    if (strstr(url, ".tar.xz")) return ".tar.xz";
    if (strstr(url, ".tar.gz") || strstr(url, ".tgz")) return ".tar.gz";
    if (strstr(url, ".pem")) return ".pem";
    if (strstr(url, ".crt")) return ".crt";
    if (strstr(url, ".tar")) return ".tar";
    return ".tar";
}

/* Raw single-file sources (e.g. a CA bundle) are copied into the build dir
   verbatim instead of being treated as a tarball. */
static int source_is_raw(const char *url)
{
    const char *ext = source_ext(url);
    return !strcmp(ext, ".pem") || !strcmp(ext, ".crt");
}

static char *find_source_dir(const char *tmp)
{
    DIR *d = opendir(tmp);
    char *best = NULL;
    int count = 0, preferred = 0;
    if (!d) return strdup(tmp);
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char *p = path_join(tmp, de->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode) && strcmp(de->d_name, "dest")) {
            count++;
            char *cfg = path_join(p, "configure");
            char *cmk = path_join(p, "CMakeLists.txt");
            int is_source = access(cfg, R_OK) == 0 || access(cmk, R_OK) == 0;
            free(cfg); free(cmk);
            if (is_source && !preferred) { free(best); best = p; preferred = 1; }
            else if (!best) best = p;
            else free(p);
        } else free(p);
    }
    closedir(d);
    if (preferred || count == 1) return best;
    free(best);
    return strdup(tmp);
}

int cmd_crush(const char *spec)
{
    char *path = NULL;
    if (strchr(spec, '/') && access(spec, R_OK) == 0) path = strdup(spec);
    else path = recipe_find(spec);
    if (!path) ui_die("recipe not found: %s", spec);

    Recipe r;
    if (recipe_load(path, &r) != 0) return -1;
    ui_info("crushing %s %s", r.name, r.version);

    if (!r.build[0]) ui_warn("recipe has no build command (meta package)");

    /* Fetch and verify source. Meta recipes have no source at all. */
    int has_source = r.source[0] != 0;
    char *local = NULL, *tarpath = NULL;
    if (has_source) {
        char *srcdir = cache_dir("src");
        char *ext = source_ext(r.source);
        if (asprintf(&local, "%s/%s-%s%s", srcdir, r.name, r.version, ext) < 0)
            ui_die("out of memory");
        free(srcdir); /* ext is a static string literal */

        char *err = NULL;
        size_t raw_len = 0;
        void *raw = NULL;
        struct stat st;
        if (stat(local, &st) == 0) {
            ui_info("using cached source %s", local);
            raw = read_file(local, &raw_len);
        } else {
            /* Specjalna forma komunikatu: bootstrap ma swoje klimaty~ */
            ui_info(g_uwu ? "warming thighs for %s~" : "warming thighs for %s", r.source);
            raw = fetch_url(r.source, &raw_len, &err);
            if (!raw) ui_die("fetch failed: %s", err ? err : "unknown error");
            write_file(local, raw, raw_len);
        }
        if (r.sha256[0]) {
            char got[65];
            sha256_buf(raw, raw_len, got);
            if (strcmp(got, r.sha256) != 0)
                ui_die("sha256 mismatch for %s: got %s, want %s", r.name, got, r.sha256);
            ui_info("checksum OK");
        } else {
            char got[65];
            sha256_buf(raw, raw_len, got);
            ui_warn("recipe has no sha256; computed %s (pin it!)", got);
        }

        /* Decompress into a .tar in the cache. */
        char *srcdir2 = cache_dir("src");
        if (asprintf(&tarpath, "%s/%s-%s.tar", srcdir2, r.name, r.version) < 0)
            ui_die("out of memory");
        free(srcdir2);
        if (!source_is_raw(r.source)) {
            FILE *tf = fopen(tarpath, "wb");
            if (!tf) ui_die("cannot create %s", tarpath);
            int ok;
            if (strstr(local, ".tar.gz")) ok = gunzip_stream(raw, raw_len, tf) == 0;
            else if (strstr(local, ".tar.xz")) ok = unxz_stream(raw, raw_len, tf) == 0;
            else ok = fwrite(raw, 1, raw_len, tf) == raw_len;
            if (fclose(tf) != 0 || !ok) ui_die("decompression failed for %s", local);
        }
        free(raw); free(err);
    }

    /* Build in a private directory. Respect TMPDIR - kernel source trees
       are huge and a tmpfs /tmp would fill up during a parallel build. */
    const char *tmpbase = getenv("TMPDIR");
    if (!tmpbase || !*tmpbase) tmpbase = "/tmp";
    char *tmpl = path_join(tmpbase, "thigh-build-XXXXXX");
    char *mk = mkdtemp(tmpl);
    if (!mk) ui_die("mkdtemp failed");
    /* mkdtemp() updates tmpl in place and returns the SAME pointer. Copy
       before freeing, otherwise strdup() reads freed memory. */
    char *tmp = strdup(mk);
    if (!tmp) ui_die("out of memory");
    free(tmpl);
    g_build_tmp = tmp;
    atexit(build_tmp_cleanup);
    if (has_source) {
        if (source_is_raw(r.source)) {
            const char *base = strrchr(r.source, '/');
            base = base ? base + 1 : r.source;
            size_t rl = 0;
            char *rb = read_file(local, &rl);
            if (!rb) ui_die("cannot read cached source %s", local);
            char *dst = path_join(tmp, base);
            write_file(dst, rb, rl);
            free(dst); free(rb);
        } else if (tar_extract(tarpath, tmp) != 0) {
            ui_die("cannot extract source");
        }
        /* The expanded tar is only a build intermediate. Keep the compressed
           source in the cache (reusable offline) but drop the huge .tar -
           gcc alone expands to over 1 GB. */
        unlink(tarpath);
    }
    char *src = find_source_dir(tmp);
    char *destdir = path_join(tmp, "dest");
    mkdir_p(destdir);

    char *script_path = path_join(tmp, "build.sh");
    char *script;
    if (asprintf(&script, "set -e\ncd \"$SRC\"\n%s\n", r.build) < 0) ui_die("out of memory");
    write_file(script_path, script, strlen(script));
    free(script);
    chmod(script_path, 0755);

    /* GCC 16 defaults to C23 / C++20. Pin older standards so vintage
       sources (GMP configure tests, dinit's allocator::construct) still
       build. Keep them separate: -std=gnu17 is invalid for g++. */
    /* Modern toolchains (gcc 16, clang) need their native language defaults:
       forcing -std=gnu17 breaks GCC's own libgcc (bool) and LLVM. */
    int nostd = strstr(r.flags, "nostd") != NULL;
    const char *cflags = nostd ? (g_monster ? "-O3 -march=native -pipe" : "-O2 -pipe")
                        : (g_monster ? "-O3 -march=native -pipe -std=gnu17"
                                     : "-O2 -pipe -std=gnu17");
    const char *cxxflags = nostd ? (g_monster ? "-O3 -march=native -pipe" : "-O2 -pipe")
                          : (g_monster ? "-O3 -march=native -pipe -std=gnu++17"
                                       : "-O2 -pipe -std=gnu++17");
    char jobs[16];
    snprintf(jobs, sizeof(jobs), "%d", g_monster ? count_nproc() : 1);
    setenv("DESTDIR", destdir, 1);
    setenv("SRC", src, 1);
    setenv("CFLAGS", cflags, 1);
    setenv("CXXFLAGS", cxxflags, 1);
    setenv("JOBS", jobs, 1);
    char mf[32]; snprintf(mf, sizeof(mf), "-j%s", jobs);
    setenv("MAKEFLAGS", g_monster ? mf : "", 1);

    int rc;
    if (g_shy) {
        char *log = path_join(tmp, "build.log");
        char *cmd;
        if (asprintf(&cmd, "sh '%s' > '%s' 2>&1", script_path, log) < 0) ui_die("out of memory");
        rc = system(cmd);
        free(cmd);
        ui_info("build log: %s", log);
        free(log);
    } else {
        char *cmd;
        if (asprintf(&cmd, "sh '%s'", script_path) < 0) ui_die("out of memory");
        rc = system(cmd);
        free(cmd);
    }
    if (rc != 0) ui_die("build failed for %s", r.name);
    ui_ok(g_uwu ? "compiled %s successfully~" : "compiled %s", r.name);

    /* Pack, install, record. */
    char *pkgdir = cache_dir("pkg");
    char *pkgpath;
    if (asprintf(&pkgpath, "%s/%s-%s.tar", pkgdir, r.name, r.version) < 0) ui_die("out of memory");
    if (tar_pack(destdir, pkgpath) != 0) ui_die("cannot pack package");
    const char *target = g_root && *g_root ? g_root : "/";
    if (tar_extract(pkgpath, target) != 0) ui_die("cannot install package");

    char *man = path_join(tmp, "manifest");
    if (manifest_write(destdir, man) != 0) ui_die("cannot write manifest");
    size_t manlen = 0;
    char *mantext = read_file(man, &manlen);
    db_put(r.name, &r, mantext);
    free(mantext);

    /* Keep the recipe so peek/dress work on a fresh system. */
    char *repodir = rooted("/var/lib/thigh/repo");
    char *repopath = path_join(repodir, "PLACEHOLDER");
    free(repopath);
    if (asprintf(&repopath, "%s/%s.recipe", repodir, r.name) < 0) ui_die("out of memory");
    size_t n = 0;
    char *rtext = read_file(path, &n);
    if (rtext) { write_file(repopath, rtext, n); free(rtext); }
    free(repopath); free(repodir);

    ui_ok(g_uwu ? "crushed %s into the system~" : "installed %s %s", r.name, r.version);
    free(pkgpath); free(pkgdir); free(man); free(tarpath); free(local);
    free(destdir); free(src); free(path);
    build_tmp_cleanup();
    return 0;
}

static int remove_package(const char *name, int purge)
{
    Pkg p;
    if (!db_get(name, &p)) { ui_err("package not installed: %s", name); return -1; }
    char *mpath;
    char *dir = db_pkgdir(name);
    if (asprintf(&mpath, "%s/manifest", dir) < 0) return -1;
    free(dir);

    size_t len = 0;
    char *txt = read_file(mpath, &len);
    free(mpath);
    if (txt) {
        char *cur = txt;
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
                char *full = rooted(trim(line + 1));
                rmdir(full); free(full);
            } else {
                char *sp = strchr(line, ' ');
                if (sp) { char *full = rooted(trim(sp + 1)); unlink(full); free(full); }
            }
            if (!nl) break;
            cur = nl + 1;
        }
        free(txt);
    }
    if (purge) {
        char *tok = strdup(p.configs);
        char *save = tok;
        for (char *c = strtok(tok, " \t"); c; c = strtok(NULL, " \t")) {
            char *full = rooted(c);
            unlink(full); free(full);
        }
        free(save);
    }
    db_remove_entry(name);
    ui_ok(g_uwu ? "stripped %s away~" : "removed %s", name);
    return 0;
}

int cmd_strip(const char *name)
{
    return remove_package(name, g_purge);
}

int cmd_maid(void)
{
    char **names; size_t n;
    db_list_names(&names, &n);
    char *used = strdup("");
    for (size_t i = 0; i < n; i++) {
        Pkg p;
        if (db_get(names[i], &p)) {
            char *tmp;
            if (asprintf(&tmp, "%s %s", used, p.deps) < 0) tmp = strdup(used);
            free(used); used = tmp;
        }
    }
    const char *base[] = {"thigh","glibc","coreutils","bash","dinit","limine","kernel",NULL};
    int removed = 0;
    for (size_t i = 0; i < n; i++) {
        int keep = 0;
        for (int b = 0; base[b]; b++) if (!strcmp(names[i], base[b])) keep = 1;
        char needle[256];
        snprintf(needle, sizeof(needle), " %s ", names[i]);
        char *hay;
        if (asprintf(&hay, " %s ", used) < 0) hay = strdup(used);
        if (strstr(hay, needle)) keep = 1;
        free(hay);
        if (!keep) { ui_info("orphan: %s", names[i]); if (!remove_package(names[i], 0)) removed++; }
    }
    char *pkgdir = cache_dir("pkg");
    DIR *d = opendir(pkgdir);
    int cleaned = 0;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (de->d_name[0] == '.' || !strstr(de->d_name, ".tar")) continue;
            char *p = path_join(pkgdir, de->d_name);
            struct stat s;
            if (stat(p, &s) == 0 && time(NULL) - s.st_mtime > 7 * 86400) { unlink(p); cleaned++; }
            free(p);
        }
        closedir(d);
    }
    free(pkgdir); free(used);
    for (size_t i = 0; i < n; i++) free(names[i]);
    free(names);
    ui_ok("maid did her job: %d orphan(s), %d old package(s)", removed, cleaned);
    return 0;
}

int cmd_dress(void)
{
    /* One universal command: refresh metadata first, then rebuild what
       changed. Bootstrap/dev sets THIGH_REPO_SRC, installed systems use
       HTTPS; THIGH_OFFLINE=1 keeps the local cache. */
    const char *local = getenv("THIGH_REPO_SRC");
    const char *offline = getenv("THIGH_OFFLINE");
    if (local && *local) {
        if (repo_sync_from(local) != 0) return -1;
    } else if (!offline || !*offline) {
        if (repo_refresh() != 0) return -1;
    } else {
        ui_info("offline: using cached recipes");
    }

    char **names; size_t n;
    db_list_names(&names, &n);
    int updated = 0;
    for (size_t i = 0; i < n; i++) {
        Pkg p;
        if (!db_get(names[i], &p)) continue;
        if (p.pinned[0]) { ui_info("%s pinned at %s", names[i], p.pinned); continue; }
        char *rp = recipe_find(names[i]);
        if (!rp) continue;
        Recipe r;
        if (recipe_load(rp, &r) == 0 && strcmp(r.version, p.version) != 0) {
            ui_info("%s: %s -> %s", names[i], p.version, r.version);
            if (cmd_crush(names[i]) == 0) updated++;
        }
        free(rp);
    }
    for (size_t i = 0; i < n; i++) free(names[i]);
    free(names);
    ui_ok("dressed %d package(s)", updated);
    return 0;
}

int cmd_pat(const char *name)
{
    int bad = 0;
    if (name) {
        char *dir = db_pkgdir(name);
        char *m;
        if (asprintf(&m, "%s/manifest", dir) < 0) return -1;
        free(dir);
        bad = manifest_check(g_root, m, 1);
        free(m);
    } else {
        char **names; size_t n;
        db_list_names(&names, &n);
        int total = 0;
        for (size_t i = 0; i < n; i++) {
            char *dir = db_pkgdir(names[i]);
            char *m;
            if (asprintf(&m, "%s/manifest", dir) < 0) continue;
            free(dir);
            bad += manifest_check(g_root, m, 0);
            free(m); total++;
        }
        for (size_t i = 0; i < n; i++) free(names[i]);
        free(names);
        ui_ok("checked %d package(s), %d problem(s)", total, bad);
    }
    if (bad == 0 && g_uwu) ui_ok("everything is good boy~");
    return bad;
}

int cmd_flex(void)
{
    char **names; size_t n;
    db_list_names(&names, &n);
    printf("%-20s %-14s %-14s %s\n", "PACKAGE", "VERSION", "PINNED", "BUILT");
    for (size_t i = 0; i < n; i++) {
        Pkg p;
        if (db_get(names[i], &p))
            printf("%-20s %-14s %-14s %s\n", p.name, p.version,
                   p.pinned[0] ? p.pinned : "-", p.buildtime);
    }
    printf("%zu package(s) installed\n", n);
    for (size_t i = 0; i < n; i++) free(names[i]);
    free(names);
    return 0;
}

static const char *g_sync_from = NULL, *g_sync_to = NULL;
static int g_sync_count = 0;

static int sync_cb(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st; (void)ftw;
    if (type != FTW_F) return 0;
    size_t l = strlen(path);
    if (l < 7 || strcmp(path + l - 7, ".recipe")) return 0;
    /* Zachowujemy podkatalogi liter: F/fastfetch.recipe -> repo/F/... */
    const char *rel = path + strlen(g_sync_from) + 1;
    char *dst = path_join(g_sync_to, rel);
    char *parent = strdup(dst);
    char *slash = strrchr(parent, '/');
    if (slash) *slash = 0;
    mkdir_p(parent);
    free(parent);
    size_t len = 0;
    char *txt = read_file(path, &len);
    if (txt) { write_file(dst, txt, len); free(txt); g_sync_count++; }
    free(dst);
    return 0;
}

static int repo_sync_from(const char *from)
{
    if (!from || !*from) from = "recipes";
    const char *src = from;
    char *repodir = rooted("/var/lib/thigh/repo");
    while (strlen(src) > 1 && src[strlen(src) - 1] == '/') src--;
    g_sync_from = src;
    g_sync_to = repodir;
    g_sync_count = 0;
    if (nftw(src, sync_cb, 16, FTW_PHYS) != 0)
        ui_die("cannot sync recipes from %s", src);
    free(repodir);
    ui_ok("synced %d recipe(s)", g_sync_count);
    return 0;
}

/* Refresh the recipe repo over HTTPS. Only replaces metadata, never rebuilds.
   Called by the universal `dress` command, not exposed as a user command. */
static int repo_refresh(void)
{
    const char *url = getenv("THIGH_REPO_URL");
    if (!url || !*url)
        url = "https://github.com/Aktywnya/FemboyLinux-Recipes/archive/refs/heads/main.tar.gz";
    ui_info("refreshing recipes from %s", url);

    char *err = NULL;
    size_t raw_len = 0;
    void *raw = fetch_url(url, &raw_len, &err);
    if (!raw) ui_die("repo fetch failed: %s", err ? err : "unknown error");

    size_t tar_len = 0;
    char *tar = gunzip_buf(raw, raw_len, &tar_len);
    if (!tar) ui_die("repo archive is not gzip");
    free(raw);

    char *cache = cache_dir("src");
    char *tarpath = path_join(cache, "recipes-main.tar");
    write_file(tarpath, tar, tar_len);
    free(tar); free(cache);

    const char *tmpbase = getenv("TMPDIR");
    if (!tmpbase || !*tmpbase) tmpbase = "/tmp";
    char *tmpl = path_join(tmpbase, "thigh-repo-XXXXXX");
    if (!mkdtemp(tmpl)) ui_die("mkdtemp failed");
    char *tmp = strdup(tmpl);
    free(tmpl);
    if (!tmp) ui_die("out of memory");
    if (tar_extract(tarpath, tmp) != 0) ui_die("cannot extract repo archive");
    free(tarpath);

    char *src = find_source_dir(tmp);
    const char *envrepo = getenv("THIGH_REPO");
    char *repo = envrepo && *envrepo ? strdup(envrepo) : rooted("/var/lib/thigh/repo");
    nftw(repo, unlink_cb, 16, FTW_DEPTH | FTW_PHYS);   /* wipe old metadata */
    mkdir_p(repo);

    g_sync_from = src;
    g_sync_to = repo;
    g_sync_count = 0;
    if (nftw(src, sync_cb, 16, FTW_PHYS) != 0) ui_die("cannot install recipes");
    int count = g_sync_count;

    nftw(tmp, unlink_cb, 16, FTW_DEPTH | FTW_PHYS);
    rmdir(tmp);
    free(src); free(repo); free(tmp);
    ui_ok("refreshed %d recipe(s)", count);
    return 0;
}
