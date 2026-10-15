# config.mk - build configuration for wow-addon-manager.
#
# Override anything here on the command line, e.g.
#   make PREFIX=$HOME/.local all

PROJECT		:= wow-addon-manager
VERSION		:= 0.2.0

# Installation layout.
PREFIX		?= /usr/local
BINDIR		?= $(PREFIX)/bin
DATADIR		?= $(PREFIX)/share
DOCDIR		?= $(DATADIR)/doc/$(PROJECT)

# Toolchain.
CC		?= gcc
INSTALL		?= install
PKG_CONFIG	?= pkg-config
SHELLCHECK	?= shellcheck

# Dependencies.  libsoup for HTTP, json-glib for the API's responses, libyaml
# for the configuration and state files, zlib for addon archives.
PKGS		:= \
	glib-2.0 \
	gobject-2.0 \
	gio-2.0 \
	libsoup-3.0 \
	json-glib-1.0 \
	yaml-0.1 \
	zlib

PKG_CFLAGS	:= $(shell $(PKG_CONFIG) --cflags $(PKGS))
PKG_LIBS	:= $(shell $(PKG_CONFIG) --libs $(PKGS))

# gnu89 throughout.  -pedantic is deliberately absent: GLib's own headers use
# C99 variadic macros and trailing enum commas, so it would fail on glib.h
# rather than on anything in this tree.
STD		:= -std=gnu89

WARNINGS	:= \
	-Wall \
	-Wextra \
	-Werror \
	-Wshadow \
	-Wpointer-arith \
	-Wcast-align \
	-Wstrict-prototypes \
	-Wmissing-prototypes \
	-Wmissing-declarations \
	-Wredundant-decls \
	-Wwrite-strings \
	-Wundef \
	-Wformat=2 \
	-Wswitch-enum \
	-Wvla

OPTIMIZE	?= -O2
DEBUG		?= -g3

HARDENING	:= \
	-D_FORTIFY_SOURCE=3 \
	-fstack-protector-strong \
	-fno-strict-aliasing

# STATIC=1 links statically whatever has an archive on the system, and only
# that: it probes rather than assumes, so it does not fail on a machine where
# a -static package is absent.
#
# A fully static build is not available from Fedora packages.  libsoup3,
# json-glib and libyaml ship no .a, and linking a static GLib alongside those
# dynamic libraries would put two GLib copies - and two GType registries - in
# one process.  TLS makes it worse: GIO loads its backend as a dynamically
# opened module, so even a static GLib pulls a second one in at runtime.
#
# The packages that do ship archives, should that ever change upstream:
#   glib2-static pcre2-static zlib-ng-compat-static glibc-static
STATIC		?= 0
STATIC_LIBS	:=

ifeq ($(STATIC),1)
# gcc prints the bare name back when it cannot find an archive, so a wildcard
# on the result is a reliable existence test.
ZLIB_ARCHIVE	:= $(shell $(CC) -print-file-name=libz.a)

ifneq ($(wildcard $(ZLIB_ARCHIVE)),)
STATIC_LIBS	+= -Wl,-Bstatic -lz -Wl,-Bdynamic
endif

STATIC_FLAGS	:= -static-libgcc $(STATIC_LIBS)
else
STATIC_FLAGS	:= -static-libgcc
endif

CPPFLAGS	+= -I$(SRCDIR) -DWOWAM_VERSION='"$(VERSION)"'
CFLAGS		+= $(STD) $(WARNINGS) $(OPTIMIZE) $(DEBUG) $(HARDENING) $(PKG_CFLAGS)
LDFLAGS		+= -Wl,-z,relro -Wl,-z,now $(STATIC_FLAGS)
LDLIBS		+= $(PKG_LIBS)

# Layout.
SRCDIR		:= src
TESTDIR		:= tests
BUILDDIR	:= build
OBJDIR		:= $(BUILDDIR)/obj

# The library half: everything except the command line entry point, so the
# tests can link against it.
LIB_SOURCES	:= \
	$(SRCDIR)/murmur2.c \
	$(SRCDIR)/wowam-api.c \
	$(SRCDIR)/wowam-app.c \
	$(SRCDIR)/wowam-cmd.c \
	$(SRCDIR)/wowam-flavor.c \
	$(SRCDIR)/wowam-fs.c \
	$(SRCDIR)/wowam-log.c \
	$(SRCDIR)/wowam-state.c \
	$(SRCDIR)/wowam-zip.c

LIB_OBJECTS	:= $(LIB_SOURCES:$(SRCDIR)/%.c=$(OBJDIR)/%.o)

PROGRAM		:= $(BUILDDIR)/wowam
PROGRAM_SOURCES	:= $(SRCDIR)/main.c
PROGRAM_OBJECTS	:= $(PROGRAM_SOURCES:$(SRCDIR)/%.c=$(OBJDIR)/%.o)

TEST_SOURCES	:= \
	$(TESTDIR)/test-murmur2.c \
	$(TESTDIR)/test-state.c \
	$(TESTDIR)/test-zip.c

TEST_BINARIES	:= $(TEST_SOURCES:$(TESTDIR)/%.c=$(BUILDDIR)/%)
TEST_OBJECTS	:= $(TEST_SOURCES:$(TESTDIR)/%.c=$(OBJDIR)/%.o)

INTEGRATION	:= $(TESTDIR)/test-wowam.sh
MOCK_SERVER	:= $(TESTDIR)/mock-curseforge.py
LINT_SCRIPTS	:= $(INTEGRATION)

ALL_OBJECTS	:= $(LIB_OBJECTS) $(PROGRAM_OBJECTS) $(TEST_OBJECTS)
DEPFILES	:= $(ALL_OBJECTS:.o=.d)
