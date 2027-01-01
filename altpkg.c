#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700  // realpath

#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// Release tags (v1.2.3) must match this
#define VERSION "1.10.11"

// Enum for supported distributions
typedef enum {
    DISTRO_UNKNOWN,
    DISTRO_DEBIAN,
    DISTRO_ARCH,
    DISTRO_GENTOO
} Distro;

typedef enum {
    CMD_INSTALL, CMD_REMOVE, CMD_PURGE, CMD_UPDATE, CMD_UPGRADE, CMD_SEARCH,
    CMD_INFO, CMD_LIST, CMD_FILES, CMD_OWNER, CMD_DEPENDS,
    CMD_CLEAN, CMD_CONFIG, CMD_CATEGORY, CMD_TESTING, CMD_USE,
    CMD_HISTORY, CMD_LOGS, CMD_SECURITY
} CommandId;

// NULL-terminated argument vector for a child process
typedef struct {
    const char** items;
    size_t count;
    size_t capacity;
} Args;

// Where Gentoo packages should come from
typedef enum {
    SOURCE_DEFAULT,  // whatever make.conf says
    SOURCE_BIN,      // prefer binary packages, build the rest
    SOURCE_BIN_ONLY,
    SOURCE_BUILD
} PackageSource;

// Parsed command line of a single altpkg command
typedef struct {
    PackageSource source;
    int oneshot;
    int pretend;
    int yes;
    int installed;
    int description;
    int exact;
    int all;
    int force;
    int kernels;
    int json;
    int upgradable;
    int brief;  // not an option: clean has already shown a preview
    Args names;  // positional arguments
    Args extra;  // everything after "--", passed on untouched
} Options;

typedef struct {
    char letter;
    const char* name;
} OptionName;

static const OptionName OPTION_NAMES[] = {
    {'b', "bin"},       {'B', "bin-only"},    {'s', "source"},
    {'1', "oneshot"},   {'p', "pretend"},     {'y', "yes"},
    {'i', "installed"}, {'d', "description"}, {'e', "exact"},
    {'a', "all"},       {'f', "force"},
    {'k', "kernels"},   {'K', "no-kernels"},  {'j', "json"},
    {'u', "upgradable"},
};

/* ---------- argument vectors ---------- */

static void addArg(Args* args, const char* arg) {
    if (args->count + 1 >= args->capacity) {
        size_t capacity = args->capacity ? args->capacity * 2 : 16;
        const char** items = realloc(args->items, capacity * sizeof(*items));
        if (!items) {
            fprintf(stderr, "Error: Out of memory.\n");
            exit(1);
        }
        args->items = items;
        args->capacity = capacity;
    }
    args->items[args->count++] = arg;
    args->items[args->count] = NULL;
}

static void addAll(Args* args, const Args* other) {
    for (size_t i = 0; i < other->count; i++) addArg(args, other->items[i]);
}

static void freeArgs(Args* args) {
    free(args->items);
    memset(args, 0, sizeof(*args));
}

// Build a vector from a NULL-terminated list of strings
#define ARGS(...) makeArgs((const char*[]){__VA_ARGS__, NULL})

static Args makeArgs(const char* const* list) {
    Args args = {0};
    while (*list) addArg(&args, *list++);
    return args;
}

static int containsWord(const char* text, const char* word) {
    size_t len = strlen(word);
    while (*text) {
        text += strspn(text, " \t\n");
        size_t current = strcspn(text, " \t\n");
        if (current == len && strncmp(text, word, len) == 0) return 1;
        text += current;
    }
    return 0;
}

// Path of a system file. ALTPKG_ROOT moves them elsewhere for the tests.
static int systemPath(char* path, size_t size, const char* file) {
    const char* root = getenv("ALTPKG_ROOT");
    int length = snprintf(path, size, "%s%s", root ? root : "", file);
    return length > 0 && (size_t)length < size;
}

/* ---------- settings ---------- */

// The settings of altpkg, and those of altpkg-gui with "gui." in front
typedef struct {
    const char* name;
    const char* choices;  // separated by spaces, or NULL for a number
    int min, max;
    const char* standard;
} Setting;

static const Setting SETTINGS[] = {
    {"packages", "auto binary source", 0, 0, "auto"},
    {"root_command", "auto sudo doas", 0, 0, "auto"},
    {"clean_kernels", "yes no", 0, 0, "no"},
    {"keep_kernels", NULL, 1, 20, "2"},
    {"cache_hours", NULL, 0, 720, "24"},
    {"aur", "yes no", 0, 0, "yes"},
    {"gui.start_page", "installed search updates cleaning", 0, 0, "installed"},
    {"gui.check_on_start", "yes no", 0, 0, "yes"},
    {"gui.watch_changes", "yes no", 0, 0, "yes"},
    {"gui.show_held", "yes no", 0, 0, "yes"},
    {"gui.config_reminder", "yes no", 0, 0, "yes"},
    {"gui.news_reminder", "yes no", 0, 0, "yes"},
    {"gui.security_reminder", "yes no", 0, 0, "yes"},
    {"gui.tray", "yes no", 0, 0, "no"},
    {"gui.check_hours", NULL, 1, 168, "6"},
    {"gui.close_terminal", "yes no", 0, 0, "no"},
    {"gui.terminal_font_size", NULL, 0, 40, "0"},
    {"gui.language", "auto en pl", 0, 0, "auto"},
};
#define SETTING_COUNT (sizeof(SETTINGS) / sizeof(SETTINGS[0]))

static const char* const SETTING_FILES[] = {"/etc/altpkg/altpkg.conf", "/etc/altpkg/gui/gui.conf"};

static char settingValues[SETTING_COUNT][32];  // empty: the default
static char settingProblems[2048];

static int settingFile(const Setting* setting) {
    return strncmp(setting->name, "gui.", 4) == 0;
}

// The name as it is written in its file
static const char* settingKey(const Setting* setting) {
    return setting->name + (settingFile(setting) ? 4 : 0);
}

static const char* settingValue(const char* name) {
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        if (strcmp(SETTINGS[i].name, name) != 0) continue;
        return settingValues[i][0] ? settingValues[i] : SETTINGS[i].standard;
    }
    return "";
}

static int settingIs(const char* name, const char* value) {
    return strcmp(settingValue(name), value) == 0;
}

static int isValidSetting(const Setting* setting, const char* value) {
    size_t length = strlen(value);
    if (setting->choices) return length > 0 && !strpbrk(value, " \t\n") && containsWord(setting->choices, value);
    if (length == 0 || length > 4 || strspn(value, "0123456789") != length) return 0;
    return atoi(value) >= setting->min && atoi(value) <= setting->max;
}

// Find the key and the value in a line like "key = value  # comment". Returns 0 for
// a line without a setting, and -1 if it makes no sense.
static int splitSetting(const char* line, size_t* key, size_t* keyLength, size_t* value, size_t* valueLength) {
    size_t at = strspn(line, " \t\r\n");
    if (line[at] == '\0' || line[at] == '#' || line[at] == ';') return 0;
    *key = at;
    *keyLength = strcspn(line + at, " \t\r\n=#");
    at += *keyLength;
    at += strspn(line + at, " \t");
    if (*keyLength == 0 || line[at] != '=') return -1;
    at++;
    at += strspn(line + at, " \t");
    *value = at;
    size_t end = at;
    while (line[end] && line[end] != '\n' && line[end] != '#') end++;
    while (end > at && strchr(" \t\r", line[end - 1])) end--;
    *valueLength = end - at;
    return 1;
}

static void addProblem(const char* file, int number, const char* text) {
    size_t used = strlen(settingProblems);
    snprintf(settingProblems + used, sizeof(settingProblems) - used,
             "Warning: %s, line %d: %s. Using the default.\n", file, number, text);
}

static void loadSettings(void) {
    for (int file = 0; file < 2; file++) {
        char path[4096], line[1024];
        FILE* stream = systemPath(path, sizeof(path), SETTING_FILES[file]) ? fopen(path, "r") : NULL;
        if (!stream) continue;
        int complete = 1;
        for (int number = 0; fgets(line, sizeof(line), stream);) {
            size_t key, keyLength, value, valueLength;
            const int rest = !complete;  // of a very long line
            complete = strchr(line, '\n') != NULL;
            if (rest) continue;
            number++;
            int found = splitSetting(line, &key, &keyLength, &value, &valueLength);
            if (found == 0) continue;
            if (found < 0) {
                addProblem(SETTING_FILES[file], number, "expected 'name = value'");
                continue;
            }
            line[key + keyLength] = line[value + valueLength] = '\0';
            size_t i = 0;
            while (i < SETTING_COUNT &&
                   (settingFile(&SETTINGS[i]) != file || strcmp(settingKey(&SETTINGS[i]), line + key) != 0)) {
                i++;
            }
            if (i == SETTING_COUNT) {
                addProblem(SETTING_FILES[file], number, "unknown setting");
            } else if (!isValidSetting(&SETTINGS[i], line + value)) {
                settingValues[i][0] = '\0';
                addProblem(SETTING_FILES[file], number, "wrong value");
            } else {
                snprintf(settingValues[i], sizeof(settingValues[i]), "%s", line + value);
            }
        }
        fclose(stream);
    }
}

/* ---------- running programs ---------- */

static int isExecutable(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, X_OK) == 0;
}

// Check if a command exists in PATH (or at the given path, if it has a slash)
static int commandExists(const char* cmd) {
    if (strchr(cmd, '/')) return isExecutable(cmd);
    const char* dir = getenv("PATH");
    while (dir && *dir) {
        size_t len = strcspn(dir, ":");
        char fullpath[4096];
        int written = snprintf(fullpath, sizeof(fullpath), "%.*s/%s", (int)len, dir, cmd);
        if (len > 0 && written > 0 && (size_t)written < sizeof(fullpath) && isExecutable(fullpath)) {
            return 1;
        }
        dir += len;
        if (*dir == ':') dir++;
    }
    return 0;
}

static int exitCode(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

static int waitFor(pid_t pid) {
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 1;
    }
    return exitCode(status);
}

static void execArgs(const Args* args) {
    execvp(args->items[0], (char* const*)args->items);
    fprintf(stderr, "Error: Cannot run '%s': %s\n", args->items[0], strerror(errno));
    _exit(127);
}

// Run a command without a shell and return its exit code. Frees args.
static int run(Args args) {
    struct sigaction ignore, oldInt, oldQuit;
    memset(&ignore, 0, sizeof(ignore));
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);

    // Ctrl+C belongs to the child; we stay around to report its exit code
    sigaction(SIGINT, &ignore, &oldInt);
    sigaction(SIGQUIT, &ignore, &oldQuit);

    fflush(NULL);
    int result = 1;
    pid_t pid = fork();
    if (pid == 0) {
        sigaction(SIGINT, &oldInt, NULL);
        sigaction(SIGQUIT, &oldQuit, NULL);
        execArgs(&args);
    } else if (pid < 0) {
        fprintf(stderr, "Error: fork failed: %s\n", strerror(errno));
    } else {
        result = waitFor(pid);
    }

    sigaction(SIGINT, &oldInt, NULL);
    sigaction(SIGQUIT, &oldQuit, NULL);
    freeArgs(&args);
    return result;
}

// Put sudo or doas in front of a command unless we already are root. Returns 0 on
// success, and frees args otherwise.
static int asRoot(Args* args) {
    if (geteuid() == 0) return 0;

    const char* prefix = commandExists("sudo") ? "sudo" : commandExists("doas") ? "doas" : NULL;
    if (!settingIs("root_command", "auto")) {
        prefix = settingValue("root_command");
        if (!commandExists(prefix)) {
            fprintf(stderr, "Error: '%s' not found. It is set as root_command in %s.\n", prefix, SETTING_FILES[0]);
            freeArgs(args);
            return 1;
        }
    }
    if (!prefix) {
        fprintf(stderr,
                "Error: '%s' needs root, but neither 'sudo' nor 'doas' is available. "
                "Run altpkg as root.\n",
                args->items[0]);
        freeArgs(args);
        return 1;
    }
    Args full = ARGS(prefix);
    addAll(&full, args);
    freeArgs(args);
    *args = full;
    return 0;
}

static int runRoot(Args args) {
    return asRoot(&args) == 0 ? run(args) : 1;
}

// Run altpkg itself as root. Frees args.
static int runSelfAsRoot(Args args) {
    char self[4096];
    ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (length <= 0) {
        freeArgs(&args);
        return 1;
    }
    self[length] = '\0';
    // It may just have been removed or updated. Then take the new one, or what still runs.
    static const char deleted[] = " (deleted)";
    const size_t end = (size_t)length - (sizeof(deleted) - 1);
    if ((size_t)length >= sizeof(deleted) && strcmp(self + end, deleted) == 0 && !isExecutable(self)) {
        self[end] = '\0';
        if (!isExecutable(self)) snprintf(self, sizeof(self), "/proc/%ld/exe", (long)getpid());
    }
    Args full = ARGS(self);
    addAll(&full, &args);
    freeArgs(&args);
    return runRoot(full);
}

// While there is a temporary configuration, these signals only end the running command, so
// that it can be removed. See createTrial and removeTrial.
static const int STOP_SIGNALS[] = {SIGINT, SIGTERM, SIGHUP};
#define STOP_COUNT (sizeof(STOP_SIGNALS) / sizeof(STOP_SIGNALS[0]))
static struct sigaction stopActions[STOP_COUNT];  // what they did before
static int stopsLater;
static volatile sig_atomic_t stopSignal, stopChild;

static void stopLater(int number) {
    const int error = errno;
    stopSignal = number;
    if (stopChild > 0) kill((pid_t)stopChild, SIGTERM);
    errno = error;
}

static void holdSignals(void) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stopLater;
    sigemptyset(&action.sa_mask);
    stopSignal = 0;
    for (size_t i = 0; i < STOP_COUNT; i++) {
        sigaction(STOP_SIGNALS[i], NULL, &stopActions[i]);
        if (stopActions[i].sa_handler != SIG_IGN) sigaction(STOP_SIGNALS[i], &action, NULL);
    }
    stopsLater = 1;
}

static void restoreSignals(void) {
    for (size_t i = 0; stopsLater && i < STOP_COUNT; i++) sigaction(STOP_SIGNALS[i], &stopActions[i], NULL);
    stopsLater = 0;
}

// Run a command and store its whole stdout in a new string, which the caller
// frees. Its stderr stays visible, is hidden if quiet is 1, or is stored too if it
// is 2. With tied set, the command ends if altpkg is killed. Frees args.
static int captureTied(Args args, int quiet, int tied, char** output) {
    int fds[2];
    size_t used = 0, capacity = 4096;
    char* text = malloc(capacity);
    if (!text) {
        fprintf(stderr, "Error: Out of memory.\n");
        exit(1);
    }
    text[0] = '\0';
    *output = text;
    if (pipe(fds) != 0) {
        freeArgs(&args);
        return 1;
    }
    fflush(NULL);
    pid_t parent = getpid(), pid = fork();
    if (pid == 0) {
        restoreSignals();
        if (stopSignal) _exit(128 + stopSignal);
        if (tied) {
            prctl(PR_SET_PDEATHSIG, SIGTERM);
            if (getppid() != parent) _exit(1);  // killed before that
        }
        int null = quiet == 1 ? open("/dev/null", O_WRONLY) : -1;
        if (null >= 0) dup2(null, STDERR_FILENO);
        dup2(fds[1], STDOUT_FILENO);
        if (quiet == 2) dup2(fds[1], STDERR_FILENO);
        close(fds[0]);
        close(fds[1]);
        execArgs(&args);
    }
    close(fds[1]);
    int result = 1;
    if (pid > 0) {
        stopChild = pid;
        if (stopSignal) kill(pid, SIGTERM);  // it came before that
        ssize_t got;
        while ((got = read(fds[0], text + used, capacity - used - 1)) > 0 ||
               (got < 0 && errno == EINTR)) {
            if (got > 0) used += (size_t)got;
            if (capacity - used > 1) continue;
            capacity *= 2;
            char* bigger = realloc(text, capacity);
            if (!bigger) {
                fprintf(stderr, "Error: Out of memory.\n");
                exit(1);
            }
            text = bigger;
        }
        text[used] = '\0';
        *output = text;
        result = waitFor(pid);
        stopChild = 0;
    }
    close(fds[0]);
    freeArgs(&args);
    return result;
}

static int captureAll(Args args, int quiet, char** output) {
    return captureTied(args, quiet, 0, output);
}

// Run a command with no visible output and store its stdout (truncated to size).
// Frees args.
static int capture(Args args, char* buffer, size_t size) {
    char* output;
    int result = captureAll(args, 1, &output);
    snprintf(buffer, size, "%s", output);
    free(output);
    return result;
}

// Print a message if a package manager action failed, and pass the code on
static int report(const char* action, int result) {
    if (result > 128 && result <= 128 + 64) {  // killed by a signal; 255 is a plain error
        fprintf(stderr, "%s interrupted.\n", action);
    } else if (result != 0) {
        fprintf(stderr, "Error: %s failed (exit code %d).\n", action, result);
    }
    return result;
}

/* ---------- distribution detection ---------- */

static Distro distroFromId(const char* id) {
    if (strcmp(id, "gentoo") == 0) return DISTRO_GENTOO;
    if (strcmp(id, "debian") == 0 || strcmp(id, "ubuntu") == 0) return DISTRO_DEBIAN;
    if (strcmp(id, "arch") == 0) return DISTRO_ARCH;
    return DISTRO_UNKNOWN;
}

static Distro detectFromOsRelease(void) {
    FILE* file = fopen("/etc/os-release", "r");
    if (!file) return DISTRO_UNKNOWN;

    Distro byId = DISTRO_UNKNOWN, byLike = DISTRO_UNKNOWN;
    char line[512];
    while (fgets(line, sizeof(line), file)) {
        int isId = strncmp(line, "ID=", 3) == 0;
        if (!isId && strncmp(line, "ID_LIKE=", 8) != 0) continue;

        Distro* target = isId ? &byId : &byLike;
        char* word = strtok(strchr(line, '=') + 1, " \t\r\n\"'");
        while (word && *target == DISTRO_UNKNOWN) {
            *target = distroFromId(word);
            word = strtok(NULL, " \t\r\n\"'");
        }
    }
    fclose(file);
    return byId != DISTRO_UNKNOWN ? byId : byLike;
}

// ALTPKG_DISTRO overrides detection; then os-release, then the package manager
static Distro detectDistro(void) {
    const char* forced = getenv("ALTPKG_DISTRO");
    if (forced && *forced) return distroFromId(forced);

    Distro distro = detectFromOsRelease();
    if (distro != DISTRO_UNKNOWN) return distro;
    if (commandExists("emerge")) return DISTRO_GENTOO;
    if (commandExists("apt")) return DISTRO_DEBIAN;
    if (commandExists("pacman")) return DISTRO_ARCH;
    return DISTRO_UNKNOWN;
}

/* ---------- command line parsing ---------- */

static void applyOption(Options* opts, char letter) {
    switch (letter) {
        case 'b': opts->source = SOURCE_BIN; break;
        case 'B': opts->source = SOURCE_BIN_ONLY; break;
        case 's': opts->source = SOURCE_BUILD; break;
        case '1': opts->oneshot = 1; break;
        case 'p': opts->pretend = 1; break;
        case 'y': opts->yes = 1; break;
        case 'i': opts->installed = 1; break;
        case 'd': opts->description = 1; break;
        case 'e': opts->exact = 1; break;
        case 'a': opts->all = 1; break;
        case 'f': opts->force = 1; break;
        case 'k': opts->kernels = 1; break;
        case 'K': opts->kernels = -1; break;
        case 'j': opts->json = 1; break;
        case 'u': opts->upgradable = 1; break;
    }
}

static char longOptionLetter(const char* name) {
    for (size_t i = 0; i < sizeof(OPTION_NAMES) / sizeof(OPTION_NAMES[0]); i++) {
        if (strcmp(OPTION_NAMES[i].name, name) == 0) return OPTION_NAMES[i].letter;
    }
    return '\0';
}

// Parse arguments of a command. 'allowed' lists the accepted option letters,
// 'gentoo' the ones that would be accepted on Gentoo. Returns 0 on success.
static int parseOptions(Options* opts, const char* cmd, const char* allowed, const char* gentoo,
                        int allowExtra, char** argv) {
    for (; *argv; argv++) {
        const char* arg = *argv;
        if (strcmp(arg, "--") == 0 && allowExtra) {
            while (*++argv) addArg(&opts->extra, *argv);
            return 0;
        }
        if (arg[0] == '\0') {
            fprintf(stderr, "Error: Empty argument for '%s'.\n", cmd);
            return 1;
        }
        if (arg[0] != '-') {
            addArg(&opts->names, arg);
            continue;
        }

        char longLetter[2] = {0};
        const char* letters = arg + 1;
        if (arg[1] == '-') {
            longLetter[0] = longOptionLetter(arg + 2);
            letters = longLetter;
        }
        int valid = *letters != '\0';
        for (const char* p = letters; *p && valid; p++) {
            valid = strchr(allowed, *p) != NULL;
            if (valid) {
                applyOption(opts, *p);
            } else if (strchr(gentoo, *p)) {
                fprintf(stderr, "Error: Option '%s' for '%s' is only supported on Gentoo.\n", arg, cmd);
                return 1;
            }
        }
        if (!valid) {
            fprintf(stderr, "Error: Unknown option '%s' for '%s'. Use 'help' for usage information.\n",
                    arg, cmd);
            return 1;
        }
    }
    return 0;
}

/* ---------- categories ---------- */

// Groups of Gentoo categories and Debian sections. The first match counts, and the
// last group gets everything else.
typedef struct {
    const char* name;
    const char* gentoo;
    const char* debian;
} Category;

static const Category CATEGORIES[] = {
    {"games", "games-*", "games"},
    {"libraries",
     "*-libs perl-core dev-perl dev-python dev-ruby dev-haskell dev-java dev-php dev-lua dev-ml dev-go dev-gap "
     "dev-ada dev-dotnet dev-erlang dev-scheme dev-lisp dev-tcltk dev-tex dev-texlive dev-cpp dev-qt "
     "kde-frameworks gnustep-* app-emacs app-xemacs app-vim www-apache www-nginx llvm-runtimes",
     "libs libdevel oldlibs introspection perl python ruby rust haskell java javascript php ocaml lisp golang "
     "cli-mono gnu-r gnustep zope"},
    {"internet",
     "www-client www-plugins net-im net-irc net-news net-nntp net-p2p net-ftp net-voip net-mail mail-client",
     "web net mail news comm"},
    {"multimedia", "media-sound media-video media-tv media-radio media-plugins app-cdr", "sound video"},
    {"graphics", "media-gfx", "graphics"},
    {"office", "app-office app-officeext app-text app-dicts app-doc app-pda", "text doc tex"},
    {"development",
     "app-editors dev-* llvm-core sys-devel", "devel editors vcs debug database interpreters embedded"},
    {"science", "sci-*", "science math education electronics hamradio"},
    {"desktop",
     "kde-* gnome-* xfce-* lxqt-* lxde-* mate-* x11-* gui-* media-fonts",
     "kde gnome xfce x11 fonts localization"},
    {"network", "net-* www-* mail-*", "httpd"},
    {"system", "sys-* app-*", "admin shells utils kernel otherosfs"},
    {"other", "", ""},
};
#define CATEGORY_COUNT (sizeof(CATEGORIES) / sizeof(CATEGORIES[0]))

static int matchesWord(const char* patterns, const char* text) {
    char pattern[64];
    while (*(patterns += strspn(patterns, " "))) {
        size_t length = strcspn(patterns, " ");
        snprintf(pattern, sizeof(pattern), "%.*s", (int)length, patterns);
        if (fnmatch(pattern, text, 0) == 0) return 1;
        patterns += length;
    }
    return 0;
}

// For the name of a Gentoo package
static const char* gentooCategory(const char* package) {
    char category[128];
    snprintf(category, sizeof(category), "%.*s", (int)strcspn(package, "/"), package);
    size_t i = 0;
    while (i + 1 < CATEGORY_COUNT && !matchesWord(CATEGORIES[i].gentoo, category)) i++;
    return CATEGORIES[i].name;
}

// For a section like "games" or "non-free/games"
static const char* debianCategory(const char* section) {
    const char* slash = strrchr(section, '/');
    size_t i = 0;
    while (i + 1 < CATEGORY_COUNT && !matchesWord(CATEGORIES[i].debian, slash ? slash + 1 : section)) i++;
    return CATEGORIES[i].name;
}

static const Category* findCategory(const char* name) {
    for (size_t i = 0; i < CATEGORY_COUNT; i++) {
        if (strcmp(CATEGORIES[i].name, name) == 0) return &CATEGORIES[i];
    }
    fprintf(stderr, "Error: Unknown category '%s'. 'altpkg category' lists them.\n", name);
    return NULL;
}

static int printCategories(int json) {
    for (size_t i = 0; i < CATEGORY_COUNT; i++) {
        printf(json ? "%s\"%s\"%s" : "%s%s%s", !json ? "" : i == 0 ? "[" : ", ", CATEGORIES[i].name,
               !json ? "\n" : i + 1 == CATEGORY_COUNT ? "]\n" : "");
    }
    return 0;
}

/* ---------- JSON output ---------- */

// Strings are NULL if unknown and point into the buffers of the list
typedef struct {
    const char* name;
    const char* installed;  // versions separated by spaces
    const char* installedFrom;
    const char* available;
    const char* availableFrom;
    const char* testing;  // Gentoo: a version of the testing branch, if no other is available
    const char* repository;
    const char* homepage;
    const char* description;
    const char* category;  // one of CATEGORIES
    int held;            // there is a newer version, but 'upgrade' skips it
    const char* heldBy;  // packages that need the old one, separated by spaces
} Package;

typedef struct {
    Package* items;
    size_t count;
    size_t capacity;
    Args buffers;
} PackageList;

static Package* addPackage(PackageList* list, const char* name) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 64;
        Package* items = realloc(list->items, capacity * sizeof(*items));
        if (!items) {
            fprintf(stderr, "Error: Out of memory.\n");
            exit(1);
        }
        list->items = items;
        list->capacity = capacity;
    }
    Package* package = &list->items[list->count++];
    memset(package, 0, sizeof(*package));
    package->name = name;
    return package;
}

