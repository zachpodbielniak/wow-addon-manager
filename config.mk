# config.mk - build configuration for wow-addon-manager.
#
# Override anything here on the command line, e.g.
#   make PREFIX=$HOME/.local all

PROJECT		:= wow-addon-manager
VERSION		:= 0.1.0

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

# Dependencies.  Only GLib is needed; the fingerprint helper does no I/O
# beyond reading a file and does not need gio or gobject.
PKGS		:= glib-2.0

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

CPPFLAGS	+= -I$(SRCDIR) -DWOWAM_VERSION='"$(VERSION)"'
CFLAGS		+= $(STD) $(WARNINGS) $(OPTIMIZE) $(DEBUG) $(HARDENING) $(PKG_CFLAGS)
LDFLAGS		+= -Wl,-z,relro -Wl,-z,now
LDLIBS		+= $(PKG_LIBS)

# Layout.
SRCDIR		:= src
TESTDIR		:= tests
BINSRCDIR	:= bin
BUILDDIR	:= build
OBJDIR		:= $(BUILDDIR)/obj

# Artifacts.
LIB_SOURCES	:= $(SRCDIR)/murmur2.c
LIB_OBJECTS	:= $(LIB_SOURCES:$(SRCDIR)/%.c=$(OBJDIR)/%.o)

HELPER		:= $(BUILDDIR)/wowam-murmur2
HELPER_SOURCES	:= $(SRCDIR)/wowam-murmur2.c
HELPER_OBJECTS	:= $(HELPER_SOURCES:$(SRCDIR)/%.c=$(OBJDIR)/%.o)

TEST_BINARIES	:= $(BUILDDIR)/test-murmur2
TEST_SOURCES	:= $(TESTDIR)/test-murmur2.c
TEST_OBJECTS	:= $(TEST_SOURCES:$(TESTDIR)/%.c=$(OBJDIR)/%.o)

SCRIPTS		:= $(BINSRCDIR)/wowam
INTEGRATION	:= $(TESTDIR)/test-wowam.sh
MOCK_SERVER	:= $(TESTDIR)/mock-curseforge.py
LINT_SCRIPTS	:= $(SCRIPTS) $(INTEGRATION)

ALL_OBJECTS	:= $(LIB_OBJECTS) $(HELPER_OBJECTS) $(TEST_OBJECTS)
DEPFILES	:= $(ALL_OBJECTS:.o=.d)
