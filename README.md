# altpkg

[![Makefile CI](https://github.com/centi07/altpkg/actions/workflows/makefile.yml/badge.svg)](https://github.com/centi07/altpkg/actions/workflows/makefile.yml)

One set of package manager commands for Gentoo, Debian/Ubuntu and Arch Linux.

altpkg is a small C program that runs the package manager you already have.
Gentoo gets the most attention: binary packages, eix search, package queries
and overlays all work through the same command.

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

On Gentoo you can get all three at once:

```sh
altpkg install app-portage/eix app-portage/gentoolkit app-eselect/eselect-repository
altpkg update   # also builds the eix database
```

## Commands

| Command | Gentoo | Debian/Ubuntu | Arch |
|---|---|---|---|
| `install <package>...` | `emerge` | `apt install` | `pacman -S` |
| `remove <package>...` | `emerge --depclean` | `apt remove` | `pacman -R` |
| `purge <package>...` | `emerge --depclean`, then orphans | `apt purge` | `pacman -Rns` |
| `update` | `emerge --sync`, `eix-update` | `apt update` | `pacman -Sy` |
| `upgrade` | `emerge -uDN @world` | `apt upgrade` | `pacman -Syu` |
| `search <pattern>` | `eix` | `apt-cache search` | `pacman -Ss` |

`altpkg help` lists every command and option.

On Gentoo and Arch you are asked to confirm changes. On Debian and Ubuntu,
altpkg passes `-y` to apt, so **changes start without a prompt**.

Everything after `--` goes straight to the package manager:

```sh
altpkg install app-misc/jq -- --autounmask=y
```

## Gentoo

### Installing and upgrading

| Option | Effect |
|---|---|
| `-b`, `--bin` | Use binary packages when available, build the rest |
| `-B`, `--bin-only` | Use only binary packages |
| `-s`, `--source` | Always build from source |
| `-1`, `--oneshot` | Do not add to the world file (`install` only) |
| `-p`, `--pretend` | Only show what would happen, no root needed |
| `-y`, `--yes` | Do not ask for confirmation |

Without `-b`, `-B` or `-s`, your `make.conf` decides. Binary packages come from
the hosts in `/etc/portage/binrepos.conf`.

### Removing

`-p` and `-y` work here too.

- `remove` keeps packages that others still need.
- `purge` also removes **every** orphaned dependency on the system, not only
  those of the given package. Without a package it does just that. Check first
  with `altpkg purge -p <package>`.
- Modified files in `/etc` are protected by Portage and stay in place.

### Searching and package information

| Command | Shows |
|---|---|
| `search <pattern>` | Packages with a matching name |
| `search -i <pattern>` | Only installed packages |
| `search -d <pattern>` | Matches in descriptions too |
| `search -e <name>` | Only the exact name |
| `info <package>` | Versions, USE flags and homepage |
| `list` | All installed packages |
| `files <package>...` | Files installed by a package |
| `owner <file>...` | The package a file belongs to |
| `depends <package>...` | Packages that depend on a package |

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

## License

[MIT](LICENSE)
