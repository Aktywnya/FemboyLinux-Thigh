# thigh 💗

`thigh` is the source package manager for Femboy Linux. It is a single C
binary with no runtime dependency beyond glibc: it has its own SHA-256,
ustar reader/writer, plain-HTTP fetcher and vendored gzip/xz decoders.

This repository is the **source of truth for the package manager itself**.
Recipes live in a separate repository:
https://github.com/Aktywnya/FemboyLinux-Recipes

## Build

```sh
make -j$(nproc)
make install PREFIX=/usr DESTDIR=/some/sysroot
```

Build defaults are `-O2 -g`; Femboy Linux passes `-O3 -march=native` via
`CFLAGS` during bootstrap. Binaries are intentionally not portable.

## Commands

```
crush <pkg>       fetch, build and install a package
strip <pkg>       remove a package
maid              remove orphans and clean old cache entries
sync              copy recipes from THIGH_REPO_SRC into the repo
dress             rebuild packages whose recipe version changed
peek <pkg>        show a recipe
collar <pkg> [v]  pin a package to a version
uncollar <pkg>    remove a version pin
pat [pkg]         verify checksums and symlinks
flex              list installed packages and stats
```

Global options: `--root <dir>`, `--uwu`, `--shy`, `--no-monster`, `--help`.

## Updating thigh itself

`thigh` is also a package (`T/thigh.recipe` in the recipes repository), so an
installed system upgrades it with the same mechanism as any other package:

```sh
thigh dress          # refresh recipes and rebuild changed packages
thigh crush thigh    # rebuild the package manager from this repository
```

There is no reinstall and no rebootstrap involved.

## Vendored code

- `vendor/miniz` — zlib/gzip decompression (public domain)
- `vendor/xz` — XZ/LZMA2 decompression (public domain / 0BSD)

See `THIRD_PARTY.md` in the main FemboyLinux tree for the full list.
