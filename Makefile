CC ?= gcc
CFLAGS ?= -O2
WARNINGS = -std=c99 -Wall -Wextra
SRC = altpkg.c
EXEC = altpkg
PREFIX ?= /usr
BINDIR = $(DESTDIR)$(PREFIX)/bin

all: $(EXEC)

$(EXEC): $(SRC)
	$(CC) $(WARNINGS) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< -o $@

check: $(EXEC)
	sh tests/run.sh ./$(EXEC)

install: $(EXEC)
	install -d $(BINDIR)
	install -m 755 $(EXEC) $(BINDIR)/$(EXEC)

uninstall:
	rm -f $(BINDIR)/$(EXEC)

clean:
	rm -f $(EXEC)

.PHONY: all check install uninstall clean