static void freePackages(PackageList* list) {
    for (size_t i = 0; i < list->buffers.count; i++) free((char*)list->buffers.items[i]);
    freeArgs(&list->buffers);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

// Run a command and return its output, which lives as long as the list
static char* captureFor(PackageList* list, Args args, int* result) {
    char* output;
    *result = captureAll(args, 0, &output);
    addArg(&list->buffers, output);
    return output;
}

// Cut the next field off the text. Returns NULL after the last one.
static char* nextField(char** text, char separator) {
    char* field = *text;
    if (!field) return NULL;
    char* end = strchr(field, separator);
    if (end) *end++ = '\0';
    *text = end;
    return field;
}

static const char* orNull(const char* text) {
    return text && *text ? text : NULL;
}

static int comparePackages(const void* a, const void* b) {
    return strcmp(((const Package*)a)->name, ((const Package*)b)->name);
}

// The list must be sorted with comparePackages
static const Package* findPackage(const PackageList* list, const char* name) {
    Package key = {0};
    key.name = name;
    if (list->count == 0) return NULL;
    return bsearch(&key, list->items, list->count, sizeof(key), comparePackages);
}

static void sortPackages(PackageList* list) {
    if (list->count > 0) qsort(list->items, list->count, sizeof(*list->items), comparePackages);
}

// Parse blocks of "Key: value" lines separated by empty lines, as printed by
// apt-cache show, pacman -Qi and pacman -Si. With wrapped set, indented lines
// continue the description.
static void parseBlocks(PackageList* list, char* text, int wrapped) {
    Package block = {0};
    char* description = NULL;
    int last = 0, inDescription = 0;
    while (!last) {
        char* line = nextField(&text, '\n');
        last = line == NULL;
        if (last || line[0] == '\0') {
            if (block.name) *addPackage(list, block.name) = block;
            memset(&block, 0, sizeof(block));
            description = NULL;
            inDescription = 0;
            continue;
        }
        if (line[0] == ' ') {
            if (wrapped && inDescription && description) {
                // Move it up to the end of the text; it only gets shorter
                line += strspn(line, " ");
                size_t length = strlen(description);
                description[length] = ' ';
                memmove(description + length + 1, line, strlen(line) + 1);
            }
            continue;
        }
        char* value = strchr(line, ':');
        if (!value) continue;
        char* end = value;
        while (end > line && end[-1] == ' ') end--;
        *end = '\0';
        value++;
        value += strspn(value, " ");
        inDescription = 0;
        if (*value == '\0' || strcmp(value, "None") == 0) continue;

        if (strcmp(line, "Package") == 0 || strcmp(line, "Name") == 0) {
            block.name = value;
        } else if (strcmp(line, "Version") == 0) {
            block.available = value;
        } else if (strcmp(line, "Repository") == 0) {
            block.repository = value;
        } else if (strcmp(line, "Homepage") == 0 || strcmp(line, "URL") == 0) {
            block.homepage = value;
        } else if (strncmp(line, "Description", 11) == 0 && strcmp(line, "Description-md5") != 0) {
            block.description = description = value;
            inDescription = 1;
        } else if (strcmp(line, "Section") == 0) {
            block.category = debianCategory(value);
        }
    }
}

// Length of the UTF-8 sequence at the start of the text, 0 if it is not valid
static size_t utf8Length(const unsigned char* text) {
    size_t length = text[0] < 0x80 ? 1 : text[0] >= 0xC2 && text[0] < 0xE0 ? 2
                  : text[0] >= 0xE0 && text[0] < 0xF0 ? 3
                  : text[0] >= 0xF0 && text[0] < 0xF5 ? 4 : 0;
    for (size_t i = 1; i < length; i++) {
        if ((text[i] & 0xC0) != 0x80) return 0;
    }
    // Overlong forms, surrogates and values above U+10FFFF
    if ((text[0] == 0xE0 && text[1] < 0xA0) || (text[0] == 0xED && text[1] > 0x9F) ||
        (text[0] == 0xF0 && text[1] < 0x90) || (text[0] == 0xF4 && text[1] > 0x8F)) {
        return 0;
    }
    return length;
}

static void printJsonString(const char* text, size_t size) {
    const unsigned char* p = (const unsigned char*)text;
    const unsigned char* end = p + size;
    putchar('"');
    while (p < end) {
        size_t length = utf8Length(p);
        if (length == 0) {
            printf("\\ufffd");
            length = 1;
        } else if (*p == '"' || *p == '\\') {
            printf("\\%c", *p);
        } else if (*p < 0x20) {
            printf("\\u%04x", *p);
        } else {
            fwrite(p, 1, length, stdout);
        }
        p += length;
    }
    putchar('"');
}

static void printJsonField(const char* key, const char* value) {
    printf(", \"%s\": ", key);
    if (value) {
        printJsonString(value, strlen(value));
    } else {
        printf("null");
    }
}

// Print words separated by spaces as an array
static void printJsonWords(const char* words) {
    printf("[");
    for (int first = 1; *(words += strspn(words, " ")); first = 0) {
        size_t length = strcspn(words, " ");
        if (!first) printf(", ");
        printJsonString(words, length);
        words += length;
    }
    printf("]");
}

// Print the packages as an array and free them. An empty one is a failure, like
// a search without matches: 'result' is the exit code of the package manager.
static int printJson(PackageList* list, int result) {
    printf("[");
    for (size_t i = 0; i < list->count; i++) {
        const Package* package = &list->items[i];
        printf("%s\n  {\"name\": ", i > 0 ? "," : "");
        printJsonString(package->name, strlen(package->name));
        printf(", \"installed\": ");
        printJsonWords(package->installed ? package->installed : "");
        printJsonField("installed_from", package->installedFrom);
        printJsonField("available", package->available);
        printJsonField("available_from", package->availableFrom);
        printJsonField("repository", package->repository);
        printJsonField("homepage", package->homepage);
        printJsonField("description", package->description);
        if (package->testing) printJsonField("testing", package->testing);
        if (package->category) printJsonField("category", package->category);
        if (package->held) {
            printf(", \"held\": true, \"held_by\": ");
            printJsonWords(package->heldBy ? package->heldBy : "");
        }
        printf("}");
    }
    printf("%s]\n", list->count > 0 ? "\n" : "");
    if (list->count > 0) {
        result = 0;
    } else if (result == 0) {
        result = 1;
    }
    freePackages(list);
    return result;
}

// The packages of one category, for people or as JSON. Frees the list.
static int printCategory(PackageList* list, const char* name, int json, int result) {
    size_t kept = 0;
    for (size_t i = 0; i < list->count; i++) {
        const char* category = list->items[i].category;
        if (category && strcmp(category, name) == 0) list->items[kept++] = list->items[i];
    }
    list->count = kept;
    if (json) return printJson(list, result);
    for (size_t i = 0; i < kept; i++) {
        const Package* package = &list->items[i];
        printf("%s%s - %s\n", package->name, package->installed && *package->installed ? " [installed]" : "",
               package->description ? package->description : "");
    }
    if (kept == 0) printf("No matches found\n");
    freePackages(list);
    return kept > 0 ? 0 : result != 0 ? result : 1;
}

/* ---------- cleaning ---------- */

// Only an explicit yes counts; no answer at all means no
static int confirm(const char* question) {
    char answer[64];
    printf("\n%s [y/N] ", question);
    fflush(stdout);
    if (!fgets(answer, sizeof(answer), stdin)) {
        printf("\n");
        return 0;
    }
    answer[strcspn(answer, "\r\n")] = '\0';
    return strcmp(answer, "y") == 0 || strcmp(answer, "Y") == 0 || strcmp(answer, "yes") == 0;
}

// Like captureAll, but as root. The caller frees output in any case.
static int captureRoot(Args args, char** output) {
    *output = NULL;
    if (asRoot(&args) == 0) return captureAll(args, 0, output);
    *output = calloc(1, 1);
    if (!*output) {
        fprintf(stderr, "Error: Out of memory.\n");
        exit(1);
    }
    return 1;
}

// Heading of one of the parts of a cleanup, or the start of its line in the summary
static void printPart(const Options* opts, int part, int parts, const char* title) {
    printf(opts->brief ? "%d/%d %s: " : "\n=== %d/%d %s ===\n", part, parts, title);
    fflush(stdout);
}

// The cleaning tools do not ask, so show a preview and ask here (unless -y)
static int cleanWith(int (*clean)(const Options*), const Options* opts) {
    if (!opts->pretend && !opts->yes) {
        Options preview = *opts;
        preview.pretend = 1;
        int result = clean(&preview);
        if (result != 0) return report("Clean", result);
        if (!confirm("Delete everything listed above?")) {
            printf("Nothing was deleted.\n");
            return 1;
        }
        printf("Deleting...\n");
        Options confirmed = *opts;
        confirmed.brief = 1;
        return report("Clean", clean(&confirmed));
    }
    return report("Clean", clean(opts));
}

/* ---------- Gentoo ---------- */

static int requireTool(const char* tool, const char* package) {
    if (commandExists(tool)) return 0;
    fprintf(stderr, "Error: '%s' not found. Install it with: altpkg install %s\n", tool, package);
    return 1;
}

// emerge with the flags shared by all actions that change the system
static Args emergeArgs(const Options* opts) {
    return ARGS("emerge", opts->pretend ? "--pretend" : opts->yes ? "--ask=n" : "--ask", "--verbose");
}

static int runEmerge(const Options* opts, Args args) {
    addAll(&args, &opts->extra);
    return opts->pretend ? run(args) : runRoot(args);
}

static void addSourceFlags(Args* args, PackageSource source) {
    switch (source) {
        case SOURCE_DEFAULT:
            break;
        case SOURCE_BIN:
            addArg(args, "--getbinpkg");
            break;
        case SOURCE_BIN_ONLY:
            addArg(args, "--getbinpkg");
            addArg(args, "--usepkgonly");
            break;
        case SOURCE_BUILD:
            addArg(args, "--getbinpkg=n");
            addArg(args, "--usepkg=n");
            break;
    }
}

static int gentooInstall(const Options* opts) {
    Args args = emergeArgs(opts);
    addSourceFlags(&args, opts->source);
    if (opts->oneshot) addArg(&args, "--oneshot");
    addAll(&args, &opts->names);
    return report("Install", runEmerge(opts, args));
}

// Add "category/name:slot" for every installed slot of a package, as emerge would
// otherwise go to the highest slot. The caller frees the strings in atoms.
// Returns 0 if the package is installed.
static int addInstalledSlots(Args* atoms, const char* name) {
    char file[1024], pattern[4096];
    snprintf(file, sizeof(file), "/var/db/pkg/%s%s-[0-9]*", strchr(name, '/') ? "" : "*/", name);
    glob_t found;
    if (strpbrk(name, "*?[\\") || !systemPath(pattern, sizeof(pattern), file) ||
        glob(pattern, 0, NULL, &found) != 0) {
        return 1;
    }
    size_t before = atoms->count, length = strlen(strrchr(name, '/') ? strrchr(name, '/') + 1 : name);
    for (size_t i = 0; i < found.gl_pathc; i++) {
        // ".../category/name-version", where only a revision may follow after a "-".
        // Otherwise it is another package, like font-100dpi-1.0 for font.
        char* package = strrchr(found.gl_pathv[i], '/') + 1;
        const char* revision = strchr(package + length + 1, '-');
        if (revision && (revision[1] != 'r' || revision[2 + strspn(revision + 2, "0123456789")])) continue;

        char slot[256] = "";
        snprintf(pattern, sizeof(pattern), "%s/SLOT", found.gl_pathv[i]);
        FILE* stream = fopen(pattern, "r");
        if (!stream) continue;
        if (fgets(slot, sizeof(slot), stream)) slot[strcspn(slot, "/\n")] = '\0';
        fclose(stream);
        package[length] = '\0';
        package[-1] = '\0';
        const char* category = strrchr(found.gl_pathv[i], '/') + 1;
        char* atom = malloc(strlen(category) + length + strlen(slot) + 3);
        if (!atom) {
            fprintf(stderr, "Error: Out of memory.\n");
            exit(1);
        }
        sprintf(atom, "%s/%s:%s", category, package, slot);
        addArg(atoms, atom);
    }
    globfree(&found);
    return atoms->count > before ? 0 : 1;
}

// Update only some packages, without recording them as an explicit choice
static int gentooUpgradeSome(const Options* opts) {
    Args atoms = {0};
    int result = 0;
    for (size_t i = 0; i < opts->names.count && result == 0; i++) {
        if (addInstalledSlots(&atoms, opts->names.items[i]) != 0) {
            fprintf(stderr, "Error: Package '%s' is not installed.\n", opts->names.items[i]);
            result = 1;
        }
    }
    if (result == 0) {
        Args args = emergeArgs(opts);
        addSourceFlags(&args, opts->source);
        addArg(&args, "--update");
        addArg(&args, "--oneshot");
        addAll(&args, &atoms);
        result = report("Upgrade", runEmerge(opts, args));
    }
    for (size_t i = 0; i < atoms.count; i++) free((char*)atoms.items[i]);
    freeArgs(&atoms);
    return result;
}

static void addWorldUpdate(Args* args) {
    addArg(args, "--update");
    addArg(args, "--deep");
    addArg(args, "--newuse");
    addArg(args, "@world");
}

static int gentooUpgrade(const Options* opts) {
    if (opts->names.count > 0) return gentooUpgradeSome(opts);
    Args args = emergeArgs(opts);
    addSourceFlags(&args, opts->source);
    addWorldUpdate(&args);
    return report("Upgrade", runEmerge(opts, args));
}

// Without names this removes all packages nothing depends on
static int gentooDepclean(const Options* opts, const Args* names) {
    Args args = emergeArgs(opts);
    addArg(&args, "--depclean");
    if (names) addAll(&args, names);
    return runEmerge(opts, args);
}

static void offerCleanup(const Options* opts);

static int gentooPurge(const Options* opts) {
    int result = 0;
    if (opts->names.count > 0) result = gentooDepclean(opts, &opts->names);
    if (result == 0) result = gentooDepclean(opts, NULL);
    if (result == 0 && opts->names.count > 0) offerCleanup(opts);
    return report("Purge", result);
}

static int gentooRemove(const Options* opts) {
    int result = gentooDepclean(opts, &opts->names);
    if (result == 0) offerCleanup(opts);
    return report("Remove", result);
}

static int updateEixDatabase(void) {
    if (!commandExists("eix-update")) return 0;
    return report("eix-update", runRoot(ARGS("eix-update")));
}

// Store the path of the eix database. Returns 0 on success.
static int eixDatabasePath(char* path, size_t size) {
    if (capture(ARGS("eix", "--print", "EIX_CACHEFILE"), path, size) != 0) return 1;
    path[strcspn(path, "\n")] = '\0';
    return path[0] ? 0 : 1;
}

// Sync the given repositories, or all of them if there are no names.
// The eix package installs a Portage hook that runs eix-update after a sync, so
// run it here only if the database is still the same as before.
static int gentooSync(const Args* names) {
    char path[4096];
    struct stat before, after;
    int known = commandExists("eix-update") && eixDatabasePath(path, sizeof(path)) == 0;
    int existed = known && stat(path, &before) == 0;

    Args args = ARGS("emerge", "--sync");
    if (names) addAll(&args, names);
    int result = report("Sync", runRoot(args));
    if (result != 0) return result;

    if (known && stat(path, &after) == 0 &&
        (!existed || before.st_ino != after.st_ino || before.st_size != after.st_size ||
         before.st_mtim.tv_sec != after.st_mtim.tv_sec ||
         before.st_mtim.tv_nsec != after.st_mtim.tv_nsec)) {
        return 0;
    }
    return updateEixDatabase();
}

// Whether a command line has --pretend or a group of short options with -p
static int isPretend(const char* command) {
    for (const char* word = command; (word = strstr(word, " -"));) {
        word += 2;
        size_t length = strcspn(word, " ");
        if (word[0] == '-' ? length == 8 && strncmp(word, "-pretend", 8) == 0
                           : memchr(word, 'p', length) != NULL) {
            return 1;
        }
    }
    return 0;
}

// Cleaning while Portage works would delete files it is using. An emerge that
// only shows a preview does not count, as 'list --upgradable' runs one.
static int checkPortageIdle(void) {
    char* text;
    int busy = 0, result = captureAll(ARGS("pgrep", "-a", "-x", "emerge|ebuild"), 1, &text);
    if (result > 1) {
        fprintf(stderr, "Error: Cannot check if emerge is running ('pgrep' failed).\n");
        busy = 1;
    } else if (result == 0) {
        char* rest = text;
        for (char* line; (line = nextField(&rest, '\n'));) {
            if (*line == '\0' || isPretend(line)) continue;
            if (!busy) fprintf(stderr, "Error: emerge is running. Wait until it finishes, then clean.\n");
            busy = 1;
            fprintf(stderr, "  process %s\n", line);
        }
    }
    free(text);
    return busy;
}

// Store the path of a directory from the Portage configuration. Returns 0 on success.
static int portageDir(const char* variable, char* path, size_t size) {
    int result = capture(ARGS("portageq", "envvar", variable), path, size);
    path[strcspn(path, "\n")] = '\0';
    if (result == 0 && path[0] == '/') return 0;
    fprintf(stderr, "Error: Cannot read %s from the Portage configuration.\n", variable);
    return 1;
}

static int isDirectory(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// Whether a directory has nothing in it. One we cannot read may have something.
static int isEmpty(const char* path) {
    DIR* dir = opendir(path);
    if (!dir) return 0;
    int empty = 1;
    for (struct dirent* entry; empty && (entry = readdir(dir));) {
        empty = strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0;
    }
    closedir(dir);
    return empty;
}

static int cleanBuildFiles(const Options* opts, const char* dir) {
    if (isEmpty(dir)) {
        printf(opts->brief ? "nothing to delete\n" : "Nothing to delete.\n");
        return 0;
    }
    if (opts->pretend) {
        run(ARGS("du", "-sh", dir));  // fails if some files are not readable
        return 0;
    }
    char* size = NULL;
    if (opts->brief) captureRoot(ARGS("du", "-sh", dir), &size);
    int result = runRoot(ARGS("find", dir, "-xdev", "-mindepth", "1", "-delete"));
    if (opts->brief && result == 0) {
        size[strcspn(size, "\t\n")] = '\0';
        printf("freed %s\n", *size ? size : "all");
    }
    free(size);
    return result;
}

// Run eclean-dist or eclean-pkg. The brief form prints only the totals, as the
// preview has already shown the files.
static int runEclean(const Options* opts, const char* tool) {
    Args args = ARGS(tool, "--deep");
    if (opts->pretend) addArg(&args, "--pretend");
    if (!opts->brief) return opts->pretend ? run(args) : runRoot(args);

    char* text;
    int result = captureRoot(args, &text);
    if (result != 0) {
        printf("\n%s", text);
        free(text);
        return result;
    }
    int found = 0;
    char* rest = text;
    for (char* line; (line = nextField(&rest, '\n'));) {
        // " [    5.3 M ] Total space from 18 files were freed in the distfiles directory"
        // " [    1.0 K ] 2 invalid binpkgs were removed from the packages directory"
        char size[32];
        unsigned long files;
        int end = 0, invalid = 0;
        if (sscanf(line, " [ %31[0-9.] %n", size, &end) != 1) continue;
        char unit = line[end];
        char* message = strchr(line, ']');
        if (!message) continue;
        if (sscanf(message, "] Total space from %lu files were freed", &files) != 1) {
            end = 0;
            if (sscanf(message, "] %lu invalid binpkgs were removed%n", &files, &end) != 1 || end == 0) continue;
            invalid = 1;
        }
        printf("%sfreed %s %c (%s: %lu)", found ? ", " : "", size, unit, invalid ? "invalid files" : "files", files);
        found = 1;
    }
    printf(found ? "\n" : "nothing to delete\n");
    free(text);
    return 0;
}

static int gentooClean(const Options* opts) {
    char tmpdir[4096], pkgdir[4096], build[4200];
    if (portageDir("PORTAGE_TMPDIR", tmpdir, sizeof(tmpdir)) != 0 ||
        portageDir("PKGDIR", pkgdir, sizeof(pkgdir)) != 0) {
        return 1;
    }
    // Checked again after the question, which may have been open for long
    if (!opts->pretend && checkPortageIdle() != 0) return 1;

    // The slash at the end makes find enter the directory if it is a link
    snprintf(build, sizeof(build), "%s/portage/", tmpdir);
    int hasBuild = isDirectory(build), hasPackages = isDirectory(pkgdir);
    int part = 0, parts = 1 + hasBuild + hasPackages + opts->kernels;
    int result = 0;
    if (hasBuild) {
        printPart(opts, ++part, parts, "Build files");
        result = cleanBuildFiles(opts, build);
    }
    if (result == 0) {
        printPart(opts, ++part, parts, "Source archives");
        result = runEclean(opts, "eclean-dist");
    }
    if (result == 0 && hasPackages) {
        printPart(opts, ++part, parts, "Binary packages");
        result = runEclean(opts, "eclean-pkg");
    }
    if (result == 0 && opts->kernels) {
        // Needs root even for a preview; keeps the running kernel
        printPart(opts, ++part, parts, "Old kernels");
        if (opts->brief) printf("\n");
        Args args = ARGS("eclean-kernel", "--num", settingValue("keep_kernels"));
        if (opts->pretend) addArg(&args, "--pretend");
        result = runRoot(args);
    }
    return result;
}

static int gentooCleanCommand(const Options* opts) {
    if (requireTool("eclean-dist", "app-portage/gentoolkit") != 0) return 1;
    if (opts->kernels && requireTool("eclean-kernel", "app-admin/eclean-kernel") != 0) return 1;
    if (!opts->pretend && checkPortageIdle() != 0) return 1;
    return cleanWith(gentooClean, opts);
}

/* ---------- configuration files ---------- */

// Print the new versions of configuration files that wait for a decision. The
// paths are in the list; 'name' of a package is the file, 'available' its update.
static int printPending(PackageList* list, int json) {
    size_t count = list->count;
    if (json) printf("[");
    for (size_t i = 0; i < count; i++) {
        const Package* file = &list->items[i];
        if (json) {
            printf("%s\n  {\"file\": ", i > 0 ? "," : "");
            printJsonString(file->name, strlen(file->name));
            printJsonField("update", file->available);
            printf("}");
        } else {
            printf("%s\n", file->name);
        }
    }
    if (json) {
        printf("%s]\n", count > 0 ? "\n" : "");
    } else if (count == 0) {
        printf("No configuration files are waiting.\n");
    }
    freePackages(list);
    return count > 0 ? 0 : 1;
}

// Portage puts new versions of protected files next to them, as ._cfg0000_name
static int gentooConfig(const Options* opts) {
    if (!opts->pretend && !opts->json) return report("Config", runRoot(ARGS("dispatch-conf")));

    PackageList list = {0};
    int result;
    char* dirs = captureFor(&list, ARGS("portageq", "envvar", "CONFIG_PROTECT"), &result);
    if (result != 0) {
        fprintf(stderr, "Error: Cannot read CONFIG_PROTECT from the Portage configuration.\n");
        freePackages(&list);
        return 1;
    }
    dirs[strcspn(dirs, "\n")] = '\0';
    Args args = ARGS("find");
    for (char* dir; (dir = nextField(&dirs, ' '));) {
        char path[4096];
        if (dir[0] != '/' || !systemPath(path, sizeof(path), dir) || access(path, F_OK) != 0) continue;
        char* copy = strdup(path);
        if (!copy) continue;
        addArg(&list.buffers, copy);
        addArg(&args, copy);
    }
    if (args.count == 1) {
        freeArgs(&args);
        return printPending(&list, opts->json);
    }
    addArg(&args, "-name");
    addArg(&args, "._cfg????_*");
    char* text;
    captureAll(args, 1, &text);  // fails if it may not read everything
    addArg(&list.buffers, text);
    for (char* line; (line = nextField(&text, '\n'));) {
        char* name = strrchr(line, '/');
        if (!name || strlen(name) <= strlen("/._cfg0000_")) continue;
        char* file = strdup(line);
        if (!file) continue;
        addArg(&list.buffers, file);
        strcpy(file + (name - line) + 1, name + strlen("/._cfg0000_"));
        addPackage(&list, file)->available = line;
    }
    sortPackages(&list);
    return printPending(&list, opts->json);
}

// eix exits with 1 both for "no matches" and for a missing database
static int checkEix(int result) {
    if (result == 1) {
        char path[4096];
        if (eixDatabasePath(path, sizeof(path)) == 0 && access(path, R_OK) != 0) {
            fprintf(stderr, "Error: No readable eix database. Create it with: altpkg update\n");
        }
    }
    return result;
}

static int runEix(Args args) {
    return checkEix(run(args));
}

static void addEixFilters(Args* args, const Options* opts) {
    if (opts->installed) addArg(args, "-I");
    if (opts->exact) addArg(args, "-e");
    if (opts->description) {
        addArg(args, "-s");
        addArg(args, "-S");
    }
}

// Packages with a newer version. By default eix also counts versions in a
// higher slot, which emerge does not install on its own.
static void addEixUpgradable(Args* args) {
    setenv("UPGRADE_TO_HIGHEST_SLOT", "false", 1);
    addArg(args, "-u");
}

// Portage keeps the checksum of the binary package a package was installed from
static const char* gentooInstalledFrom(const char* name, const char* versions) {
    // Of several versions take the last one, which is the newest
    size_t end = strlen(versions);
    while (end > 0 && versions[end - 1] == ' ') end--;
    size_t start = end;
    while (start > 0 && versions[start - 1] != ' ') start--;
    if (start == end) return NULL;

    char file[1024], path[4096];
    struct stat st;
    snprintf(file, sizeof(file), "/var/db/pkg/%s-%.*s", name, (int)(end - start), versions + start);
    if (!systemPath(path, sizeof(path) - 16, file) || stat(path, &st) != 0) return NULL;
    strcat(path, "/BINPKGMD5");
    return access(path, F_OK) == 0 ? "binary" : "source";
}

// Add the "category/name-version" of every package in an index of binary packages
static void readBinaryIndex(PackageList* list, const char* path) {
    if (access(path, R_OK) != 0) return;
    int result;
    char* text = captureFor(list, ARGS("cat", path), &result);
    for (char* line; (line = nextField(&text, '\n'));) {
        if (strncmp(line, "CPV: ", 5) == 0) addPackage(list, line + 5);
    }
}

// Binary packages emerge can use, sorted. Empty if it is not set up to use them.
static void gentooBinaries(PackageList* list, PackageSource source) {
    if (source == SOURCE_BUILD) return;
    char settings[16384], path[4096];
    if (capture(ARGS("portageq", "envvar", "FEATURES", "EMERGE_DEFAULT_OPTS", "PKGDIR"), settings,
                sizeof(settings)) != 0) {
        return;
    }
    char* rest = settings;
    const char* features = nextField(&rest, '\n');
    const char* options = nextField(&rest, '\n');
    const char* pkgdir = nextField(&rest, '\n');
    static const char* const OPTIONS[] = {"--getbinpkg", "--getbinpkg=y", "--getbinpkgonly", "-g", "-G"};
    int remote = source == SOURCE_BIN || containsWord(features, "getbinpkg");
    for (size_t i = 0; options && i < sizeof(OPTIONS) / sizeof(OPTIONS[0]); i++) {
        remote |= containsWord(options, OPTIONS[i]);
    }
    int local = remote || (options && (containsWord(options, "--usepkg") || containsWord(options, "-k") ||
                                       containsWord(options, "--usepkgonly") || containsWord(options, "-K")));
    if (remote && systemPath(path, sizeof(path), "/var/cache/edb/binhost") && access(path, R_OK) == 0) {
        // One index for every host, in directories named after its address
        int result;
        char* files = captureFor(list, ARGS("find", path, "-name", "Packages", "-type", "f"), &result);
        for (char* file; (file = nextField(&files, '\n'));) {
            if (*file) readBinaryIndex(list, file);
        }
    }
    if (local && pkgdir) {
        snprintf(path, sizeof(path), "%s/Packages", pkgdir);
        readBinaryIndex(list, path);
    }
    sortPackages(list);
}

// If text is a version of the package, like "a/b-1.2-r1:0::gentoo [1.1]" for
// "a/b", cut everything after the version and return it
static char* cutVersion(char* text, const char* name, int binary) {
    size_t length = strlen(name);
    if (strncmp(text, name, length) != 0 || text[length] != '-' ||
        !strchr("0123456789", text[length + 1])) {
        return NULL;
    }
    char* version = text + length + 1;
    size_t end = strcspn(version, ": ");
    for (char* p = version; (p = memchr(p, '-', end - (size_t)(p - version)));) {
        size_t digits = strspn(p + 1 + (p[1] == 'r'), "0123456789");
        char* next = p + 1 + (p[1] == 'r') + digits;
        if (digits == 0) return NULL;  // another package with a longer name
        if (p[1] != 'r') {
            // The build number of a binary package
            if (!binary || next != version + end) return NULL;
            end = (size_t)(p - version);
            break;
        }
        p = next;
    }
    version[end] = '\0';
    return version;
}

// Add data to a hash (FNV-1a)
static void addHash(unsigned long long* hash, const void* data, size_t size) {
    const unsigned char* bytes = data;
    for (size_t i = 0; i < size; i++) *hash = (*hash ^ bytes[i]) * 1099511628211ULL;
}

// Sum up the names, sizes and times of a file or directory and, down to a depth,
// of everything in it. The order of the entries does not matter.
static unsigned long long hashFiles(const char* path, int depth) {
    struct stat st;
    unsigned long long hash = 14695981039346656037ULL;
    addHash(&hash, path, strlen(path));
    if (stat(path, &st) != 0) return hash;
    long long values[] = {(long long)st.st_ino, (long long)st.st_size, (long long)st.st_mtim.tv_sec,
                          (long long)st.st_mtim.tv_nsec};
    addHash(&hash, values, sizeof(values));
    DIR* dir = depth > 0 && S_ISDIR(st.st_mode) ? opendir(path) : NULL;
    if (!dir) return hash;
    for (struct dirent* entry; (entry = readdir(dir));) {
        char file[4096];
        // Portage's own keys do not matter for a plan
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ||
            strcmp(entry->d_name, "gnupg") == 0) {
            continue;
        }
        int length = snprintf(file, sizeof(file), "%s/%s", path, entry->d_name);
        if (length > 0 && (size_t)length < sizeof(file)) hash += hashFiles(file, depth - 1);
    }
    closedir(dir);
    return hash;
}

// A value that changes with everything a plan of emerge depends on: the
// repositories (eix reads them after a sync), the installed packages (Portage
// touches their directories for this), the configuration and the world file.
static unsigned long long updateState(void) {
    static const struct {
        const char* path;
        int depth;
    } FILES[] = {{"/var/db/pkg", 1}, {"/etc/portage", 6}, {"/var/lib/portage/world", 0}, {"/var/lib/portage/world_sets", 0}};
    static const char* const VARIABLES[] = {"USE", "ACCEPT_KEYWORDS", "ACCEPT_LICENSE", "FEATURES", "EMERGE_DEFAULT_OPTS"};
    unsigned long long state = 14695981039346656037ULL;
    char path[4096];
    addHash(&state, VERSION, sizeof(VERSION));
    for (size_t i = 0; i < sizeof(VARIABLES) / sizeof(VARIABLES[0]); i++) {
        const char* value = getenv(VARIABLES[i]);
        if (value) addHash(&state, value, strlen(value));
        addHash(&state, "", 1);
    }
    for (size_t i = 0; i < sizeof(FILES) / sizeof(FILES[0]); i++) {
        if (systemPath(path, sizeof(path), FILES[i].path)) state += hashFiles(path, FILES[i].depth);
    }
    if (eixDatabasePath(path, sizeof(path)) == 0) state += hashFiles(path, 0);
    return state;
}

// Path of the file with the last plan. Returns 0 if there is no place for it: it
// must belong to this user, as root may have the home directory of another one.
static int planPath(char* path, size_t size, const char* name) {
    if (settingIs("cache_hours", "0")) return 0;
    const char* cache = getenv("XDG_CACHE_HOME");
    const char* home = getenv("HOME");
    struct stat st;
    int length = cache && cache[0] == '/' ? snprintf(path, size, "%s", cache)
                 : home && home[0] == '/' ? snprintf(path, size, "%s/.cache", home)
                                          : -1;
    if (length <= 0 || (size_t)length + strlen(name) + 32 > size) return 0;
    if (stat(path, &st) != 0 || st.st_uid != geteuid()) return 0;
    strcat(path, "/altpkg");
    mkdir(path, 0700);
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) return 0;
    strcat(path, "/");
    strcat(path, name);
    return 1;
}

