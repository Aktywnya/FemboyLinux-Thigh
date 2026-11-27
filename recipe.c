/* Recipe parser. Flat key = value format, optionally continued with '\'. */
#include "thigh.h"

#include <unistd.h>
#include <ctype.h>

static char *repo_dir(void)
{
    const char *env = getenv("THIGH_REPO");
    if (env && *env) return strdup(env);
    return rooted("/var/lib/thigh/repo");
}

/* Recipe repo is sorted by the first letter: F/fastfetch.recipe,
   N/neovim.recipe. The old flat layout is kept as a fallback. */
static char *try_recipe_dir(const char *dir, const char *file, char letter)
{
    char ldir[2] = { letter, 0 };
    char *sub = path_join(dir, ldir);
    char *p = path_join(sub, file);
    free(sub);
    if (access(p, R_OK) == 0) return p;
    free(p);
    p = path_join(dir, file);
    if (access(p, R_OK) == 0) return p;
    free(p);
    return NULL;
}

char *recipe_find(const char *name)
{
    char *file;
    if (asprintf(&file, "%s.recipe", name) < 0) return NULL;
    char letter = (name && name[0] && isalnum((unsigned char)name[0]))
                  ? (char)toupper((unsigned char)name[0]) : '_';

    char *p = NULL;
    char *repo = repo_dir();
    p = try_recipe_dir(repo, file, letter);
    free(repo);
    if (p) { free(file); return p; }

    const char *local = getenv("THIGH_RECIPE_SRC");
    if (!local || !*local) local = "recipes";
    p = try_recipe_dir(local, file, letter);
    free(file);
    return p;
}

static void set_field(Recipe *r, char *key, char *val)
{
    if (!strcmp(key, "name")) snprintf(r->name, sizeof(r->name), "%s", val);
    else if (!strcmp(key, "version")) snprintf(r->version, sizeof(r->version), "%s", val);
    else if (!strcmp(key, "source")) snprintf(r->source, sizeof(r->source), "%s", val);
    else if (!strcmp(key, "sha256")) snprintf(r->sha256, sizeof(r->sha256), "%s", val);
    else if (!strcmp(key, "deps")) snprintf(r->deps, sizeof(r->deps), "%s", val);
    else if (!strcmp(key, "configs")) snprintf(r->configs, sizeof(r->configs), "%s", val);
    else if (!strcmp(key, "flags")) snprintf(r->flags, sizeof(r->flags), "%s", val);
    else if (!strcmp(key, "build")) snprintf(r->build + strlen(r->build),
                 sizeof(r->build) - strlen(r->build), "%s%s",
                 r->build[0] ? "\n" : "", val);
    else ui_warn("unknown recipe field '%s' in %s", key, r->path);
}

int recipe_load(const char *path, Recipe *r)
{
    memset(r, 0, sizeof(*r));
    snprintf(r->path, sizeof(r->path), "%s", path);
    size_t len = 0;
    char *text = read_file(path, &len);
    if (!text) { ui_err("cannot read recipe %s", path); return -1; }

    char *cursor = text;
    while (*cursor) {
        char *line = cursor;
        char *nl = strchr(cursor, '\n');
        if (nl) { *nl = 0; cursor = nl + 1; } else cursor += strlen(cursor);

        char *t = trim(line);
        if (!*t || *t == '#') continue;
        char *eq = strchr(t, '=');
        if (!eq) { ui_warn("bad recipe line: %s", t); continue; }
        *eq = 0;
        char *key = trim(t);
        char *val = trim(eq + 1);
        /* Join continuation lines: a trailing '\' means "append next line". */
        while (val[0] && val[strlen(val) - 1] == '\\') {
            val[strlen(val) - 1] = 0;
            char *next = cursor;
            char *nnl = strchr(cursor, '\n');
            if (nnl) { *nnl = 0; cursor = nnl + 1; } else cursor += strlen(cursor);
            char *nval = trim(next);
            size_t need = strlen(val) + strlen(nval) + 2;
            char *joined = malloc(need);
            snprintf(joined, need, "%s %s", val, nval);
            val = joined;
        }
        set_field(r, key, val);
    }
    free(text);
    if (!r->name[0]) {
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        snprintf(r->name, sizeof(r->name), "%.*s",
                 (int)(strchr(base, '.') ? (size_t)(strchr(base, '.') - base) : strlen(base)), base);
    }
    return 0;
}

void recipe_print(const Recipe *r)
{
    printf("name    : %s\nversion : %s\nsource  : %s\nsha256  : %s\n"
           "deps    : %s\nconfigs : %s\nbuild   :\n%s\n",
           r->name, r->version, r->source, r->sha256[0] ? r->sha256 : "(unverified)",
           r->deps[0] ? r->deps : "-", r->configs[0] ? r->configs : "-",
           r->build[0] ? r->build : "  (none)");
}
