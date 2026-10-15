# rules.mk - wow-addon-manager Build Rules
# Pattern rules and common build recipes
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later

# ── Source dependencies on generated headers ─────────────────────────
# The version header is generated, so every object that reaches it through
# the umbrella header must wait for it.  Without this, a parallel build can
# compile before sed has run.
$(LIB_OBJS) $(MAIN_OBJ) $(TEST_OBJS): src/wowam-version.h

# ── Object file compilation ──────────────────────────────────────────

$(OBJDIR)/%.o: src/%.c | $(OBJDIR)
	@$(MKDIR_P) $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(OBJDIR)/core/%.o: src/core/%.c | $(OBJDIR)
	@$(MKDIR_P) $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# ── Test compilation ─────────────────────────────────────────────────

$(OBJDIR)/tests/%.o: tests/%.c | $(OBJDIR)
	@$(MKDIR_P) $(dir $@)
	$(CC) $(TEST_CFLAGS) -MMD -MP -c $< -o $@

# Prevent make from deleting intermediate test objects
.PRECIOUS: $(OBJDIR)/tests/%.o

# ── Static library ───────────────────────────────────────────────────

$(OUTDIR)/$(LIB_STATIC): $(LIB_OBJS)
	@$(MKDIR_P) $(dir $@)
	$(AR) rcs $@ $^

# ── Executable ───────────────────────────────────────────────────────

$(OUTDIR)/wowam: $(MAIN_OBJ) $(OUTDIR)/$(LIB_STATIC)
	$(CC) -o $@ $(MAIN_OBJ) $(OUTDIR)/$(LIB_STATIC) $(LDFLAGS) $(LDFLAGS_DEPS)

# ── Test binaries ────────────────────────────────────────────────────

$(OUTDIR)/test-%: $(OBJDIR)/tests/test-%.o $(OUTDIR)/$(LIB_STATIC)
	$(CC) -o $@ $< $(OUTDIR)/$(LIB_STATIC) $(TEST_LDFLAGS)

# ── Generated files ──────────────────────────────────────────────────

# Version header: depends on both the template and the version configuration.
src/wowam-version.h: src/wowam-version.h.in config.mk
	sed \
		-e 's|@WOWAM_VERSION_MAJOR@|$(VERSION_MAJOR)|g' \
		-e 's|@WOWAM_VERSION_MINOR@|$(VERSION_MINOR)|g' \
		-e 's|@WOWAM_VERSION_MICRO@|$(VERSION_MICRO)|g' \
		-e 's|@WOWAM_VERSION@|$(VERSION)|g' \
		$< > $@

# ── Directory creation ───────────────────────────────────────────────

$(BUILDDIR):
	@$(MKDIR_P) $(BUILDDIR)

$(OBJDIR): | $(BUILDDIR)
	@$(MKDIR_P) $(OBJDIR)
	@$(MKDIR_P) $(OBJDIR)/core
	@$(MKDIR_P) $(OBJDIR)/tests

$(OUTDIR):
	@$(MKDIR_P) $(OUTDIR)

# ── Clean rules ──────────────────────────────────────────────────────

.PHONY: clean clean-all

clean:
	rm -rf $(BUILDDIR)/$(BUILD_TYPE)
	rm -f src/wowam-version.h

clean-all:
	rm -rf $(BUILDDIR)
	rm -f src/wowam-version.h

# ── Installation rules ───────────────────────────────────────────────

.PHONY: install install-bin install-docs uninstall

install: install-bin install-docs

install-bin: $(OUTDIR)/wowam
	$(MKDIR_P) $(DESTDIR)$(BINDIR)
	$(INSTALL_PROGRAM) $(OUTDIR)/wowam $(DESTDIR)$(BINDIR)/

install-docs:
	$(MKDIR_P) $(DESTDIR)$(DOCDIR)/docs
	$(INSTALL_DATA) README.org LICENSE $(DESTDIR)$(DOCDIR)/
	$(INSTALL_DATA) docs/*.org $(DESTDIR)$(DOCDIR)/docs/

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/wowam
	rm -rf $(DESTDIR)$(DOCDIR)