// The stored plan, or NULL if anything has changed since. It also expires after
// some time, for changes nobody told us about. The caller frees it.
static char* readPlan(const char* path, unsigned long long state) {
    struct stat st;
    time_t now = time(NULL);
    if (stat(path, &st) != 0 || st.st_mtime > now || now - st.st_mtime > atoi(settingValue("cache_hours")) * 60 * 60) return NULL;
    FILE* stream = fopen(path, "r");
    if (!stream) return NULL;
    unsigned long long stored;
    char* text = malloc((size_t)st.st_size + 1);
    if (text && fscanf(stream, "%llx", &stored) == 1 && stored == state) {
        text[fread(text, 1, (size_t)st.st_size, stream)] = '\0';
    } else {
        free(text);
        text = NULL;
    }
    fclose(stream);
    return text;
}

// Failures do not matter: then the next call asks emerge again
static void writePlan(const char* path, unsigned long long state, const char* plan) {
    char temporary[4128];
    snprintf(temporary, sizeof(temporary), "%s.XXXXXX", path);
    int fd = mkstemp(temporary);
    if (fd < 0) return;
    FILE* stream = fdopen(fd, "w");
    if (!stream) {
        close(fd);
        unlink(temporary);
        return;
    }
    int failed = fprintf(stream, "%llx\n%s", state, plan) < 0;
    failed |= fclose(stream) != 0;
    if (failed || rename(temporary, path) != 0) unlink(temporary);
}

// Ask emerge for a plan. This takes long, so the answer is kept in a file until
// something changes. With messages set, they are a part of it and the plan may have
// failed. Returns the exit code; the caller frees the plan. Frees args.
static int askEmerge(Args args, const char* name, int messages, int talk, char** plan) {
    char path[4096];
    int stored = planPath(path, sizeof(path), name);
    unsigned long long question = 0;
    for (size_t i = 0; i < args.count; i++) addHash(&question, args.items[i], strlen(args.items[i]) + 1);
    unsigned long long state = stored ? updateState() + question : 0;
    if (stored && (*plan = readPlan(path, state))) {
        freeArgs(&args);
        return 0;
    }
    if (talk) fprintf(stderr, "Asking emerge what it would update...\n");
    int result = captureTied(args, messages ? 2 : 1, 1, plan);
    // Not if something has changed meanwhile
    if ((result == 0 || (messages && result == 1)) && stored && updateState() + question == state) {
        writePlan(path, state, *plan);
    }
    return result;
}

// Find out which packages keep the held ones at their old version
static void addHoldReasons(PackageList* list, PackageSource source) {
    Args atoms = {0}, args = ARGS("emerge", "--pretend", "--color=n", "--nospinner");
    addSourceFlags(&args, source);
    addArg(&args, "--update");
    addArg(&args, "--oneshot");
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i].held) addInstalledSlots(&atoms, list->items[i].name);
    }
    if (atoms.count > 0) {
        addAll(&args, &atoms);
        char* text;
        askEmerge(args, "held", 1, 0, &text);
        addArg(&list->buffers, text);
        Package* package = NULL;
        for (char* line; (line = nextField(&text, '\n'));) {
            // "a/b:0" starts a part about this package, which has lines like
            // "    =a/b-1*:= required by (c/d-1:0/0::gentoo, installed) USE=..."
            size_t length = strcspn(line, ": ");
            if (line[length] == ':' && !strchr(line, ' ') && memchr(line, '/', length)) {
                package = NULL;
                for (size_t i = 0; i < list->count && !package; i++) {
                    const char* name = list->items[i].name;
                    if (list->items[i].held && strlen(name) == length && strncmp(name, line, length) == 0) {
                        package = &list->items[i];
                    }
                }
                continue;
            }
            char* by = package ? strstr(line, " required by (") : NULL;
            if (!by) continue;
            by += strlen(" required by (");
            by[strcspn(by, ":, )")] = '\0';
            const char* known = package->heldBy ? package->heldBy : "";
            if (!*by || containsWord(known, by)) continue;
            char* all = malloc(strlen(known) + strlen(by) + 2);
            if (!all) {
                fprintf(stderr, "Error: Out of memory.\n");
                exit(1);
            }
            sprintf(all, "%s%s%s", known, *known ? " " : "", by);
            addArg(&list->buffers, all);
            package->heldBy = all;
        }
    } else {
        freeArgs(&args);
    }
    for (size_t i = 0; i < atoms.count; i++) free((char*)atoms.items[i]);
    freeArgs(&atoms);
}

// eix only compares versions. Keep the packages 'upgrade' would really update, as
// emerge also skips versions that other packages do not accept. With all set, those
// stay in the list too, but marked as held.
static void keepPlannedUpdates(PackageList* list, const Options* opts, int talk) {
    if (list->count == 0) return;
    char* text;
    Args args = ARGS("emerge", "--pretend", "--color=n", "--nospinner");
    addSourceFlags(&args, opts->source);
    addWorldUpdate(&args);
    int result = askEmerge(args, "updates", 0, talk, &text);
    addArg(&list->buffers, text);
    if (result != 0) {
        fprintf(stderr, "Warning: emerge cannot plan the update, so some of these may be held back. "
                        "See: altpkg upgrade -p\n");
        return;
    }
    PackageList planned = {0};
    for (char* line; (line = nextField(&text, '\n'));) {
        // "[ebuild     U  ] a/b-2 [1]"
        int binary = strncmp(line, "[binary", 7) == 0;
        char* flags = nextField(&line, ']');
        if (!line || (!binary && strncmp(flags, "[ebuild", 7) != 0) || !strchr(flags, 'U')) continue;
        addPackage(&planned, line + strspn(line, " "))->availableFrom = binary ? "binary" : "source";
    }
    size_t kept = 0;
    for (size_t i = 0; i < list->count; i++) {
        Package package = list->items[i];
        int found = 0;
        for (size_t j = 0; j < planned.count; j++) {
            const Package* update = &planned.items[j];
            const char* version = cutVersion((char*)update->name, package.name, update->availableFrom[0] == 'b');
            if (!version) continue;
            // Of several slots prefer the one eix has chosen
            int same = list->items[i].available && strcmp(version, list->items[i].available) == 0;
            if (found && !same) continue;
            found = 1;
            package.available = version;
            package.availableFrom = update->availableFrom;
        }
        package.held = !found;
        if (found || opts->all) list->items[kept++] = package;
    }
    list->count = kept;
    freePackages(&planned);
    if (opts->all) addHoldReasons(list, opts->source);
}

// search, info and list as JSON
// Make a regular expression for eix. Returns 0 if it is for everything that is not in
// the category, which is the last one.
static int categoryPattern(const Category* category, char* pattern, size_t size) {
    int last = category == &CATEGORIES[CATEGORY_COUNT - 1];
    size_t used = (size_t)snprintf(pattern, size, "^(");
    for (const Category* c = last ? CATEGORIES : category; c <= category; c++) {
        for (const char* p = c->gentoo; *p && used + 8 < size; p++) {
            if (p == c->gentoo && used > 2) pattern[used++] = '|';
            if (*p == '*') pattern[used++] = '.';
            pattern[used++] = *p == ' ' ? '|' : *p;
        }
    }
    snprintf(pattern + used, size - used, ")$");
    return !last;
}

static int gentooJson(CommandId id, const Options* opts) {
    const Category* category = id == CMD_CATEGORY ? findCategory(opts->names.items[0]) : NULL;
    if (id == CMD_CATEGORY && !category) return 1;
    if (requireTool("eix", "app-portage/eix") != 0) return 1;

    // eix takes the formats of versions from variables
    setenv("ALTPKG_INSTALLED", "<version> ", 1);
    setenv("ALTPKG_VERSION", "<version>", 1);
    setenv("ALTPKG_REPOSITORY", "<overlayplainname*>", 1);
    setenv("EIX_LIMIT", "0", 1);
    setenv("EIX_LIMIT_COMPACT", "0", 1);
    setenv("ALTPKG_UPGRADE", "{last}<version>{}", 1);
    Args args = ARGS("eix", "--nocolor", "--pure-packages", "--format",
                     opts->upgradable
                         ? "<category>/<name>\\t<installedversions:ALTPKG_INSTALLED>\\t"
                           "<bestslotupgradeversions:ALTPKG_UPGRADE>\\t"
                           "<bestversion:ALTPKG_REPOSITORY>\\t<bestversion*:ALTPKG_VERSION>\\t"
                           "<bestversion*:ALTPKG_REPOSITORY>\\t<homepage>\\t<description>\\n"
                         : "<category>/<name>\\t<installedversions:ALTPKG_INSTALLED>\\t"
                           "<bestversion:ALTPKG_VERSION>\\t<bestversion:ALTPKG_REPOSITORY>\\t"
                           "<bestversion*:ALTPKG_VERSION>\\t<bestversion*:ALTPKG_REPOSITORY>\\t"
                           "<homepage>\\t<description>\\n");
    if (opts->upgradable) {
        addEixUpgradable(&args);
    } else if (id == CMD_LIST) {
        addArg(&args, "-I");
    }
    if (id == CMD_INFO) addArg(&args, "-e");
    addEixFilters(&args, opts);
    char pattern[2048];
    if (category) {
        // More than the category if an earlier one has some of them: printCategory
        // drops those
        if (!categoryPattern(category, pattern, sizeof(pattern))) addArg(&args, "--not");
        addArg(&args, "--category");
        addArg(&args, "--regex");
        addArg(&args, pattern);
    } else {
        addAll(&args, &opts->names);
    }

    PackageList list = {0}, binaries = {0};
    int result;
    char* text = captureFor(&list, args, &result);
    if (*text) gentooBinaries(&binaries, opts->source);
    for (char* line; (line = nextField(&text, '\n'));) {
        if (!strchr(line, '\t')) continue;
        Package* package = addPackage(&list, nextField(&line, '\t'));
        package->installed = nextField(&line, '\t');
        package->available = orNull(nextField(&line, '\t'));
        package->repository = orNull(nextField(&line, '\t'));
        const char* testing = orNull(nextField(&line, '\t'));
        const char* testingRepository = orNull(nextField(&line, '\t'));
        if (!package->available && testing) {
            package->testing = testing;
            package->repository = testingRepository;
        }
        char* homepages = nextField(&line, '\t');
        package->homepage = orNull(nextField(&homepages, ' '));
        package->description = orNull(line);
        package->category = gentooCategory(package->name);

        package->installedFrom = gentooInstalledFrom(package->name, package->installed);
        if (package->available) {
            char key[1024];
            snprintf(key, sizeof(key), "%s-%s", package->name, package->available);
            package->availableFrom = findPackage(&binaries, key) ? "binary" : "source";
        }
    }
    freePackages(&binaries);
    if (opts->upgradable) keepPlannedUpdates(&list, opts, 0);
    if (category) return printCategory(&list, category->name, opts->json, checkEix(result));
    return printJson(&list, checkEix(result));
}

static int gentooListUpgradable(const Options* opts) {
    if (requireTool("eix", "app-portage/eix") != 0) return 1;
    setenv("EIX_LIMIT", "0", 1);
    setenv("EIX_LIMIT_COMPACT", "0", 1);
    Args args = ARGS("eix", "--nocolor", "--pure-packages", "--only-names");
    addEixUpgradable(&args);
    PackageList list = {0};
    int result;
    char* text = captureFor(&list, args, &result);
    for (char* line; (line = nextField(&text, '\n'));) {
        if (*line) addPackage(&list, line);
    }
    result = checkEix(result);
    size_t newer = list.count;
    keepPlannedUpdates(&list, opts, 1);
    size_t updates = 0;
    for (size_t i = 0; i < list.count; i++) updates += !list.items[i].held;
    if (updates > 0) {
        args = ARGS("eix", "-c");
        for (size_t i = 0, first = 1; i < list.count; i++) {
            if (list.items[i].held) continue;
            if (!first) addArg(&args, "-o");
            first = 0;
            addArg(&args, "-e");
            addArg(&args, list.items[i].name);
        }
        result = runEix(args);
    } else {
        printf("No updates found.\n");
        if (result == 0) result = 1;
    }
    if (newer > updates && opts->all) {
        printf("\nNewer versions that emerge does not install now:\n");
        for (size_t i = 0; i < list.count; i++) {
            const Package* package = &list.items[i];
            if (!package->held) continue;
            printf("  %s%s%s\n", package->name, package->heldBy ? ", held back by " : "",
                   package->heldBy ? package->heldBy : "");
        }
    } else if (newer > updates) {
        fprintf(stderr, "Newer versions that emerge does not install now: %zu. See: altpkg list -ua\n",
                newer - updates);
    }
    freePackages(&list);
    return result;
}

static int gentooSearch(const Options* opts) {
    const char* pattern = opts->names.items[0];
    if (commandExists("eix")) {
        Args args = ARGS("eix");
        addEixFilters(&args, opts);
        addArg(&args, pattern);
        return runEix(args);
    }
    if (opts->installed || opts->exact) return requireTool("eix", "app-portage/eix");
    return run(ARGS("emerge", opts->description ? "--searchdesc" : "--search", pattern));
}

static int runEquery(const char* module, const Args* names) {
    if (requireTool("equery", "app-portage/gentoolkit") != 0) return 1;
    Args args = ARGS("equery", module);
    addAll(&args, names);
    return run(args);
}

static int gentooInfo(const Options* opts) {
    if (commandExists("eix")) return runEix(ARGS("eix", "-v", "-e", opts->names.items[0]));
    return runEquery("meta", &opts->names);
}

static int gentooList(const Options* opts) {
    if (opts->upgradable) return gentooListUpgradable(opts);
    if (commandExists("eix")) return runEix(ARGS("eix", "-I", "-c"));
    Args all = ARGS("*");
    int result = runEquery("list", &all);
    freeArgs(&all);
    return result;
}

/* ---------- Gentoo overlays ---------- */

// eselect also takes list indexes, but emerge --sync needs real names
static int checkOverlayNames(const Args* names) {
    for (size_t i = 0; i < names->count; i++) {
        if (strspn(names->items[i], "0123456789") == strlen(names->items[i])) {
            fprintf(stderr, "Error: Use the overlay name instead of the number '%s'.\n",
                    names->items[i]);
            return 1;
        }
    }
    return 0;
}

// Check that all overlays are enabled, or that none of them is
static int checkEnabled(const Args* names, int wanted) {
    static char repos[65536];
    if (capture(ARGS("portageq", "get_repos", "/"), repos, sizeof(repos)) != 0) {
        fprintf(stderr, "Error: Cannot read the list of repositories.\n");
        return 1;
    }
    int result = 0;
    for (size_t i = 0; i < names->count; i++) {
        if (containsWord(repos, names->items[i]) != wanted) {
            fprintf(stderr, "Error: Overlay '%s' is %s enabled.\n", names->items[i],
                    wanted ? "not" : "still");
            result = 1;
        }
    }
    return result;
}

// disable/remove: eselect may exit with 0 even if it refused or did not know the
// name, so check the list of repositories before and after
static int overlayDrop(const char* action, const Options* opts) {
    if (checkEnabled(&opts->names, 1) != 0) return 1;

    Args args = ARGS("eselect", "repository", action);
    if (opts->force) addArg(&args, "-f");
    addAll(&args, &opts->names);
    int result = report("eselect repository", runRoot(args));
    if (result != 0) return result;

    result = checkEnabled(&opts->names, 0);
    int updated = updateEixDatabase();
    return result != 0 ? result : updated;
}

static char* makeText(const char* format, ...);
static char* cutAtom(char* atom);
static const char* repositoryDirectory(const Args* lines, const char* name);

