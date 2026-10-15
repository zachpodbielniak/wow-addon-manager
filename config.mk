# config.mk - wow-addon-manager Configuration
# World of Warcraft addon management over the CurseForge API
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# This file contains all configurable build options.
# Override any variable on the command line:
#   make DEBUG=1
#   make PREFIX=$HOME/.local

# ── Project info ──────────────────────────────────────────────────────
PROJECT_NAME := wowam
VERSION_MAJOR := 0
VERSION_MINOR := 2
VERSION_MICRO := 0
VERSION := $(VERSION_MAJOR).$(VERSION_MINOR).$(VERSION_MICRO)
API_VERSION := 0.2

# Git SHA for version traceability
GIT_SHA := $(shell git rev-parse --short HEAD 2>/dev/null || echo "unknown")
GIT_DIRTY := $(shell git diff --quiet 2>/dev/null || echo "-UNSTAGED")
VERSION_FULL := $(VERSION)-$(GIT_SHA)$(GIT_DIRTY)

# ── Installation directories ─────────────────────────────────────────
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

# Auto-detect lib vs lib64 for 64-bit systems (Fedora, RHEL, SUSE, etc.)
LIBDIR_SUFFIX := $(shell if [ -d /usr/lib64 ]; then echo lib64; else echo lib; fi)
LIBDIR ?= $(PREFIX)/$(LIBDIR_SUFFIX)

INCLUDEDIR ?= $(PREFIX)/include
DATADIR ?= $(PREFIX)/share
SYSCONFDIR ?= /etc
DOCDIR ?= $(DATADIR)/doc/wow-addon-manager

# ── Build directories ────────────────────────────────────────────────
BUILDDIR := build
OBJDIR_DEBUG := $(BUILDDIR)/debug/obj
OBJDIR_RELEASE := $(BUILDDIR)/release/obj
BINDIR_DEBUG := $(BUILDDIR)/debug
BINDIR_RELEASE := $(BUILDDIR)/release

# ── Build options (0 or 1) ───────────────────────────────────────────
DEBUG ?= 0
ASAN ?= 0
UBSAN ?= 0
BUILD_TESTS ?= 1

# Link statically whatever has an archive installed.  A fully static build is
# not available from Fedora packages: libsoup3, json-glib and libyaml ship no
# .a, and a static GLib beside those dynamic libraries would put two GLib
# copies - and two GType registries - in one process.  GIO also loads its TLS
# backend as a dynamically opened module.  See README.org.
STATIC ?= 0

# Select build directories based on DEBUG
ifeq ($(DEBUG),1)
    OBJDIR := $(OBJDIR_DEBUG)
    OUTDIR := $(BINDIR_DEBUG)
    BUILD_TYPE := debug
else
    OBJDIR := $(OBJDIR_RELEASE)
    OUTDIR := $(BINDIR_RELEASE)
    BUILD_TYPE := release
endif

# ── Compiler and tools ───────────────────────────────────────────────
CC := gcc
AR := ar
PKG_CONFIG ?= pkg-config
INSTALL := install
INSTALL_PROGRAM := $(INSTALL) -m 755
INSTALL_DATA := $(INSTALL) -m 644
MKDIR_P := mkdir -p
SHELLCHECK ?= shellcheck
VALGRIND ?= valgrind

# ── C standard and warnings ─────────────────────────────────────────
# -pedantic is deliberately absent: GLib's own headers use C99 variadic
# macros and trailing enum commas, so it would fail on glib.h rather than on
# anything in this tree.
CSTD := -std=gnu89
WARNINGS := \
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

# ── Base compiler flags ──────────────────────────────────────────────
CFLAGS_BASE := $(CSTD) $(WARNINGS)
CFLAGS_BASE += -fPIC
CFLAGS_BASE += -DWOWAM_COMPILATION
CFLAGS_BASE += -DWOWAM_VERSION_FULL=\"$(VERSION_FULL)\"
CFLAGS_BASE += -DG_LOG_DOMAIN=\"Wowam\"

# ── Debug/Release flags ──────────────────────────────────────────────
ifeq ($(DEBUG),1)
    CFLAGS_BUILD := -g3 -O0 -DDEBUG
else
    CFLAGS_BUILD := -O2 -g -DNDEBUG
    # _FORTIFY_SOURCE needs an optimizing build to see through to the buffer
    # sizes it checks, and warns if asked for at -O0, so it is release only.
    CFLAGS_BUILD += -D_FORTIFY_SOURCE=3
endif

# These hold for both build types.
CFLAGS_BUILD += -fstack-protector-strong -fno-strict-aliasing

# AddressSanitizer (most useful with DEBUG=1)
ifeq ($(ASAN),1)
    CFLAGS_BUILD += -fsanitize=address -fno-omit-frame-pointer
    LDFLAGS_ASAN := -fsanitize=address
