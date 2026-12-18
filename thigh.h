/* thigh - Femboy Linux source package manager */
#ifndef THIGH_H
#define THIGH_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

#define THIGH_VERSION "0.3.6"

/* Runtime options (set by main.c) */
extern const char *g_root;    /* sysroot prefix, "" for live system */
extern int g_uwu;
extern int g_shy;
extern int g_monster;
extern int g_force;
extern int g_purge;

/* Logging (ui.c) */
void ui_ok(const char *fmt, ...);
void ui_info(const char *fmt, ...);
void ui_warn(const char *fmt, ...);
void ui_err(const char *fmt, ...);
void ui_die(const char *fmt, ...);

/* Path helpers (ui.c) */
char *path_join(const char *a, const char *b);
char *rooted(const char *path);          /* g_root + path */
void mkdir_p(const char *path);          /* mode 0755 */
char *read_file(const char *path, size_t *len_out);
int write_file(const char *path, const char *data, size_t len);
int write_file_atomic(const char *path, const char *data, size_t len);
char *trim(char *s);
int count_nproc(void);

/* SHA-256 (sha256.c) */
void sha256_file(const char *path, char out[65]);
void sha256_buf(const void *buf, size_t len, char out[65]);

/* Decompression (decomp.c): returns malloc'd buffer or NULL */
void *gunzip_buf(const void *in, size_t in_len, size_t *out_len);
void *unxz_buf(const void *in, size_t in_len, size_t *out_len);
/* Streaming variants: write decompressed bytes to `out` in chunks, so large
   sources (gcc, kernel) never need a fully expanded tar in memory. */
int gunzip_stream(const void *in, size_t in_len, FILE *out);
int unxz_stream(const void *in, size_t in_len, FILE *out);

/* Fetch (fetch.c): returns malloc'd buffer */
void *fetch_url(const char *url, size_t *out_len, char **err);

/* Recipe (recipe.c) */
typedef struct {
    char path[1024];
    char name[128];
    char version[64];
    char source[1024];
    char sha256[65];
    char deps[512];
    char configs[512];
    char flags[256];        /* e.g. "nostd" - keep compiler language defaults */
    char build[8192];
} Recipe;

int recipe_load(const char *path, Recipe *r);
void recipe_print(const Recipe *r);
char *recipe_find(const char *name);     /* path in repo, or name.recipe in ./recipes */

/* DB (db.c) */
typedef struct {
    char name[128];
    char version[64];
    char deps[512];
    char configs[512];
    char pinned[64];
    char buildtime[32];
    char **files;
    size_t nfiles;
} Pkg;

typedef struct {
    char op[32];      /* install | remove */
    char name[128];
    char version[64];
    char stage[32];   /* unpack | db | files */
    char pkg[1024];   /* cached package tar path (install) */
} Txn;

void db_init(void);
char *db_pkgdir(const char *name);
int  db_get(const char *name, Pkg *p);   /* 1 = found */
void db_put(const char *name, const Recipe *r, const char *manifest);
void db_remove_entry(const char *name);
int  db_is_installed(const char *name);
void db_list_names(char ***names, size_t *n);
void db_set_pin(const char *name, const char *ver);

void txn_begin(const Txn *t);
void txn_set_stage(const char *stage);
void txn_clear(void);
int  txn_read(Txn *t); /* 1 = active txn */
int  txn_recover(void);

/* Archive (archive.c) */
int tar_pack(const char *dir, const char *out_path);
int tar_extract(const char *tar_path, const char *dest);
int manifest_write(const char *dest, const char *manifest_path);
int manifest_check(const char *root, const char *manifest_path, int verbose);

/* Build / install (build.c) */
int cmd_crush(const char *spec);
int cmd_strip(const char *name);
int cmd_maid(void);
int cmd_dress(void);
int cmd_pat(const char *name);
int cmd_flex(void);
int repo_refresh(void);


#endif