static int compareTexts(const void* a, const void* b) {
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

// The installed packages with the repository they came from, sorted, as "repository category/name"
static void installedRepositories(Args* result) {
    char pattern[4096];
    glob_t files;
    if (!systemPath(pattern, sizeof(pattern), "/var/db/pkg/*/*/repository")) return;
    if (glob(pattern, 0, NULL, &files) != 0) return;
    for (size_t i = 0; i < files.gl_pathc; i++) {
        char* path = files.gl_pathv[i];
        char repository[256] = "";
        FILE* file = fopen(path, "r");
        if (file && !fgets(repository, sizeof(repository), file)) repository[0] = '\0';
        if (file) fclose(file);
        repository[strcspn(repository, " \n")] = '\0';
        *strrchr(path, '/') = '\0';
        char* name = strrchr(path, '/');
        do name--; while (*name != '/');
        // A directory like "-MERGING-name-1" is there while a package is being installed
        if (!*repository || strstr(name, "/-MERGING-") || !cutAtom(++name)) continue;
        addArg(result, makeText("%s %s", repository, name));
    }
    globfree(&files);
    if (result->count > 1) qsort(result->items, result->count, sizeof(*result->items), compareTexts);
}

// When a repository was last synced, 0 if that is not known. Only git leaves a reliable trace:
// FETCH_HEAD is written by every sync, also without news, but not yet by the first one.
static long long lastSync(const char* directory) {
    static const char* const files[] = {"FETCH_HEAD", "HEAD"};
    for (size_t i = 0; directory && i < 2; i++) {
        char path[8192];
        struct stat info;
        char* file = makeText("%s/.git/%s", directory, files[i]);
        const int found = systemPath(path, sizeof(path), file) && stat(path, &info) == 0;
        free(file);
        if (found) return (long long)info.st_mtime;
    }
    return 0;
}

// Parse "[1] name * (homepage)". The marks are * for enabled overlays, # for
// enabled with another address than in the official list, @ for not on that list.
static int overlayJson(Args args) {
    char* output;
    int result = captureAll(args, 1, &output);
    if (result != 0) {
        fprintf(stderr, "Error: Cannot read the list of overlays.\n");
        free(output);
        return result;
    }
    char *text = output, *configuration;
    Args installed = {0}, lines = {0};
    installedRepositories(&installed);
    captureAll(ARGS("portageq", "repositories_configuration", "/"), 1, &configuration);
    char* rest = configuration;
    for (char* line; (line = nextField(&rest, '\n'));) addArg(&lines, line);
    int count = 0;
    printf("[");
    for (char* line; (line = nextField(&text, '\n'));) {
        line += strspn(line, " ");
        char* rest = line[0] == '[' ? strchr(line, ']') : NULL;
        if (!rest) continue;
        rest += 1 + strspn(rest + 1, " ");
        const char* name = nextField(&rest, ' ');
        if (!*name) continue;
        char mark = rest && *rest && *rest != '(' ? *rest : ' ';
        char* homepage = rest ? strchr(rest, '(') : NULL;
        if (homepage) {
            homepage++;
            char* end = strrchr(homepage, ')');
            if (end) *end = '\0';
        }
        printf("%s\n  {\"name\": ", count++ > 0 ? "," : "");
        printJsonString(name, strlen(name));
        printf(", \"enabled\": %s, \"official\": %s", mark == ' ' ? "false" : "true",
               mark == '@' ? "false" : "true");
        printJsonField("homepage", orNull(homepage));
        const long long synced = mark == ' ' ? 0 : lastSync(repositoryDirectory(&lines, name));
        if (synced > 0) {
            printf(", \"synced\": %lld", synced);
        } else {
            printf(", \"synced\": null");
        }
        printf(", \"packages\": [");
        const size_t length = strlen(name);
        int packages = 0;
        for (size_t i = 0; i < installed.count; i++) {
            const char* item = installed.items[i];
            if (strncmp(item, name, length) != 0 || item[length] != ' ') continue;
            if (i > 0 && strcmp(item, installed.items[i - 1]) == 0) continue;  // another slot
            if (packages++ > 0) printf(", ");
            printJsonString(item + length + 1, strlen(item + length + 1));
        }
        printf("]}");
    }
    printf("%s]\n", count > 0 ? "\n" : "");
    for (size_t i = 0; i < installed.count; i++) free((char*)installed.items[i]);
    freeArgs(&installed);
    freeArgs(&lines);
    free(configuration);
    free(output);
    return 0;
}

static int gentooOverlay(char** argv) {
    static const struct {
        const char* name;
        const char* allowed;
        size_t min, max;
        const char* usage;
    } ACTIONS[] = {
        {"list", "aj", 0, 0, "list [-a] [--json]"},
        {"enable", "", 1, (size_t)-1, "enable <name>..."},
        {"add", "", 3, 3, "add <name> <sync-type> <sync-uri>"},
        {"disable", "f", 1, (size_t)-1, "disable [-f] <name>..."},
        {"remove", "f", 1, (size_t)-1, "remove [-f] <name>..."},
        {"sync", "", 0, (size_t)-1, "sync [name...]"},
    };
    const size_t count = sizeof(ACTIONS) / sizeof(ACTIONS[0]);
    const char* action = argv[0] ? argv[0] : "list";

    size_t index = 0;
    while (index < count && strcmp(ACTIONS[index].name, action) != 0) index++;
    if (index == count) {
        fprintf(stderr, "Error: Unknown overlay command '%s'. Use 'help' for usage information.\n", action);
        return 1;
    }

    Options opts = {0};
    int result = parseOptions(&opts, "overlay", ACTIONS[index].allowed, "", 0,
                              argv[0] ? argv + 1 : argv);
    if (result == 0 && (opts.names.count < ACTIONS[index].min || opts.names.count > ACTIONS[index].max)) {
        fprintf(stderr, "Usage: altpkg overlay %s\n", ACTIONS[index].usage);
        result = 1;
    }
    if (result == 0) result = checkOverlayNames(&opts.names);
    if (result != 0) goto done;

    if (strcmp(action, "sync") == 0) {
        result = gentooSync(&opts.names);
        goto done;
    }

    char ignored[16];
    if (!commandExists("eselect") ||
        capture(ARGS("eselect", "modules", "has", "repository"), ignored, sizeof(ignored)) != 0) {
        fprintf(stderr, "Error: 'eselect repository' not found. Install it with: "
                        "altpkg install app-eselect/eselect-repository\n");
        result = 1;
    } else if (strcmp(action, "list") == 0) {
        Args args = ARGS("eselect", "repository", "list");
        if (!opts.all) addArg(&args, "-i");
        result = opts.json ? overlayJson(args) : run(args);
    } else if (strcmp(action, "disable") == 0 || strcmp(action, "remove") == 0) {
        result = overlayDrop(action, &opts);
    } else {  // enable, add
        Args args = ARGS("eselect", "repository", action);
        addAll(&args, &opts.names);
        result = report("eselect repository", runRoot(args));
        if (result == 0) {
            // 'add' takes name, type and URI; only the name can be synced
            Args names = {0};
            size_t synced = strcmp(action, "add") == 0 ? 1 : opts.names.count;
            for (size_t i = 0; i < synced; i++) addArg(&names, opts.names.items[i]);
            result = gentooSync(&names);
            freeArgs(&names);
        }
    }

done:
    freeArgs(&opts.names);
    freeArgs(&opts.extra);
    return result;
}

/* ---------- Gentoo testing branch ---------- */

// Read a text file, at most 1 MiB. The caller frees the result, NULL if it cannot be read.
static char* readText(const char* path) {
    const size_t size = 1 << 20;
    FILE* file = fopen(path, "r");
    char* text = file ? malloc(size + 1) : NULL;
    if (text) text[fread(text, 1, size, file)] = '\0';
    if (file) fclose(file);
    return text;
}

// "category/name" without anything that has a meaning in the files of Portage
static int isPackageName(const char* name) {
    const char* slash = strchr(name, '/');
    return slash && slash != name && slash[1] != '\0' && !strchr("-.", name[0]) && !strchr("-.", slash[1]) &&
           strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+_.-/") == strlen(name) &&
           !strchr(slash + 1, '/');
}

// The files that say what Portage may use, for single packages
typedef enum { FILE_KEYWORDS, FILE_USE, PACKAGE_FILES } PackageFile;
static const char* const PACKAGE_FILE_NAMES[] = {"package.accept_keywords", "package.use"};

// The file for new entries: 'packages', if it is a directory
static int packageFilePath(PackageFile file, char* path, size_t size) {
    char name[128];
    snprintf(name, sizeof(name), "/etc/portage/%s", PACKAGE_FILE_NAMES[file]);
    if (!systemPath(path, size, name)) return 0;
    struct stat st;
    if (stat(path, &st) == 0 && !S_ISDIR(st.st_mode)) return 1;
    strcat(name, "/packages");
    return systemPath(path, size, name);
}

// Like sprintf, into a new string
static char* makeText(const char* format, ...) {
    va_list args;
    va_start(args, format);
    int length = vsnprintf(NULL, 0, format, args);
    va_end(args);
    char* text = length < 0 ? NULL : malloc((size_t)length + 1);
    if (!text) {
        fprintf(stderr, "Error: Out of memory.\n");
        exit(1);
    }
    va_start(args, format);
    vsnprintf(text, (size_t)length + 1, format, args);
    va_end(args);
    return text;
}

static void insertLine(Args* lines, size_t index, char* line) {
    addArg(lines, line);
    memmove(&lines->items[index + 1], &lines->items[index], (lines->count - 1 - index) * sizeof(*lines->items));
    lines->items[index] = line;
}

static void dropLine(Args* lines, size_t index) {
    free((char*)lines->items[index]);
    lines->count--;
    memmove(&lines->items[index], &lines->items[index + 1], (lines->count - index) * sizeof(*lines->items));
}

static int isBlank(const char* line) { return line[strspn(line, " \t")] == '\0'; }

// Return what follows the atom in its line, or NULL if the line is for something else
static const char* entryOf(const char* line, const char* atom) {
    line += strspn(line, " \t");
    size_t length = strcspn(line, " \t#");
    return length > 0 && length == strlen(atom) && strncmp(line, atom, length) == 0 ? line + length : NULL;
}

// Whether a line of the file already accepts the keyword for the package
static int acceptsKeyword(const char* line, const char* package, const char* keyword) {
    const char* rest = entryOf(line, package);
    if (!rest) return 0;
    char text[1024];
    snprintf(text, sizeof(text), "%.*s", (int)strcspn(rest, "#"), rest);
    // Without a keyword Portage takes the testing one
    return isBlank(text) || containsWord(text, keyword);
}

// The category in a heading like "## category", or NULL
static const char* headingCategory(const char* line) {
    if (strncmp(line, "## ", 3) != 0) return NULL;
    line += 3;
    size_t length = strspn(line, "abcdefghijklmnopqrstuvwxyz0123456789+_-");
    return length > 0 && isBlank(line + length) ? line : NULL;
}

// Add a line for the package below the heading "## category", in the order of the names.
// Everything else stays as it is.
static void addEntry(Args* lines, const char* package, char* line) {
    const int length = (int)strcspn(package, "/");
    size_t i = 0, place = lines->count;
    for (; i < lines->count; i++) {
        const char* category = headingCategory(lines->items[i]);
        if (!category) continue;
        int order = strncmp(category, package, (size_t)length);
        if (order == 0 && isBlank(category + length)) break;
        // Not between a heading and a comment above it
        if (order >= 0 && place == lines->count && (i == 0 || isBlank(lines->items[i - 1]))) place = i;
    }
    if (i == lines->count) {
        char* heading = makeText("## %.*s", length, package);
        if (place < lines->count) {
            insertLine(lines, place, heading);
            insertLine(lines, place + 1, line);
            insertLine(lines, place + 2, makeText(""));
            return;
        }
        if (lines->count > 0 && !isBlank(lines->items[lines->count - 1])) addArg(lines, strdup(""));
        addArg(lines, heading);
        addArg(lines, line);
        return;
    }
    size_t comment = ++i;  // start of the comments above the line
    for (; i < lines->count && !isBlank(lines->items[i]) && strncmp(lines->items[i], "##", 2) != 0; i++) {
        const char* text = lines->items[i] + strspn(lines->items[i], " \t");
        if (*text == '#') continue;
        text += strspn(text, "<>=~");
        size_t size = strcspn(text, " \t:");
        char* name = makeText("%.*s", (int)size, text);
        const int after = strcasecmp(name, package) > 0;
        free(name);
        if (after) {
            i = comment;
            break;
        }
        comment = i + 1;
    }
    insertLine(lines, i, line);
}

static int addKeyword(Args* lines, const char* package, const char* keyword) {
    for (size_t i = 0; i < lines->count; i++) {
        if (acceptsKeyword(lines->items[i], package, keyword)) return 0;
    }
    addEntry(lines, package, makeText("%s %s", package, keyword));
    return 1;
}

// Whether "flag" or "-flag" is one of the words
static int mentionsFlag(const Args* flags, const char* word, size_t length) {
    if (length > 0 && *word == '-') word++, length--;
    for (size_t i = 0; i < flags->count; i++) {
        const char* flag = flags->items[i] + (*flags->items[i] == '-');
        if (strlen(flag) == length && strncmp(flag, word, length) == 0) return 1;
    }
    return 0;
}

// " flag -other"
static char* joinFlags(const Args* flags) {
    char* text = makeText("");
    for (size_t i = 0; i < flags->count; i++) {
        char* longer = makeText("%s %s", text, flags->items[i]);
        free(text);
        text = longer;
    }
    return text;
}

// Set these flags for the package. The last line for it wins in Portage, so they go
// there and replace their opposite. The other flags stay.
static int addUseFlags(Args* lines, const char* package, const Args* flags) {
    size_t last = lines->count;
    for (size_t i = 0; i < lines->count; i++) {
        if (entryOf(lines->items[i], package)) last = i;
    }
    char* wanted = joinFlags(flags);
    if (last == lines->count) {
        addEntry(lines, package, makeText("%s%s", package, wanted));
        free(wanted);
        return 1;
    }
    const char* rest = entryOf(lines->items[last], package);
    size_t end = strcspn(rest, "#");
    char* old = makeText("%.*s", (int)end, rest);
    int missing = 0;
    for (size_t i = 0; i < flags->count; i++) missing |= !containsWord(old, flags->items[i]);
    // "-*" and groups like "VIDEO_CARDS: x" depend on the order
    if (strpbrk(old, "*:")) {
        insertLine(lines, last + 1, makeText("%s%s", package, wanted));
        missing = 1;
    } else if (missing) {
        char* line = makeText("%s", package);
        for (const char* word = old; *(word += strspn(word, " \t"));) {
            size_t length = strcspn(word, " \t");
            if (!mentionsFlag(flags, word, length)) {
                char* longer = makeText("%s %.*s", line, (int)length, word);
                free(line);
                line = longer;
            }
            word += length;
        }
        char* whole = makeText("%s%s%s%s", line, wanted, rest[end] ? " " : "", rest + end);
        free(line);
        free((char*)lines->items[last]);
        lines->items[last] = whole;
    }
    free(old);
    free(wanted);
    return missing;
}

// The flags of a line after the package, without groups like "VIDEO_CARDS: x" and comments
static size_t plainFlags(const char* text) {
    size_t length = 0;
    while (text[length] && text[length] != '#') {
        const size_t start = length + strspn(text + length, " \t"), size = strcspn(text + start, " \t#");
        if (size == 0 || text[start + size - 1] == ':') break;
        length = start + size;
    }
    return length;
}

static int removeEntry(Args* lines, const char* atom);

// Take these flags out of all lines for the package, whether they are on or off there
static int resetUseFlags(Args* lines, const char* package, const Args* flags) {
    int found = 0, kept = 0;
    for (size_t i = 0; i < lines->count; i++) {
        const char* rest = entryOf(lines->items[i], package);
        if (!rest) continue;
        const size_t end = plainFlags(rest);
        char* line = makeText("%s", package);
        for (const char* word = rest; word < rest + end;) {
            word += strspn(word, " \t");
            const size_t length = strcspn(word, " \t#");
            if (length == 0) break;
            if (mentionsFlag(flags, word, length)) {
                found = 1;
            } else {
                char* longer = makeText("%s %.*s", line, (int)length, word);
                free(line);
                line = longer;
            }
            word += length;
        }
        char* whole = makeText("%s%s", line, rest + end);
        free(line);
        const char* left = entryOf(whole, package);
        left += left ? strspn(left, " \t") : 0;
        kept |= left && *left && *left != '#';
        free((char*)lines->items[i]);
        lines->items[i] = whole;
    }
    if (found && !kept) return removeEntry(lines, package);
    for (size_t i = lines->count; found && i-- > 0;) {
        const char* rest = entryOf(lines->items[i], package);
        if (rest && !rest[strspn(rest, " \t")]) dropLine(lines, i);
    }
    return found;
}

// Cut "=category/name-1.2-r3:0::repository" into its name and version
static char* cutAtom(char* atom) {
    atom[strcspn(atom, ":")] = '\0';
    char* dash = strrchr(atom, '-');
    if (dash && dash[1] == 'r' && dash[2] && strspn(dash + 2, "0123456789") == strlen(dash + 2)) {
        *dash = '\0';
        char* version = strrchr(atom, '-');
        *dash = '-';
        dash = version;
    }
    if (!dash || !strchr("0123456789", dash[1]) || !dash[1]) return NULL;
    *dash = '\0';
    return dash + 1;
}

// Store the "category/name" of an atom. Returns 0 if it is not for a single package.
static int atomName(const char* atom, char* name, size_t size) {
    const size_t operators = strspn(atom, "<>=~");
    snprintf(name, size, "%s", atom + operators);
    name[strcspn(name, ":[")] = '\0';
    if (operators > 0) {
        size_t length = strlen(name);
        if (length > 0 && name[length - 1] == '*') name[length - 1] = '\0';  // =a/b-1*
        if (!cutAtom(name)) return 0;
    }
    return isPackageName(name);
}

// Whether the line is a heading for the atom: "## category", or "## category/name" with or
// without ":repository" from older versions
static int isHeadingOf(const char* line, const char* atom) {
    char name[512];
    if (strncmp(line, "## ", 3) != 0 || !atomName(atom, name, sizeof(name))) return 0;
    line += 3;
    size_t length = strcspn(name, "/");
    if (strncmp(line, name, length) == 0 && isBlank(line + length)) return 1;
    length = strlen(name);
    return strncmp(line, name, length) == 0 && (isBlank(line + length) || line[length] == ':');
}

// Remove all lines for exactly this atom. Their heading goes too if nothing is left
// below it. Returns 0 if there is no such line.
static int removeEntry(Args* lines, const char* atom) {
    int found = 0;
    for (size_t i = 0; i < lines->count;) {
        if (!entryOf(lines->items[i], atom)) {
            i++;
            continue;
        }
        found = 1;
        dropLine(lines, i);
        int empty = i == lines->count || isBlank(lines->items[i]) || strncmp(lines->items[i], "##", 2) == 0;
        if (!empty || i == 0 || !isHeadingOf(lines->items[i - 1], atom)) continue;
        // Something else may follow after a blank line, but before the next heading
        size_t next = i;
        while (next < lines->count && isBlank(lines->items[next])) next++;
        if (next < lines->count && strncmp(lines->items[next], "##", 2) != 0) continue;
        dropLine(lines, --i);
        if (i < lines->count && isBlank(lines->items[i])) {
            dropLine(lines, i);
        } else if (i > 0 && i == lines->count && isBlank(lines->items[i - 1])) {
            dropLine(lines, --i);
        }
    }
    return found;
}

// One of the files, while it is changed
typedef struct {
    char path[4096];
    Args lines;
    struct stat st;
    int exists;
    int changed;
    char temporary[4200], backup[4210];  // while it is saved, or empty
} OpenFile;

static int openPackageFile(PackageFile file, OpenFile* open) {
    memset(open, 0, sizeof(*open));
    if (!packageFilePath(file, open->path, sizeof(open->path))) return 1;
    char* target = realpath(open->path, NULL);  // it may be a link
    if (target) snprintf(open->path, sizeof(open->path), "%s", target);
    free(target);
    open->exists = stat(open->path, &open->st) == 0;
    char* text = open->exists ? readText(open->path) : NULL;
    if (open->exists && (!text || strlen(text) != (size_t)open->st.st_size)) {
        fprintf(stderr, "Error: Cannot read %s\n", open->path);
        free(text);
        return 1;
    }
    char* rest = text;
    for (char* line; (line = nextField(&rest, '\n'));) {
        if (rest || *line) addArg(&open->lines, strdup(line));
    }
    free(text);
    return 0;
}

// Write the lines into a new file next to the real one
static int prepareFile(OpenFile* open) {
    char directory[4096];
    snprintf(directory, sizeof(directory), "%.*s", (int)(strrchr(open->path, '/') - open->path), open->path);
    umask(022);
    mkdir(directory, 0755);  // may exist
    // Portage ignores files that start with a dot
    snprintf(open->temporary, sizeof(open->temporary), "%s/.altpkg.XXXXXX", directory);
    int fd = mkstemp(open->temporary);
    FILE* out = fd >= 0 ? fdopen(fd, "w") : NULL;
    for (size_t i = 0; out && i < open->lines.count; i++) fprintf(out, "%s\n", open->lines.items[i]);
    int failed = !out || fflush(out) != 0 || fchmod(fd, open->exists ? open->st.st_mode & 07777 : 0644) != 0 ||
                 (open->exists && fchown(fd, open->st.st_uid, open->st.st_gid) != 0);
    if (out) failed |= fclose(out) != 0;
    if (!failed) return 0;
    fprintf(stderr, "Error: Cannot write %s: %s\n", open->path, strerror(errno));
    if (fd >= 0) unlink(open->temporary);
    open->temporary[0] = '\0';
    return 1;
}

// Save all changed files, or none of them
static int savePackageFiles(OpenFile* files, int count) {
    int result = 0, saved = 0;
    for (int i = 0; i < count && result == 0; i++) {
        if (files[i].changed) result = prepareFile(&files[i]);
    }
    for (; saved < count && result == 0; saved++) {
        OpenFile* file = &files[saved];
        if (!file->changed) continue;
        // The old one stays until all others are in their place too
        snprintf(file->backup, sizeof(file->backup), "%s.old", file->temporary);
        if (!file->exists || link(file->path, file->backup) != 0) file->backup[0] = '\0';
        if (rename(file->temporary, file->path) == 0) {
            file->temporary[0] = '\0';
            continue;
        }
        fprintf(stderr, "Error: Cannot write %s: %s\n", file->path, strerror(errno));
        result = 1;
        break;
    }
    for (int i = 0; i < count; i++) {
        OpenFile* file = &files[i];
        if (file->temporary[0]) unlink(file->temporary);
        if (result != 0 && i < saved && file->changed &&
            (file->backup[0] ? rename(file->backup, file->path) : file->exists ? -1 : unlink(file->path)) != 0) {
            fprintf(stderr, "Error: %s is changed already.\n", file->path);
        } else if (file->backup[0]) {
            unlink(file->backup);
        }
    }
    return result;
}

static int isRepositoryName(const char* name) {
    return *name && *name != '-' &&
           strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == strlen(name);
}

static int isUseFlag(const char* flag) {
    flag += *flag == '-';
    return *flag && !strchr("-+_@", *flag) &&
           strspn(flag, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+_@-") == strlen(flag);
}

// Whether the line turns the flag on (1) or off (-1), or 0. Also knows "GROUP: x" for group_x.
static int flagInLine(const char* line, const char* package, const char* flag) {
    const char* rest = entryOf(line, package);
    char* group = makeText("");
    int state = 0;
    while (rest && *(rest += strspn(rest, " \t\r")) && *rest != '#') {
        const size_t length = strcspn(rest, " \t\r#");
        const int off = *rest == '-';
        char* word = makeText("%.*s", (int)length - off, rest + off);
        rest += length;
        if (!off && word[length - 1] == ':') {
            free(group);
            word[length - 1] = '\0';
            for (char* c = word; *c; c++) *c = *c >= 'A' && *c <= 'Z' ? (char)(*c - 'A' + 'a') : *c;
            group = makeText("%s_", word);
        } else {
            const size_t start = strlen(group);
            const int meant = strncmp(flag, group, start) == 0 && strcmp(flag + start, word) == 0;
            if (meant || (off && strcmp(word, "*") == 0 && strncmp(flag, group, start) == 0)) state = off ? -1 : 1;
        }
        free(word);
    }
    free(group);
    return state;
}

// What a file, or the files in a directory, say last about the flag. Portage reads them sorted
// by name. With 'after' only those that come later. The caller frees where, the file.
static void flagInFiles(const char* path, const char* after, const char* package, const char* flag, int depth,
                        int* state, char** where) {
    struct stat st;
    if (stat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        char* text = S_ISREG(st.st_mode) ? readText(path) : NULL;
        char* rest = text;
        for (char* line; (line = nextField(&rest, '\n'));) {
            const int found = flagInLine(line, package, flag);
            if (found == 0) continue;
            *state = found;
            free(*where);
            *where = makeText("%s", path);
        }
        free(text);
        return;
    }
    Args names = {0};
    DIR* dir = depth > 0 ? opendir(path) : NULL;
    for (struct dirent* entry; dir && (entry = readdir(dir));) {
        const char* name = entry->d_name;
        if (*name == '.' || name[strlen(name) - 1] == '~' || (after && strcmp(name, after) <= 0)) continue;
        addArg(&names, makeText("%s", name));
    }
    if (dir) closedir(dir);
    if (names.count > 1) qsort(names.items, names.count, sizeof(*names.items), compareTexts);
    for (size_t i = 0; i < names.count; i++) {
        char* inside = makeText("%s/%s", path, names.items[i]);
        flagInFiles(inside, NULL, package, flag, depth - 1, state, where);
        free(inside);
        free((char*)names.items[i]);
    }
    freeArgs(&names);
}

// Flags in 'packages' do nothing if a later file of package.use says the opposite. Returns 1
// after an error message if that is so for one of these, like "x -y".
static int checkLaterFiles(const char* package, const char* flags) {
    char directory[4096];
    struct stat st;
    if (!systemPath(directory, sizeof(directory), "/etc/portage/package.use") || stat(directory, &st) != 0 ||
        !S_ISDIR(st.st_mode)) {
        return 0;
    }
    int result = 0;
    char* text = makeText("%s", flags);
    char* rest = text;
    for (char* flag; (flag = nextField(&rest, ' '));) {
        if (!*flag) continue;
        const int off = *flag == '-';
        int state = 0;
        char* where = NULL;
        flagInFiles(directory, "packages", package, flag + off, 8, &state, &where);
        if (state == (off ? 1 : -1)) {
            fprintf(stderr, "Error: %s needs '%s', but %s says the opposite, and Portage reads that file last. "
                            "Change it there first. Nothing was changed.\n", package, flag, where);
            result = 1;
        }
        free(where);
    }
    free(text);
    return result;
}

static int testingKeyword(char* keyword, size_t size) {
    char arch[64];
    int result = capture(ARGS("portageq", "envvar", "ARCH"), arch, sizeof(arch));
    arch[strcspn(arch, "\n")] = '\0';
    if (result != 0 || !*arch || strspn(arch, "abcdefghijklmnopqrstuvwxyz0123456789-_") != strlen(arch)) {
        fprintf(stderr, "Error: Cannot read ARCH from the Portage configuration.\n");
        return 1;
    }
    snprintf(keyword, size, "~%s", arch);
    return 0;
}

// testing apply, use apply: run as root, also for altpkg-gui through pkexec. They never
// call sudo.
//   [--json] [--remove] [--testing] category/name[::repository]... [--use] category/name[::repository] flag...
//   [--reset] category/name flag...
// --reset takes flags out again. With --json nothing is changed: it only asks emerge to install
// the packages with these changes, and prints what that would do.
// The repository is accepted for altpkg-gui, but not written. --testing and --use select the
// file for what follows. Either everything is done or nothing.
static int tryEntries(OpenFile* files, const Args* packages);

static int applyEntries(PackageFile file, char** argv) {
    OpenFile files[PACKAGE_FILES];
    int result = openPackageFile(FILE_KEYWORDS, &files[FILE_KEYWORDS]);
    result |= openPackageFile(FILE_USE, &files[FILE_USE]);
    int removing = 0, resetting = 0, trying = 0, count = 0;
    Args packages = {0};
    char keyword[66] = "";
    for (; result == 0 && *argv; argv++) {
        if (strcmp(*argv, "--json") == 0) {
            trying = 1;
        } else if (strcmp(*argv, "--remove") == 0) {
            removing = 1;
        } else if (strcmp(*argv, "--reset") == 0) {
            file = FILE_USE;
            resetting = 1;
        } else if (strcmp(*argv, "--testing") == 0) {
            file = FILE_KEYWORDS;
        } else if (strcmp(*argv, "--use") == 0) {
            file = FILE_USE;
            resetting = 0;
        } else if (removing) {
            count++;
            files[file].changed = 1;
            if (!removeEntry(&files[file].lines, *argv)) {
                fprintf(stderr, "Error: '%s' is not in %s\n", *argv, files[file].path);
                result = 1;
            }
        } else {
            count++;
            char* name = makeText("%s", *argv);
            char* repository = strstr(name, "::");
            if (repository) {
                *repository = '\0';
                repository += 2;
            }
            Args flags = {0};
            while (file == FILE_USE && argv[1] && isUseFlag(argv[1])) addArg(&flags, *++argv);
            if (!isPackageName(name) || (repository && !isRepositoryName(repository))) {
                fprintf(stderr, "Error: '%s' is not a package like category/name.\n", name);
                result = 1;
            } else if (file == FILE_USE && flags.count == 0) {
                fprintf(stderr, "Error: No USE flags for '%s'.\n", name);
                result = 1;
            } else if (file == FILE_USE && resetting) {
                files[file].changed |= resetUseFlags(&files[file].lines, name, &flags);
            } else if (file == FILE_USE) {
                char* wanted = joinFlags(&flags);
                result = checkLaterFiles(name, wanted);
                free(wanted);
                files[file].changed |= addUseFlags(&files[file].lines, name, &flags);
            } else {
                if (!*keyword) result = testingKeyword(keyword, sizeof(keyword));
                if (result == 0) files[file].changed |= addKeyword(&files[file].lines, name, keyword);
            }
            freeArgs(&flags);
            addArg(&packages, name);
        }
    }
    if (result == 0 && count == 0) {
        fprintf(stderr, "Error: Missing argument for 'apply'.\n");
        result = 1;
    }
    if (trying && result == 0) {
        result = tryEntries(files, &packages);
    } else if (trying) {
        printf("[]\n");
    }
    for (size_t i = 0; i < packages.count; i++) free((char*)packages.items[i]);
    freeArgs(&packages);
    if (!trying && result == 0) result = savePackageFiles(files, PACKAGE_FILES);
    for (int i = 0; i < PACKAGE_FILES; i++) {
        for (size_t j = 0; j < files[i].lines.count; j++) free((char*)files[i].lines.items[j]);
        freeArgs(&files[i].lines);
    }
    return result;
}

// Run "use apply" with these arguments as root. Frees them.
static int applyAsRoot(Args arguments) {
    int result;
    if (geteuid() == 0) {
        result = applyEntries(FILE_USE, (char**)arguments.items);
    } else {
        Args args = ARGS("use", "apply");
        addAll(&args, &arguments);
        result = runSelfAsRoot(args);
    }
    freeArgs(&arguments);
    return result;
}

// What a package needs before emerge can install it
typedef struct {
    const char* name;
    const char* version;
    const char* repository;
    const char* keyword;  // to accept, or NULL
    const char* use;      // flags to set, or NULL
    int merged;           // emerge would install it
    int rebuild;          // it is installed in this version already
    int binary;
} Change;

typedef struct {
    Change* items;
    size_t count;
    Args buffers;  // the strings of the items
} ChangeList;

static void freeChanges(ChangeList* list) {
    free(list->items);
    for (size_t i = 0; i < list->buffers.count; i++) free((char*)list->buffers.items[i]);
    freeArgs(&list->buffers);
}

static const char* keepText(ChangeList* list, const char* text) {
    char* copy = makeText("%s", text);
    addArg(&list->buffers, copy);
    return copy;
}

static Change* findChange(const ChangeList* list, const char* name) {
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].name, name) == 0) return &list->items[i];
    }
    return NULL;
}

static Change* changeFor(ChangeList* list, const char* name, const char* version) {
    Change* change = findChange(list, name);
    if (change) return change;
    Change* items = realloc(list->items, (list->count + 1) * sizeof(*items));
    if (!items) {
        fprintf(stderr, "Error: Out of memory.\n");
        exit(1);
    }
    list->items = items;
    change = &items[list->count++];
    memset(change, 0, sizeof(*change));
    change->name = keepText(list, name);
    change->version = keepText(list, version);
    return change;
}

// Add flags like "x -y +z". Returns whether that changed anything, or -1 if a flag was
// wanted the other way round before.
static int needFlags(ChangeList* list, Change* change, char* flags) {
    int changed = 0;
    for (char* flag; (flag = nextField(&flags, ' '));) {
        flag += *flag == '+';
        if (!isUseFlag(flag)) continue;
        const char* use = change->use ? change->use : "";
        if (containsWord(use, flag)) continue;
        char* opposite = *flag == '-' ? makeText("%s", flag + 1) : makeText("-%s", flag);
        const int conflict = containsWord(use, opposite);
        free(opposite);
        if (conflict) return -1;
        char* all = makeText("%s%s%s", use, *use ? " " : "", flag);
        addArg(&list->buffers, all);
        change->use = all;
        changed = 1;
    }
    return changed;
}

// With --binpkg-respect-use=y in EMERGE_DEFAULT_OPTS Portage does not say which USE flags
// are missing. Returns the options without it, or NULL if it is not there.
static char* optionsForProposals(void) {
    char options[8192];
    if (capture(ARGS("portageq", "envvar", "EMERGE_DEFAULT_OPTS"), options, sizeof(options)) != 0) return NULL;
    char* kept = makeText("");
    int dropped = 0;
    for (const char* word = options; *(word += strspn(word, " \t\n"));) {
        static const char NAME[] = "--binpkg-respect-use";
        size_t length = strcspn(word, " \t\n"), size = strlen(NAME);
        const char* next = word + length;
        if (length >= size && strncmp(word, NAME, size) == 0 && (length == size || word[size] == '=')) {
            const char* value = length > size ? word + size + 1 : next + strspn(next, " \t\n");
            size_t end = strcspn(value, " \t\n");
            int yes = (end == 1 && *value == 'y') || (end == 4 && strncmp(value, "True", 4) == 0);
            int no = (end == 1 && *value == 'n') || (end == 5 && strncmp(value, "False", 5) == 0);
            if (yes || (length == size && !no)) {
                dropped = 1;
                word = length == size && yes ? value + end : next;
                continue;
            }
        }
        char* longer = makeText("%s%s%.*s", kept, *kept ? " " : "", (int)length, word);
        free(kept);
        kept = longer;
        word = next;
    }
    if (dropped) return kept;
    free(kept);
    return NULL;
}

// A package that emerge would install
typedef struct {
    const char* name;
    const char* version;
    const char* repository;  // or NULL
    const char* installed;   // the version that it replaces, or NULL
    const char* action;
    int binary;
} Merge;

// Read a line like "[ebuild   R   ~] category/name-1.2-r3:0/1::repository [1.1::gentoo] USE=..."
// and change it. Returns 0 if it is another one.
static int readMerge(Merge* merge, char* line) {
    int binary = strncmp(line, "[binary ", 8) == 0;
    char* end = strchr(line, ']');
    if (!end || (!binary && strncmp(line, "[ebuild ", 8) != 0)) return 0;
    *end++ = '\0';
    const char* marks = line + 8;
    char* atom = end + strspn(end, " ");
    char* rest = atom + strcspn(atom, " ");
    if (*rest) *rest++ = '\0';
    rest += strspn(rest, " ");
    char* repository = strstr(atom, "::");
    if (repository) {
        *repository = '\0';
        repository += 2;
    }
    atom[strcspn(atom, ":")] = '\0';
    // Binary packages also have the number of their build: name-1.2-r3-4
    char* build = binary ? strrchr(atom, '-') : NULL;
    if (build && build[1] && strspn(build + 1, "0123456789") == strlen(build + 1)) {
        char* without = makeText("%.*s", (int)(build - atom), atom);
        if (cutAtom(without)) *build = '\0';
        free(without);
    }
    char* version = cutAtom(atom);
    if (!version || !isPackageName(atom)) return 0;
    merge->name = atom;
    merge->version = version;
    merge->repository = repository && isRepositoryName(repository) ? repository : NULL;
    merge->action = strchr(marks, 'R')   ? "reinstall"
                    : strchr(marks, 'D') ? "downgrade"
                    : strchr(marks, 'U') ? "update"
                                         : "new";
    merge->installed = NULL;
    if (*rest == '[' && strchr(marks, 'U')) {
        rest[strcspn(rest, ":,]")] = '\0';
        merge->installed = orNull(rest + 1);
    }
    merge->binary = binary;
    return 1;
}

static void readMerges(ChangeList* list, const char* output) {
    char* text = makeText("%s", output);
    char* rest = text;
    for (char* line; (line = nextField(&rest, '\n'));) {
        Merge merge;
        if (!readMerge(&merge, line)) continue;
        const int rebuild = strcmp(merge.action, "reinstall") == 0;
        if (!rebuild && !findChange(list, merge.name)) continue;
        Change* change = changeFor(list, merge.name, merge.version);
        change->version = keepText(list, merge.version);
        if (merge.repository) change->repository = keepText(list, merge.repository);
        change->merged = 1;
        change->rebuild |= rebuild;
        change->binary = merge.binary;
    }
    free(text);
}

// Print the packages in the output of emerge as JSON, or none after an error. Changes the text.
static void printMerges(char* output, int failed) {
    int count = 0;
    char* rest = output;
    printf("[");
    for (char* line; !failed && (line = nextField(&rest, '\n'));) {
        Merge merge;
        if (!readMerge(&merge, line)) continue;
        printf("%s\n  {\"name\": ", count++ > 0 ? "," : "");
        printJsonString(merge.name, strlen(merge.name));
        printJsonField("version", merge.version);
        printJsonField("repository", merge.repository);
        printJsonField("action", merge.action);
        printJsonField("installed", merge.installed);
        printJsonField("source", merge.binary ? "binary" : "source");
        printf("}");
    }
    printf("%s]\n", count > 0 ? "\n" : "");
}

// install --pretend --json: everything that emerge would install, with the dependencies
static int printPlan(const Options* opts) {
    if (!opts->pretend) {
        fprintf(stderr, "Error: '--json' for 'install' only works together with '--pretend'.\n");
        return 1;
    }
    char* output;
    Args args = ARGS("emerge", "--pretend", "--verbose", "--color=n", "--nospinner");
    addSourceFlags(&args, opts->source);
    if (opts->oneshot) addArg(&args, "--oneshot");
    addAll(&args, &opts->names);
    addAll(&args, &opts->extra);
    const int result = captureAll(args, 2, &output);
    if (result != 0) fprintf(stderr, "%s\nError: emerge cannot install this.\n", output);
    printMerges(output, result);
    free(output);
    return result;
}

// Read which changes emerge proposes. Returns 1 if there are new ones, 0 if not, and -1
// after an error message if altpkg does not make them.
static int readProposals(ChangeList* list, const char* output, int use) {
    enum { NOTHING, KEYWORDS, USE, OTHERS } section = NOTHING;
    int found = 0, unwanted = 0;
    char* text = makeText("%s", output);
    char* rest = text;
    for (char* line; found >= 0 && (line = nextField(&rest, '\n'));) {
        if (strncmp(line, "The following ", 14) == 0 && strstr(line, " changes are necessary")) {
            section = strncmp(line + 14, "keyword ", 8) == 0 ? KEYWORDS
                      : strncmp(line + 14, "USE ", 4) == 0   ? USE
                                                             : OTHERS;
            if (section == OTHERS) {
                fprintf(stderr, "%s\n", line);
                unwanted = 1;
            }
            continue;
        }
        // Without a proposal: "- category/name-1.2::repository (Change USE: +flag)"
        char* hint = strncmp(line, "- ", 2) == 0 ? strstr(line, " (Change USE: ") : NULL;
        if (hint && found == 0) {
            *hint = '\0';
            hint += strlen(" (Change USE: ");
            hint[strcspn(hint, ",)")] = '\0';
            char* atom = line + 2;
            char* version = cutAtom(atom);
            if (!version || !isPackageName(atom)) continue;
            // Only the first one: the others are alternatives
            found = needFlags(list, changeFor(list, atom, version), hint) == 1;
            break;
        }
        if (section == OTHERS && *line) fprintf(stderr, "%s\n", line);
        if (!*line) section = NOTHING;
        if ((section != KEYWORDS && section != USE) || !strchr("=>", *line)) continue;
        char* atom = nextField(&line, ' ');
        atom += strspn(atom, ">=");
        char* version = cutAtom(atom);
        if (!version || !isPackageName(atom) || (section == KEYWORDS && (!line || *line != '~'))) {
            fprintf(stderr, "Error: %s has no version for this kind of computer.\n", atom);
            found = -1;
            break;
        }
        Change* change = changeFor(list, atom, version);
        if (section == USE) {
            found |= needFlags(list, change, line) == 1;
        } else if (!change->keyword) {
            change->keyword = keepText(list, nextField(&line, ' '));
            found = 1;
        }
    }
    free(text);
    if (unwanted && found >= 0) {
        fprintf(stderr, "Error: This also needs the changes above, which altpkg does not make. Nothing was changed.\n");
        return -1;
    }
    if (found > 0 && !use) {
        int missing = 0;
        for (size_t i = 0; i < list->count; i++) {
            if (!list->items[i].use) continue;
            if (missing++ == 0) fprintf(stderr, "These packages need other USE flags:\n");
            fprintf(stderr, "  %s %s\n", list->items[i].name, list->items[i].use);
        }
        if (missing > 0) {
            fprintf(stderr, "Error: 'altpkg use' also sets USE flags, 'altpkg testing' does not. Nothing was changed.\n");
            return -1;
        }
    }
    return found;
}

// Create a directory that looks like the configuration of Portage, with links to the real
// one and a file of our own in the directories for package.accept_keywords and package.use.
// Call removeTrial in any case. The name in root is empty if there is no directory.
static int createTrial(char* root, size_t size) {
    const char* temporary = getenv("TMPDIR");
    char path[4096], real[4096], link[4200];
    holdSignals();
    if (snprintf(root, size, "%s/altpkg.XXXXXX", temporary && *temporary == '/' ? temporary : "/tmp") >= (int)size ||
        !mkdtemp(root)) {
        root[0] = '\0';
        return 1;
    }
    snprintf(path, sizeof(path), "%s/etc", root);
    int failed = mkdir(path, 0700) != 0;
    snprintf(path, sizeof(path), "%s/etc/portage", root);
    failed |= mkdir(path, 0700) != 0;
    for (int file = -1; file < PACKAGE_FILES && !failed; file++) {
        char name[128] = "/etc/portage";
        if (file >= 0) {
            snprintf(name, sizeof(name), "/etc/portage/%s", PACKAGE_FILE_NAMES[file]);
            snprintf(path, sizeof(path), "%s%s", root, name);
            failed |= mkdir(path, 0700) != 0;
        }
        if (failed || !systemPath(real, sizeof(real), name)) return 1;
        struct stat st;
        if (stat(real, &st) != 0) continue;
        if (!S_ISDIR(st.st_mode)) {
            snprintf(link, sizeof(link), "%s/packages", path);
            failed |= symlink(real, link) != 0;
            continue;
        }
        DIR* dir = opendir(real);
        if (!dir) return 1;
        for (struct dirent* entry; (entry = readdir(dir));) {
            const char* item = entry->d_name;
            if (*item == '.') continue;
            if (file < 0 && (strcmp(item, PACKAGE_FILE_NAMES[0]) == 0 || strcmp(item, PACKAGE_FILE_NAMES[1]) == 0)) continue;
            char* source = makeText("%s/%s", real, item);
            // The profile may be a relative link
            char* target = realpath(source, NULL);
            if (snprintf(link, sizeof(link), "%s/%s", path, item) >= (int)sizeof(link)) failed = 1;
            failed |= symlink(target ? target : source, link) != 0;
            free(target);
            free(source);
        }
        closedir(dir);
    }
    return failed;
}

