# thigh 💗

`thigh` is the source package manager for Femboy Linux. It is a single C
binary with no runtime dependency beyond glibc: it has its own SHA-256,
ustar reader/writer, a plain-HTTP and HTTPS fetcher, and vendored
gzip/xz decoders plus mbedTLS for TLS 1.2/1.3.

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
refresh           fetch the recipe repo over HTTPS (metadata only)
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

## Updating the system

```sh
thigh refresh     # like apt update / pacman -Sy: only recipes, no rebuilds
thigh dress       # rebuild packages whose recipe version changed
```

`refresh` fetches `https://github.com/Aktywnya/FemboyLinux-Recipes` over HTTPS
and replaces `/var/lib/thigh/repo`. Override it with `THIGH_REPO_URL`.
TLS verification uses `/etc/ssl/certs/ca-certificates.crt` (override with
`THIGH_CA_BUNDLE`), installed by the `ca-certificates` package in Femboy Linux.

## Updating thigh itself

`thigh` is also a package (`T/thigh.recipe` in the recipes repository), so an
installed system upgrades it with the same mechanism as any other package:

```sh
thigh refresh
thigh crush thigh    # rebuild the package manager from this repository
```

There is no reinstall and no rebootstrap involved. Because recipes are
source-based, rebuilding requires a compiler and `make` inside the system.

## Vendored code

- `vendor/miniz` — zlib/gzip decompression (public domain)
- `vendor/xz` — XZ/LZMA2 decompression (public domain / 0BSD)
- `vendor/mbedtls` — TLS and X.509 verification (Apache-2.0 / GPL-2.0-or-later)

See `THIRD_PARTY.md` in the main FemboyLinux tree for the full list.
