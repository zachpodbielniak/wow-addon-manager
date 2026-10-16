# Makefile - wow-addon-manager
# World of Warcraft addon management over the CurseForge API
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage:
#   make             - Build wowam
#   make tests       - Build and run every suite
#   make install     - Install to PREFIX
#   make clean       - Clean artifacts for the current build type
#   make DEBUG=1     - Build with debug symbols
#   make ASAN=1      - Build with AddressSanitizer

.DEFAULT_GOAL := all
.PHONY: all lib wowam check-deps help

# Include configuration
include config.mk

# Check dependencies before anything else, skipping targets that do not need
# them so that `make help` works on a machine with nothing installed.
# These have to work on a machine with nothing installed yet - which is
# precisely when someone runs them - so they must not trip the check below.
SKIP_DEP_CHECK_TARGETS := install-deps print-deps print-deps-fedora \
	print-deps-arch help check-deps show-config clean clean-all
ifeq ($(filter $(SKIP_DEP_CHECK_TARGETS),$(MAKECMDGOALS)),)
$(foreach dep,$(DEPS_REQUIRED),$(call check_dep,$(dep)))
endif

# ── Source files: core library ───────────────────────────────────────
# Explicit lists, never wildcards: a stale glob silently drops a file from
# the link, and the failure surfaces far from the cause.

LIB_SRCS := \
	src/wowam-types.c \
	src/core/wowam-log.c \
	src/core/wowam-format.c \
	src/core/wowam-fs.c \
	src/core/wowam-zip.c \
	src/core/wowam-backup.c \
	src/core/wowam-murmur2.c \
	src/core/wowam-flavor.c \
	src/core/wowam-state.c \
	src/core/wowam-api.c \
	src/core/wowam-app.c \
	src/core/wowam-cmd.c

# ── Header files (for installation and tooling) ──────────────────────

LIB_HDRS := \
	src/wowam.h \
	src/wowam-types.h \
	src/wowam-error.h \
	src/core/wowam-log.h \
	src/core/wowam-format.h \
	src/core/wowam-fs.h \
	src/core/wowam-zip.h \
	src/core/wowam-backup.h \
	src/core/wowam-murmur2.h \
	src/core/wowam-flavor.h \
	src/core/wowam-state.h \
	src/core/wowam-api.h \
	src/core/wowam-app.h \
	src/core/wowam-cmd.h

# ── Entry point ──────────────────────────────────────────────────────

MAIN_SRC := src/main.c

# ── Test sources ─────────────────────────────────────────────────────

TEST_SRCS := \
	tests/test-backup.c \
	tests/test-format.c \
	tests/test-murmur2.c \
	tests/test-state.c \
	tests/test-zip.c

INTEGRATION := tests/test-wowam.sh
MOCK_SERVER := tests/mock-curseforge.py
LINT_SCRIPTS := $(INTEGRATION)

# ── Object file mappings ─────────────────────────────────────────────

LIB_OBJS := $(patsubst src/%.c,$(OBJDIR)/%.o,$(LIB_SRCS))
MAIN_OBJ := $(patsubst src/%.c,$(OBJDIR)/%.o,$(MAIN_SRC))
TEST_OBJS := $(patsubst tests/%.c,$(OBJDIR)/tests/%.o,$(TEST_SRCS))
TEST_BINS := $(patsubst tests/%.c,$(OUTDIR)/%,$(TEST_SRCS))

DEPFILES := $(LIB_OBJS:.o=.d) $(MAIN_OBJ:.o=.d) $(TEST_OBJS:.o=.d)

# Include build rules
include rules.mk

# Keep intermediate objects so a second `make tests` does not recompile them.
.SECONDARY: $(LIB_OBJS) $(MAIN_OBJ) $(TEST_OBJS)

# ── Default target ───────────────────────────────────────────────────

all: wowam

# ── Build the internal core library ──────────────────────────────────

lib: src/wowam-version.h $(OUTDIR)/$(LIB_STATIC)

# ── Build the executable ─────────────────────────────────────────────

wowam: lib $(OUTDIR)/wowam

# ── Build and run tests ──────────────────────────────────────────────
#
# `make tests` builds and runs everything; `test` is an alias, so either
# documented spelling works.

.PHONY: tests test unit-tests integration-tests lint

tests: unit-tests integration-tests

test: tests