// Removes only links and our own files and directories. Ends altpkg if a signal wanted that.
static void removeTrial(const char* root) {
    static const char* const DIRECTORIES[] = {"/etc/portage/package.accept_keywords", "/etc/portage/package.use",
                                              "/etc/portage", "/etc", ""};
    for (size_t i = 0; *root && i < sizeof(DIRECTORIES) / sizeof(DIRECTORIES[0]); i++) {
        char* path = makeText("%s%s", root, DIRECTORIES[i]);
        DIR* dir = opendir(path);
        for (struct dirent* entry; dir && (entry = readdir(dir));) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
            char* item = makeText("%s/%s", path, entry->d_name);
            unlink(item);
            free(item);
        }
        if (dir) closedir(dir);
        rmdir(path);
        free(path);
    }
    restoreSignals();
    if (stopSignal) raise(stopSignal);
}

static int writeTrial(const char* root, const ChangeList* list) {
    int failed = 0;
    for (int file = 0; file < PACKAGE_FILES; file++) {
        // Portage reads the files sorted by name, and the last line wins
        char* path = makeText("%s/etc/portage/%s/zzzz-altpkg", root, PACKAGE_FILE_NAMES[file]);
        FILE* out = fopen(path, "w");
        free(path);
        for (size_t i = 0; out && i < list->count; i++) {
            const Change* change = &list->items[i];
            const char* value = file == FILE_USE ? change->use : change->keyword;
            if (value) fprintf(out, "%s %s\n", change->name, value);
        }
        failed |= !out || fclose(out) != 0;
    }
    return failed;
}

static void setOrUnset(const char* name, const char* value) {
    if (value) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
}

// Ask emerge what these packages and their dependencies need: versions of the testing
// branch and, with 'use', USE flags. Then try that with the options that an installation
// has, until emerge needs nothing more. Returns 0 on success; without any needed change
// the list is empty.
static int neededChanges(ChangeList* list, const Options* opts, int use) {
    char* output;
    Args args = ARGS("emerge", "--pretend", "--verbose", "--color=n", "--nospinner", "--autounmask=y",
                     "--autounmask-write=n", "--autounmask-backtrack=y", "--oneshot");
    addSourceFlags(&args, opts->source);
    char* options = optionsForProposals();
    if (options && opts->source != SOURCE_BIN_ONLY) {
        // Binary packages must have the wanted flags, so find out what building would need
        addArg(&args, "--usepkg=n");
        addArg(&args, "--getbinpkg=n");
    }
    addAll(&args, &opts->names);
    const char* before = getenv("EMERGE_DEFAULT_OPTS");
    char* saved = before ? makeText("%s", before) : NULL;
    if (options) setenv("EMERGE_DEFAULT_OPTS", options, 1);
    int code = captureAll(args, 2, &output);
    if (options) setOrUnset("EMERGE_DEFAULT_OPTS", saved);
    free(saved);
    int found = readProposals(list, output, use);
    if (found <= 0 && (found < 0 || code == 0 || !options)) {
        if (found == 0 && code != 0) fprintf(stderr, "%s\nError: emerge cannot install this.\n", output);
        free(output);
        free(options);
        return found < 0 || code != 0;
    }
    free(options);

    char root[2048];
    int result = createTrial(root, sizeof(root)) || writeTrial(root, list);
    if (result) fprintf(stderr, "Error: Cannot create a temporary configuration: %s\n", strerror(errno));
    before = getenv("PORTAGE_CONFIGROOT");
    saved = before ? makeText("%s", before) : NULL;
    char* configuration = makeText("%s/", root);
    // Every round finds at least one more flag
    for (int round = 0; result == 0; round++) {
        free(output);
        args = ARGS("emerge", "--pretend", "--verbose", "--color=n", "--nospinner", "--oneshot");
        addSourceFlags(&args, opts->source);
        addAll(&args, &opts->names);
        setenv("PORTAGE_CONFIGROOT", configuration, 1);
        code = captureAll(args, 2, &output);
        setOrUnset("PORTAGE_CONFIGROOT", saved);
        if (code == 0 || stopSignal) break;
        found = round < 20 ? readProposals(list, output, use) : 0;
        if (found == 0) fprintf(stderr, "%s\nError: emerge cannot install this.\n", output);
        result = found <= 0 || writeTrial(root, list);
    }
    removeTrial(root);
    free(configuration);
    free(saved);
    if (result == 0) {
        readMerges(list, output);
        // What only building would need is not needed for binary packages
        size_t count = 0;
        int needed = 0;
        for (size_t i = 0; i < list->count; i++) {
            if (!list->items[i].merged) continue;
            needed |= list->items[i].keyword || list->items[i].use;
            list->items[count++] = list->items[i];
        }
        list->count = needed ? count : 0;
        for (size_t i = 0; i < list->count; i++) {
            if (list->items[i].use) result |= checkLaterFiles(list->items[i].name, list->items[i].use);
        }
    }
    free(output);
    return result;
}

// Read a file of an installed package
static char* readInstalled(const char* category, const char* package, const char* file) {
    char path[4096];
    char* inside = makeText("/var/db/pkg/%s/%s/%s", category, package, file);
    char* text = NULL;
    if (systemPath(path, sizeof(path), inside) && access(path, R_OK) == 0) captureAll(ARGS("cat", path), 0, &text);
    free(inside);
    return text;
}

// Ask emerge to install the packages with the changed files, in a temporary configuration
static int tryEntries(OpenFile* files, const Args* packages) {
    char root[2048];
    int result = createTrial(root, sizeof(root));
    for (int file = 0; result == 0 && file < PACKAGE_FILES; file++) {
        if (!files[file].changed) continue;
        // Replaces the link to the real file
        OpenFile trial = files[file];
        trial.exists = 0;
        snprintf(trial.path, sizeof(trial.path), "%s/etc/portage/%s/packages", root, PACKAGE_FILE_NAMES[file]);
        result = savePackageFiles(&trial, 1);
    }
    if (result != 0) {
        fprintf(stderr, "Error: Cannot create a temporary configuration.\n");
        printf("[]\n");
        removeTrial(root);
        return 1;
    }
    const char* before = getenv("PORTAGE_CONFIGROOT");
    char* saved = before ? makeText("%s", before) : NULL;
    char* configuration = makeText("%s/", root);
    char* output;
    Args args = ARGS("emerge", "--pretend", "--verbose", "--color=n", "--nospinner", "--binpkg-respect-use=y", "--oneshot");
    for (size_t i = 0; i < packages->count; i++) {
        int known = 0;
        for (size_t j = 0; j < i; j++) known |= strcmp(packages->items[i], packages->items[j]) == 0;
        if (!known) addArg(&args, packages->items[i]);
    }
    setenv("PORTAGE_CONFIGROOT", configuration, 1);
    result = captureAll(args, 2, &output);
    setOrUnset("PORTAGE_CONFIGROOT", saved);
    removeTrial(root);
    if (result != 0) fprintf(stderr, "%s\nError: emerge cannot install this.\n", output);
    printMerges(output, result);
    free(output);
    free(configuration);
    free(saved);
    return result;
}

// The text between two places in XML without tags, on a single line
static char* xmlText(const char* text, const char* end) {
    static const char* const entities[][2] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
    char* result = makeText("%.*s", (int)(end - text), text);
    char* out = result;
    for (const char* in = result; *in;) {
        if (*in == '<') {
            in += strcspn(in, ">");
            in += *in == '>';
        } else if (strchr(" \t\r\n", *in)) {
            in += strspn(in, " \t\r\n");
            if (out > result && out[-1] != ' ') *out++ = ' ';
        } else {
            size_t entity = 0;
            while (entity < 5 && strncmp(in, entities[entity][0], strlen(entities[entity][0])) != 0) entity++;
            const char c = entity < 5 ? *entities[entity][1] : *in;
            in += entity < 5 ? strlen(entities[entity][0]) : 1;
            *out++ = c;
        }
    }
    while (out > result && out[-1] == ' ') out--;
    *out = '\0';
    return result;
}

// What metadata.xml says about a flag: <flag name="x">Text with <pkg>a/b</pkg></flag>
static char* localDescription(const char* xml, const char* flag) {
    char* start = makeText("<flag name=\"%s\"", flag);
    const char* text = xml ? strstr(xml, start) : NULL;
    free(start);
    const char* end = text ? strstr(text, "</flag>") : NULL;
    text = text ? strchr(text, '>') : NULL;
    return text && end && text < end ? xmlText(text + 1, end) : NULL;
}

// What a file like use.desc says, with lines like "flag - Text"
static char* globalDescription(const char* repository, const char* file, const char* flag) {
    char path[4096];
    char* name = makeText("/var/db/repos/%s/profiles/%s", repository, file);
    char* text = systemPath(path, sizeof(path), name) ? readText(path) : NULL;
    char *rest = text, *result = NULL;
    const size_t length = strlen(flag);
    for (char* line; !result && rest && (line = nextField(&rest, '\n'));) {
        if (strncmp(line, flag, length) == 0 && strncmp(line + length, " - ", 3) == 0) result = makeText("%s", line + length + 3);
    }
    free(text);
    free(name);
    return result;
}

// Read USE or IUSE of the installed version, or else of any other one
static char* installedFlags(const char* name, const char* version, const char* file) {
    char directory[4096];
    char* category = makeText("%.*s", (int)strcspn(name, "/"), name);
    char* exact = makeText("%s-%s", strchr(name, '/') + 1, version);
    char* text = readInstalled(category, exact, file);
    char* below = makeText("/var/db/pkg/%s", category);
    DIR* dir = !text && systemPath(directory, sizeof(directory), below) ? opendir(directory) : NULL;
    for (struct dirent* entry; dir && !text && (entry = readdir(dir));) {
        char* installed = makeText("%s/%s", category, entry->d_name);
        if (entry->d_name[0] != '-' && cutAtom(installed) && strcmp(installed, name) == 0) {
            text = readInstalled(category, entry->d_name, file);
        }
        free(installed);
    }
    if (dir) closedir(dir);
    free(below);
    free(exact);
    free(category);
    return text;
}

// Whether the flag is on (1) or off (-1) in the lines for the package, or not there
static int ownFlag(const Args* lines, const char* package, const char* flag) {
    int state = 0;
    for (size_t i = 0; i < lines->count; i++) {
        const char* rest = entryOf(lines->items[i], package);
        if (!rest) continue;
        char* words = makeText("%.*s", (int)plainFlags(rest), rest);
        char* off = makeText("-%s", flag);
        if (containsWord(words, flag)) state = 1;
        if (containsWord(words, off)) state = -1;
        free(off);
        free(words);
    }
    return state;
}

// IUSE has the defaults of an ebuild in front, like "+flag"
static int hasFlag(const char* words, const char* flag) {
    char *on = makeText("+%s", flag), *off = makeText("-%s", flag);
    const int found = containsWord(words, flag) || containsWord(words, on) || containsWord(words, off);
    free(on);
    free(off);
    return found;
}

// use flags: all USE flags of a package as emerge would use them now
static int useFlags(const char* package, int json) {
    char* output;
    // Without dependencies, so that it is fast and works for every package that is not masked
    int result = captureAll(ARGS("emerge", "--pretend", "--verbose", "--color=n", "--nospinner", "--nodeps", "--oneshot",
                                 "--usepkg=n", "--getbinpkg=n", package), 2, &output);
    char* copy = makeText("%s", output);
    char *line = NULL, *rest = copy, *name = NULL;
    Merge merge = {0};
    for (char* next; result == 0 && (next = nextField(&rest, '\n'));) {
        const size_t offset = (size_t)(next - copy);
        if (!readMerge(&merge, next)) continue;
        line = output + offset;
        name = makeText("%s", merge.name);
        line[strcspn(line, "\n")] = '\0';
        break;
    }
    if (!line) {
        fprintf(stderr, "%s\nError: emerge does not tell the USE flags of '%s'.\n", output, package);
        if (json) printf("[]\n");
        free(copy);
        free(output);
        return result != 0 ? result : 1;
    }
    const char* repository = merge.repository ? merge.repository : "gentoo";
    OpenFile file;
    if (openPackageFile(FILE_USE, &file) != 0) file.lines.count = 0;
    char path[4096];
    char* inside = makeText("/var/db/repos/%s/%s/metadata.xml", repository, name);
    char* xml = systemPath(path, sizeof(path), inside) ? readText(path) : NULL;
    free(inside);
    char *use = installedFlags(name, merge.version, "USE"), *all = installedFlags(name, merge.version, "IUSE");
    for (char* p = use; p && (p = strchr(p, '\n'));) *p = ' ';
    for (char* p = all; p && (p = strchr(p, '\n'));) *p = ' ';

    // USE="a -b (-c) d* -e%" VIDEO_CARDS="x": in parentheses what the profile has fixed, and
    // with other marks what is different from the installed version
    int count = 0;
    if (json) printf("[");
    for (char* group = line; (group = strstr(group, "=\"" ));) {
        char *values = group + 2, *end = strchr(values, '"'), *start = group;
        while (start > line && (start[-1] == '_' || (start[-1] >= 'A' && start[-1] <= 'Z') || (start[-1] >= '0' && start[-1] <= '9'))) start--;
        if (!end) break;
        char* variable = makeText("%.*s", (int)(group - start), start);
        for (char* p = variable; *p; p++) *p += *p >= 'A' && *p <= 'Z' ? 'a' - 'A' : 0;
        *end = '\0';
        group = end + 1;
        for (char* word; (word = strtok(values, " "));) {
            values = NULL;
            const int fixed = *word == '(';
            word += strspn(word, "({");
            const int off = *word == '-';
            word += off;
            word[strcspn(word, ")}*%")] = '\0';
            const int plain = strcmp(variable, "use") == 0;
            char* flag = plain ? makeText("%s", word) : makeText("%s_%s", variable, word);
            if (!isUseFlag(flag)) {
                free(flag);
                continue;
            }
            char* description = localDescription(xml, flag);
            char* list = plain ? makeText("use.desc") : makeText("desc/%s.desc", variable);
            if (!description) description = globalDescription(repository, list, word);
            if (!description && strcmp(repository, "gentoo") != 0) description = globalDescription("gentoo", list, word);
            free(list);
            const int own = ownFlag(&file.lines, name, flag);
            const int known = all && hasFlag(all, flag);
            if (json) {
                printf("%s\n  {\"flag\": ", count > 0 ? "," : "");
                printJsonString(flag, strlen(flag));
                printf(", \"enabled\": %s, \"fixed\": %s, \"installed\": %s", off ? "false" : "true", fixed ? "true" : "false",
                       !known ? "null" : containsWord(use ? use : "", flag) ? "true" : "false");
                printJsonField("set", own > 0 ? "on" : own < 0 ? "off" : NULL);
                printJsonField("description", description);
                printf("}");
            } else {
                printf("%c %-24s %s%s%s\n", off ? '-' : '+', flag, fixed ? "(fixed by the profile) " : "",
                       own ? "(set in package.use) " : "", description ? description : "");
            }
            count++;
            free(description);
            free(flag);
        }
        free(variable);
    }
    if (json) {
        printf("%s]\n", count > 0 ? "\n" : "");
    } else if (count == 0) {
        printf("%s has no USE flags.\n", name);
    }
    for (size_t i = 0; i < file.lines.count; i++) free((char*)file.lines.items[i]);
    freeArgs(&file.lines);
    free(use);
    free(all);
    free(xml);
    free(name);
    free(copy);
    free(output);
    return 0;
}

static int flagsCommand(char** argv) {
    Options opts = {0};
    int result = parseOptions(&opts, "use flags", "j", "", 0, argv);
    if (result == 0 && opts.names.count != 1) {
        fprintf(stderr, "Error: 'use flags' needs a single package.\n");
        result = 1;
    }
    if (result == 0) result = useFlags(opts.names.items[0], opts.json);
    freeArgs(&opts.names);
    freeArgs(&opts.extra);
    return result;
}

// Whether the package of the atom is installed, in any version, slot and from any
// repository. Returns -1 if the atom is not for a single package.
static int isAtomInstalled(const char* atom) {
    char name[512], path[1024], directory[4096];
    if (!atomName(atom, name, sizeof(name))) return -1;
    char* package = strchr(name, '/');
    *package++ = '\0';
    snprintf(path, sizeof(path), "/var/db/pkg/%s", name);
    DIR* dir = systemPath(directory, sizeof(directory), path) ? opendir(directory) : NULL;
    int found = 0;
    for (struct dirent* entry; dir && !found && (entry = readdir(dir));) {
        char installed[512];
        snprintf(installed, sizeof(installed), "%s", entry->d_name);
        found = entry->d_name[0] != '-' && cutAtom(installed) && strcmp(installed, package) == 0;
    }
    if (dir) closedir(dir);
    return found;
}

// Cut the next entry of the text into its atom and value. Returns 0 at the end.
static int nextEntry(char** rest, char** atom, char** value) {
    for (char* line; (line = nextField(rest, '\n'));) {
        line[strcspn(line, "#\r")] = '\0';
        line += strspn(line, " \t");
        size_t length = strcspn(line, " \t");
        if (length == 0) continue;
        *atom = line;
        *value = line + length;
        if (**value) *(*value)++ = '\0';
        *value += strspn(*value, " \t");
        for (size_t end = strlen(*value); end > 0 && strchr(" \t", (*value)[end - 1]);) (*value)[--end] = '\0';
        return 1;
    }
    return 0;
}

// testing list, use list: what is in the file now
static int listEntries(PackageFile file, int json) {
    char path[4096];
    if (!packageFilePath(file, path, sizeof(path))) return 1;
    char* text = readText(path);
    if (!text && errno != ENOENT) {
        fprintf(stderr, "Error: Cannot read %s: %s\n", path, strerror(errno));
        return 1;
    }
    int count = 0;
    char *rest = text, *atom, *value;
    if (json) printf("[");
    while (nextEntry(&rest, &atom, &value)) {
        const int installed = isAtomInstalled(atom);
        if (!json) {
            printf("%s%s%s%s\n", atom, *value ? " " : "", value, installed == 0 ? "  (not installed)" : "");
            count++;
            continue;
        }
        const char* category = atom + strspn(atom, "<>=~");
        printf("%s\n  {\"name\": ", count++ > 0 ? "," : "");
        printJsonString(atom, strlen(atom));
        printJsonField(file == FILE_USE ? "use" : "keyword", orNull(value));
        printf(", \"group\": ");
        if (installed < 0) {
            printf("null");
        } else {
            printJsonString(category, strcspn(category, "/"));
        }
        printf(", \"installed\": %s}", installed < 0 ? "null" : installed ? "true" : "false");
    }
    if (json) {
        printf("%s]\n", count > 0 ? "\n" : "");
    } else if (count == 0) {
        printf("Nothing in %s\n", path);
    }
    free(text);
    return 0;
}

// testing and use with list, remove or apply. Anything else is a package.
static int entriesCommand(PackageFile file, const char* action, char** argv) {
    if (strcmp(action, "apply") == 0) return applyEntries(file, argv);
    if (strcmp(action, "flags") == 0) return flagsCommand(argv);
    const char* command = file == FILE_USE ? "use" : "testing";
    const int list = strcmp(action, "list") == 0;
    Options opts = {0};
    int result = parseOptions(&opts, command, list ? "j" : "", "", 0, argv);
    if (result == 0 && list && opts.names.count > 0) {
        fprintf(stderr, "Error: Unexpected argument '%s' for '%s list'.\n", opts.names.items[0], command);
        result = 1;
    } else if (result == 0 && !list && opts.names.count == 0) {
        fprintf(stderr, "Error: Missing argument for '%s remove'.\n", command);
        result = 1;
    } else if (result == 0 && list) {
        result = listEntries(file, opts.json);
    } else if (result == 0) {
        Args args = ARGS("--remove", file == FILE_USE ? "--use" : "--testing");
        addAll(&args, &opts.names);
        result = applyAsRoot(args);
        if (result == 0) printf("Removed. Nothing was uninstalled.\n");
    }
    freeArgs(&opts.names);
    freeArgs(&opts.extra);
    return result;
}

// Whether the user may have meant the package of the atom with this argument
static int namesPackage(const char* argument, const char* atom) {
    char name[512], wanted[512];
    if (!atomName(atom, name, sizeof(name))) return 0;
    const size_t operators = strspn(argument, "<>=~");
    snprintf(wanted, sizeof(wanted), "%s", argument + operators);
    if (operators > 0 && !cutAtom(wanted)) return 0;
    wanted[strcspn(wanted, ":[")] = '\0';
    return strcmp(wanted, strchr(wanted, '/') ? name : strchr(name, '/') + 1) == 0;
}

// After these packages were removed: offer to remove their entries too
static void offerCleanup(const Options* opts) {
    if (opts->pretend || opts->yes) return;
    Args args = ARGS("--remove");
    char* texts[PACKAGE_FILES] = {0};
    for (int file = 0; file < PACKAGE_FILES; file++) {
        char path[4096];
        if (!packageFilePath(file, path, sizeof(path)) || !(texts[file] = readText(path))) continue;
        int first = 1;
        char *rest = texts[file], *atom, *value;
        while (nextEntry(&rest, &atom, &value)) {
            int meant = 0, known = 0;
            for (size_t i = 0; i < opts->names.count; i++) meant |= namesPackage(opts->names.items[i], atom);
            if (!meant || isAtomInstalled(atom) != 0) continue;
            if (args.count == 1) printf("\nThese entries for what you removed are still there:\n");
            if (first) {
                printf("\n%s:\n", path);
                addArg(&args, file == FILE_USE ? "--use" : "--testing");
            }
            printf("  %s %s\n", atom, value);
            for (size_t i = args.count; i-- > 0 && args.items[i][0] != '-';) known |= strcmp(args.items[i], atom) == 0;
            if (!known) addArg(&args, atom);
            first = 0;
        }
    }
    if (args.count > 1 && confirm("Remove these entries too?")) {
        if (applyAsRoot(args) == 0) printf("Removed.\n");
    } else {
        if (args.count > 1) printf("They stay.\n");
        freeArgs(&args);
    }
    for (int file = 0; file < PACKAGE_FILES; file++) free(texts[file]);
}

static void printChanges(const ChangeList* list) {
    char path[4096];
    int count = 0;
    for (size_t i = 0; i < list->count; i++) {
        const Change* change = &list->items[i];
        if (!change->keyword) continue;
        if (count++ == 0) {
            if (!packageFilePath(FILE_KEYWORDS, path, sizeof(path))) path[0] = '\0';
            printf("These need the testing branch and would be added to %s:\n\n", path);
        }
        printf("  %s %s  (now %s)\n", change->name, change->keyword, change->version);
    }
    if (count > 0) printf("\nThis also accepts all later testing versions of them.\n");
    const int accepted = count > 0;
    count = 0;
    for (size_t i = 0; i < list->count; i++) {
        const Change* change = &list->items[i];
        if (!change->use) continue;
        if (count++ == 0) {
            if (!packageFilePath(FILE_USE, path, sizeof(path))) path[0] = '\0';
            printf("%sThese need other USE flags, which would be set in %s:\n\n", accepted ? "\n" : "", path);
        }
        printf("  %s %s\n", change->name, change->use);
    }
    count = 0;
    for (size_t i = 0; i < list->count; i++) {
        const Change* change = &list->items[i];
        if (!change->rebuild) continue;
        if (count++ == 0) printf("\nThese are already installed and would be installed again:\n\n");
        printf("  %s-%s  (%s)\n", change->name, change->version, change->binary ? "binary package" : "built from source");
    }
}

// testing and use with packages. Only 'use' also changes USE flags.
static int gentooNeeds(const Options* opts, int use) {
    ChangeList list = {0};
    int result = neededChanges(&list, opts, use);
    if (opts->json) {
        int count = 0;
        printf("[");
        for (size_t i = 0; result == 0 && i < list.count; i++) {
            const Change* change = &list.items[i];
            if (!use && !change->keyword) continue;
            printf("%s\n  {\"name\": ", count++ > 0 ? "," : "");
            printJsonString(change->name, strlen(change->name));
            printJsonField("version", change->version);
            if (use) printJsonField("repository", change->repository);
            printJsonField("keyword", change->keyword);
            if (use) {
                printJsonField("use", change->use);
                printf(", \"rebuild\": %s", change->rebuild ? "true" : "false");
                printJsonField("source", change->binary ? "binary" : "source");
            }
            printf("}");
        }
        printf("%s]\n", count > 0 ? "\n" : "");
    } else if (result == 0 && list.count == 0) {
        printf(use ? "Nothing to add: no other USE flags or testing versions are needed.\n"
                   : "Nothing to add: no testing versions are needed.\n");
    } else if (result == 0) {
        printChanges(&list);
        if (!opts->pretend && (opts->yes || confirm("Add them?"))) {
            Args args = {0}, buffers = {0};
            for (size_t i = 0; i < list.count; i++) {
                const Change* change = &list.items[i];
                char* atom = makeText("%s%s%s", change->name, change->repository ? "::" : "",
                                      change->repository ? change->repository : "");
                addArg(&buffers, atom);
                if (change->keyword) {
                    addArg(&args, "--testing");
                    addArg(&args, atom);
                }
                if (!change->use) continue;
                addArg(&args, "--use");
                addArg(&args, atom);
                char* flags = makeText("%s", change->use);
                addArg(&buffers, flags);
                for (char* flag; (flag = nextField(&flags, ' '));) {
                    if (*flag) addArg(&args, flag);
                }
            }
            result = applyAsRoot(args);
            for (size_t i = 0; i < buffers.count; i++) free((char*)buffers.items[i]);
            freeArgs(&buffers);
            if (result == 0) {
                printf("Added. Install with: altpkg install");
                for (size_t i = 0; i < opts->names.count; i++) printf(" %s", opts->names.items[i]);
                printf("\n");
            }
        } else if (!opts->pretend) {
            printf("Nothing was changed.\n");
            result = 1;
        }
    }
    freeChanges(&list);
    return result;
}

/* ---------- Gentoo news ---------- */

static const char* const NEWS_DIRECTORY = "/var/lib/gentoo/news";

typedef struct {
    const char* name;
    const char* repository;
    int unread;
} NewsItem;

static int compareNews(const void* a, const void* b) {
    return strcmp(((const NewsItem*)b)->name, ((const NewsItem*)a)->name);  // newest first
}

// The text of a news item in the language of the user, or in English
static char* readNews(const char* directory, const char* name) {
    const char* language = getenv("LC_ALL");
    if (!language || !*language) language = getenv("LANG");
    if (!language) language = "";
    int longer = (int)strcspn(language, ".@"), shorter = (int)strcspn(language, "_.@");
    const struct { const char* text; int length; } tries[] = {{language, longer}, {language, shorter}, {"en", 2}};
    for (size_t i = 0; i < 3; i++) {
        char file[4096], path[8192];
        int length = snprintf(file, sizeof(file), "%s/metadata/news/%s/%s.%.*s.txt", directory, name, name,
                              tries[i].length, tries[i].text);
        if (memchr(tries[i].text, '/', (size_t)tries[i].length) || length >= (int)sizeof(file)) continue;
        if (!systemPath(path, sizeof(path), file)) continue;
        char* text = readText(path);
        if (text) return text;
    }
    return NULL;
}

// Directory of a repository in the output of 'portageq repositories_configuration',
// cut to one string per line. NULL if it is not there.
static const char* repositoryDirectory(const Args* lines, const char* name) {
    int found = 0;
    for (size_t i = 0; i < lines->count; i++) {
        const char* line = lines->items[i];
        size_t length = strlen(name);
        if (line[0] == '[') found = strncmp(line + 1, name, length) == 0 && strcmp(line + 1 + length, "]") == 0;
        if (found && strncmp(line, "location = ", 11) == 0) return line + 11;
    }
    return NULL;
}

static void printNews(const NewsItem* item, char* text, int first) {
    const char *title = NULL, *author = NULL, *date = NULL;
    for (char* line; (line = nextField(&text, '\n')) && *line;) {
        char* value = strchr(line, ':');
        if (!value) continue;
        *value++ = '\0';
        value += strspn(value, " \t");
        if (strcmp(line, "Title") == 0 && !title) title = value;
        if (strcmp(line, "Author") == 0 && !author) author = value;
        if (strcmp(line, "Posted") == 0 && !date) date = value;
    }
    printf("%s\n  {\"id\": ", first ? "" : ",");
    printJsonString(item->name, strlen(item->name));
    printJsonField("repository", item->repository);
    printf(", \"unread\": %s", item->unread ? "true" : "false");
    printJsonField("title", title ? title : item->name);
    printJsonField("author", author);
    printJsonField("date", date);
    printJsonField("text", text ? text : "");
    printf("}");
}

