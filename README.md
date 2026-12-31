# altpkg

[![Makefile CI](https://github.com/centi07/altpkg/actions/workflows/makefile.yml/badge.svg)](https://github.com/centi07/altpkg/actions/workflows/makefile.yml)

One set of package manager commands for Gentoo, Debian/Ubuntu and Arch Linux.

altpkg is a small C program that runs the package manager you already have.
Installing, removing, searching and package queries work the same everywhere.
Gentoo also gets binary package options and overlay management.

```sh
altpkg install -b www-client/firefox   # use a binary package if there is one
altpkg search -i python                # search installed packages
altpkg overlay enable guru             # enable an overlay and sync it
altpkg upgrade -p                      # preview a full system upgrade
```

## Installation

You need a C compiler and make.

```sh
git clone https://github.com/centi07/altpkg.git
cd altpkg
make
sudo make install
```

This installs `/usr/bin/altpkg`. For another location, use
`sudo make install PREFIX=/usr/local`. To remove it, run `sudo make uninstall`
with the same `PREFIX`.

altpkg calls `sudo` or `doas` itself when a command needs root.

### Optional tools

| Distribution | Package | Used for |
|---|---|---|
| Gentoo | `app-portage/eix` | `search`, `info`, `list` (slower or limited without it) |
| Gentoo | `app-portage/gentoolkit` | `files`, `owner`, `depends` |
| Gentoo | `app-eselect/eselect-repository` | `overlay` |
| Arch | `yay` | AUR support; used instead of pacman when installed |
| Arch | `pacman-contrib` | `depends` |

On Gentoo you can get everything at once:

```sh
altpkg install app-portage/eix app-portage/gentoolkit app-eselect/eselect-repository
altpkg update   # also builds the eix database
```

## Commands

| Command | Gentoo | Debian/Ubuntu | Arch |
|---|---|---|---|
| `install <package>...` | `emerge` | `apt install` | `pacman -S` |
| `remove <package>...` | `emerge --depclean` | `apt remove` | `pacman -R` |
| `purge <package>...` | `emerge --depclean`, then orphans | `apt purge --autoremove` | `pacman -Rns` |
| `purge` (orphans only) | `emerge --depclean` | `apt autoremove --purge` | `pacman -Rns` on `-Qdt` |
| `update` | `emerge --sync`, `eix-update` | `apt update` | `pacman -Sy` |
| `upgrade` | `emerge -uDN @world` | `apt upgrade` | `pacman -Syu` |
| `search <pattern>` | `eix` | `apt-cache search` | `pacman -Ss` |
| `info <package>` | `eix -ve` | `apt show` | `pacman -Qi` or `-Si` |
| `list` | `eix -Ic` | `apt list --installed` | `pacman -Q` |
| `files <package>...` | `equery files` | `dpkg -L` | `pacman -Ql` |
| `owner <file>...` | `equery belongs` | `dpkg -S` | `pacman -Qo` |
| `depends <package>...` | `equery depends` | `apt-cache rdepends` | `pactree -r` |

`depends` lists installed packages that depend on the given one.
`altpkg help` lists every command and option.

| Option | Works with | Effect |
|---|---|---|
| `-p`, `--pretend` | `install`, `remove`, `purge`, `upgrade` | Only show what would happen, no root needed |
| `-y`, `--yes` | `install`, `remove`, `purge`, `upgrade` | Do not ask for confirmation |
| `-1`, `--oneshot` | `install` | Install as a dependency, so `purge` can clean it up later |
| `-i`, `--installed` | `search` | Only installed packages |
| `-d`, `--description` | `search` | Search descriptions too (Debian and Arch always do) |
| `-e`, `--exact` | `search` | Only the exact name |

Good to know:

- Scripts need `-y`. Without it the package manager may ask, and gives up if
  nobody can answer.
- On Debian and Gentoo, `purge` removes **every** orphaned dependency on the
  system, not only those of the given package. Check with `altpkg purge -p`.
- On Debian, `search -i` looks at names only and cannot be combined with `-d`.
- On Arch, run `altpkg upgrade` after `update` and before installing anything:
  partial upgrades are not supported there. `-p` covers repository packages,
  not the AUR.

Everything after `--` goes straight to the package manager:

```sh
altpkg install app-misc/jq -- --autounmask=y
```

## Gentoo

### Binary packages

These work with `install` and `upgrade`:

| Option | Effect |
|---|---|
| `-b`, `--bin` | Use binary packages when available, build the rest |
| `-B`, `--bin-only` | Use only binary packages |
| `-s`, `--source` | Always build from source |

Without them, your `make.conf` decides. Binary packages come from the hosts in
`/etc/portage/binrepos.conf`.

### Removing

`remove` keeps packages that others still need. Modified files in `/etc` are
protected by Portage and stay in place, even after `purge`.

### Overlays

| Command | Effect |
|---|---|
| `overlay list` | List enabled overlays (`-a`: all available) |
| `overlay enable <name>...` | Enable and sync overlays from the official list |
| `overlay add <name> <sync-type> <sync-uri>` | Add and sync a custom overlay |
| `overlay sync [name...]` | Sync the given overlays, or all repositories |
| `overlay disable <name>...` | Disable overlays, keep their files |
| `overlay remove <name>...` | Disable overlays and **delete their files** |

`disable` and `remove` need `-f` for overlays that are not on the official list.

```sh
altpkg overlay add my-overlay git https://example.org/my-overlay.git
```

## Scripting

altpkg returns the exit code of the package manager, and prints its own errors
to stderr.

The distribution is read from `/etc/os-release`. Set `ALTPKG_DISTRO` to
`gentoo`, `debian` or `arch` to override it.

## Development

`make check` runs the tests. They use fake package managers, so nothing on your
system changes and they work on any distribution.

`tests/smoke.sh` runs altpkg against the real apt or pacman. It installs and
removes packages, so use it only in a throwaway container. CI runs it on Debian,
Ubuntu and Arch.

## License

[MIT](LICENSE)
