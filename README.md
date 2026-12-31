# altpkg
Universal package manager wrapper for easier package management across Linux distributions.

Supported distributions (detected from `/etc/os-release`, then by package manager):
- Gentoo (emerge, eix, equery, eselect repository)
- Debian/Ubuntu (apt)
- Arch Linux (pacman, with yay support for AUR)

## Installation
Compile with: `make`  
Run the tests with: `make check`  
Install with: `sudo make install` (or `doas make install`)

`PREFIX` (default `/usr`) and `DESTDIR` are supported.

## Dependencies
`sudo` or `doas`, unless you run altpkg as root.

Gentoo, all optional but recommended:
- `app-portage/eix`: fast `search`, `info` and `list`
- `app-portage/gentoolkit`: `files`, `owner` and `depends`
- `app-eselect/eselect-repository`: `overlay`

Arch, optional: yay for AUR support.

## Usage

| Command | Description |
|---|---|
| `install <package>...` | Install packages |
| `remove <package>...` | Remove packages |
| `purge <package>...` | Remove packages and what they leave behind |
| `update` | Sync package repositories |
| `upgrade` | Update all installed packages |
| `search <pattern>` | Search for a package |
| `help` | Show all commands and options |

### Gentoo

| Command | Description |
|---|---|
| `info <package>` | Versions, USE flags, homepage |
| `list` | Installed packages |
| `files <package>...` | Files installed by a package |
| `owner <file>...` | Package that owns a file |
| `depends <package>...` | Packages that depend on a package |
| `overlay list [-a]` | Enabled overlays, or all available ones |
| `overlay enable <name>...` | Enable and sync overlays from the official list |
| `overlay add <name> <sync-type> <sync-uri>` | Add and sync a custom overlay |
| `overlay disable [-f] <name>...` | Disable overlays, keep their files |
| `overlay remove [-f] <name>...` | Remove overlays and their files |
| `overlay sync [name...]` | Sync the given overlays, or everything |

`remove` uses `emerge --depclean`, so it keeps packages that others still need.
`purge` also removes all orphaned dependencies on the system; without a package
it does only that. Modified files in `/etc` are protected by Portage and stay.

Options for `install` and `upgrade`:

| Option | Description |
|---|---|
| `-b`, `--bin` | Use binary packages when available |
| `-B`, `--bin-only` | Use only binary packages |
| `-s`, `--source` | Always build from source |
| `-1`, `--oneshot` | Do not add to the world file (`install` only) |
| `-p`, `--pretend` | Only show what would be done (also `remove`, `purge`) |
| `-y`, `--yes` | Do not ask for confirmation (also `remove`, `purge`) |

Without `-b`, `-B` or `-s`, your `make.conf` decides. Binary packages come from
the hosts in `/etc/portage/binrepos.conf`.

Options for `search`: `-i` (installed only), `-d` (search descriptions too),
`-e` (exact name).

Everything after `--` goes straight to the package manager:

```
altpkg install -b www-client/firefox
altpkg install app-misc/jq -- --autounmask=y
altpkg search -i python
altpkg overlay enable guru
```