// Portage decides after a sync which news matter on this system, and keeps their names
// in news-<repository>.unread. eselect moves them to news-<repository>.read.
static int newsJson(void) {
    char directory[4096], path[8192];
    if (!systemPath(directory, sizeof(directory), NEWS_DIRECTORY)) return 1;
    NewsItem* items = NULL;
    size_t count = 0;
    Args buffers = {0}, lines = {0};
    DIR* dir = opendir(directory);
    for (struct dirent* entry; dir && (entry = readdir(dir));) {
        char* end = strrchr(entry->d_name, '.');
        if (strncmp(entry->d_name, "news-", 5) != 0 || !end) continue;
        int unread = strcmp(end, ".unread") == 0;
        if (!unread && strcmp(end, ".read") != 0) continue;
        snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
        char *text = readText(path), *repository = strdup(entry->d_name + 5);
        if (!text || !repository) {
            free(text);
            free(repository);
            continue;
        }
        *strrchr(repository, '.') = '\0';
        addArg(&buffers, text);
        addArg(&buffers, repository);
        for (char* line; (line = nextField(&text, '\n'));) {
            if (!*line || strchr(line, '/')) continue;
            NewsItem* bigger = realloc(items, (count + 1) * sizeof(*items));
            if (!bigger) break;
            items = bigger;
            items[count++] = (NewsItem){line, repository, unread};
        }
    }
    if (dir) closedir(dir);

    int result = 1, printed = 0;
    if (count > 0) {
        char* text;
        if (captureAll(ARGS("portageq", "repositories_configuration", "/"), 1, &text) != 0) {
            fprintf(stderr, "Error: Cannot read the list of repositories.\n");
        }
        addArg(&buffers, text);
        for (char* line; (line = nextField(&text, '\n'));) addArg(&lines, line);
        qsort(items, count, sizeof(*items), compareNews);
    }
    printf("[");
    for (size_t i = 0; i < count; i++) {
        const char* repository = repositoryDirectory(&lines, items[i].repository);
        char* text = repository ? readNews(repository, items[i].name) : NULL;
        if (!text) continue;  // deleted, as it is too old
        printNews(&items[i], text, printed++ == 0);
        free(text);
        result = 0;
    }
    printf("%s]\n", printed > 0 ? "\n" : "");
    for (size_t i = 0; i < buffers.count; i++) free((char*)buffers.items[i]);
    freeArgs(&buffers);
    freeArgs(&lines);
    free(items);
    return result;
}

static int newsCommand(char** argv) {
    const char* action = argv[0] && argv[0][0] != '-' ? *argv++ : "list";
    int list = strcmp(action, "list") == 0, mark = strcmp(action, "mark") == 0;
    if (!list && !mark && strcmp(action, "read") != 0) {
        fprintf(stderr, "Error: Unknown news command '%s'. Use 'help' for usage information.\n", action);
        return 1;
    }
    Options opts = {0};
    int result = parseOptions(&opts, "news", list ? "j" : "", "", 0, argv);
    if (result == 0 && list && opts.names.count > 0) {
        fprintf(stderr, "Error: Unexpected argument '%s' for 'news list'.\n", opts.names.items[0]);
        result = 1;
    }
    if (result == 0 && list && opts.json) {
        result = newsJson();
    } else if (result == 0 && requireTool("eselect", "app-admin/eselect") != 0) {
        result = 1;
    } else if (result == 0 && list) {
        result = run(ARGS("eselect", "news", "list"));
    } else if (result == 0) {
        Args args = ARGS("eselect", "news", "read");
        if (mark) addArg(&args, "--quiet");
        if (opts.names.count == 0) addArg(&args, "new");
        addAll(&args, &opts.names);
        // Both change the lists, which members of the group portage may do
        char path[4096];
        int allowed = systemPath(path, sizeof(path), NEWS_DIRECTORY) && access(path, W_OK) == 0;
        result = report("eselect news", allowed ? run(args) : runRoot(args));
    }
    freeArgs(&opts.names);
    freeArgs(&opts.extra);
    return result;
}

/* ---------- Gentoo security ---------- */

// The text of the first element with this name, NULL if there is none
static char* xmlElement(const char* xml, const char* name) {
    char *open = makeText("<%s", name), *close = makeText("</%s>", name);
    const size_t length = strlen(open);
    const char* text = xml;
    while (text && (text = strstr(text, open)) && !strchr("> \t\n", text[length])) text += length;
    const char* end = text ? strstr(text, close) : NULL;
    text = end ? strchr(text, '>') : NULL;
    free(open);
    free(close);
    return text && text < end ? xmlText(text + 1, end) : NULL;
}

// How bad it is, from <impact type="high">
static char* adviceSeverity(const char* xml) {
    const char* text = xml ? strstr(xml, "<impact type=\"") : NULL;
    if (!text) return NULL;
    text += strlen("<impact type=\"");
    return makeText("%.*s", (int)strcspn(text, "\""), text);
}

// Security advisories (GLSA) of Gentoo for the installed packages. glsa-check prints for each:
//   Checking GLSA 202612-02
//   >>> Updates that will be performed:
//        sys-apps/portage-3.0.84 (vulnerable: sys-apps/portage-3.0.80)
//   >>> No upgrade path exists for these packages:
//        a/b-1, c/d-2
static int gentooSecurity(const Options* opts) {
    if (requireTool("glsa-check", "sys-apps/portage") != 0) return 1;
    char *output, *repositories = NULL;
    // --emergelike: the newest version with the fix, like in an update
    int result = captureAll(ARGS("glsa-check", "--nocolor", "--emergelike", "--pretend", "affected"), 1, &output);
    if (result != 0) {
        fprintf(stderr, "Error: glsa-check failed. This shows why: glsa-check --list affected\n");
        if (opts->json) printf("[]\n");
        free(output);
        return result;
    }
    Args lines = {0};
    int count = 0, packages = 0;
    if (opts->json) printf("[");
    char* rest = output;
    for (char* line; (line = nextField(&rest, '\n'));) {
        static const char header[] = "Checking GLSA ";
        if (strncmp(line, header, strlen(header)) == 0) {
            const char* id = line + strlen(header);
            if (!repositories) {
                captureAll(ARGS("portageq", "repositories_configuration", "/"), 1, &repositories);
                char* text = repositories;
                for (char* next; (next = nextField(&text, '\n'));) addArg(&lines, next);
            }
            const char* directory = repositoryDirectory(&lines, "gentoo");
            char path[4096];
            char* file = makeText("%s/metadata/glsa/glsa-%s.xml", directory ? directory : "/var/db/repos/gentoo", id);
            char* xml = systemPath(path, sizeof(path), file) ? readText(path) : NULL;
            char *title = xmlElement(xml, "title"), *severity = adviceSeverity(xml), *date = xmlElement(xml, "announced");
            if (opts->json) {
                static const char* const texts[] = {"synopsis", "impact", "workaround"};
                printf("%s\n  {\"id\": ", count == 0 ? "" : "]},");
                printJsonString(id, strlen(id));
                printJsonField("title", title);
                printJsonField("severity", severity);
                printJsonField("date", date);
                for (size_t i = 0; i < 3; i++) {
                    char* text = xmlElement(xml, texts[i]);
                    printJsonField(texts[i], text);
                    free(text);
                }
                printf(", \"packages\": [");
            } else {
                printf("%sGLSA %s: %s (%s, %s)\n", count > 0 ? "\n" : "", id, title ? title : "no description",
                       severity ? severity : "unknown severity", date ? date : "unknown date");
            }
            free(date);
            free(severity);
            free(title);
            free(xml);
            free(file);
            count++;
            packages = 0;
        } else if (count > 0 && strncmp(line, "     ", 5) == 0) {
            char *vulnerable = line + 5, *fixed = NULL;
            char* middle = strstr(line, " (vulnerable: ");
            if (middle) {
                *middle = '\0';
                fixed = cutAtom(vulnerable);
                vulnerable = middle + strlen(" (vulnerable: ");
                vulnerable[strcspn(vulnerable, ")")] = '\0';
            }
            for (char* name; (name = nextField(&vulnerable, ','));) {
                name += strspn(name, " ");
                const char* version = cutAtom(name);
                if (!version) continue;
                if (opts->json) {
                    printf("%s{\"name\": ", packages++ > 0 ? ", " : "");
                    printJsonString(name, strlen(name));
                    printJsonField("version", version);
                    printJsonField("fixed", fixed);
                    printf("}");
                } else if (fixed) {
                    printf("  %s %s, fixed in %s\n", name, version, fixed);
                } else {
                    printf("  %s %s, no version with a fix can be installed\n", name, version);
                }
            }
        }
    }
    if (opts->json) {
        printf("%s]\n", count > 0 ? "]}\n" : "");
    } else if (count == 0) {
        printf("No security advisory of Gentoo is about the installed versions.\n");
    }
    freeArgs(&lines);
    free(repositories);
    free(output);
    return 0;
}

/* ---------- Gentoo history ---------- */

// An installation or removal from emerge.log
typedef struct {
    char* name;
    char* version;
    char* replaced;      // the version it replaces, or NULL
    const char* action;  // NULL while it is not finished
    long long started;   // -1 if the log does not know
    long long finished;
    int binary;
    int merging;  // it is being installed, so the old version goes away now
} Event;

typedef struct {
    Event* items;
    size_t count, capacity;
} EventList;

static void freeEvent(Event* event) {
    free(event->name);
    free(event->version);
    free(event->replaced);
}

// Order of two versions of Gentoo: -1, 0 or 1
static int compareVersions(const char* a, const char* b) {
    static const char* const suffixes[] = {"_alpha", "_beta", "_pre", "_rc", "", "_p"};
    while (*a || *b) {
        const int digits = strchr("0123456789", *a) && *a && strchr("0123456789", *b) && *b;
        if (digits) {
            a += strspn(a, "0");
            b += strspn(b, "0");
            const size_t left = strspn(a, "0123456789"), right = strspn(b, "0123456789");
            const int order = left != right ? (left < right ? -1 : 1) : strncmp(a, b, left);
            if (order != 0) return order < 0 ? -1 : 1;
            a += left;
            b += right;
        } else if (*a == '_' || *b == '_') {
            int ranks[2] = {4, 4};
            for (int i = 0; i < 6; i++) {
                const size_t length = strlen(suffixes[i]);
                // "_pre" also starts with "_p", but comes first
                if (ranks[0] == 4 && length > 0 && strncmp(a, suffixes[i], length) == 0) ranks[0] = i;
                if (ranks[1] == 4 && length > 0 && strncmp(b, suffixes[i], length) == 0) ranks[1] = i;
            }
            if (ranks[0] != ranks[1]) return ranks[0] < ranks[1] ? -1 : 1;
            if (ranks[0] == 4) return strcmp(a, b) < 0 ? -1 : 1;  // not a version
            a += strlen(suffixes[ranks[0]]);
            b += strlen(suffixes[ranks[1]]);
        } else if (*a == *b) {
            a++;
            b++;
        } else if (*a == '-' || *b == '-') {  // the revision, which the other one does not have
            return *a == '\0' || (*b != '\0' && *a == '-') ? -1 : 1;
        } else {
            return *a == '\0' || (*b != '\0' && *a < *b) ? -1 : 1;
        }
    }
    return 0;
}

// Add the "category/name-version" at the start of the text. NULL if there is none.
static Event* addEvent(EventList* list, const char* text, long long started) {
    char* name = makeText("%.*s", (int)strcspn(text, " :)"), text);
    const char* version = cutAtom(name);
    if (!version || !isPackageName(name)) {
        free(name);
        return NULL;
    }
    if (list->count == list->capacity) {
        list->capacity = list->capacity ? list->capacity * 2 : 256;
        Event* bigger = realloc(list->items, list->capacity * sizeof(*bigger));
        if (!bigger) {
            fprintf(stderr, "Error: Out of memory.\n");
            exit(1);
        }
        list->items = bigger;
    }
    Event* event = &list->items[list->count++];
    *event = (Event){name, makeText("%s", version), NULL, NULL, started, -1, 0, 0};
    return event;
}

static void dropEvent(EventList* list, Event* event) {
    freeEvent(event);
    const size_t index = (size_t)(event - list->items);
    memmove(event, event + 1, (--list->count - index) * sizeof(*event));
}

// The package in the running installations. Without version: any that is being installed.
static Event* findRunning(EventList* running, const Event* wanted, int version) {
    for (size_t i = running->count; i-- > 0;) {
        Event* event = &running->items[i];
        if (strcmp(event->name, wanted->name) != 0) continue;
        if (version ? strcmp(event->version, wanted->version) == 0 : event->merging) return event;
    }
    return NULL;
}

// Read the log of emerge. It has lines like these, mixed if several packages are built at once:
//   1767280000:  >>> emerge (1 of 2) category/name-2 to /
//   1767280001:  === (1 of 2) Merging Binary (category/name-2::/path)      only binary packages
//   1767280009:  === (1 of 2) Merging (category/name-2::/path)             only if compiled
//   1767280010:  >>> unmerge success: category/name-1
//   1767280011:  ::: completed emerge (1 of 2) category/name-2 to /
static void readHistory(EventList* done, char* text) {
    EventList running = {0};
    for (char* line; (line = nextField(&text, '\n'));) {
        char* rest;
        const long long when = strtoll(line, &rest, 10);
        if (rest == line || *rest != ':') continue;
        rest += 1 + strspn(rest + 1, " ");
        const int start = strncmp(rest, ">>> emerge (", 12) == 0, end = strncmp(rest, "::: completed emerge (", 22) == 0;
        const int step = strncmp(rest, "=== (", 5) == 0;
        if (strncmp(rest, ">>> unmerge success: ", 21) == 0) {
            Event* event = addEvent(done, rest + 21, -1);
            if (!event) continue;
            Event* by = findRunning(&running, event, 0);
            if (by) {
                free(by->replaced);
                by->replaced = makeText("%s", event->version);
                dropEvent(done, event);
            } else {
                event->finished = when;
                event->action = "remove";
            }
            continue;
        }
        if ((!start && !end && !step) || !(rest = strstr(rest, ") "))) continue;
        rest += 2;
        int binary = 0;
        if (step) {
            binary = strncmp(rest, "Merging Binary (", 16) == 0;
            if (!binary && strncmp(rest, "Merging (", 9) != 0) continue;
            rest += binary ? 16 : 9;
        }
        EventList one = {0};
        Event* event = addEvent(&one, rest, start ? when : -1);
        Event* known = event ? findRunning(&running, event, 1) : NULL;
        if (known && start) {  // that one has failed
            dropEvent(&running, known);
            known = NULL;
        }
        if (known && step) {
            known->merging = 1;
            known->binary |= binary;
            if (binary) known->started = when;  // before that it was waiting for others
        } else if (event && !step) {
            Event* target = addEvent(start ? &running : done, rest, when);
            if (end) {
                target->started = known ? known->started : -1;
                target->finished = when;
                target->binary = known ? known->binary : 0;
                target->replaced = known ? known->replaced : NULL;
                const int order = target->replaced ? compareVersions(target->version, target->replaced) : 0;
                target->action = !target->replaced ? "new" : order > 0 ? "update" : order < 0 ? "downgrade" : "reinstall";
                if (known) {
                    known->replaced = NULL;
                    dropEvent(&running, known);
                }
            }
        }
        if (event) freeEvent(event);
        free(one.items);
    }
    for (size_t i = 0; i < running.count; i++) freeEvent(&running.items[i]);
    free(running.items);
}

// Store the log of emerge. Portage lets only root and its own group read it.
static int readEmergeLog(char** text, int json) {
    char path[4096], directory[4000];
    *text = NULL;
    if (!systemPath(path, sizeof(path), "/var/log/emerge.log")) return 1;
    if (access(path, F_OK) != 0 && capture(ARGS("portageq", "envvar", "EMERGE_LOG_DIR"), directory, sizeof(directory)) == 0 &&
        directory[0] == '/') {
        directory[strcspn(directory, "\n")] = '\0';
        snprintf(path, sizeof(path), "%s/emerge.log", directory);
    }
    if (access(path, R_OK) == 0) return captureAll(ARGS("cat", path), 0, text);
    if (errno != EACCES) {
        fprintf(stderr, "Error: Cannot read %s: %s\n", path, strerror(errno));
        return 1;
    }
    if (json) {
        fprintf(stderr, "Error: Only root and members of the group portage may read %s\n", path);
        return 1;
    }
    return captureRoot(ARGS("cat", path), text);
}

static void printDuration(long long seconds) {
    if (seconds >= 3600) {
        printf("%lldh %lldm", seconds / 3600, seconds % 3600 / 60);
    } else if (seconds >= 60) {
        printf("%lldm %llds", seconds / 60, seconds % 60);
    } else {
        printf("%llds", seconds);
    }
}

static void printEvent(const Event* event) {
    char date[32] = "?";
    const time_t when = (time_t)event->finished;
    struct tm local;
    if (localtime_r(&when, &local)) strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local);
    printf("%s  %-9s  %s ", date, event->action, event->name);
    if (event->replaced && strcmp(event->replaced, event->version) != 0) printf("%s -> ", event->replaced);
    printf("%s", event->version);
    if (strcmp(event->action, "remove") != 0 && event->started >= 0) {
        printf("  (%s, ", event->binary ? "binary" : "source");
        printDuration(event->finished - event->started);
        printf(")");
    }
    printf("\n");
}

static void printEventJson(const Event* event, int first) {
    const int removed = strcmp(event->action, "remove") == 0;
    printf("%s\n  {\"name\": ", first ? "" : ",");
    printJsonString(event->name, strlen(event->name));
    printJsonField("version", event->version);
    printJsonField("action", event->action);
    printJsonField("replaced", event->replaced);
    printJsonField("source", removed || event->started < 0 ? NULL : event->binary ? "binary" : "source");
    printf(", \"time\": %lld, \"seconds\": ", event->finished);
    if (removed || event->started < 0) {
        printf("null}");
    } else {
        printf("%lld}", event->finished - event->started);
    }
}

// history: what was installed and removed, and how long it took
static int gentooHistory(const Options* opts) {
    const size_t limit = 50;
    char* text;
    const char* wanted = opts->names.count > 0 ? opts->names.items[0] : NULL;
    int result = readEmergeLog(&text, opts->json);
    EventList list = {0};
    if (result == 0) readHistory(&list, text);
    free(text);

    size_t kept = 0;
    long long total = 0, builds = 0;
    int same = 1;
    for (size_t i = 0; i < list.count; i++) {
        Event* event = &list.items[i];
        event->finished = event->finished < event->started ? event->started : event->finished;  // the clock was changed
        // With a category only this package, else every one with the text in its name
        const int match = !wanted || (strchr(wanted, '/') ? strcmp(event->name, wanted) == 0
                                                          : strstr(strchr(event->name, '/') + 1, wanted) != NULL);
        if (!match) {
            freeEvent(event);
            continue;
        }
        if (strcmp(event->action, "remove") != 0 && event->started >= 0 && !event->binary) {
            total += event->finished - event->started;
            builds++;
        }
        list.items[kept++] = *event;
        same &= strcmp(list.items[0].name, event->name) == 0;
    }
    list.count = kept;

    const size_t first = opts->all || kept <= limit ? 0 : kept - limit;
    if (opts->json) {  // the newest first
        printf("[");
        for (size_t i = kept; i-- > first;) printEventJson(&list.items[i], i == kept - 1);
        printf("%s]\n", kept > 0 ? "\n" : "");
    } else {
        for (size_t i = first; i < kept; i++) printEvent(&list.items[i]);
        if (result == 0 && kept == 0) printf("No matches found\n");
        if (wanted && same && builds > 0) {
            printf("\nCompiled %lld time%s, on average in ", builds, builds == 1 ? "" : "s");
            printDuration(total / builds);
            printf("\n");
        }
        if (first > 0) printf("\nThese are the newest %zu of %zu. All of them: altpkg history -a\n", limit, kept);
    }
    for (size_t i = 0; i < list.count; i++) freeEvent(&list.items[i]);
    free(list.items);
    return result != 0 ? result : kept > 0 ? 0 : 1;
}

/* ---------- Gentoo package contents ---------- */

// The path in a line of CONTENTS, or NULL for a directory:
//   obj /usr/bin/a b 0123456789abcdef0123456789abcdef 1700000000
//   sym /usr/lib/a -> b 1700000000
static char* contentsPath(char* line) {
    const int file = strncmp(line, "obj ", 4) == 0, link = strncmp(line, "sym ", 4) == 0;
    if (!file && !link) return strncmp(line, "fif ", 4) == 0 || strncmp(line, "dev ", 4) == 0 ? line + 4 : NULL;
    char* end = link ? strstr(line, " -> ") : NULL;
    if (end) *end = '\0';
    for (int i = 0; file && i < 2; i++) {
        if ((end = strrchr(line + 4, ' '))) *end = '\0';
    }
    return line + 4;
}

// files --json: the files of each installed version, without directories
static int filesJson(const char* name) {
    char directory[4096];
    char* category = makeText("%.*s", (int)strcspn(name, "/"), name);
    char* below = makeText("/var/db/pkg/%s", category);
    DIR* dir = systemPath(directory, sizeof(directory), below) ? opendir(directory) : NULL;
    int count = 0;
    printf("[");
    for (struct dirent* entry; dir && (entry = readdir(dir));) {
        char* installed = makeText("%s/%s", category, entry->d_name);
        const char* version = entry->d_name[0] == '-' ? NULL : cutAtom(installed);
        char* text = version && strcmp(installed, name) == 0 ? readInstalled(category, entry->d_name, "CONTENTS") : NULL;
        if (text) {
            char* size = readInstalled(category, entry->d_name, "SIZE");
            printf("%s\n  {\"name\": ", count++ > 0 ? "," : "");
            printJsonString(name, strlen(name));
            printJsonField("version", version);
            printf(", \"size\": %lld, \"files\": [", size ? strtoll(size, NULL, 10) : 0);
            int files = 0;
            char* rest = text;
            for (char* line; (line = nextField(&rest, '\n'));) {
                const char* path = contentsPath(line);
                if (!path) continue;
                if (files++ > 0) printf(", ");
                printJsonString(path, strlen(path));
            }
            printf("]}");
            free(size);
        }
        free(text);
        free(installed);
    }
    printf("%s]\n", count > 0 ? "\n" : "");
    if (dir) closedir(dir);
    free(below);
    free(category);
    return count > 0 ? 0 : 1;
}

// depends --json: the installed packages that need this one
static int dependsJson(const char* name) {
    char* output = NULL;
    int count = 0, result = requireTool("equery", "app-portage/gentoolkit");
    if (result == 0) result = captureAll(ARGS("equery", "--quiet", "--no-color", "depends", name), 0, &output);
    printf("[");
    char* rest = output;
    for (char* line; rest && (line = nextField(&rest, '\n'));) {
        const char* version = cutAtom(line);
        if (!version || !isPackageName(line)) continue;
        printf("%s\n  {\"name\": ", count++ > 0 ? "," : "");
        printJsonString(line, strlen(line));
        printJsonField("version", version);
        printf("}");
    }
    printf("%s]\n", count > 0 ? "\n" : "");
    free(output);
    return count > 0 ? 0 : result != 0 ? result : 1;
}

static int contentsJson(CommandId id, const Options* opts) {
    const char* name = opts->names.items[0];
    if (opts->names.count > 1 || !isPackageName(name)) {
        fprintf(stderr, "Error: '--json' needs a single package like category/name here.\n");
        printf("[]\n");
        return 1;
    }
    return id == CMD_FILES ? filesJson(name) : dependsJson(name);
}

/* ---------- Gentoo logs ---------- */

static const char* const LOG_LEVELS[][2] = {
    {"ERROR: ", "error"}, {"WARN: ", "warning"}, {"LOG: ", "log"}, {"INFO: ", "info"}, {"QA: ", "qa"},
};
#define LOG_LEVEL_COUNT (sizeof(LOG_LEVELS) / sizeof(LOG_LEVELS[0]))

// The index of the level if the line is a heading like "WARN: postinst", or -1. The text of
// a message can have lines that only look like one.
static int messageLevel(const char* line) {
    for (size_t i = 0; i < LOG_LEVEL_COUNT; i++) {
        const size_t length = strlen(LOG_LEVELS[i][0]);
        if (strncmp(line, LOG_LEVELS[i][0], length) != 0) continue;
        return strchr(line + length, ' ') == NULL &&
               containsWord("pretend setup unpack prepare configure compile test install preinst postinst prerm "
                            "postrm config info nofetch other", line + length) ? (int)i : -1;
    }
    return -1;
}

// Print the messages of one package, which are everything up to the next heading ">>> Messages"
static void printMessages(const char* name, const char* version, const char* date, char* text, int json, int first) {
    if (json) {
        printf("%s\n  {\"name\": ", first ? "" : ",");
        printJsonString(name, strlen(name));
        printJsonField("version", version);
        printJsonField("time", date);
        printf(", \"messages\": [");
    } else {
        printf("%s%s  %s %s\n", first ? "" : "\n", date, name, version);
    }
    int count = 0;
    for (char* line = text; line && *line;) {
        char* end = line + strcspn(line, "\n");
        char* next = *end ? end + 1 : end;
        *end = '\0';
        const int level = messageLevel(line);
        if (level < 0) {
            line = next;
            continue;
        }
        const char* phase = line + strlen(LOG_LEVELS[level][0]);
        char* body = next;
        for (line = body; *line;) {  // find its end
            char* stop = line + strcspn(line, "\n");
            const char saved = *stop;
            *stop = '\0';
            const int heading = messageLevel(line) >= 0;
            *stop = saved;
            if (heading) break;
            line = saved ? stop + 1 : stop;
        }
        size_t length = (size_t)(line - body);
        while (length > 0 && strchr("\n ", body[length - 1])) length--;
        if (json) {
            printf("%s\n    {\"level\": \"%s\"", count++ > 0 ? "," : "", LOG_LEVELS[level][1]);
            printJsonField("phase", phase);
            printf(", \"text\": ");
            printJsonString(body, length);
            printf("}");
            continue;
        }
        printf("  %s (%s)\n", LOG_LEVELS[level][1], phase);
        for (size_t at = 0; at < length;) {
            const size_t size = strcspn(body + at, "\n");
            printf("    %.*s\n", (int)(size < length - at ? size : length - at), body + at);
            at += size + 1;
        }
    }
    if (json) printf("]}");
}

// The messages of ebuilds, which Portage collects in a file
static int logMessages(const Options* opts) {
    const size_t limit = 50;
    const char* wanted = opts->names.count > 0 ? opts->names.items[0] : NULL;
    char path[4096], directory[4000];
    if (!systemPath(path, sizeof(path), "/var/log/portage/elog/summary.log")) return 1;
    if (access(path, F_OK) != 0 && capture(ARGS("portageq", "envvar", "PORTAGE_LOGDIR"), directory, sizeof(directory)) == 0 &&
        directory[0] == '/') {
        directory[strcspn(directory, "\n")] = '\0';
        snprintf(path, sizeof(path), "%s/elog/summary.log", directory);
    }
    char* text = NULL;
    int result = 0;
    if (access(path, R_OK) == 0) {
        result = captureAll(ARGS("cat", path), 0, &text);
    } else if (errno == EACCES) {
        if (opts->json) {
            fprintf(stderr, "Error: Only root may read %s\n", path);
            result = 1;
        } else {
            result = captureRoot(ARGS("cat", path), &text);
        }
    } else if (errno != ENOENT) {
        fprintf(stderr, "Error: Cannot read %s: %s\n", path, strerror(errno));
        result = 1;
    }

    // ">>> Messages generated by process 1 on 2026-12-31 14:31:27 CET for package a/b-1:"
    Args blocks = {0};  // name, version, date and text of each
    Args names = {0};
    static const char start[] = ">>> Messages generated by process ";
    for (char* at = result == 0 ? text : NULL; at && (at = strstr(at, start));) {
        char* line = at;
        at += strlen(start);
        if (line != text && line[-1] != '\n') continue;
        char *end = strchr(line, '\n'), *date = strstr(line, " on "), *package = strstr(line, " for package ");
        if (!end || !date || !package || date > end || package > end) continue;
        if (line != text) line[-1] = '\0';  // the end of the one before
        *end = '\0';
        at = end + 1;
        char* name = makeText("%s", package + strlen(" for package "));
        date += 4;
        date[strcspn(date, " ") == 10 && strlen(date) > 16 ? 16 : 0] = '\0';
        char* version = cutAtom(name);
        const int match = version && isPackageName(name) &&
                          (!wanted || (strchr(wanted, '/') ? strcmp(name, wanted) == 0
                                                           : strstr(strchr(name, '/') + 1, wanted) != NULL));
        if (!match) {
            free(name);
            continue;
        }
        addArg(&names, name);
        addArg(&blocks, name);
        addArg(&blocks, version);
        addArg(&blocks, date);
        addArg(&blocks, at);
    }
    const size_t count = names.count, first = opts->all || count <= limit ? 0 : count - limit;
    if (opts->json) printf("[");
    for (size_t i = first; i < count; i++) {
        const char** block = blocks.items + 4 * (opts->json ? count - 1 - (i - first) : i);  // JSON: the newest first
        printMessages(block[0], block[1], block[2], (char*)block[3], opts->json, i == first);
    }
    if (opts->json) {
        printf("%s]\n", count > 0 ? "\n" : "");
    } else if (result == 0 && count == 0) {
        printf("No messages found\n");
    } else if (first > 0) {
        printf("\nThese are the newest %zu of %zu. All of them: altpkg logs -a\n", limit, count);
    }
    for (size_t i = 0; i < count; i++) free((char*)names.items[i]);
    freeArgs(&names);
    freeArgs(&blocks);
    free(text);
    return result != 0 ? result : count > 0 ? 0 : 1;
}

