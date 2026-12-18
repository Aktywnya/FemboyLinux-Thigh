/* Package build, install and maintenance commands. */
#include "thigh.h"

#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <ftw.h>
#include <sys/wait.h>
#include <signal.h>

/* Private build trees can hold gigabytes of kernel sources. Always remove
   them - also when ui_die() exits early via atexit(). Keep a small stack so
   recursive dependency installs don't clobber an outer build's tmp dir. */
#define BUILD_TMP_MAX 64
static char *g_build_tmps[BUILD_TMP_MAX];
static int g_build_tmp_n = 0;

static int repo_sync_from(const char *from);

static int unlink_cb(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st; (void)ftw;
    if (type == FTW_DP) rmdir(path);
    else unlink(path);
    return 0;
}

static void rm_rf_path(const char *path)
{
    if (!path) return;
    nftw(path, unlink_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static void build_tmp_cleanup_all(void)
{
    while (g_build_tmp_n > 0) {
        g_build_tmp_n--;
        rm_rf_path(g_build_tmps[g_build_tmp_n]);
        free(g_build_tmps[g_build_tmp_n]);
        g_build_tmps[g_build_tmp_n] = NULL;
    }
}

static void build_tmp_push(char *path)
{
    if (g_build_tmp_n == 0) atexit(build_tmp_cleanup_all);
    if (g_build_tmp_n < BUILD_TMP_MAX) g_build_tmps[g_build_tmp_n++] = path;
    else { /* shouldn't happen; still clean it up eagerly on pop */ }
}

static void build_tmp_pop(char *path)
{
    for (int i = g_build_tmp_n - 1; i >= 0; i--) {
        if (g_build_tmps[i] == path) {
            rm_rf_path(path);
            free(path);
            for (int j = i; j + 1 < g_build_tmp_n; j++) g_build_tmps[j] = g_build_tmps[j + 1];
            g_build_tmp_n--;
            g_build_tmps[g_build_tmp_n] = NULL;
            return;
        }
    }
    rm_rf_path(path);
    free(path);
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

/* Count how many installed packages list `name` as a dependency. */
static int is_base_pkg(const char *name)
{
    static const char *base[] = {"thigh","glibc","coreutils","bash","dinit","limine","kernel",NULL};
    for (int i = 0; base[i]; i++) if (strcmp(name, base[i]) == 0) return 1;
    return 0;
}

/* Count how many installed packages list `name` as a dependency. */
static int dependents_count(const char *name)
{
    char **names; size_t n;
    db_list_names(&names, &n);
    int count = 0;
    for (size_t i = 0; i < n; i++) {
        Pkg p;
        if (!db_get(names[i], &p)) continue;
        char *tok = strdup(p.deps);
        for (char *t = strtok(tok, " \t"); t; t = strtok(NULL, " \t")) {
            if (strcmp(t, name) == 0) { count++; break; }
        }
        free(tok);
    }
    for (size_t i = 0; i < n; i++) free(names[i]);
    free(names);
    return count;
}

static int crush_one(const char *spec, int as_dep, int depth);
static int g_repo_refreshed = 0;

/* Find a recipe locally; on miss refresh the repo once (unless local/offline). */
static char *recipe_find_or_refresh(const char *name)
{
    char *p = recipe_find(name);
    if (p) return p;
    const char *local = getenv("THIGH_REPO_SRC");
    const char *offline = getenv("THIGH_OFFLINE");
    if ((local && *local) || (offline && *offline)) return NULL;
    if (g_repo_refreshed) return NULL;
    ui_info("recipe not found locally, refreshing recipes...");
    repo_refresh();
    g_repo_refreshed = 1;
    return recipe_find(name);
}

/* Simple recursion guard for dependency cycles. */
static const char *g_crushing[128];
static int g_crushing_n = 0;

static int crushing_has(const char *name)
{
    for (int i = 0; i < g_crushing_n; i++)
        if (strcmp(g_crushing[i], name) == 0) return 1;
    return 0;
}
static void crushing_push(const char *name) { if (g_crushing_n < 128) g_crushing[g_crushing_n++] = name; }
static void crushing_pop(const char *name) {
    for (int i = g_crushing_n - 1; i >= 0; i--) {
        if (strcmp(g_crushing[i], name) == 0) {
            for (int j = i; j + 1 < g_crushing_n; j++) g_crushing[j] = g_crushing[j+1];
            g_crushing_n--; return;
        }
    }
}

static int ensure_deps(const Recipe *r, int depth)
{
    if (getenv("THIGH_NO_DEPS") && *getenv("THIGH_NO_DEPS")) {
        ui_warn("THIGH_NO_DEPS set, skipping dependency resolution for %s", r->name);
        return 0;
    }
    char *tok = strdup(r->deps);
    if (!tok) return 0;
    int rc = 0;
    char *save = NULL;
    for (char *d = strtok_r(tok, " \t", &save); d; d = strtok_r(NULL, " \t", &save)) {
        if (db_is_installed(d)) continue;
        if (is_base_pkg(d)) {
            /* When installing into a sysroot (--root), base packages must be
               built into the target. On the live host, assume they're present. */
            int sysroot_mode = (g_root && *g_root);
            if (!sysroot_mode) {
                ui_info("dependency '%s' assumed present (base package)", d);
                continue;
            }
            /* sysroot: fall through and crush it if recipe exists */
        }
        if (crushing_has(d)) {
            ui_warn("dependency cycle detected: %s (skipping)", d);
            continue;
        }
        ui_info("dependency '%s' (needed by %s) is missing, crushing it...", d, r->name);
        if (crush_one(d, 1, depth + 1) != 0) { rc = -1; break; }
    }
    free(tok);
    return rc;
}

static int crush_one(const char *spec, int as_dep, int depth)
{
    (void)depth;
    char *path = NULL;
    if (strchr(spec, '/') && access(spec, R_OK) == 0) path = strdup(spec);
    else {
        /* Refresh recipes before resolving so updates are picked up (not only on miss). */
        const char *local = getenv("THIGH_REPO_SRC");
        const char *offline = getenv("THIGH_OFFLINE");
        if (!(local && *local) && !(offline && *offline) && !g_repo_refreshed) {
            repo_refresh();
            g_repo_refreshed = 1;
        }
        path = recipe_find_or_refresh(spec);
    }
    if (!path) ui_die("recipe not found: %s", spec);

    Recipe r;
    if (recipe_load(path, &r) != 0) { free(path); return -1; }

    if (crushing_has(r.name)) { free(path); return 0; }
    crushing_push(r.name);

    /* Resolve dependencies before building this package. */
    if (ensure_deps(&r, depth) != 0) { crushing_pop(r.name); free(path); return -1; }

    ui_info("crushing %s %s", r.name, r.version);

    if (!r.build[0]) ui_warn("recipe has no build command (meta package)");
    (void)as_dep;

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
        int fetched = 0;
        if (stat(local, &st) == 0) {
            ui_info("using cached source %s", local);
            raw = read_file(local, &raw_len);
            if (!raw) ui_die("cannot read cached source %s", local);
        } else {
            /* Specjalna forma komunikatu: bootstrap ma swoje klimaty~ */
            ui_info(g_uwu ? "warming thighs for %s~" : "warming thighs for %s", r.source);
            raw = fetch_url(r.source, &raw_len, &err);
            if (!raw) ui_die("fetch failed: %s", err ? err : "unknown error");
            fetched = 1;
        }
        if (r.sha256[0]) {
            char got[65];
            sha256_buf(raw, raw_len, got);
            if (strcmp(got, r.sha256) != 0) {
                if (!fetched) {
                    /* Corrupt/stale cache: remove and re-fetch once. */
                    ui_warn("cached source checksum mismatch for %s, re-fetching", r.name);
                    free(raw); raw = NULL;
                    unlink(local);
                    raw = fetch_url(r.source, &raw_len, &err);
                    if (!raw) ui_die("fetch failed: %s", err ? err : "unknown error");
                    fetched = 1;
                    sha256_buf(raw, raw_len, got);
                    if (strcmp(got, r.sha256) != 0)
                        ui_die("sha256 mismatch for %s: got %s, want %s", r.name, got, r.sha256);
                } else {
                    ui_die("sha256 mismatch for %s: got %s, want %s", r.name, got, r.sha256);
                }
            }
            ui_info("checksum OK");
        } else {
            char got[65];
            sha256_buf(raw, raw_len, got);
            ui_warn("recipe has no sha256; computed %s (pin it!)", got);
        }
        if (fetched) write_file_atomic(local, raw, raw_len);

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
    build_tmp_push(tmp);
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

    /* Some build systems (cmake --install --prefix $DESTDIR/usr) embed DESTDIR
       into install paths. Normalize so recipes can use either convention. */
    char *destdir_usr = path_join(destdir, "/usr");
    char *destdir_usr2 = path_join(destdir, destdir_usr); /* doubled form */
    /* We only need the canonical path; export it as DESTDIR and also provide
       THIGH_DESTDIR. The doubled-path bug is handled post-install below. */
    setenv("THIGH_DESTDIR", destdir, 1);
    free(destdir_usr2);
    free(destdir_usr);

    int rc;
    if (g_shy) {
        char *log = path_join(tmp, "build.log");
        pid_t pid = fork();
        if (pid < 0) ui_die("fork failed: %s", strerror(errno));
        if (pid == 0) {
            int fd = open(log, O_WRONLY|O_CREAT|O_TRUNC, 0644);
            if (fd >= 0) { dup2(fd, STDOUT_FILENO); dup2(fd, STDERR_FILENO); close(fd); }
            execl("/bin/sh", "sh", script_path, (char *)NULL);
            _exit(127);
        }
        int elapsed = 0;
        const char spin[] = "|/-\\";
        int si = 0;
        int status = 0;
        for (;;) {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid) break;
            if (w < 0 && errno != EINTR) { status = 1; break; }
            /* count build artifacts as a rough progress hint */
            char *countcmd = NULL;
            int objs = 0;
            if (asprintf(&countcmd, "find '%s' -type f \\( -name '*.o' -o -name '*.a' -o -name '*.so*' \\) 2>/dev/null | wc -l", tmp) > 0) {
                FILE *cf = popen(countcmd, "r");
                if (cf) { if (fscanf(cf, "%d", &objs) != 1) objs = 0; pclose(cf); }
                free(countcmd);
            }
            int pct = objs > 0 ? (objs % 100) : ((elapsed * 2) % 100);
            int width = 24;
            int fill = (pct * width) / 100;
            char bar[64]; int bi = 0;
            for (int k = 0; k < width && bi < (int)sizeof(bar)-1; k++) bar[bi++] = (k < fill ? '=' : (k == fill ? '>' : ' '));
            bar[bi] = 0;
            fprintf(stderr, "\r\033[36m[..]\033[0m building %s [%s] %3d%% %c %ds  ", r.name, bar, pct, spin[si % 4], elapsed);
            fflush(stderr);
            si++;
            struct timespec ts = {1, 0}; nanosleep(&ts, NULL);
            elapsed++;
        }
        fprintf(stderr, "\r\033[K");
        if (WIFEXITED(status)) rc = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) rc = 128 + WTERMSIG(status);
        else rc = status;
        ui_info("build log: %s", log);
        free(log);
    } else {
        char *cmd;
        if (asprintf(&cmd, "sh '%s'", script_path) < 0) ui_die("out of memory");
        rc = system(cmd);
        /* system() returns a wait status, not the command's exit code. */
        if (rc != 0) {
            if (WIFEXITED(rc)) rc = WEXITSTATUS(rc);
            else if (WIFSIGNALED(rc)) rc = 128 + WTERMSIG(rc);
        }
        free(cmd);
    }
    if (rc != 0) ui_die("build failed for %s (exit %d). Re-run without --shy to see output, or check the build log.", r.name, rc);
    ui_ok(g_uwu ? "compiled %s successfully~" : "compiled %s", r.name);

    /* Normalize doubled DESTDIR nesting: some recipes do
       `cmake --install build --prefix $DESTDIR/usr` which, when the build
       system also honors DESTDIR, produces $DESTDIR/$DESTDIR/usr/... */
    char *nested = path_join(destdir, destdir);
    struct stat nst;
    if (stat(nested, &nst) == 0 && S_ISDIR(nst.st_mode)) {
        char *fix;
        /* Move nested contents up into destdir, then remove the junk tree.
           The junk starts at destdir/<first-component-of-absolute-destdir>. */
        if (asprintf(&fix,
            "set -e; cd '%s'; cp -a . '%s/'; "
            "p='%s'; p=\"${p#/}\"; top=\"${p%%%%/*}\"; "
            "if [ -n \"$top\" ]; then rm -rf '%s'/$top; fi",
            nested, destdir, destdir, destdir) < 0)
            ui_die("out of memory");
        int frc = system(fix);
        free(fix);
        if (frc != 0) ui_warn("could not fully normalize doubled DESTDIR; package may install to wrong paths");
    }
    free(nested);

    /* Pack, install, record. */
    if (g_shy) { fprintf(stderr, "\r\033[36m[..]\033[0m installing %s [=>                      ]  10%%  packing\033[K", r.name); fflush(stderr); }
    char *pkgdir = cache_dir("pkg");
    char *pkgpath;
    if (asprintf(&pkgpath, "%s/%s-%s.tar", pkgdir, r.name, r.version) < 0) ui_die("out of memory");
    if (tar_pack(destdir, pkgpath) != 0) ui_die("cannot pack package");

    Txn txn;
    memset(&txn, 0, sizeof(txn));
    snprintf(txn.op, sizeof(txn.op), "install");
    snprintf(txn.name, sizeof(txn.name), "%s", r.name);
    snprintf(txn.version, sizeof(txn.version), "%s", r.version);
    snprintf(txn.stage, sizeof(txn.stage), "unpack");
    snprintf(txn.pkg, sizeof(txn.pkg), "%s", pkgpath);
    txn_begin(&txn);

    if (g_shy) { fprintf(stderr, "\r\033[36m[..]\033[0m installing %s [=========>              ]  40%%  extracting\033[K", r.name); fflush(stderr); }
    const char *target = g_root && *g_root ? g_root : "/";
    if (tar_extract(pkgpath, target) != 0) ui_die("cannot install package");

    txn_set_stage("db");
    if (g_shy) { fprintf(stderr, "\r\033[36m[..]\033[0m installing %s [=================>      ]  70%%  recording\033[K", r.name); fflush(stderr); }
    char *man = path_join(tmp, "manifest");
    if (manifest_write(destdir, man) != 0) ui_die("cannot write manifest");
    size_t manlen = 0;
    char *mantext = read_file(man, &manlen);
    db_put(r.name, &r, mantext);
    free(mantext);
    txn_clear();
    if (g_shy) { fprintf(stderr, "\r\033[36m[..]\033[0m installing %s [========================] 100%%  done\033[K\n", r.name); fflush(stderr); }

    /* Keep the recipe so peek/dress work on a fresh system. */
    char *repodir = rooted("/var/lib/thigh/repo");
    char *repopath;
    if (asprintf(&repopath, "%s/%s.recipe", repodir, r.name) < 0) ui_die("out of memory");
    size_t n = 0;
    char *rtext = read_file(path, &n);
    if (rtext) { write_file_atomic(repopath, rtext, n); free(rtext); }
    free(repopath); free(repodir);

    ui_ok(g_uwu ? "crushed %s into the system~" : "installed %s %s", r.name, r.version);
    free(pkgpath); free(pkgdir); free(man); free(tarpath); free(local);
    free(destdir); free(src); free(path);
    build_tmp_pop(tmp);
    crushing_pop(r.name);
    return 0;
}

int cmd_crush(const char *spec)
{
    return crush_one(spec, 0, 0);
}

static int remove_package(const char *name, int purge)
{
    Pkg p;
    if (!db_get(name, &p)) { ui_err("package not installed: %s", name); return -1; }

    /* Snapshot deps before we delete the DB entry. */
    char deps[sizeof(p.deps)];
    snprintf(deps, sizeof(deps), "%s", p.deps);

    Txn txn;
    memset(&txn, 0, sizeof(txn));
    snprintf(txn.op, sizeof(txn.op), "remove");
    snprintf(txn.name, sizeof(txn.name), "%s", name);
    snprintf(txn.version, sizeof(txn.version), "%s", p.version);
    snprintf(txn.stage, sizeof(txn.stage), "files");
    txn_begin(&txn);

    char *mpath;
    char *dir = db_pkgdir(name);
    if (asprintf(&mpath, "%s/manifest", dir) < 0) return -1;
    free(dir);

    size_t len = 0;
    char *txt = read_file(mpath, &len);
    free(mpath);
    size_t ndirs = 0, cdirs = 0;
    char **dirs = NULL;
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
                /* Manifests list parents before children; defer rmdir so the
                   deepest directories go first. */
                if (ndirs + 1 > cdirs) {
                    cdirs = cdirs ? cdirs * 2 : 32;
                    char **nd = realloc(dirs, cdirs * sizeof(char *));
                    if (nd) dirs = nd;
                }
                if (dirs && ndirs < cdirs) dirs[ndirs++] = strdup(trim(line + 1));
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
    for (ssize_t i = (ssize_t)ndirs - 1; i >= 0; i--) {
        if (!dirs[i]) continue;
        char *full = rooted(dirs[i]);
        rmdir(full);
        free(full); free(dirs[i]);
    }
    free(dirs);
    txn_set_stage("db");
    db_remove_entry(name);
    txn_clear();
    ui_ok(g_uwu ? "stripped %s away~" : "removed %s", name);

    /* Autoremove: drop deps that were installed only for this package and are
       no longer referenced by anything else. Skip base/system packages. */
    const char *noauto = getenv("THIGH_NO_AUTOREMOVE");
    if (noauto && *noauto) return 0;
    char *tok = strdup(deps);
    char *save = NULL;
    for (char *d = strtok_r(tok, " \t", &save); d; d = strtok_r(NULL, " \t", &save)) {
        if (!db_is_installed(d)) continue;
        if (is_base_pkg(d)) { ui_info("keeping %s (base package)", d); continue; }
        int refs = dependents_count(d);
        if (refs > 0) {
            ui_info("keeping %s (still needed by %d package(s))", d, refs);
            continue;
        }
        ui_info("autoremove: %s (no longer needed)", d);
        remove_package(d, purge);
    }
    free(tok);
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
    if (txt) { write_file_atomic(dst, txt, len); free(txt); g_sync_count++; }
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
   Called by `dress` and as a lazy fallback when a recipe is missing locally. */
int repo_refresh(void)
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
