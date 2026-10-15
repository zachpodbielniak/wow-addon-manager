# wow-addon-manager

World of Warcraft addon management over the CurseForge API. One C binary, `wowam`.

## What this is

A replacement for the CurseForge desktop client's only job that matters on Linux: keeping `Interface/AddOns` current. It searches, installs, updates, adopts and removes addons, locally or on another machine over SSH.

Read `docs/00_index.org` first. The documentation is org-mode and is updated in the same change as the code, not afterwards.

## Layout

```
src/wowam.h             umbrella header; implementation units include only this
src/wowam-types.h       forward declarations for every core type
src/wowam-error.h       the WOWAM_ERROR domain and its codes
src/wowam-types.c       error quark and version accessors
src/wowam-version.h.in  template; the build generates wowam-version.h
src/main.c              the command line, and nothing else
src/core/               every reusable operation
tests/                  GTest suites, the mock API, the integration suite
docs/                   org documentation
```

`src/core/` plus `src/wowam-types.c` build into `libwowam-core.a`, an internal static archive. `src/main.c` and every test binary link it, so tests exercise the code the binary runs. It is not installed: nothing consumes wowam as a library, and an unused ABI is a liability.

## Conventions

- GCC with `-std=gnu89`. Locals declared at block start; cleanup variables initialised to `NULL` before any early exit.
- TAB indentation at four columns. `lowercase_snake_case` functions, PascalCase types, `UPPERCASE_SNAKE_CASE` macros. Never camelCase.
- Comments are `/* ... */` only. Public functions carry GTK-Doc/GIR annotations documenting transfer, nullability and element types.
- Every file starts with `SPDX-License-Identifier: AGPL-3.0-or-later`.
- Multi-line parameter lists for declarations and definitions, one parameter per line, types aligned.
- Comments explain ownership, decisions and failure behaviour — not what the next line does.

Types are plain structs with a free function and `G_DEFINE_AUTOPTR_CLEANUP_FUNC`. There are no GObjects: nothing here needs properties, signals, introspection or subclassing, and adding the machinery without a reason is noise. Revisit that if an in-process consumer or a GUI appears.

Failures wowam decides on use `WOWAM_ERROR` with a code from `WowamError`. Failures that originate inside GLib keep their own domain — a failed `g_file_get_contents()` stays a `G_FILE_ERROR` — so the cause is not obscured. `g_return_*` guards diagnose programming errors; they are not input validation.

No command calls `exit`. Each returns `gboolean` and sets a `GError`; `main` prints it and returns a status. The work directory holds the SSH control socket, so teardown must always run.

## Build

```
make                 build
make tests           build and run everything (alias: test)
make help            every target
make print-deps      the Fedora packages needed
make check-deps      what is actually installed
```

Zero warnings is a requirement, not a goal. `-Werror` is on; fix causes rather than lowering flags.

## Testing

`make tests` runs three GTest binaries and a 136-assertion integration suite that drives the real binary against `tests/mock-curseforge.py` and a throwaway WoW tree, both locally and through an SSH shim.

That integration suite predates the rewrite from Bash to C and passed unaltered afterwards. **Keep it that way** — it is the behavioural contract, and it is the reason the rewrite was safe. Tests must stay hermetic: no network, no real CurseForge, no touching `~/.config` or `~/.local/state`.

The mock server carries its own independent implementation of the fingerprint hash and fold, transcribed separately from the C. That cross-check is deliberate; do not make one call into the other.

## The thing most likely to confuse you

`adopt` identifies installed addons by fingerprint. The hash and the fold are solved and pinned to values published by CurseForge. **Which files contribute to a folder's fingerprint is only partly known** — two candidate rules are implemented and both are posted, because they disagree often enough to matter. On a real 140-folder installation that recognises 36 projects covering 49 folders; the rest are unmatchable or unrecognised, and `adopt` reports the count it could not claim.

`docs/fingerprinting.org` has the algorithm, the measurement table, and the method used to recover it. Read it before touching `src/core/wowam-murmur2.c`.
