CC ?= gcc
CFLAGS ?= -O2
WARNINGS = -std=c99 -Wall -Wextra
SRC = altpkg.c
EXEC = altpkg
PREFIX ?= /usr
SYSCONFDIR ?= /etc
BINDIR = $(DESTDIR)$(PREFIX)/bin
CONFDIR = $(DESTDIR)$(SYSCONFDIR)/altpkg
POLICYDIR = $(DESTDIR)$(PREFIX)/share/polkit-1/actions
DATADIR = $(DESTDIR)$(PREFIX)/share
BASHDIR = $(DATADIR)/bash-completion/completions
ZSHDIR = $(DATADIR)/zsh/site-functions
MANDIR = $(DATADIR)/man/man1
POLICY = io.github.centi07.altpkg.policy

all: $(EXEC)

$(EXEC): $(SRC)
	$(CC) $(WARNINGS) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< -o $@

check: $(EXEC)
	sh tests/run.sh ./$(EXEC)

install: $(EXEC)
	install -d $(BINDIR)
	install -m 755 $(EXEC) $(BINDIR)/$(EXEC)
	install -d $(POLICYDIR)
	sed 's|@BINDIR@|$(PREFIX)/bin|' data/$(POLICY) > $(POLICYDIR)/$(POLICY)
	chmod 644 $(POLICYDIR)/$(POLICY)
	install -d $(BASHDIR) $(ZSHDIR) $(MANDIR)
	install -m 644 completions/altpkg.bash $(BASHDIR)/$(EXEC)
	install -m 644 completions/_altpkg $(ZSHDIR)/_altpkg
	install -m 644 man/altpkg.1 $(MANDIR)/altpkg.1
	install -d $(CONFDIR)
	[ -e $(CONFDIR)/altpkg.conf ] || install -m 644 data/altpkg.conf $(CONFDIR)/altpkg.conf

uninstall:
	rm -f $(BINDIR)/$(EXEC) $(POLICYDIR)/$(POLICY) $(BASHDIR)/$(EXEC) $(ZSHDIR)/_altpkg $(MANDIR)/altpkg.1

clean:
	rm -f $(EXEC)

.PHONY: all check install uninstall clean
