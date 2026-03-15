#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Enum for supported distributions
typedef enum {
    DISTRO_UNKNOWN,
    DISTRO_DEBIAN,
    DISTRO_ARCH,
    DISTRO_GENTOO
} Distro;

// Function to check if a command exists in PATH
int commandExists(const char* cmd) {
    if (access(cmd, X_OK) == 0) {
        return 1; // if absolute or relative path works
    }
    char* path = getenv("PATH");
    if (!path) return 0;
    char* path_copy = strdup(path);
    char* dir = strtok(path_copy, ":");
    while (dir) {
        char fullpath[1024];
        snprintf(fullpath, sizeof(fullpath), "%s/%s", dir, cmd);
        if (access(fullpath, X_OK) == 0) {
            free(path_copy);
            return 1;
        }
        dir = strtok(NULL, ":");
    }
    free(path_copy);
    return 0;
}

// Function to detect the Linux distribution
Distro detectDistro() {
    if (commandExists("apt")) {
        return DISTRO_DEBIAN;
    } else if (commandExists("pacman")) {
        return DISTRO_ARCH;
    } else if (commandExists("emerge")) {
        return DISTRO_GENTOO;
    }
    return DISTRO_UNKNOWN;
}

// Function to get the command prefix (sudo or doas)
const char* getCommandPrefix() {
    if (commandExists("/usr/bin/sudo") || commandExists("/bin/sudo"))
        return "sudo";
    else if (commandExists("/usr/bin/doas") || commandExists("/bin/doas"))
        return "doas";
    else
        return "";
}

// Print usage information
void printHelp() {
    printf("Usage: AltPkg - Universal Package Manager Wrapper\n");
    printf("Supported distributions: Debian/Ubuntu (apt), Arch Linux (pacman), Gentoo (emerge)\n");
    printf("Commands:\n");
    printf("  install <package>: Install a package\n");
    printf("  remove <package>: Remove a package\n");
    printf("  purge <package>: Completely remove a package and its config\n");
    printf("  update: Sync package repositories\n");
    printf("  upgrade: Update all installed packages\n");
    printf("  search <package>: Search for a package\n");
    printf("  help: Display this help information\n");
}

// Function to execute install command
void executeInstall(Distro distro, const char* cmdPrefix, const char* package) {
    char command[512];
    switch (distro) {
        case DISTRO_DEBIAN:
            snprintf(command, sizeof(command), "%s apt install -y %s", cmdPrefix, package);
            break;
        case DISTRO_ARCH:
            if (commandExists("yay")) {
                snprintf(command, sizeof(command), "yay -S %s", package);
            } else {
                snprintf(command, sizeof(command), "%s pacman -S %s", cmdPrefix, package);
            }
            break;
        case DISTRO_GENTOO:
            snprintf(command, sizeof(command), "%s emerge --ask --verbose --quiet %s", cmdPrefix, package);
            break;
        default:
            printf("Error: Unsupported distribution for install.\n");
            return;
    }
    int result = system(command);
    if (result != 0) {
        printf("Error: Install command failed.\n");
    }
}

// Function to execute remove command
void executeRemove(Distro distro, const char* cmdPrefix, const char* package) {
    char command[512];
    switch (distro) {
        case DISTRO_DEBIAN:
            snprintf(command, sizeof(command), "%s apt remove -y %s", cmdPrefix, package);
            break;
        case DISTRO_ARCH:
            if (commandExists("yay")) {
                snprintf(command, sizeof(command), "yay -R %s", package);
            } else {
                snprintf(command, sizeof(command), "%s pacman -R %s", cmdPrefix, package);
            }
            break;
        case DISTRO_GENTOO:
            snprintf(command, sizeof(command), "%s emerge --deselect %s", cmdPrefix, package);
            break;
        default:
            printf("Error: Unsupported distribution for remove.\n");
            return;
    }
    int result = system(command);
    if (result != 0) {
        printf("Error: Remove command failed.\n");
    }
}

// Function to execute purge command
void executePurge(Distro distro, const char* cmdPrefix, const char* package) {
    char command[512];
    switch (distro) {
        case DISTRO_DEBIAN:
            if (package) {
                snprintf(command, sizeof(command), "%s apt purge -y %s", cmdPrefix, package);
            } else {
                printf("Error: Package name required for purge on Debian.\n");
                return;
            }
            break;
        case DISTRO_ARCH:
            if (package) {
                if (commandExists("yay")) {
                    snprintf(command, sizeof(command), "yay -Rns %s", package);
                } else {
                    snprintf(command, sizeof(command), "%s pacman -Rns %s", cmdPrefix, package);
                }
            } else {
                printf("Error: Package name required for purge on Arch.\n");
                return;
            }
            break;
        case DISTRO_GENTOO:
            if (package) {
                snprintf(command, sizeof(command), "%s emerge --unmerge --depclean %s", cmdPrefix, package);
            } else {
                snprintf(command, sizeof(command), "%s emerge --depclean --ask", cmdPrefix);
            }
            break;
        default:
            printf("Error: Unsupported distribution for purge.\n");
            return;
    }
    int result = system(command);
    if (result != 0) {
        printf("Error: Purge command failed.\n");
    }
}

