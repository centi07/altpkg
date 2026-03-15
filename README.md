# altpkg
Universal package manager wrapper for easier package management across Linux distributions.

Supported distributions (detected by package manager presence):
- Debian/Ubuntu (apt)
- Arch Linux (pacman, with yay support for AUR)
- Gentoo (emerge, requires eix for search)

## Installation
Compile with: `make`  
Install with: `sudo make install` (or `doas make install`)

## Dependencies
- For Gentoo: eix (`sudo emerge -a eix`)
- For Arch (optional): yay for AUR support (`pacman -S yay`)

## Usage
See `altpkg help` for commands.