// The log of a build that failed or was interrupted
typedef struct {
    char* name;
    char* version;
    char* text;  // at most the last part
    long long size, time;
} BuildLog;

// Open something in a directory, but no link: the user portage can write there
static int openInside(int directory, const char* name, int flags) {
    return openat(directory, name, flags | O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
}

// Read <directory>/temp/build.log. Returns 0 on success, and -1 if it is not allowed.
static int readBuildLog(BuildLog* log, int directory, long long most) {
    int temp = openInside(directory, "temp", O_DIRECTORY);
    int file = temp < 0 ? -1 : openInside(temp, "build.log", 0);
    const int denied = (temp < 0 || file < 0) && errno == EACCES;
    struct stat st;
    int result = denied ? -1 : 1;
    if (file >= 0 && fstat(file, &st) == 0 && S_ISREG(st.st_mode)) {
        const long long skipped = most > 0 && st.st_size > most ? st.st_size - most : 0;
        const size_t size = (size_t)(st.st_size - skipped);
        log->text = malloc(size + 1);
        size_t used = 0;
        ssize_t got;
        if (log->text && lseek(file, skipped, SEEK_SET) >= 0) {
            while (used < size && (got = read(file, log->text + used, size - used)) > 0) used += (size_t)got;
            log->text[used] = '\0';
            for (char* p = log->text; (p = memchr(p, '\0', used - (size_t)(p - log->text)));) *p = ' ';
            if (skipped > 0) {  // start with a whole line
                const char* line = strchr(log->text, '\n');
                if (line) memmove(log->text, line + 1, strlen(line + 1) + 1);
            }
            log->size = st.st_size;
            log->time = st.st_mtime;
            result = 0;
        }
    }
    if (file >= 0) close(file);
    if (temp >= 0) close(temp);
    return result;
}

static int compareBuildLogs(const void* a, const void* b) {
    const long long left = ((const BuildLog*)a)->time, right = ((const BuildLog*)b)->time;
    return left < right ? -1 : left > right;
}

// Find the logs below the build directory of Portage, only of one package if it is given.
// Returns 0, or -1 if something there may not be read.
static int findBuildLogs(BuildLog** logs, size_t* count, const char* root, const char* wanted, long long most) {
    int result = 0;
    DIR* top = opendir(root);
    if (!top) return errno == EACCES ? -1 : 0;
    for (struct dirent* category; (category = readdir(top));) {
        if (category->d_name[0] == '.') continue;
        int inner = openInside(dirfd(top), category->d_name, O_DIRECTORY);
        DIR* packages = inner < 0 ? NULL : fdopendir(inner);
        if (!packages) {
            if (errno == EACCES) result = -1;
            if (inner >= 0) close(inner);
            continue;
        }
        for (struct dirent* package; (package = readdir(packages));) {
            if (package->d_name[0] == '.') continue;
            BuildLog log = {0};
            log.name = makeText("%s/%s", category->d_name, package->d_name);
            const int match = !wanted || strcmp(log.name, wanted) == 0;
            char* version = cutAtom(log.name);
            int directory = match && version && isPackageName(log.name) ? openInside(dirfd(packages), package->d_name, O_DIRECTORY) : -1;
            int got = directory >= 0 ? readBuildLog(&log, directory, most) : match && version && errno == EACCES ? -1 : 1;
            if (directory >= 0) close(directory);
            if (got < 0) result = -1;
            BuildLog* bigger = got == 0 ? realloc(*logs, (*count + 1) * sizeof(**logs)) : NULL;
            if (!bigger) {
                free(log.name);
                free(log.text);
                continue;
            }
            log.version = version;
            *logs = bigger;
            (*logs)[(*count)++] = log;
        }
        closedir(packages);
    }
    closedir(top);
    if (*count > 1) qsort(*logs, *count, sizeof(**logs), compareBuildLogs);
    return result;
}

// Whether the ebuild has reported an error: "ERROR: category/name-1::repository failed (compile phase):"
static int hasFailed(const char* text) {
    while ((text = strstr(text, "ERROR: "))) {
        const char* failed = strstr(text, " failed (");
        if (failed && failed < text + strcspn(text, "\n")) return 1;
        text += 7;
    }
    return 0;
}

// logs builds: what is left of builds that did not finish. logs show: the log of one of them.
static int buildLogs(const Options* opts, const char* wanted) {
    char directory[4000], root[4096];
    if (portageDir("PORTAGE_TMPDIR", directory, sizeof(directory)) != 0) return 1;
    snprintf(root, sizeof(root), "%s/portage", directory);
    BuildLog* logs = NULL;
    size_t count = 0;
    int result = findBuildLogs(&logs, &count, root, wanted, wanted ? 0 : 512 * 1024);
    const int again = result < 0 && geteuid() != 0 && !opts->json;
    if (result < 0 && !again) fprintf(stderr, "Error: Only root may read the logs in %s\n", root);
    if (wanted && !again) {
        if (count > 0) {
            fputs(logs[0].text, stdout);
        } else if (result == 0) {
            fprintf(stderr, "Error: No log of '%s' in %s. Use the category and the version, as in: altpkg logs builds\n", wanted, root);
        }
    } else if (!again) {
        if (opts->json) printf("[");
        for (size_t i = 0; i < count; i++) {
            const BuildLog* log = &logs[opts->json ? count - 1 - i : i];  // JSON: the newest first
            const int failed = hasFailed(log->text);
            if (opts->json) {
                printf("%s\n  {\"name\": ", i > 0 ? "," : "");
                printJsonString(log->name, strlen(log->name));
                printJsonField("version", log->version);
                printf(", \"time\": %lld, \"failed\": %s, \"size\": %lld", log->time, failed ? "true" : "false", log->size);
                printJsonField("log", log->text);
                printf("}");
            } else {
                char date[32] = "?";
                const time_t when = (time_t)log->time;
                struct tm local;
                if (localtime_r(&when, &local)) strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local);
                printf("%s  %-12s  %s-%s\n", date, failed ? "failed" : "not finished", log->name, log->version);
            }
        }
        if (opts->json) {
            printf("%s]\n", count > 0 ? "\n" : "");
        } else if (result == 0 && count == 0) {
            printf("No logs of failed builds in %s\n", root);
        }
    }
    for (size_t i = 0; i < count; i++) {
        free(logs[i].name);
        free(logs[i].text);
    }
    free(logs);
    if (again) return runSelfAsRoot(wanted ? ARGS("logs", "show", wanted) : ARGS("logs", "builds"));
    return result < 0 || count == 0;
}

static int gentooLogs(const Options* opts) {
    const char* action = opts->names.count > 0 ? opts->names.items[0] : "";
    const int builds = strcmp(action, "builds") == 0, show = strcmp(action, "show") == 0;
    if (opts->names.count != (show ? 2 : opts->names.count > 0 ? 1 : 0)) {
        fprintf(stderr, "Error: Use 'logs [package]', 'logs builds' or 'logs show <category/name-version>'.\n");
        return 1;
    }
    if ((builds || show) && (opts->all || (show && opts->json))) {
        fprintf(stderr, "Error: '%s' does not work with 'logs %s'.\n", opts->all ? "-a" : "-j", action);
        return 1;
    }
    return builds || show ? buildLogs(opts, show ? opts->names.items[1] : NULL) : logMessages(opts);
}

/* ---------- Debian and Arch ---------- */

// Put text between prefix and suffix, escaping regex characters if asked to.
// The caller frees the result.
static char* wrapPattern(const char* prefix, const char* text, const char* suffix, int escape) {
    char* result = malloc(strlen(prefix) + 2 * strlen(text) + strlen(suffix) + 1);
    if (!result) {
        fprintf(stderr, "Error: Out of memory.\n");
        exit(1);
    }
    strcpy(result, prefix);
    char* out = result + strlen(prefix);
    for (; *text; text++) {
        if (escape && strchr("\\.[]*^$+?(){}|", *text)) *out++ = '\\';
        *out++ = *text;
    }
    strcpy(out, suffix);
    return result;
}

static int runNames(Args args, const Options* opts) {
    addAll(&args, &opts->names);
    return run(args);
}

/* ---------- Debian ---------- */

// Simulation works without root
static int runApt(Args args, const Options* opts) {
    if (opts->pretend) addArg(&args, "--simulate");
    if (opts->yes) addArg(&args, "-y");
    if (opts->oneshot) addArg(&args, "--mark-auto");
    addAll(&args, &opts->names);
    addAll(&args, &opts->extra);
    return opts->pretend ? run(args) : runRoot(args);
}

static int debianPurge(const Options* opts) {
    if (opts->names.count == 0) return runApt(ARGS("apt", "autoremove", "--purge"), opts);
    return runApt(ARGS("apt", "purge", "--autoremove"), opts);
}

static int debianClean(const Options* opts) {
    if (opts->pretend) return run(ARGS("apt-get", "clean", "--simulate"));
    return runRoot(ARGS("apt-get", "clean"));
}

static int debianSearch(const Options* opts) {
    const char* text = opts->names.items[0];

    Args args, probe = {0};
    char* pattern;
    if (opts->installed) {
        pattern = opts->exact ? wrapPattern("", text, "", 0) : wrapPattern("*", text, "*", 0);
        args = ARGS("apt", "list", "--installed", pattern);
    } else if (opts->exact) {
        pattern = wrapPattern("^", text, "$", 1);
        args = ARGS("apt-cache", "search", "--names-only", pattern);
    } else {
        pattern = wrapPattern("", text, "", 0);
        args = ARGS("apt-cache", "search", pattern);
    }

    // apt exits with 0 and says nothing if there are no matches. Every match has
    // a " - " or "/" in it, unlike the "Listing..." header of apt list.
    char output[4096];
    addAll(&probe, &args);
    int result = capture(probe, output, sizeof(output));
    if (result == 0 && !strstr(output, opts->installed ? "/" : " - ")) {
        printf("No matches found\n");
        freeArgs(&args);
        result = 1;
    } else {
        result = run(args);
    }
    free(pattern);
    return result;
}

// Installed packages, all or only those that match a shell pattern
static int debianInstalled(PackageList* list, const char* pattern) {
    Args args = ARGS("dpkg-query", "-W", "-f",
                     "${db:Status-Status}\\t${Package}\\t${Version}\\t${Homepage}\\t${Section}\\t"
                     "${binary:Summary}\\n");
    if (pattern) addArg(&args, pattern);
    int result;
    char* text = captureFor(list, args, &result);
    for (char* line; (line = nextField(&text, '\n'));) {
        if (strcmp(nextField(&line, '\t'), "installed") != 0 || !line) continue;
        const char* name = nextField(&line, '\t');
        const char* version = nextField(&line, '\t');
        // The same package for several architectures is listed in a row
        if (list->count > 0 && strcmp(list->items[list->count - 1].name, name) == 0) continue;
        Package* package = addPackage(list, name);
        package->installed = version;
        package->homepage = orNull(nextField(&line, '\t'));
        const char* section = orNull(nextField(&line, '\t'));
        if (section) package->category = debianCategory(section);
        package->description = orNull(line);
    }
    return result;
}

// What apt would install for these names
static int debianAvailable(PackageList* list, const Args* names) {
    const size_t few = 200;
    int result = 0, code;
    Args rest = {0};
    if (names->count > few) {
        // 'apt-cache show' gets very slow with many names, so read everything at
        // once. Only packages that are in no repository are missing there.
        PackageList all = {0};
        parseBlocks(&all, captureFor(list, ARGS("apt-cache", "dumpavail"), &code), 0);
        sortPackages(&all);
        for (size_t i = 0; i < names->count; i++) {
            const Package* found = findPackage(&all, names->items[i]);
            if (found) {
                *addPackage(list, found->name) = *found;
            } else {
                addArg(&rest, names->items[i]);
            }
        }
        freePackages(&all);
    } else {
        addAll(&rest, names);
    }
    for (size_t i = 0; i < rest.count;) {
        Args args = ARGS("apt-cache", "show", "--no-all-versions");
        for (size_t end = i + few; i < end && i < rest.count; i++) addArg(&args, rest.items[i]);
        char* text = captureFor(list, args, &code);
        parseBlocks(list, text, 0);
        if (code != 0) result = code;
    }
    freeArgs(&rest);
    return result;
}

static int debianCategoryCommand(const Options* opts) {
    const Category* category = findCategory(opts->names.items[0]);
    if (!category) return 1;
    PackageList list = {0}, installed = {0};
    int result;
    parseBlocks(&list, captureFor(&list, ARGS("apt-cache", "dumpavail"), &result), 0);
    debianInstalled(&installed, NULL);
    sortPackages(&list);
    sortPackages(&installed);
    for (size_t i = 0; i < list.count; i++) {
        const Package* found = findPackage(&installed, list.items[i].name);
        if (found) list.items[i].installed = found->installed;
    }
    result = printCategory(&list, category->name, opts->json, result);
    freePackages(&installed);
    return result;
}

// search, info and list as JSON
static int debianJson(CommandId id, const Options* opts) {
    PackageList list = {0}, other = {0};
    Args names = {0};
    char* pattern = NULL;
    int result;

    if (id == CMD_LIST || opts->installed) {
        if (id == CMD_SEARCH) {
            pattern = opts->exact ? wrapPattern("", opts->names.items[0], "", 0)
                                  : wrapPattern("*", opts->names.items[0], "*", 0);
        }
        result = debianInstalled(&list, pattern);
        for (size_t i = 0; i < list.count; i++) addArg(&names, list.items[i].name);
        debianAvailable(&other, &names);
        sortPackages(&other);
        for (size_t i = 0; i < list.count; i++) {
            const Package* found = findPackage(&other, list.items[i].name);
            if (found) list.items[i].available = found->available;
        }
        if (opts->upgradable) {
            size_t kept = 0;
            for (size_t i = 0; i < list.count; i++) {
                const Package* package = &list.items[i];
                if (package->available && strcmp(package->available, package->installed) != 0) {
                    list.items[kept++] = *package;
                }
            }
            list.count = kept;
        }
    } else {
        if (id == CMD_SEARCH) {
            Args args = ARGS("apt-cache", "search");
            if (opts->exact) addArg(&args, "--names-only");
            pattern = opts->exact ? wrapPattern("^", opts->names.items[0], "$", 1)
                                  : wrapPattern("", opts->names.items[0], "", 0);
            addArg(&args, pattern);
            char* text = captureFor(&other, args, &result);
            for (char* line; (line = nextField(&text, '\n'));) {
                if (strchr(line, ' ')) addArg(&names, nextField(&line, ' '));
            }
        } else {
            result = 0;
            addAll(&names, &opts->names);
        }
        int code = debianAvailable(&list, &names);
        if (result == 0) result = code;
        debianInstalled(&other, NULL);
        sortPackages(&other);
        for (size_t i = 0; i < list.count; i++) {
            const Package* found = findPackage(&other, list.items[i].name);
            if (found) list.items[i].installed = found->installed;
        }
    }
    result = printJson(&list, result);
    freePackages(&other);
    freeArgs(&names);
    free(pattern);
    return result;
}

// With merged /usr the same file may be recorded as /bin/x or /usr/bin/x
static int debianOwner(const char* file) {
    char* other = NULL;
    if (strncmp(file, "/usr/", 5) == 0) {
        other = wrapPattern("", file + 4, "", 0);
    } else if (strncmp(file, "/bin/", 5) == 0 || strncmp(file, "/sbin/", 6) == 0 ||
               strncmp(file, "/lib", 4) == 0) {
        other = wrapPattern("/usr", file, "", 0);
    }

    char ignored[16];
    if (other && capture(ARGS("dpkg", "-S", file), ignored, sizeof(ignored)) != 0 &&
        capture(ARGS("dpkg", "-S", other), ignored, sizeof(ignored)) == 0) {
        file = other;
    }
    int result = run(ARGS("dpkg", "-S", file));
    free(other);
    return result;
}

static int runDebian(CommandId id, const Options* opts) {
    int result = 0;
    if (opts->installed && opts->description) {
        fprintf(stderr, "Error: Options -i and -d cannot be combined on Debian.\n");
        return 1;
    }
    if (id == CMD_CONFIG) {
        // dpkg asks about changed files right away
        fprintf(stderr, "Error: 'config' is not supported on Debian.\n");
        return 1;
    }
    if (id == CMD_CATEGORY) return debianCategoryCommand(opts);
    if (opts->json) return debianJson(id, opts);
    switch (id) {
        case CMD_INSTALL: return report("Install", runApt(ARGS("apt", "install"), opts));
        case CMD_REMOVE:  return report("Remove", runApt(ARGS("apt", "remove"), opts));
        case CMD_PURGE:   return report("Purge", debianPurge(opts));
        case CMD_UPDATE:  return report("Update", runRoot(ARGS("apt", "update")));
        case CMD_UPGRADE:
            // Keeps the mark of manually installed packages
            if (opts->names.count > 0) {
                return report("Upgrade", runApt(ARGS("apt", "install", "--only-upgrade"), opts));
            }
            return report("Upgrade", runApt(ARGS("apt", "upgrade"), opts));
        case CMD_SEARCH:  return debianSearch(opts);
        case CMD_INFO:    return runNames(ARGS("apt", "show"), opts);
        case CMD_LIST:
            return run(ARGS("apt", "list", opts->upgradable ? "--upgradable" : "--installed"));
        case CMD_FILES:   return runNames(ARGS("dpkg", "-L"), opts);
        case CMD_DEPENDS: return runNames(ARGS("apt-cache", "rdepends", "--installed"), opts);
        case CMD_CLEAN:   return cleanWith(debianClean, opts);
        case CMD_CATEGORY:
        case CMD_TESTING:
        case CMD_USE:
        case CMD_HISTORY:
        case CMD_LOGS:
        case CMD_SECURITY:
        case CMD_CONFIG:  break;
        case CMD_OWNER:
            for (size_t i = 0; i < opts->names.count; i++) {
                int code = debianOwner(opts->names.items[i]);
                if (code != 0) result = code;
            }
            return result;
    }
    return 1;
}

/* ---------- Arch ---------- */

// yay calls sudo on its own and must not run as root
static int useYay(void) {
    return geteuid() != 0 && settingIs("aur", "yes") && commandExists("yay");
}

// Printing the transaction works without root, but only for repository packages
static int runPacman(const char* flags, const Options* opts, const Args* names) {
    int yay = !opts->pretend && useYay();
    Args args = ARGS(yay ? "yay" : "pacman", flags);
    if (opts->pretend) {
        addArg(&args, "--print");
        addArg(&args, "--print-format");
        addArg(&args, "%n %v");
    }
    if (opts->yes) addArg(&args, "--noconfirm");
    if (opts->oneshot) addArg(&args, "--asdeps");
    addAll(&args, names);
    addAll(&args, &opts->extra);
    return yay || opts->pretend ? run(args) : runRoot(args);
}

// Without names this removes all packages nothing depends on
static int archPurge(const Options* opts) {
    // pacman refuses to combine --nosave (-n) with --print
    const char* flags = opts->pretend ? "-Rs" : "-Rns";
    if (opts->names.count > 0) return runPacman(flags, opts, &opts->names);

    static char orphans[65536];
    capture(ARGS("pacman", "-Qdtq"), orphans, sizeof(orphans));
    Args names = {0};
    for (char* name = strtok(orphans, "\n"); name; name = strtok(NULL, "\n")) addArg(&names, name);
    int result = 0;
    if (names.count == 0) {
        printf("No orphaned packages to remove.\n");
    } else {
        result = runPacman(flags, opts, &names);
    }
    freeArgs(&names);
    return result;
}

// pacman keeps the install reason of packages that are already installed
static int archUpgradeSome(const Options* opts) {
    char ignored[16];
    for (size_t i = 0; i < opts->names.count; i++) {
        if (capture(ARGS("pacman", "-Q", opts->names.items[i]), ignored, sizeof(ignored)) != 0) {
            fprintf(stderr, "Error: Package '%s' is not installed.\n", opts->names.items[i]);
            return 1;
        }
    }
    fprintf(stderr, "Note: Arch does not support partial upgrades. If something breaks, "
                    "run 'altpkg upgrade' without packages.\n");
    return report("Upgrade", runPacman("-S", opts, &opts->names));
}

static int archUpdate(void) {
    int result = report("Update", runRoot(ARGS("pacman", "-Sy")));
    if (result == 0) {
        printf("Note: Arch does not support partial upgrades. "
               "Run 'altpkg upgrade' before installing packages.\n");
    }
    return result;
}

// Print only the "repo/name version" entries with exactly this name, each with
// its indented description. Returns 0 if there were any.
static int printExactMatches(char* output, const char* name) {
    size_t len = strlen(name);
    int found = 0, printing = 0;
    for (char* line = strtok(output, "\n"); line; line = strtok(NULL, "\n")) {
        if (line[0] != ' ') {
            const char* slash = strchr(line, '/');
            printing = slash && strncmp(slash + 1, name, len) == 0 && slash[1 + len] == ' ';
            found |= printing;
        }
        if (printing) printf("%s\n", line);
    }
    return found ? 0 : 1;
}

// The AUR knows no regular expressions, and yay exits with 0 without matches
static int yaySearch(const char* text, int exact) {
    static char output[4 * 1024 * 1024];
    int result = capture(ARGS("yay", "-Ss", text), output, sizeof(output));
    int empty = output[strspn(output, " \n")] == '\0';
    if (exact && !empty) {
        result = printExactMatches(output, text);
        empty = result != 0;
    } else if (!empty || result != 0) {
        return run(ARGS("yay", "-Ss", text));  // again, now with colors and errors
    }
    if (empty) {
        printf("No matches found\n");
        result = 1;
    }
    return result;
}

// Descriptions are always searched, pacman has no option to skip them
static int archSearch(const Options* opts) {
    const char* text = opts->names.items[0];
    if (!opts->installed && useYay()) return yaySearch(text, opts->exact);

    char* pattern = opts->exact ? wrapPattern("^", text, "$", 1) : wrapPattern("", text, "", 0);
    int result = run(ARGS("pacman", opts->installed ? "-Qs" : "-Ss", pattern));
    free(pattern);
    return result;
}

// Installed packages first: that also covers the ones built from the AUR
static int archInfo(const char* package) {
    char ignored[16];
    if (capture(ARGS("pacman", "-Q", package), ignored, sizeof(ignored)) == 0) {
        return run(ARGS("pacman", "-Qi", package));
    }
    return run(ARGS(useYay() ? "yay" : "pacman", "-Si", package));
}

// Lines of "repository name version", the first repository with a package wins
static void archRepositories(PackageList* list) {
    int result;
    char* text = captureFor(list, ARGS("pacman", "-Sl"), &result);
    for (char* line; (line = nextField(&text, '\n'));) {
        const char* repository = nextField(&line, ' ');
        const char* name = nextField(&line, ' ');
        const char* version = nextField(&line, ' ');
        if (!version) continue;
        Package* package = addPackage(list, name);
        package->repository = repository;
        package->available = version;
    }
}

// Parse "repository/name version ..." lines, each with an indented description
static void parseArchSearch(PackageList* list, char* text, const char* exact) {
    Package* package = NULL;
    for (char* line; (line = nextField(&text, '\n'));) {
        if (line[0] == ' ') {
            if (package && !package->description) package->description = orNull(line + strspn(line, " "));
            continue;
        }
        package = NULL;
        if (!strchr(line, '/')) continue;
        const char* repository = nextField(&line, '/');
        const char* name = nextField(&line, ' ');
        const char* version = nextField(&line, ' ');
        if (!version || (exact && strcmp(name, exact) != 0)) continue;
        package = addPackage(list, name);
        package->repository = repository;
        package->available = version;
    }
}

// Lines of "name old -> new", with "[ignored]" if an upgrade would skip it
static int archUpgradable(PackageList* list, const char* tool, int all) {
    int result;
    char* text = captureFor(list, ARGS(tool, "-Qu", "--color", "never"), &result);
    for (char* line; (line = nextField(&text, '\n'));) {
        int held = strstr(line, "[ignored]") != NULL;
        if (held && !all) continue;
        char* version = strstr(line, " -> ");
        if (!version) continue;
        version += 4;
        Package* package = addPackage(list, nextField(&line, ' '));
        package->available = nextField(&version, ' ');
        package->held = held;
    }
    return result;
}

// search, info and list as JSON
static int archJson(CommandId id, const Options* opts) {
    PackageList list = {0}, other = {0}, updates = {0};
    const char* text = opts->names.count > 0 ? opts->names.items[0] : NULL;
    const char* tool = useYay() ? "yay" : "pacman";
    int result, local = id == CMD_LIST || opts->installed;

    // The output is parsed, so it must not be translated
    unsetenv("LANGUAGE");
    setenv("LC_ALL", "C.UTF-8", 1);

    if (opts->upgradable) {
        result = archUpgradable(&updates, tool, opts->all);
        if (updates.count == 0) {
            freePackages(&updates);
            return printJson(&list, result);
        }
        Args args = ARGS("pacman", "-Qi", "--color", "never");
        for (size_t i = 0; i < updates.count; i++) addArg(&args, updates.items[i].name);
        parseBlocks(&list, captureFor(&list, args, &result), 1);
        sortPackages(&updates);
    } else if (id == CMD_SEARCH) {
        // yay knows no regular expressions; inexact matches are dropped later
        int regex = opts->exact && (local || strcmp(tool, "pacman") == 0);
        char* pattern = regex ? wrapPattern("^", text, "$", 1) : wrapPattern("", text, "", 0);
        Args args = ARGS(local ? "pacman" : tool, local ? "-Qs" : "-Ss", "--color", "never", pattern);
        parseArchSearch(&list, captureFor(&list, args, &result), opts->exact ? text : NULL);
        free(pattern);
        if (local && list.count > 0) {
            // Ask again by name, as a search does not print the homepage
            args = ARGS("pacman", "-Qi", "--color", "never");
            for (size_t i = 0; i < list.count; i++) addArg(&args, list.items[i].name);
            list.count = 0;
            parseBlocks(&list, captureFor(&list, args, &result), 1);
        }
    } else {
        char ignored[16];
        if (id == CMD_INFO) local = capture(ARGS("pacman", "-Q", text), ignored, sizeof(ignored)) == 0;
        Args args = ARGS(local ? "pacman" : tool, local ? "-Qi" : "-Si", "--color", "never");
        if (text) addArg(&args, text);
        parseBlocks(&list, captureFor(&list, args, &result), 1);
    }

    if (local) {
        // So far these are the installed versions. The first repository that has a
        // package wins, so go through the repositories in their order
        archRepositories(&other);
        PackageList first = {0};
        for (size_t i = 0; i < list.count; i++) {
            list.items[i].installed = list.items[i].available;
            list.items[i].available = NULL;
            list.items[i].repository = NULL;
            addPackage(&first, list.items[i].name);
        }
        sortPackages(&first);
        for (size_t i = 0; i < other.count; i++) {
            Package* found = (Package*)findPackage(&first, other.items[i].name);
            if (found && !found->available) *found = other.items[i];
        }
        for (size_t i = 0; i < list.count; i++) {
            const Package* found = findPackage(&first, list.items[i].name);
            list.items[i].available = found->available;
            list.items[i].repository = found->repository;
            const Package* update = findPackage(&updates, list.items[i].name);
            if (update) {
                list.items[i].available = update->available;
                list.items[i].held = update->held;
            }
        }
        freePackages(&first);
    } else {
        int code;
        char* installed = captureFor(&other, ARGS("pacman", "-Q"), &code);
        for (char* line; (line = nextField(&installed, '\n'));) {
            const char* name = nextField(&line, ' ');
            if (line) addPackage(&other, name)->installed = nextField(&line, ' ');
        }
        sortPackages(&other);
        for (size_t i = 0; i < list.count; i++) {
            const Package* found = findPackage(&other, list.items[i].name);
            if (found) list.items[i].installed = found->installed;
        }
    }
    for (size_t i = 0; i < list.count; i++) {
        // Installed packages that are in no repository most likely come from the AUR
        Package* package = &list.items[i];
        int aur = !package->repository || strcmp(package->repository, "aur") == 0;
        if (package->installed) package->installedFrom = aur ? "aur" : "pacman";
        if (package->available) package->availableFrom = aur ? "aur" : "pacman";
    }
    result = printJson(&list, result);
    freePackages(&other);
    freePackages(&updates);
    return result;
}

// pacman puts new versions of changed files next to them, as name.pacnew
static int archConfig(const Options* opts) {
    if (requireTool("pacdiff", "pacman-contrib") != 0) return 1;
    if (!opts->pretend && !opts->json) return report("Config", runRoot(ARGS("pacdiff")));
    PackageList list = {0};
    int result;
    char* text = captureFor(&list, ARGS("pacdiff", "--output"), &result);
    for (char* line; (line = nextField(&text, '\n'));) {
        char* end = strstr(line, ".pac");
        if (line[0] != '/' || !end) continue;
        char* file = strdup(line);
        if (!file) continue;
        addArg(&list.buffers, file);
        file[end - line] = '\0';
        addPackage(&list, file)->available = line;
    }
    sortPackages(&list);
    return printPending(&list, opts->json);
}