// Function to execute update command
void executeUpdate(Distro distro, const char* cmdPrefix) {
    char command[512];
    int result;
    switch (distro) {
        case DISTRO_DEBIAN:
            snprintf(command, sizeof(command), "%s apt update", cmdPrefix);
            result = system(command);
            break;
        case DISTRO_ARCH:
            if (commandExists("yay")) {
                snprintf(command, sizeof(command), "yay -Sy");
            } else {
                snprintf(command, sizeof(command), "%s pacman -Sy", cmdPrefix);
            }
            result = system(command);
            break;
        case DISTRO_GENTOO:
            snprintf(command, sizeof(command), "%s emerge --sync", cmdPrefix);
            result = system(command);
            if (result == 0) {
                int dummy = system("eix-update");
                (void)dummy;
            }
            break;
        default:
            printf("Error: Unsupported distribution for update.\n");
            return;
    }
    if (result != 0) {
        printf("Error: Update command failed.\n");
    }
}

// Function to execute upgrade command
void executeUpgrade(Distro distro, const char* cmdPrefix) {
    char command[512];
    switch (distro) {
        case DISTRO_DEBIAN:
            snprintf(command, sizeof(command), "%s apt upgrade -y", cmdPrefix);
            break;
        case DISTRO_ARCH:
            if (commandExists("yay")) {
                snprintf(command, sizeof(command), "yay -Syu");
            } else {
                snprintf(command, sizeof(command), "%s pacman -Syu", cmdPrefix);
            }
            break;
        case DISTRO_GENTOO:
            snprintf(command, sizeof(command), "%s emerge --ask --verbose --deep --update --newuse --quiet @world", cmdPrefix);
            break;
        default:
            printf("Error: Unsupported distribution for upgrade.\n");
            return;
    }
    int result = system(command);
    if (result != 0) {
        printf("Error: Upgrade command failed.\n");
    }
}

// Function to execute search command
void executeSearch(Distro distro, const char* package) {
    char command[512];
    switch (distro) {
        case DISTRO_DEBIAN:
            snprintf(command, sizeof(command), "apt-cache search %s", package);
            break;
        case DISTRO_ARCH:
            if (commandExists("yay")) {
                snprintf(command, sizeof(command), "yay -Ss %s", package);
            } else {
                snprintf(command, sizeof(command), "pacman -Ss %s", package);
            }
            break;
        case DISTRO_GENTOO:
            if (commandExists("eix")) {
                snprintf(command, sizeof(command), "eix %s", package);
            } else {
                printf("Error: eix not found. Install eix for search on Gentoo.\n");
                return;
            }
            break;
        default:
            printf("Error: Unsupported distribution for search.\n");
            return;
    }
    int result = system(command);
    if (result != 0) {
        printf("Error: Search command failed.\n");
    }
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        printf("Error: Missing command. Use 'help' for usage information.\n");
        return 1;
    }

    // Detect distribution
    Distro distro = detectDistro();
    if (distro == DISTRO_UNKNOWN) {
        printf("Error: Unsupported Linux distribution.\n");
        return 1;
    }

    // Get the command prefix
    const char* cmdPrefix = getCommandPrefix();
    if (strcmp(cmdPrefix, "") == 0 && distro != DISTRO_ARCH) {  // Arch may not need sudo for some commands
        printf("Error: Neither 'sudo' nor 'doas' is available in the system.\n");
        return 1;
    }

    // Get the command
    const char* cmd = argv[1];

    if (strcmp(cmd, "install") == 0) {
        if (argc < 3) {
            printf("Error: Missing package name for 'install' command.\n");
            return 1;
        }
        executeInstall(distro, cmdPrefix, argv[2]);
    } else if (strcmp(cmd, "remove") == 0) {
        if (argc < 3) {
            printf("Error: Missing package name for 'remove' command.\n");
            return 1;
        }
        executeRemove(distro, cmdPrefix, argv[2]);
    } else if (strcmp(cmd, "purge") == 0) {
        const char* package = (argc >= 3) ? argv[2] : NULL;
        executePurge(distro, cmdPrefix, package);
    } else if (strcmp(cmd, "update") == 0) {
        executeUpdate(distro, cmdPrefix);
    } else if (strcmp(cmd, "upgrade") == 0) {
        executeUpgrade(distro, cmdPrefix);
    } else if (strcmp(cmd, "search") == 0) {
        if (argc < 3) {
            printf("Error: Missing package name for 'search' command.\n");
            return 1;
        }
        executeSearch(distro, argv[2]);
    } else if (strcmp(cmd, "help") == 0) {
        printHelp();
    } else {
        printf("Error: Unknown command '%s'. Use 'help' for usage information.\n", cmd);
        return 1;
    }

    return 0;
}
