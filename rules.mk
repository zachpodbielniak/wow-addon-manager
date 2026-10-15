# rules.mk - pattern rules shared by every target in the Makefile.

# Generate a .d sidecar alongside each object so a header change rebuilds
# everything that includes it.
DEPFLAGS	= -MMD -MP -MF $(@:.o=.d)

$(OBJDIR)/%.o: $(SRCDIR)/%.c | $(OBJDIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(OBJDIR)/%.o: $(TESTDIR)/%.c | $(OBJDIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(BUILDDIR)/test-%: $(OBJDIR)/test-%.o $(LIB_OBJECTS) | $(BUILDDIR)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILDDIR) $(OBJDIR):
	mkdir -p $@
