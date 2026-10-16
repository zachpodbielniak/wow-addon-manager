/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-backup.h - addon archives for backup, restore and sync */

#ifndef WOWAM_BACKUP_H
#define WOWAM_BACKUP_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

#include "wowam-types.h"
#include "core/wowam-fs.h"

G_BEGIN_DECLS

/* Everything inside an archive lives under this one directory, so an archive
 * is self-describing and extraction has exactly one safe prefix to enforce. */
#define WOWAM_BACKUP_PREFIX    "wowam-backup"
#define WOWAM_BACKUP_MANIFEST  WOWAM_BACKUP_PREFIX "/manifest.yaml"
#define WOWAM_BACKUP_STATE     WOWAM_BACKUP_PREFIX "/state.yaml"
#define WOWAM_BACKUP_ADDONS    WOWAM_BACKUP_PREFIX "/AddOns"

/* What a backup describes, read from or written to the manifest. */
typedef struct {
	gchar  *wowam_version;
	gchar  *created;
	gchar  *host;
	gchar  *flavor;
	gchar  *flavor_directory;
	gchar  *wow_path;
	gint    game_version_type_id;
	gint    addon_folders;
} WowamBackupManifest;

void
wowam_backup_manifest_free(
    WowamBackupManifest    *manifest
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamBackupManifest, wowam_backup_manifest_free)

/* The tar compression flag implied by a file name: "" for a plain .tar, or
 * NULL when the extension is not one wowam writes. */
const gchar *
wowam_backup_compression_flag(
    const gchar    *path
);

/* The tar flag for an existing archive's actual compression, detected from
 * its magic bytes rather than its name.  tar can auto-detect when it reads a
 * seekable file but not when it reads a pipe, and restore feeds it a pipe so
 * that one code path serves a local and a remote destination.  Sniffing also
 * means a gzip archive named .tar still restores.  Returns "" for an
 * uncompressed tar, or NULL when the file cannot be read. */
const gchar *
wowam_backup_detect_compression(
    const gchar    *archive
);

/* The command a given compression needs, or NULL when none is needed.  Used
 * to check the machine that will do the compressing before starting. */
const gchar *
wowam_backup_compression_command(
    const gchar    *path
);

/* A default file name for a backup of one flavor on one host. */
gchar *
wowam_backup_default_name(
    const gchar    *host,
    const gchar    *flavor_directory
);

/* Writes an archive of @addons_dir, with @manifest and optionally the state
 * file beside it.  Compression is chosen from @output's extension and done
 * on the machine holding the addons, so only compressed bytes cross the
 * network. */
gboolean
wowam_backup_create(
    WowamFs                    *fs,
    const gchar                *addons_dir,
    const WowamBackupManifest  *manifest,
    const gchar                *state_path,
    const gchar                *work_dir,
    const gchar                *output,
    GError                    **error
);

/* Lists an archive's members.  Fails if any member would write outside
 * %WOWAM_BACKUP_PREFIX, so a caller can refuse before extracting.  Returns a
 * GPtrArray of gchar *. */
GPtrArray *
wowam_backup_list(
    const gchar    *archive,
    GError        **error
);

/* The addon folder names an archive would create. */
GPtrArray *
wowam_backup_addon_folders(
    const gchar    *archive,
    GError        **error
);

/* Reads an archive's manifest. */
WowamBackupManifest *
wowam_backup_read_manifest(
    const gchar    *archive,
    const gchar    *work_dir,
    GError        **error
);

/* Extracts the archive's state file to @destination, if it has one.  Returns
 * FALSE with @error unset when the archive carries no state. */
gboolean
wowam_backup_extract_state(
    const gchar    *archive,
    const gchar    *destination,
    GError        **error
);

/* Extracts the archive's addon folders into @addons_dir on @fs. */
gboolean
wowam_backup_extract_addons(
    WowamFs        *fs,
    const gchar    *archive,
    const gchar    *addons_dir,
    GError        **error
);

G_END_DECLS

#endif /* WOWAM_BACKUP_H */
