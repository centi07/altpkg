# altpkg

[![Makefile CI](https://github.com/centi07/altpkg/actions/workflows/makefile.yml/badge.svg)](https://github.com/centi07/altpkg/actions/workflows/makefile.yml)

One set of package manager commands for Gentoo, Debian/Ubuntu and Arch Linux.

> **Development focuses on Gentoo for now.** Support for Debian/Ubuntu and Arch is on
> hold: it stays and keeps working as it is, but gets few tests on real systems and no
> new features until Gentoo is finished.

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

Packages for Debian, Ubuntu and Arch on 64-bit x86 are on the
[releases page](https://github.com/centi07/altpkg/releases/latest). Download the
one for your distribution and run the command in the same directory.

**Debian 12 or newer, Ubuntu 22.04 or newer**

```sh
sudo apt install ./altpkg_*_amd64.deb
```

**Arch Linux**

```sh
sudo pacman -U altpkg-*-x86_64.pkg.tar.zst
```

**Gentoo** (from the overlay [gentoo-centi07](https://github.com/centi07/gentoo-centi07), also for arm64)

```sh
sudo emerge --ask --noreplace app-eselect/eselect-repository dev-vcs/git
sudo eselect repository add gentoo-centi07 git https://github.com/centi07/gentoo-centi07.git
sudo emaint sync -r gentoo-centi07
sudo emerge --ask app-portage/altpkg
```

This installs the stable version. For the newest one, accept the testing branch first:

```sh
echo 'app-portage/altpkg ~amd64' | sudo tee -a /etc/portage/package.accept_keywords/altpkg
```

On Gentoo, new versions come with `altpkg update` and `altpkg upgrade`, like for any other
package. On the others, download the new package and repeat the command.

### From source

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
| Gentoo | `app-portage/gentoolkit` | `files`, `owner`, `depends`, `clean` |
| Gentoo | `app-eselect/eselect-repository` | `overlay` |
| Gentoo | `app-admin/eclean-kernel` | `clean -k` |
| Arch | `yay` | AUR support; used instead of pacman when installed |
| Arch | `pacman-contrib` | `depends`, `clean`, `config` |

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
| `update` | `emerge --sync`, `eix-update` if no Portage hook ran it | `apt update` | `pacman -Sy` |
| `upgrade` | `emerge -uDN @world` | `apt upgrade` | `pacman -Syu` |
| `upgrade <package>...` | `emerge -u1` | `apt install --only-upgrade` | `pacman -S` |
| `search <pattern>` | `eix` | `apt-cache search` | `pacman -Ss` |
| `info <package>` | `eix -ve` | `apt show` | `pacman -Qi` or `-Si` |
| `list` | `eix -Ic` | `apt list --installed` | `pacman -Q` |
| `files <package>...` | `equery files` | `dpkg -L` | `pacman -Ql` |
| `owner <file>...` | `equery belongs` | `dpkg -S` | `pacman -Qo` |
| `depends <package>...` | `equery depends` | `apt-cache rdepends` | `pactree -r` |
| `clean` | `eclean-dist`, `eclean-pkg`, build files | `apt-get clean` | `paccache -r` |
| `config` | `dispatch-conf` | – | `pacdiff` |
| `category [name]` | `eix` | `apt-cache dumpavail` | – |

`depends` lists installed packages that depend on the given one. `config` reviews new
versions of configuration files you have changed; `config -p` only lists them.
`category` lists the packages of a category like `games` or `internet`, and without a
name the categories. They are groups of Gentoo categories or Debian sections.
`altpkg help` lists every command and option, and `man altpkg` describes them. In bash and
zsh the Tab key completes commands, options, packages and settings. In bash this needs the
package `bash-completion`.

| Option | Works with | Effect |
|---|---|---|
| `-p`, `--pretend` | `install`, `remove`, `purge`, `upgrade`, `clean`, `config` | Only show what would happen, no root needed |
| `-y`, `--yes` | `install`, `remove`, `purge`, `upgrade`, `clean` | Do not ask for confirmation |
| `-1`, `--oneshot` | `install` | Install as a dependency, so `purge` can clean it up later |
| `-i`, `--installed` | `search` | Only installed packages |
| `-d`, `--description` | `search` | Search descriptions too (Debian and Arch always do) |
| `-e`, `--exact` | `search` | Only the exact name |
| `-u`, `--upgradable` | `list` | Only packages with a newer version, as of the last `update` |
| `-a`, `--all` | `list -u` | Also newer versions that are held back, on Gentoo with the packages that need the old one |
| `-a`, `--all` | `history`, `logs` (Gentoo) | Everything instead of the newest 50 entries |
| `-j`, `--json` | `install -p`, `files` and `depends` (Gentoo), `search`, `info`, `list`, `config`, `category`, `news`, `testing`, `use`, `history`, `logs`, `security` | Print JSON, see [Scripting](#scripting) |

Good to know:

- Scripts need `-y`. Without it the package manager may ask, and gives up if
  nobody can answer.
- On Debian and Gentoo, `purge` removes **every** orphaned dependency on the
  system, not only those of the given package. Check with `altpkg purge -p`.
- On Debian, `search -i` looks at names only and cannot be combined with `-d`.
- On Arch, run `altpkg upgrade` after `update` and before installing anything:
  partial upgrades are not supported there. `-p` covers repository packages,
  not the AUR.
- `upgrade <package>...` updates only installed packages, and keeps them marked as
  they were. On Arch such partial upgrades are not supported and may break things.

Everything after `--` goes straight to the package manager:

```sh
altpkg install app-misc/jq -- --autounmask=y
```

## Settings

The settings are in `/etc/altpkg/altpkg.conf`, a text file with a comment for each
of them. An option on the command line always wins.

| Setting | Values | Default | Effect |
|---|---|---|---|
| `packages` | `auto`, `binary`, `source` | `auto` | Gentoo: prefer binary packages or always compile; `auto` is as Portage is set up |
| `root_command` | `auto`, `sudo`, `doas` | `auto` | Runs commands as root |
| `clean_kernels` | `yes`, `no` | `no` | Gentoo: `clean` also deletes old kernels, `-K` keeps them once |
| `keep_kernels` | 1 to 20 | 2 | Gentoo: how many of the newest kernels stay |
| `cache_hours` | 0 to 720 | 24 | Gentoo: how long to keep the list of updates if nothing changes |
| `aur` | `yes`, `no` | `yes` | Arch: use `yay` |

`altpkg settings` lists them, and `altpkg settings set keep_kernels=3` changes one.
The settings of altpkg-gui are in `/etc/altpkg/gui/gui.conf` and start with `gui.`
here. A wrong line gives a warning, and the default is used.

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

### Cleaning

`altpkg clean` shows what it would delete, part by part, and asks once for all of
it. Then it prints how much each part freed:

- leftover build files in `/var/tmp/portage`, also those of failed builds
- sources and binary packages that no installed package needs. Binary packages
  you built yourself cannot be downloaded again.
- with `-k`, `--kernels`: old kernels. The newest two and the running one stay,
  see [Settings](#settings).

It refuses to run while `emerge` is running; `clean -p` always works. Unneeded
packages are a separate step: `altpkg purge`.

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

### Testing branch

`testing <package>...` accepts versions of the testing branch (like `~amd64`) for
packages that have no stable version, and for everything they need. It shows the list,
asks, and adds it to `/etc/portage/package.accept_keywords/packages`, without versions,
sorted by category:

```
## games-action
games-action/abuse ~amd64
```

So later testing versions are accepted too. The rest of the file stays as it is. With
`-p` it only shows the list, and `-y` does not ask. If a package also needs other USE
flags, a license or something masked, it says so and changes nothing. For USE flags there
is `altpkg use`.

After you remove such a package, its entry stays in the file. `testing list` shows all
entries and marks those that are not installed, and `testing remove <package>...` takes
them out again, with the heading if nothing is left below it. It uninstalls nothing. An
entry with a version or a slot has to be written as in the file, in quotes.

### USE flags

`use <package>...` asks emerge which USE flags a package and its dependencies need, shows
them together with the installed packages that would be installed again, asks, and sets
them in `/etc/portage/package.use/packages`:

```
## net-libs
net-libs/gnutls pkcs11 tools
```

If the file already has a line for the package, the flags go there and its other flags
stay. Testing versions that are needed too are accepted at the same time. `-p`, `-y`,
`use list` and `use remove <package>...` work like those of `testing`; `use remove` takes
out all lines of the package. Licenses and masked packages are still up to you.

Portage reads the files in `package.use` sorted by name. If one after `packages` says the
opposite for the same package, altpkg names that file and changes nothing.

`use flags <package>` shows all USE flags of a package with their descriptions: `+` is on and
`-` is off, as emerge would use them now. In altpkg-gui they can be changed there.

altpkg first tries the changes in a temporary configuration, with the options that emerge
has for an installation, and adds what is still missing. It only offers changes with which
emerge can install the package. This also works with `--binpkg-respect-use=y` in
`EMERGE_DEFAULT_OPTS`, with which emerge itself does not propose USE flags.

After `remove` and `purge` with package names altpkg shows the entries that are left in
these two files and asks whether to remove them too. With `-y` they stay.

### News

| Command | Effect |
|---|---|
| `news` | List the news of Gentoo that matter on this system |
| `news read` | Show the unread ones and mark them as read (`all`, or names or numbers from the list) |
| `news mark` | Only mark them as read, all or the given ones |

Marking needs root, or membership in the group `portage`.

### Security

`security` lists the installed packages with known security problems, and the versions that fix
them. It takes a few seconds and uses `glsa-check` of Portage with the security advisories
(GLSA) of Gentoo:

```
GLSA 202612-02: Portage: Remote code execution (high, 2026-12-31)
  sys-apps/portage 3.0.80, fixed in 3.0.84
```

The advisories come with `altpkg update`. Gentoo does not write one for every problem, and not
for packages from overlays, so an empty list is no promise.

### History

`history` shows what was installed and removed, and how long it took, the newest at the end:

```
2026-12-30 18:04  update     dev-qt/qtbase 6.12.0 -> 6.12.1  (source, 14m 8s)
2026-12-30 18:05  new        app-misc/jq 1.8.1  (binary, 3s)
```

`history gcc` shows only packages with `gcc` in their name, and `history sys-devel/gcc`
exactly this one, also with the average time to compile it. If several packages are built
at once, their times overlap.

This comes from `/var/log/emerge.log`, which only root and members of the group `portage`
may read. For others altpkg calls `sudo` or `doas`, except with `--json`.

### Logs

`logs` shows the messages of installations, like warnings and hints what to do next, the
newest at the end. `logs gcc` shows only those of packages with `gcc` in their name.
Portage collects them in `/var/log/portage/elog/summary.log`.

If a build fails or is interrupted, its log stays until `altpkg clean` or the next build:
`logs builds` lists these logs, and `logs show app-misc/jq-1.8.1` prints one. This may need
root.

## Scripting

altpkg returns the exit code of the package manager, and prints its own errors
to stderr.

`search`, `info`, `list` and `category <name>` print JSON with `--json`. The format is the same on
every distribution: an array of packages, also for `info`.

```json
[
  {"name": "app-misc/jq", "installed": ["1.8.1"], "installed_from": "source", "available": "1.8.2", "available_from": "binary", "repository": "gentoo", "homepage": "https://jqlang.github.io/jq/", "description": "A lightweight and flexible command-line JSON processor", "category": "system"}
]
```

- `installed` is empty if the package is not installed. Gentoo can have several
  versions at once.
- `available` is the best version you can install now.
- `installed_from` and `available_from` tell where a version comes from: `binary`
  or `source` on Gentoo, `pacman` or `aur` on Arch, `null` on Debian. On Gentoo
  `emerge` may still build a `binary` version, for example if the USE flags do not
  match. On Arch `aur` is also used for installed packages from any other place.
- Everything except `name` and `installed` is `null` if unknown. Debian never
  has a `repository`, and on Arch `search` has a `homepage` only with `-i`.
- `testing` is only there on Gentoo, if nothing is `available`: the best version of the
  testing branch, see `altpkg testing`.
- `category` is missing if unknown, and always on Arch.
- Without matches you get `[]` and a non-zero exit code. Errors go to stderr.
- With `list --upgradable`, `available` is the newer version. On Gentoo the list has
  only what `emerge -uDN @world` would update now, without versions held back by
  other packages. Asking `emerge` can take some time, so the answer is kept in
  `~/.cache/altpkg` until the packages, the repositories or the configuration change.
- With `--all` too, held back packages have `"held": true` and `held_by`, a list of
  the packages that need the old version. It is empty if that is not known.
- Gentoo needs `app-portage/eix` for this, and for `--upgradable`.

`altpkg overlay list --json` prints overlays (`-a`: all available):

```json
[
  {"name": "guru", "enabled": true, "official": true, "homepage": "https://wiki.gentoo.org/wiki/Project:GURU", "synced": 1798786898, "packages": ["app-misc/example"]}
]
```

`synced` is the time of the last sync in seconds since 1970, or `null` if it is not known, as
for overlays that do not use git. `packages` are the installed packages that came from it.

`disable` and `remove` need `-f` if `official` is `false`.

`altpkg config --json` prints the waiting configuration files. It may miss some that
only root can see:

```json
[
  {"file": "/etc/foo.conf", "update": "/etc/._cfg0000_foo.conf"}
]
```

`altpkg news --json` prints the news of Gentoo, the newest first. The text is in the
language of the system if there is a translation:

```json
[
  {"id": "2026-10-15-plasma68-retires-x11", "repository": "gentoo", "unread": true, "title": "KDE Plasma 6.8 retires X11 session", "author": "…", "date": "2026-10-15", "text": "…"}
]
```

`altpkg testing --json <package>` prints what would be added, as `name`, `version` and
`keyword`. Without anything to add you get `[]`.

`altpkg testing list --json` prints what is accepted now. `group` is the category from
Portage. It and `installed` are `null` for entries that are not for a single package:

```json
[
  {"name": "games-action/abuse", "keyword": "~amd64", "group": "games-action", "installed": false}
]
```

`altpkg use --json <package>` prints everything that is needed. `keyword` and `use` are
`null` if there is nothing to change, for packages that are only installed again:

```json
[
  {"name": "net-libs/gnutls", "version": "3.8.13", "repository": "gentoo", "keyword": null, "use": "pkcs11 tools", "rebuild": true, "source": "source"}
]
```

`altpkg install --pretend --json <package>` (Gentoo) prints everything that would be installed,
also the dependencies. `action` is `new`, `update`, `downgrade` or `reinstall`, and `installed`
the version that is replaced:

```json
[
  {"name": "net-misc/spice-gtk", "version": "0.42", "repository": "gentoo", "action": "new", "installed": null, "source": "binary"}
]
```

`altpkg use list --json` is like `testing list --json`, with `use` instead of `keyword`.

`altpkg security --json` prints the advisories for installed packages. `fixed` is `null` if no
version with a fix can be installed, and `severity` is `low`, `normal` or `high`:

```json
[
  {"id": "202612-02", "title": "Portage: Remote code execution", "severity": "high", "date": "2026-12-31", "synopsis": "…", "impact": "…", "workaround": "…", "packages": [{"name": "sys-apps/portage", "version": "3.0.80", "fixed": "3.0.84"}]}
]
```

`altpkg history --json [package]` prints the newest 50 entries, or all of them with `-a`, the
newest first. `action` is `new`, `update`, `downgrade`, `reinstall` or `remove`, and
`replaced` the version that was there before. `time` is the end in seconds since 1970.
`seconds` and `source` are `null` if unknown and for `remove`:

```json
[
  {"name": "dev-qt/qtbase", "version": "6.12.1", "action": "update", "replaced": "6.12.0", "source": "source", "time": 1798650240, "seconds": 848}
]
```

`altpkg logs --json [package]` prints the newest 50 messages, or all of them with `-a`, the
newest first. `level` is `error`, `warning`, `log`, `info` or `qa`:

```json
[
  {"name": "sys-libs/glibc", "version": "2.44-r7", "time": "2026-12-31 14:31", "messages": [
    {"level": "warning", "phase": "pretend", "text": "After upgrading glibc, please restart all running processes."}]}
]
```

`altpkg logs builds --json` prints the logs of builds that did not finish. `failed` is
`false` if there is no error in it, for example because the build was interrupted or is
still running. `log` has at most the last 512 KiB, and `size` is the whole size in bytes:

```json
[
  {"name": "app-misc/jq", "version": "1.8.1", "time": 1798650240, "failed": true, "size": 48211, "log": "…"}
]
```

`altpkg use flags --json <package>` prints all USE flags of a package as emerge would use them
now. `fixed` ones cannot be changed, as the profile forces or masks them. `installed` is the
state in the installed version, or `null` if it does not have the flag, and `set` is `on`,
`off` or `null`, as in the file of `altpkg use`:

```json
[
  {"flag": "vaapi", "enabled": false, "fixed": false, "installed": false, "set": null, "description": "Enable Video Acceleration API for hardware decoding"}
]
```

`altpkg files --json <package>` (Gentoo) prints the files of each installed version, without
directories, and their `size` in bytes. `altpkg depends --json <package>` (Gentoo) prints the
`name` and `version` of the installed packages that need it. Both take a single package with
its category:

```json
[
  {"name": "app-misc/jq", "version": "1.8.1", "size": 921600, "files": ["/usr/bin/jq", "/usr/lib64/libjq.so"]}
]
```

`altpkg category --json` prints the names of the categories.

`altpkg settings --json` prints the settings with their `value`, `default` and
either `choices` or `min` and `max`.

`altpkg distro` prints `gentoo`, `debian` or `arch`.

The distribution is read from `/etc/os-release`. Set `ALTPKG_DISTRO` to
`gentoo`, `debian` or `arch` to override it.

## Development

`make check` runs the tests. They use fake package managers, so nothing on your
system changes and they work on any distribution.

`tests/smoke.sh` runs altpkg against the real apt or pacman. It installs and
removes packages, so use it only in a throwaway container. CI runs it on Debian,
Ubuntu and Arch.

### Releasing

1. Change `VERSION` in `altpkg.c` and commit.
2. Push a matching tag: `git tag v1.2.3 && git push origin v1.2.3`

GitHub Actions then builds the packages from `packaging/`, installs them in
containers as a test, and publishes them as a release with checksums.

## License

[MIT](LICENSE)
