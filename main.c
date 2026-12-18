/* thigh - Femboy Linux source package manager. */
#include "thigh.h"

#include <unistd.h>
#include <libgen.h>
#include <sys/file.h>
#include <fcntl.h>
#include <errno.h>

/* One thigh at a time. flock(2) survives crashes; no PID files, no stale locks. */
static int g_lock_fd = -1;
static void acquire_lock(void)
{
    char *dir = rooted("/var/lib/thigh");
    mkdir_p(dir);
    char *path = path_join(dir, "lock");
    free(dir);
    g_lock_fd = open(path, O_CREAT | O_RDWR, 0644);
    if (g_lock_fd < 0) {
        int e = errno;
        if (e == EACCES || e == EPERM) {
            ui_err("no root permissions (try sudo): cannot open %s", path);
            free(path);
            exit(1);
        }
        ui_err("cannot open lock file %s: %s", path, strerror(e));
        free(path);
        exit(1);
    }
    free(path);
    if (flock(g_lock_fd, LOCK_EX) != 0) ui_die("another thigh is already running");
}
static void release_lock(void)
{
    if (g_lock_fd >= 0) { flock(g_lock_fd, LOCK_UN); close(g_lock_fd); }
}

static void usage(void)
{
    printf("thigh %s - Femboy Linux source package manager\n\n", THIGH_VERSION);
    printf("Usage: thigh [global options] <command> [args]\n\n");
    printf("Commands:\n"
           "  crush <pkg>       fetch, build and install a package\n"
           "  strip <pkg>       remove a package (--all purges configs)\n"
           "  maid              remove orphans and clean old cache entries\n"
           "  dress             refresh recipes, then rebuild changed packages\n"
           "  peek <pkg>        show a recipe\n"
           "  collar <pkg> [v]  pin a package to a version\n"
           "  uncollar <pkg>    remove a version pin\n"
           "  pat [pkg]         verify checksums and symlinks (good boy)\n"
           "  flex              list installed packages and stats\n\n");
    printf("Global options:\n"
           "  -r, --root <dir>  operate on a sysroot\n"
           "      --uwu         cute verbose logs\n"
           "      --shy         quiet mode, build output goes to a log\n"
           "      --no-monster  disable -O3 -march=native and parallel make\n"
           "      --all         purge config files when stripping\n"
           "  -h, --help        this help\n"
           "  -V, --version     version\n\n");
    printf("Build defaults: -O3 -march=native, make -j$(nproc). Recipes are portable; binaries are not.\n");
}

int main(int argc, char **argv)
{
    g_monster = 1;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--root") || !strcmp(a, "-r")) {
            if (++i >= argc) ui_die("--root needs a path");
            g_root = argv[i];
        } else if (!strcmp(a, "--uwu")) g_uwu = 1;
        else if (!strcmp(a, "--shy")) g_shy = 1;
        else if (!strcmp(a, "--monster")) g_monster = 1;
        else if (!strcmp(a, "--no-monster")) g_monster = 0;
        else if (!strcmp(a, "--force") || !strcmp(a, "--all")) { g_force = 1; g_purge = 1; }
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else if (!strcmp(a, "--version") || !strcmp(a, "-V")) { printf("thigh %s\n", THIGH_VERSION); return 0; }
        else if (a[0] == '-') ui_die("unknown option %s", a);
        else break;
    }
    if (i >= argc) { usage(); return 1; }

    const char *cmd = argv[i++];
    acquire_lock();
    atexit(release_lock);
    db_init();
    txn_recover();

    if (!strcmp(cmd, "crush")) {
        if (i >= argc) ui_die("crush needs a package name");
        return cmd_crush(argv[i]);
    }
    if (!strcmp(cmd, "strip")) {
        if (i >= argc) ui_die("strip needs a package name");
        return cmd_strip(argv[i]);
    }
    if (!strcmp(cmd, "maid")) return cmd_maid();
    if (!strcmp(cmd, "dress")) return cmd_dress();
    if (!strcmp(cmd, "flex")) return cmd_flex();
    if (!strcmp(cmd, "pat")) return cmd_pat(i < argc ? argv[i] : NULL);

    if (!strcmp(cmd, "peek")) {
        if (i >= argc) ui_die("peek needs a package name");
        char *p = recipe_find(argv[i]);
        if (!p) {
            const char *local = getenv("THIGH_REPO_SRC");
            const char *offline = getenv("THIGH_OFFLINE");
            if (!(local && *local) && !(offline && *offline)) {
                ui_info("recipe not found locally, refreshing recipes...");
                repo_refresh();
                p = recipe_find(argv[i]);
            }
        }
        if (!p) ui_die("recipe not found: %s", argv[i]);
        Recipe r;
        if (recipe_load(p, &r) == 0) recipe_print(&r);
        free(p);
        return 0;
    }
    if (!strcmp(cmd, "collar") || !strcmp(cmd, "uncollar")) {
        if (i >= argc) ui_die("%s needs a package name", cmd);
        const char *name = argv[i];
        if (!db_is_installed(name)) ui_die("package not installed: %s", name);
        char *ver = NULL;
        if (!strcmp(cmd, "collar")) {
            if (i + 1 < argc) ver = strdup(argv[i + 1]);
            else { Pkg p; if (db_get(name, &p)) ver = strdup(p.version); }
        }
        const char *state = !strcmp(cmd, "uncollar") ? "removed"
                          : (ver ? (const char *)ver : "set");
        char *msg;
        if (asprintf(&msg, "%s: pin %s", name, state) < 0) msg = strdup("pin updated");
        db_set_pin(name, ver ? ver : "");
        ui_ok("%s", msg);
        free(msg); free(ver);
        return 0;
    }
    ui_die("unknown command: %s (try --help)", cmd);
    return 1;
}
