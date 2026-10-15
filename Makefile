# Makefile - wow-addon-manager
#
#   make            build the fingerprint helper
#   make tests      build and run the test suite, lint the shell script
#   make lint       ShellCheck only
#   make install    install wowam, wowam-murmur2 and the docs
#   make clean      remove build artifacts

include config.mk
include rules.mk

.DEFAULT_GOAL	:= all

.PHONY: all tests check unit-tests integration-tests lint clean distclean install uninstall help

# Keep intermediate objects so a second `make tests` does not recompile them.
.SECONDARY: $(ALL_OBJECTS)

all: $(HELPER)

$(HELPER): $(HELPER_OBJECTS) $(LIB_OBJECTS) | $(BUILDDIR)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# `tests` is a first class target: it builds the suite, runs it, and lints the
# shell script.  Anything less than a clean run is a failure.
tests: unit-tests integration-tests

check: tests

unit-tests: $(TEST_BINARIES) lint
	@for test_binary in $(TEST_BINARIES); \
	do \
		echo "RUN  $$test_binary"; \
		$$test_binary --tap || exit 1; \
	done

# Drives the real wowam script against a mock CurseForge API and a throwaway
# WoW tree, so the shell half of the project is covered too.
integration-tests: all $(INTEGRATION) $(MOCK_SERVER)
	@echo "RUN  $(INTEGRATION)"
	@bash $(INTEGRATION)

lint: $(LINT_SCRIPTS)
	$(SHELLCHECK) --shell=bash --severity=style --external-sources $(LINT_SCRIPTS)

install: all
	$(INSTALL) -d $(DESTDIR)$(BINDIR)
	$(INSTALL) -m 0755 $(SCRIPTS) $(DESTDIR)$(BINDIR)/wowam
	$(INSTALL) -m 0755 $(HELPER) $(DESTDIR)$(BINDIR)/wowam-murmur2
	$(INSTALL) -d $(DESTDIR)$(DOCDIR)
	$(INSTALL) -m 0644 README.org LICENSE $(DESTDIR)$(DOCDIR)
	$(INSTALL) -d $(DESTDIR)$(DOCDIR)/docs
	$(INSTALL) -m 0644 docs/*.org $(DESTDIR)$(DOCDIR)/docs

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/wowam
	rm -f $(DESTDIR)$(BINDIR)/wowam-murmur2
	rm -rf $(DESTDIR)$(DOCDIR)

clean:
	rm -rf $(BUILDDIR)

distclean: clean

help:
	@echo 'Targets: all tests unit-tests integration-tests lint install uninstall clean distclean'
	@echo 'Variables: PREFIX=$(PREFIX) CC=$(CC) OPTIMIZE=$(OPTIMIZE)'

-include $(DEPFILES)