static int archDepends(const Args* names) {
    if (requireTool("pactree", "pacman-contrib") != 0) return 1;
    int result = 0;
    for (size_t i = 0; i < names->count; i++) {
        int code = run(ARGS("pactree", "--reverse", "--depth", "1", names->items[i]));
        if (code != 0) result = code;
    }
    return result;
}

// Keep three versions of installed packages and none of the others
static int archClean(const Options* opts) {
    if (opts->pretend) {
        printPart(opts, 1, 2, "Old versions of packages");
        int result = run(ARGS("paccache", "-d"));
        if (result != 0) return result;
        printPart(opts, 2, 2, "Packages that are not installed");
        return run(ARGS("paccache", "-d", "-u", "-k0"));
    }
    // paccache prints only the totals
    int result = runRoot(ARGS("paccache", "-r"));
    return result != 0 ? result : runRoot(ARGS("paccache", "-r", "-u", "-k0"));
}

static int runArch(CommandId id, const Options* opts) {
    if (id == CMD_CONFIG) return archConfig(opts);
    if (opts->json) return archJson(id, opts);
    switch (id) {
        case CMD_INSTALL: return report("Install", runPacman("-S", opts, &opts->names));
        case CMD_REMOVE:  return report("Remove", runPacman("-R", opts, &opts->names));
        case CMD_PURGE:   return report("Purge", archPurge(opts));
        case CMD_UPDATE:  return archUpdate();
        case CMD_UPGRADE:
            if (opts->names.count > 0) return archUpgradeSome(opts);
            return report("Upgrade", runPacman(opts->pretend ? "-Su" : "-Syu", opts, &opts->names));
        case CMD_SEARCH:  return archSearch(opts);
        case CMD_INFO:    return archInfo(opts->names.items[0]);
        case CMD_LIST:
            if (opts->upgradable) return run(ARGS(useYay() ? "yay" : "pacman", "-Qu"));
            return run(ARGS("pacman", "-Q"));
        case CMD_FILES:   return runNames(ARGS("pacman", "-Ql"), opts);
        case CMD_OWNER:   return runNames(ARGS("pacman", "-Qo"), opts);
        case CMD_DEPENDS: return archDepends(&opts->names);
        case CMD_CLEAN:
            if (requireTool("paccache", "pacman-contrib") != 0) return 1;
            return cleanWith(archClean, opts);
        case CMD_CONFIG:  return archConfig(opts);
        case CMD_TESTING:
        case CMD_USE:
        case CMD_HISTORY:
        case CMD_LOGS:
        case CMD_SECURITY:
        case CMD_CATEGORY: break;
    }
    return 1;
}

/* ---------- settings command ---------- */

static int printSettings(int json) {
    fputs(settingProblems, stderr);
    if (json) printf("[");
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        const Setting* setting = &SETTINGS[i];
        const char* value = settingValue(setting->name);
        if (json) {
            printf("%s\n  {\"name\": ", i > 0 ? "," : "");
            printJsonString(setting->name, strlen(setting->name));
            printJsonField("value", value);
            printJsonField("default", setting->standard);
            if (setting->choices) {
                printf(", \"choices\": ");
                printJsonWords(setting->choices);
            } else {
                printf(", \"min\": %d, \"max\": %d", setting->min, setting->max);
            }
            printf("}");
            continue;
        }
        if (i == 0 || settingFile(setting) != settingFile(setting - 1)) {
            printf("%s# %s\n", i > 0 ? "\n" : "", SETTING_FILES[settingFile(setting)]);
        }
        printf("%s = %s  (", setting->name, value);
        if (setting->choices) {
            printf("%s)\n", setting->choices);
        } else {
            printf("%d to %d)\n", setting->min, setting->max);
        }
    }
    if (json) printf("\n]\n");
    return 0;
}

// Put the new values into one of the files. All other lines stay as they are, and
// the file is replaced at once, so that nobody sees half of it.
static int writeSettings(int file, char values[][32]) {
    char path[4096], temporary[4128], line[1024];
    if (!systemPath(path, sizeof(path), SETTING_FILES[file])) return 1;
    umask(022);  // everybody may read the settings
    for (char* p = path + strlen(path) - strlen(SETTING_FILES[file]) + 1; (p = strchr(p, '/')); p++) {
        *p = '\0';
        mkdir(path, 0755);  // may exist
        *p = '/';
    }
    snprintf(temporary, sizeof(temporary), "%s.XXXXXX", path);
    int fd = mkstemp(temporary);
    FILE* out = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!out) {
        fprintf(stderr, "Error: Cannot write %s: %s\n", SETTING_FILES[file], strerror(errno));
        if (fd >= 0) {
            close(fd);
            unlink(temporary);
        }
        return 1;
    }
    FILE* in = fopen(path, "r");
    int written[SETTING_COUNT] = {0}, complete = 1;
    while (in && fgets(line, sizeof(line), in)) {
        size_t key, keyLength, value, valueLength, i = SETTING_COUNT;
        // The rest of a very long line is only copied
        if (complete && splitSetting(line, &key, &keyLength, &value, &valueLength) > 0) {
            for (i = 0; i < SETTING_COUNT; i++) {
                const char* name = settingKey(&SETTINGS[i]);
                if (values[i][0] && settingFile(&SETTINGS[i]) == file && strlen(name) == keyLength &&
                    strncmp(name, line + key, keyLength) == 0) {
                    break;
                }
            }
        }
        if (i < SETTING_COUNT) {
            fprintf(out, "%.*s%s%s", (int)value, line, values[i], line + value + valueLength);
            written[i] = 1;
        } else {
            fputs(line, out);
        }
        complete = strchr(line, '\n') != NULL;
    }
    int failed = in && ferror(in);
    if (in) fclose(in);
    if (!complete) fputc('\n', out);
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        if (values[i][0] && settingFile(&SETTINGS[i]) == file && !written[i]) {
            fprintf(out, "%s = %s\n", settingKey(&SETTINGS[i]), values[i]);
        }
    }
    failed |= fflush(out) != 0 || fchmod(fd, 0644) != 0;
    failed |= fclose(out) != 0;
    if (failed || rename(temporary, path) != 0) {
        fprintf(stderr, "Error: Cannot write %s: %s\n", SETTING_FILES[file], strerror(errno));
        unlink(temporary);
        return 1;
    }
    return 0;
}

// settings, settings --json and settings set name=value... The last one runs itself
// again as root with 'apply'; altpkg-gui calls that one through pkexec.
static int settingsCommand(char** argv) {
    if (!argv[0]) return printSettings(0);
    if (strcmp(argv[0], "--json") == 0 || strcmp(argv[0], "-j") == 0) {
        if (!argv[1]) return printSettings(1);
    }
    int apply = strcmp(argv[0], "apply") == 0;
    if ((!apply && strcmp(argv[0], "set") != 0) || !argv[1]) {
        fprintf(stderr, "Error: Use 'settings', 'settings --json' or 'settings set <name>=<value>...'.\n");
        return 1;
    }
    char values[SETTING_COUNT][32] = {{0}};
    int files[2] = {0};
    for (char** arg = argv + 1; *arg; arg++) {
        size_t length = strcspn(*arg, "="), i = 0;
        while (i < SETTING_COUNT &&
               (strlen(SETTINGS[i].name) != length || strncmp(SETTINGS[i].name, *arg, length) != 0)) {
            i++;
        }
        if (i == SETTING_COUNT || (*arg)[length] != '=') {
            fprintf(stderr, "Error: Unknown setting '%s'. See: altpkg settings\n", *arg);
            return 1;
        }
        const char* value = *arg + length + 1;
        if (!isValidSetting(&SETTINGS[i], value)) {
            fprintf(stderr, "Error: '%s' cannot be '%s'. ", SETTINGS[i].name, value);
            if (SETTINGS[i].choices) {
                fprintf(stderr, "Choose one of: %s\n", SETTINGS[i].choices);
            } else {
                fprintf(stderr, "Choose a number from %d to %d.\n", SETTINGS[i].min, SETTINGS[i].max);
            }
            return 1;
        }
        snprintf(values[i], sizeof(values[i]), "%s", value);
        files[settingFile(&SETTINGS[i])] = 1;
    }
    if (!apply && geteuid() != 0) {
        Args args = ARGS("settings", "apply");
        for (char** arg = argv + 1; *arg; arg++) addArg(&args, *arg);
        return runSelfAsRoot(args);
    }
    int result = 0;
    for (int file = 0; file < 2; file++) {
        if (files[file]) result |= writeSettings(file, values);
    }
    return result;
}

/* ---------- commands ---------- */

static void printHelp(void) {
    printf(
        "Usage: altpkg <command> [options] [arguments]\n"
        "AltPkg - Universal Package Manager Wrapper\n"
        "Supported distributions: Debian/Ubuntu (apt), Arch Linux (pacman), Gentoo (emerge)\n"
        "\n"
        "Commands:\n"
        "  install <package>...   Install packages\n"
        "  remove <package>...    Remove packages\n"
        "  purge [package...]     Remove packages, their config and unneeded dependencies;\n"
        "                         without a package only the unneeded dependencies\n"
        "  update                 Sync package repositories\n"
        "  upgrade [package...]   Update all installed packages, or only the given ones\n"
        "  search <pattern>       Search for a package\n"
        "  info <package>         Show details of a package\n"
        "  list                   List installed packages\n"
        "  files <package>...     List files installed by a package\n"
        "  owner <file>...        Find the package that owns a file\n"
        "  depends <package>...   List installed packages that depend on a package\n"
        "  clean                  Delete downloaded packages, sources and build files that\n"
        "                         are no longer needed; shows them and asks first\n"
        "  config                 Review new versions of configuration files (-p: only list\n"
        "                         them), with dispatch-conf on Gentoo and pacdiff on Arch\n"
        "  category [name]        List the packages of a category like games, without a name\n"
        "                         the categories (Gentoo and Debian)\n"
        "  settings               List the settings, which are in /etc/altpkg (-j: as JSON)\n"
        "  settings set <name>=<value>...\n"
        "                         Change settings\n"
        "  distro                 Display the detected family: gentoo, debian or arch\n"
        "  version                Display the version of altpkg\n"
        "  help                   Display this help information\n"
        "\n"
        "Options:\n"
        "  -p, --pretend          Only show what would be done (install, remove, purge, upgrade, clean)\n"
        "  -y, --yes              Do not ask for confirmation (install, remove, purge, upgrade, clean)\n"
        "  -1, --oneshot          Install as a dependency, not as an explicit choice (install)\n"
        "  -i, --installed        Only installed packages (search)\n"
        "  -d, --description      Search descriptions too, always on for Debian and Arch (search)\n"
        "  -e, --exact            Match the exact name (search)\n"
        "  -u, --upgradable       Only packages with a newer version (list)\n"
        "  -a, --all              With -u: also newer versions that are held back (list)\n"
        "  -j, --json             Print JSON for other programs (search, info, list,\n"
        "                         config, category, news, testing, use, history,\n"
        "                         logs, security, overlay list;\n"
        "                         on Gentoo also files, depends, and install with -p)\n"
        "  --                     Pass everything after it to the package manager\n"
        "\n"
        "Gentoo only:\n"
        "  -b, --bin              Use binary packages when available (install, upgrade)\n"
        "  -B, --bin-only         Use only binary packages (install, upgrade)\n"
        "  -s, --source           Always build from source (install, upgrade)\n"
        "  -k, --kernels          Also delete old kernels, keep the newest two (clean)\n"
        "  -K, --no-kernels       Keep them, even if the settings say otherwise (clean)\n"
        "  testing <package>...   Accept versions of the testing branch for these packages and\n"
        "                         what they need, in package.accept_keywords; asks first\n"
        "  testing list           List what is accepted there\n"
        "  testing remove <package>...\n"
        "                         No longer accept them; uninstalls nothing\n"
        "  use <package>...       Set the USE flags that these packages and their dependencies\n"
        "                         need, in package.use, and accept testing versions if they\n"
        "                         are needed; shows what is installed again and asks first\n"
        "  use flags <package>    Show all USE flags of a package, what they do and their state\n"
        "  use list               List what is set there\n"
        "  use remove <package>...\n"
        "                         Remove all entries of these packages there\n"
        "  news                   List the news of Gentoo\n"
        "  news read [all|item]...\n"
        "                         Show the unread (or other) news and mark them as read\n"
        "  news mark [item]...    Only mark them as read\n"
        "  history [package]      Show what was installed and removed, and how long it took;\n"
        "                         the newest 50, or everything with -a\n"
        "  logs [package]         Show the messages of installations; the newest 50, or\n"
        "                         everything with -a\n"
        "  logs builds            List the logs of builds that failed or were interrupted\n"
        "  logs show <category/name-version>\n"
        "                         Show one of them\n"
        "  security               Show installed packages with known security problems, and the\n"
        "                         versions that fix them, from the advisories (GLSA) of Gentoo\n"
        "  overlay list [-a]      List enabled (-a: all available) overlays\n"
        "  overlay enable <name>...\n"
        "                         Enable and sync overlays from the official list\n"
        "  overlay add <name> <sync-type> <sync-uri>\n"
        "                         Add and sync a custom overlay\n"
        "  overlay disable [-f] <name>...\n"
        "                         Disable overlays, keep their files\n"
        "  overlay remove [-f] <name>...\n"
        "                         Remove overlays and their files\n"
        "                         (-f, --force: also if not on the official list)\n"
        "  overlay sync [name...] Sync the given overlays, or everything\n"
        "\n"
        "On Gentoo 'remove' keeps packages that others still need, and modified files\n"
        "in /etc are protected by Portage and stay in place.\n");
}

typedef struct {
    const char* name;
    CommandId id;
    size_t min, max;      // number of positional arguments
    int allowExtra;       // accepts "-- ..."
    const char* gentoo;   // option letters accepted on Gentoo
    const char* others;   // ... and on Debian and Arch
} Command;

#define ANY ((size_t)-1)

static const Command COMMANDS[] = {
    {"install", CMD_INSTALL, 1, ANY, 1, "bBs1pyj", "1py"},
    {"remove", CMD_REMOVE, 1, ANY, 1, "py", "py"},
    {"purge", CMD_PURGE, 0, ANY, 1, "py", "py"},
    {"update", CMD_UPDATE, 0, 0, 0, "", ""},
    {"upgrade", CMD_UPGRADE, 0, ANY, 1, "bBspy", "py"},
    {"search", CMD_SEARCH, 1, 1, 0, "idej", "idej"},
    {"info", CMD_INFO, 1, 1, 0, "j", "j"},
    {"list", CMD_LIST, 0, 0, 0, "jua", "jua"},
    {"files", CMD_FILES, 1, ANY, 0, "j", ""},
    {"owner", CMD_OWNER, 1, ANY, 0, "", ""},
    {"depends", CMD_DEPENDS, 1, ANY, 0, "j", ""},
    {"clean", CMD_CLEAN, 0, 0, 0, "kKpy", "py"},
    {"config", CMD_CONFIG, 0, 0, 0, "pj", "pj"},
    {"category", CMD_CATEGORY, 0, 1, 0, "j", "j"},
    {"testing", CMD_TESTING, 1, ANY, 0, "bBspyj", "pyj"},
    {"use", CMD_USE, 1, ANY, 0, "bBspyj", "pyj"},
    {"history", CMD_HISTORY, 0, 1, 0, "aj", "aj"},
    {"logs", CMD_LOGS, 0, 2, 0, "aj", "aj"},
    {"security", CMD_SECURITY, 0, 0, 0, "j", "j"},
};

static int runGentoo(CommandId id, const Options* opts) {
    if (id == CMD_CONFIG) return gentooConfig(opts);
    if (id == CMD_HISTORY) return gentooHistory(opts);
    if (id == CMD_LOGS) return gentooLogs(opts);
    if (id == CMD_SECURITY) return gentooSecurity(opts);
    if (id == CMD_TESTING || id == CMD_USE) return gentooNeeds(opts, id == CMD_USE);
    if (opts->json && id == CMD_INSTALL) return printPlan(opts);
    if (opts->json && (id == CMD_FILES || id == CMD_DEPENDS)) return contentsJson(id, opts);
    if (opts->json || id == CMD_CATEGORY) return gentooJson(id, opts);
    switch (id) {
        case CMD_INSTALL: return gentooInstall(opts);
        case CMD_REMOVE:  return gentooRemove(opts);
        case CMD_PURGE:   return gentooPurge(opts);
        case CMD_UPDATE:  return gentooSync(NULL);
        case CMD_UPGRADE: return gentooUpgrade(opts);
        case CMD_SEARCH:  return gentooSearch(opts);
        case CMD_INFO:    return gentooInfo(opts);
        case CMD_LIST:    return gentooList(opts);
        case CMD_FILES:   return runEquery("files", &opts->names);
        case CMD_OWNER:   return runEquery("belongs", &opts->names);
        case CMD_DEPENDS: return runEquery("depends", &opts->names);
        case CMD_CLEAN:   return gentooCleanCommand(opts);
        case CMD_CONFIG:
        case CMD_TESTING:
        case CMD_USE:
        case CMD_HISTORY:
        case CMD_LOGS:
        case CMD_SECURITY:
        case CMD_CATEGORY: break;
    }
    return 1;
}

static int runCommand(const Command* command, Distro distro, char** argv) {
    Options opts = {0};
    int result = parseOptions(&opts, command->name,
                              distro == DISTRO_GENTOO ? command->gentoo : command->others,
                              command->gentoo, command->allowExtra, argv);
    if (result == 0 && opts.names.count < command->min) {
        fprintf(stderr, "Error: Missing argument for '%s' command.\n", command->name);
        result = 1;
    } else if (result == 0 && opts.names.count > command->max) {
        fprintf(stderr, "Error: Unexpected argument '%s' for '%s' command.\n",
                opts.names.items[command->max], command->name);
        result = 1;
    }
    if (!opts.json) fputs(settingProblems, stderr);
    if (distro == DISTRO_GENTOO && opts.source == SOURCE_DEFAULT) {
        opts.source = settingIs("packages", "binary")   ? SOURCE_BIN
                      : settingIs("packages", "source") ? SOURCE_BUILD
                                                        : SOURCE_DEFAULT;
    }
    if (distro == DISTRO_GENTOO && command->id == CMD_CLEAN) {
        opts.kernels = opts.kernels > 0 || (opts.kernels == 0 && settingIs("clean_kernels", "yes"));
    }
    if (result == 0 && opts.all && !opts.upgradable && command->id != CMD_HISTORY &&
        command->id != CMD_LOGS) {
        fprintf(stderr, "Error: '-a' only works together with '-u'.\n");
        result = 1;
    }
    if (result == 0 && command->id == CMD_CATEGORY && distro == DISTRO_ARCH) {
        fprintf(stderr, "Error: '%s' is not supported on Arch: pacman knows no categories.\n", command->name);
        result = 1;
    } else if (result == 0 && (command->id == CMD_TESTING || command->id == CMD_USE || command->id == CMD_HISTORY ||
                               command->id == CMD_LOGS || command->id == CMD_SECURITY) && distro != DISTRO_GENTOO) {
        fprintf(stderr, "Error: '%s' is only supported on Gentoo.\n", command->name);
        result = 1;
    } else if (result == 0 && command->id == CMD_CATEGORY && opts.names.count == 0) {
        result = printCategories(opts.json);
    } else if (result == 0) {
        switch (distro) {
            case DISTRO_GENTOO:  result = runGentoo(command->id, &opts); break;
            case DISTRO_DEBIAN:  result = runDebian(command->id, &opts); break;
            case DISTRO_ARCH:    result = runArch(command->id, &opts); break;
            case DISTRO_UNKNOWN: result = 1; break;
        }
    }
    freeArgs(&opts.names);
    freeArgs(&opts.extra);
    return result;
}

/* ---------- completion ---------- */

static void offer(const char* word, const char* start) {
    if (strncmp(word, start, strlen(start)) == 0) printf("%s\n", word);
}

static void offerWords(const char* words, const char* start) {
    while (*(words += strspn(words, " "))) {
        char* word = makeText("%.*s", (int)strcspn(words, " "), words);
        offer(word, start);
        words += strlen(word);
        free(word);
    }
}

// Offer the packages below a directory with one directory for each category. Without a
// slash in the text these are names without the category, and the categories.
static void offerPackages(const char* directory, const char* start, int versions) {
    const char* slash = strchr(start, '/');
    DIR* top = opendir(directory);
    for (struct dirent* entry; top && (entry = readdir(top));) {
        const char* category = entry->d_name;
        // Other directories of a repository, like metadata and licenses, have no dash
        if (category[0] == '.' || (!strchr(category, '-') && strcmp(category, "virtual") != 0)) continue;
        if (slash && (strlen(category) != (size_t)(slash - start) || strncmp(category, start, strlen(category)) != 0)) continue;
        char* path = makeText("%s/%s", directory, category);
        DIR* packages = opendir(path);
        if (packages && !slash && *start && strncmp(category, start, strlen(start)) == 0) printf("%s/\n", category);
        for (struct dirent* package; packages && (slash || *start) && (package = readdir(packages));) {
            if (strchr("-.", package->d_name[0]) || strcmp(package->d_name, "metadata.xml") == 0 ||
                strcmp(package->d_name, "Manifest") == 0) continue;
            char* name = makeText("%s%s%s", slash ? category : "", slash ? "/" : "", package->d_name);
            if (!versions || cutAtom(name)) offer(name, start);
            free(name);
        }
        if (packages) closedir(packages);
        free(path);
    }
    if (top) closedir(top);
}

static void offerInstalled(const char* start) {
    char path[4096];
    if (systemPath(path, sizeof(path), "/var/db/pkg")) offerPackages(path, start, 1);
}

// Everything in the repositories, or only the names of the repositories
static void offerRepositories(const char* start, int packages) {
    char directory[4096];
    DIR* dir = systemPath(directory, sizeof(directory), "/var/db/repos") ? opendir(directory) : NULL;
    for (struct dirent* entry; dir && (entry = readdir(dir));) {
        if (entry->d_name[0] == '.') continue;
        char* path = makeText("%s/%s", directory, entry->d_name);
        if (packages) {
            offerPackages(path, start, 0);
        } else {
            offer(entry->d_name, start);
        }
        free(path);
    }
    if (dir) closedir(dir);
}

static void offerEntries(PackageFile file, const char* start) {
    char path[4096];
    char* text = packageFilePath(file, path, sizeof(path)) ? readText(path) : NULL;
    char *rest = text, *atom, *value;
    while (nextEntry(&rest, &atom, &value)) offer(atom, start);
    free(text);
}

static void offerSettings(const char* start) {
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        const size_t length = strlen(SETTINGS[i].name);
        if (strncmp(SETTINGS[i].name, start, length) != 0 || start[length] != '=') {
            char* word = makeText("%s=", SETTINGS[i].name);
            offer(word, start);
            free(word);
            continue;
        }
        for (const char* choice = SETTINGS[i].choices; choice && *(choice += strspn(choice, " "));) {
            char* word = makeText("%s=%.*s", SETTINGS[i].name, (int)strcspn(choice, " "), choice);
            offer(word, start);
            free(word);
            choice += strcspn(choice, " ");
        }
    }
}

// __complete <word>...: the files in completions/ call it with everything after "altpkg" up
// to the cursor, the last one may be empty. Prints what the last word could become, also twice.
static int completeCommand(int count, char** words) {
    if (count < 1) return 1;
    const char* word = words[count - 1];
    const char* name = count > 1 ? words[0] : NULL;
    const Distro distro = detectDistro();
    const int gentoo = distro == DISTRO_GENTOO;
    if (!name) {
        for (size_t i = 0; i < sizeof(COMMANDS) / sizeof(COMMANDS[0]); i++) {
            const CommandId id = COMMANDS[i].id;
            if (!gentoo && (id == CMD_TESTING || id == CMD_USE || id == CMD_HISTORY || id == CMD_LOGS || id == CMD_SECURITY)) continue;
            if (distro == DISTRO_ARCH && id == CMD_CATEGORY) continue;
            offer(COMMANDS[i].name, word);
        }
        if (gentoo) offerWords("news overlay", word);
        offerWords("settings distro version help", word);
        return 0;
    }
    for (int i = 1; i < count - 1; i++) {
        if (strcmp(words[i], "--") == 0) return 0;  // for the package manager
    }
    const char* action = count > 2 ? words[1] : "";
    if (strcmp(name, "settings") == 0) {
        if (count == 2) offerWords("set --json", word);
        if (strcmp(action, "set") == 0) offerSettings(word);
        return 0;
    }
    if (gentoo && strcmp(name, "news") == 0) {
        if (count == 2) offerWords("list read mark --json", word);
        if (strcmp(action, "read") == 0) offerWords("all", word);
        if (strcmp(action, "list") == 0) offerWords("--json", word);
        return 0;
    }
    if (gentoo && strcmp(name, "overlay") == 0) {
        const int drop = strcmp(action, "disable") == 0 || strcmp(action, "remove") == 0;
        if (count == 2) offerWords("list enable add disable remove sync", word);
        if (strcmp(action, "list") == 0) offerWords("--all --json", word);
        if (drop && *word == '-') offerWords("--force", word);
        if ((drop || strcmp(action, "sync") == 0) && *word != '-') offerRepositories(word, 0);
        return 0;
    }
    const Command* command = NULL;
    for (size_t i = 0; i < sizeof(COMMANDS) / sizeof(COMMANDS[0]); i++) {
        if (strcmp(COMMANDS[i].name, name) == 0) command = &COMMANDS[i];
    }
    if (!command) return 0;
    const int entries = command->id == CMD_TESTING || command->id == CMD_USE;
    if (entries && !gentoo) return 0;
    if (entries && strcmp(action, "list") == 0) {
        offerWords("--json", word);
        return 0;
    }
    if (command->id == CMD_USE && strcmp(action, "flags") == 0) {
        if (*word == '-') {
            offerWords("--json", word);
        } else {
            offerRepositories(word, 1);
        }
        return 0;
    }
    if (entries && strcmp(action, "remove") == 0) {
        offerEntries(command->id == CMD_USE ? FILE_USE : FILE_KEYWORDS, word);
        return 0;
    }
    if (*word == '-') {
        const char* allowed = gentoo ? command->gentoo : command->others;
        for (size_t i = 0; i < sizeof(OPTION_NAMES) / sizeof(OPTION_NAMES[0]); i++) {
            if (!strchr(allowed, OPTION_NAMES[i].letter)) continue;
            char* option = makeText("--%s", OPTION_NAMES[i].name);
            offer(option, word);
            free(option);
        }
        return 0;
    }
    if (command->id == CMD_LOGS && count == 2) offerWords("builds show", word);
    if (command->id == CMD_LOGS && count > 2) return 0;
    if (entries && count == 2) offerWords(command->id == CMD_USE ? "flags list remove" : "list remove", word);
    switch (command->id) {
        case CMD_INSTALL:
        case CMD_SEARCH:
        case CMD_INFO:
        case CMD_TESTING:
        case CMD_USE: offerRepositories(word, 1); break;
        case CMD_REMOVE:
        case CMD_PURGE:
        case CMD_UPGRADE:
        case CMD_FILES:
        case CMD_DEPENDS:
        case CMD_HISTORY:
        case CMD_LOGS: offerInstalled(word); break;
        case CMD_CATEGORY:
            for (size_t i = 0; distro != DISTRO_ARCH && i < CATEGORY_COUNT; i++) offer(CATEGORIES[i].name, word);
            break;
        default: break;
    }
    return 0;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Error: Missing command. Use 'help' for usage information.\n");
        return 1;
    }

    const char* cmd = argv[1];
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        printHelp();
        return 0;
    }

    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("altpkg %s\n", VERSION);
        return 0;
    }

    if (strcmp(cmd, "__complete") == 0) return completeCommand(argc - 2, argv + 2);

    loadSettings();
    if (strcmp(cmd, "settings") == 0) return settingsCommand(argv + 2);

    Distro distro = detectDistro();
    if (distro == DISTRO_UNKNOWN) {
        fprintf(stderr, "Error: Unsupported Linux distribution.\n");
        return 1;
    }

    if (strcmp(cmd, "distro") == 0) {
        printf("%s\n", distro == DISTRO_GENTOO ? "gentoo" : distro == DISTRO_DEBIAN ? "debian" : "arch");
        return 0;
    }

    const int use = strcmp(cmd, "use") == 0;
    if ((use || strcmp(cmd, "testing") == 0) && argc > 2 && distro == DISTRO_GENTOO &&
        (strcmp(argv[2], "apply") == 0 || strcmp(argv[2], "list") == 0 || strcmp(argv[2], "remove") == 0 ||
         (use && strcmp(argv[2], "flags") == 0))) {
        return entriesCommand(use ? FILE_USE : FILE_KEYWORDS, argv[2], argv + 3);
    }
    int news = strcmp(cmd, "news") == 0;
    if (news || strcmp(cmd, "overlay") == 0) {
        if (distro == DISTRO_GENTOO) return news ? newsCommand(argv + 2) : gentooOverlay(argv + 2);
        fprintf(stderr, "Error: '%s' is only supported on Gentoo.\n", cmd);
        return 1;
    }
    for (size_t i = 0; i < sizeof(COMMANDS) / sizeof(COMMANDS[0]); i++) {
        if (strcmp(COMMANDS[i].name, cmd) == 0) return runCommand(&COMMANDS[i], distro, argv + 2);
    }
    fprintf(stderr, "Error: Unknown command '%s'. Use 'help' for usage information.\n", cmd);
    return 1;
}