unit-tests: lib $(TEST_BINS) lint
	@test -n "$(strip $(TEST_BINS))" || { echo "No test binaries configured" >&2; exit 1; }
	@failed=0; total=0; passed=0; \
	for test_binary in $(TEST_BINS); do \
		total=$$((total + 1)); \
		echo "RUN  $$test_binary"; \
		if $$test_binary --tap; then \
			passed=$$((passed + 1)); \
		else \
			echo "    FAIL"; \
			failed=$$((failed + 1)); \
		fi; \
	done; \
	echo "Unit results: $$passed/$$total passed"; \
	if [ $$failed -gt 0 ]; then exit 1; fi

# Drives the real binary against a mock CurseForge API and a throwaway WoW
# tree, locally and over an ssh shim.
integration-tests: all $(INTEGRATION) $(MOCK_SERVER)
	@echo "RUN  $(INTEGRATION)"
	@WOWAM_BUILD_DIR=$(abspath $(OUTDIR)) bash $(INTEGRATION)

lint: $(LINT_SCRIPTS)
	$(SHELLCHECK) --shell=bash --severity=style --external-sources $(LINT_SCRIPTS)

# ── Memory checking ──────────────────────────────────────────────────

# Only definite leaks count as failures.  GIO starts thread-pool workers whose
# stacks valgrind reports as possibly lost, and those are GLib's to free at
# exit, not ours; counting them would make the target permanently red and
# therefore useless.  Invalid accesses always count.
.PHONY: valgrind
valgrind: $(TEST_BINS)
	@for test_binary in $(TEST_BINS); do \
		echo "VALGRIND  $$test_binary"; \
		G_SLICE=always-malloc G_DEBUG=gc-friendly \
			$(VALGRIND) --leak-check=full --errors-for-leak-kinds=definite \
			--error-exitcode=9 --quiet \
			"$$test_binary" >/dev/null || exit 1; \
	done
	@echo "All unit suites are valgrind-clean"

# ── Check dependencies ───────────────────────────────────────────────

check-deps:
	@echo "Checking dependencies..."
	@for dep in $(DEPS_REQUIRED); do \
		if $(PKG_CONFIG) --exists $$dep; then \
			ver=$$($(PKG_CONFIG) --modversion $$dep 2>/dev/null); \
			echo "  $$dep: OK ($$ver)"; \
		else \
			echo "  $$dep: MISSING"; \
		fi; \
	done
	@printf '  glib-networking (runtime TLS): '
	@if [ -n "$$(find /usr/lib64/gio/modules /usr/lib/gio/modules -name 'libgio*tls*.so' -o -name 'libgiognutls.so' 2>/dev/null | head -1)" ]; \
	then echo 'OK'; else echo 'MISSING - https will fail at the handshake'; fi

# ── Help ─────────────────────────────────────────────────────────────

.PHONY: help
help:
	@echo 'wowam - World of Warcraft addon management over the CurseForge API'
	@echo ''
	@echo 'Build targets:'
	@echo '  all                - Build wowam (default)'
	@echo '  lib                - Build the internal core archive only'
	@echo '  tests              - Build and run every suite (alias: test)'
	@echo '  unit-tests         - ShellCheck and the GTest suites'
	@echo '  integration-tests  - The end-to-end suite against a mock API'
	@echo '  valgrind           - Run the GTest suites under valgrind'
	@echo '  install            - Install to PREFIX ($(PREFIX))'
	@echo '  uninstall          - Remove installed files'
	@echo '  clean              - Remove artifacts for the current build type'
	@echo '  clean-all          - Remove all build directories'
	@echo '  check-deps         - Report dependency availability'
	@echo '  print-deps         - Print the packages needed for this distribution'
	@echo '  print-deps-fedora  - Print the Fedora package names'
	@echo '  print-deps-arch    - Print the Arch package names'
	@echo '  install-deps       - Install them (Fedora or Arch); YES=1 skips the prompt'
	@echo '  show-config        - Print the resolved build configuration'
	@echo ''
	@echo 'Build options (set on the command line):'
	@echo '  DEBUG=1         - Debug build (-g3 -O0) into build/debug'
	@echo '  ASAN=1          - AddressSanitizer'
	@echo '  UBSAN=1         - UndefinedBehaviorSanitizer'
	@echo '  STATIC=1        - Link statically whatever has an archive installed'
	@echo '  PREFIX=path     - Installation prefix (default: /usr/local)'

-include $(DEPFILES)
