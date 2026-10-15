# Makefile - wow-addon-manager
#
#   make            build wowam
#   make tests      build and run the test suites, lint the shell script
#   make lint       ShellCheck only
#   make install    install wowam and the docs
#   make clean      remove build artifacts

include config.mk
include rules.mk

.DEFAULT_GOAL	:= all

.PHONY: all tests check unit-tests integration-tests lint clean distclean install uninstall help

# Keep intermediate objects so a second `make tests` does not recompile them.
.SECONDARY: $(ALL_OBJECTS)

all: $(PROGRAM)

$(PROGRAM): $(PROGRAM_OBJECTS) $(LIB_OBJECTS) | $(BUILDDIR)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

tests: unit-tests integration-tests

check: tests

unit-tests: $(TEST_BINARIES) lint
	@for test_binary in $(TEST_BINARIES); \
	do \
		echo "RUN  $$test_binary"; \
		$$test_binary --tap || exit 1; \
	done

# Drives the real wowam against a mock CurseForge API and a throwaway WoW
# tree, locally and over an ssh shim.
integration-tests: all $(INTEGRATION) $(MOCK_SERVER)
	@echo "RUN  $(INTEGRATION)"
	@bash $(INTEGRATION)

lint: $(LINT_SCRIPTS)
	$(SHELLCHECK) --shell=bash --severity=style --external-sources $(LINT_SCRIPTS)

install: all
	$(INSTALL) -d $(DESTDIR)$(BINDIR)
	$(INSTALL) -m 0755 $(PROGRAM) $(DESTDIR)$(BINDIR)/wowam
	$(INSTALL) -d $(DESTDIR)$(DOCDIR)
	$(INSTALL) -m 0644 README.org LICENSE $(DESTDIR)$(DOCDIR)
	$(INSTALL) -d $(DESTDIR)$(DOCDIR)/docs
	$(INSTALL) -m 0644 docs/*.org $(DESTDIR)$(DOCDIR)/docs

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/wowam
	rm -rf $(DESTDIR)$(DOCDIR)

clean:
	rm -rf $(BUILDDIR)

distclean: clean

help:
	@echo 'Targets: all tests unit-tests integration-tests lint install uninstall clean distclean'
	@echo 'Variables: PREFIX=$(PREFIX) CC=$(CC) OPTIMIZE=$(OPTIMIZE) STATIC=$(STATIC)'

-include $(DEPFILES)
