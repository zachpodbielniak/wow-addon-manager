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

Configuration is a flat key/value table, but `wowam_config_load()` flattens nested YAML into dotted keys, so `hosts: { sd-zach: { wow_path: X } }` is readable as `hosts.sd-zach.wow_path`. `resolve_host_setting()` prefers that over the global key, because a single `wow_path` can only be right for one machine. Resolution order throughout is option, environment, per-host key, global key.

A `host` that names this machine is worked on locally rather than over ssh, but the name is kept in `app->host_alias` so its `hosts.<name>` config block and its state file path still apply — one installation keeps one state file whether it is reached remotely or directly.

Addon listings are ordered with `wowam_table_sort()`, which is case-insensitive and compares digit runs by value. It is called explicitly per table rather than from `wowam_table_print()`, because `fingerprint` follows its argument order and `info` lists files newest first.

Downloads of several archives overlap (`wowam_api_download_many()`, `--parallel`, default 4); extraction does not, because it writes into one AddOns directory and one state file. The prefetch is speculative and swallows its errors on purpose — the sequential pass re-resolves each item and raises the real one.

## Build

```
make                 build
make tests           build and run everything (alias: test)
make help            every target
make print-deps      the Fedora packages needed
make check-deps      what is actually installed
```

Zero warnings is a requirement, not a goal. `-Werror` is on; fix causes rather than lowering flags.

`print-deps` and `install-deps` cover Fedora and Arch, detected from `/etc/os-release` (`ID`, then `ID_LIKE`). `install-deps` prompts unless `YES=1`, and refuses on an ostree/bootc host because `/usr` is read-only there — the packages belong in the image build. Two traps if you edit those lists: an unbalanced `)` inside `$(shell ...)` closes the Make call, which is why the distro detection uses `grep` rather than `case`; and every `print-deps*` target must stay in `SKIP_DEP_CHECK_TARGETS`, or it fails on exactly the bare machine that needs it.

Arch keeps headers and `.pc` files in the library package, so there is no `-devel` split; `glib2-devel` is the code generators and is *not* wanted. `go-yq`, not `yq` — on Arch `yq` is the jq wrapper and has no `strenv()`.

## Testing

`make tests` runs five GTest binaries and a 209-assertion integration suite that drives the real binary against `tests/mock-curseforge.py` and a throwaway WoW tree, both locally and through an SSH shim.

That integration suite predates the rewrite from Bash to C and passed unaltered afterwards. **Keep it that way** — it is the behavioural contract, and it is the reason the rewrite was safe. Tests must stay hermetic: no network, no real CurseForge, no touching `~/.config` or `~/.local/state`.

The mock server carries its own independent implementation of the fingerprint hash and fold, transcribed separately from the C. That cross-check is deliberate; do not make one call into the other.

## The thing most likely to confuse you

`adopt` identifies installed addons by fingerprint, and it needs **two** lookups, not one. The exact endpoint will not answer for a file whose `downloadUrl` is null — a project that opted out of third-party API distribution — so whatever it does not claim goes to `/v1/fingerprints/fuzzy/{gameId}`. The fuzzy endpoint scores a folder's posted values as a whole, so it gets only the manifest-walk value; and the file it names is approximate, so `resolve_fuzzy_file()` re-derives the real one from the project's file list.

The hash and the fold are solved and pinned to published values. The contributing file set is the **load chain** — the folder's own `.toc` files, what they list, what the `.xml` files among them include, and `Bindings.xml` — and it reproduces three quirks of CurseForge's implementation rather than of the game: references resolve case-insensitively, only `<Script file="x"/>` exactly counts, and a `.toc` entry with a load condition contributes nothing. That matches 624 of 652 published modules, and claims all 140 folders on the reference installation.

Identification and distribution are separate: an opted-out addon can be adopted without any option, but downloading it needs the explicit `--allow-web-download`.

`docs/fingerprinting.org` has the algorithm, how it was recovered, and what is still wrong. Read it before touching `src/core/wowam-murmur2.c`.