endif

# UndefinedBehaviorSanitizer
ifeq ($(UBSAN),1)
    CFLAGS_BUILD += -fsanitize=undefined
    LDFLAGS_UBSAN := -fsanitize=undefined
endif

# ── Dependencies (pkg-config) ────────────────────────────────────────
# libsoup for HTTP, json-glib for the API's responses, libyaml for the
# configuration and state files, zlib for addon archives.
DEPS_REQUIRED := \
	glib-2.0 \
	gobject-2.0 \
	gio-2.0 \
	libsoup-3.0 \
	json-glib-1.0 \
	yaml-0.1 \
	zlib

# Check for required dependencies
define check_dep
$(if $(shell $(PKG_CONFIG) --exists $(1) && echo yes),,$(error Missing dependency: $(1)))
endef

CFLAGS_DEPS := $(shell $(PKG_CONFIG) --cflags $(DEPS_REQUIRED) 2>/dev/null)
LDFLAGS_DEPS := $(shell $(PKG_CONFIG) --libs $(DEPS_REQUIRED) 2>/dev/null)

# ── Include paths ────────────────────────────────────────────────────
CFLAGS_INC := -I. -Isrc

# ── Combine all CFLAGS ───────────────────────────────────────────────
CFLAGS := $(CFLAGS_BASE) $(CFLAGS_BUILD) $(CFLAGS_INC) $(CFLAGS_DEPS)

# ── Static linking selection ─────────────────────────────────────────
STATIC_LIBS :=

ifeq ($(STATIC),1)
# gcc prints the bare name back when it cannot find an archive, so a wildcard
# on the result is a reliable existence test.
ZLIB_ARCHIVE := $(shell $(CC) -print-file-name=libz.a)

ifneq ($(wildcard $(ZLIB_ARCHIVE)),)
STATIC_LIBS += -Wl,-Bstatic -lz -Wl,-Bdynamic
endif
endif

# ── Linker flags ─────────────────────────────────────────────────────
LDFLAGS := -Wl,-z,relro -Wl,-z,now -static-libgcc $(STATIC_LIBS)
LDFLAGS += $(LDFLAGS_ASAN) $(LDFLAGS_UBSAN)

# ── Library name ─────────────────────────────────────────────────────
# An internal static archive, not an installed library: every reusable
# operation lives here so that src/main.c and the test binaries link the same
# objects.  No shared library, pkg-config file or GIR is produced, because
# nothing consumes wowam as a library and an unused ABI is a liability.
LIB_NAME := wowam-core
LIB_STATIC := lib$(LIB_NAME).a

# ── Test framework ───────────────────────────────────────────────────
TEST_CFLAGS := $(CFLAGS)
TEST_LDFLAGS := $(LDFLAGS) $(LDFLAGS_DEPS)

# ── Print configuration ──────────────────────────────────────────────
.PHONY: show-config
show-config:
	@echo "$(PROJECT_NAME) Build Configuration"
	@echo "========================"
	@echo "Version:        $(VERSION_FULL)"
	@echo "API Version:    $(API_VERSION)"
	@echo "Build type:     $(BUILD_TYPE)"
	@echo "Compiler:       $(CC)"
	@echo "CFLAGS:         $(CFLAGS)"
	@echo "LDFLAGS:        $(LDFLAGS) $(LDFLAGS_DEPS)"
	@echo "PREFIX:         $(PREFIX)"
	@echo "BINDIR:         $(BINDIR)"
	@echo "DEBUG:          $(DEBUG)"
	@echo "ASAN:           $(ASAN)"
	@echo "UBSAN:          $(UBSAN)"
	@echo "STATIC:         $(STATIC)"
	@echo "BUILD_TESTS:    $(BUILD_TESTS)"

# Report Fedora dependencies; installation belongs to the host/image workflow.
FEDORA_DEPS_TOOLS := gcc make pkgconf-pkg-config
FEDORA_DEPS_REQUIRED := \
	glibc-devel \
	glib2-devel \
	libsoup3-devel \
	json-glib-devel \
	libyaml-devel \
	zlib-ng-compat-devel
FEDORA_DEPS_RUNTIME := glib-networking
FEDORA_DEPS_TESTS := ShellCheck python3

.PHONY: print-deps install-deps
print-deps:
	@echo "$(FEDORA_DEPS_TOOLS) $(FEDORA_DEPS_REQUIRED) $(FEDORA_DEPS_RUNTIME) $(FEDORA_DEPS_TESTS)"

# Backward-compatible reporting alias; never mutates the host.
install-deps: print-deps
	@echo "Add missing packages through the authorized image-build workflow."
