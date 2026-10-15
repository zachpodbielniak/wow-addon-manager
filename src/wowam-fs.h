/* wowam-fs.h - filesystem access, local or over ssh.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_FS_H
#define WOWAM_FS_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct _WowamFs WowamFs;

/* Opens access to the machine holding the installation.  @host is NULL or
 * empty for this one; otherwise it is an ssh destination and a shared
 * connection is established up front.  @work_dir is a local scratch
 * directory the caller owns. */
WowamFs *
wowam_fs_new(
    const gchar    *host,
    const gchar    *work_dir,
    GError        **error
);

void
wowam_fs_free(
    WowamFs    *fs
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamFs, wowam_fs_free)

gboolean
wowam_fs_is_remote(
    WowamFs    *fs
);

const gchar *
wowam_fs_host(
    WowamFs    *fs
);

/* Runs a command and captures its standard output.  @argv is a NULL
 * terminated argument vector, quoted for the remote shell when needed.
 * @out_status receives the exit status; a non-zero status is not an error
 * here, so callers decide what it means. */
gboolean
wowam_fs_run(
    WowamFs             *fs,
    const gchar * const *argv,
    const gchar         *stdin_path,
    gchar              **out_stdout,
    gint                *out_status,
    GError             **error
);

gboolean
wowam_fs_is_dir(
    WowamFs        *fs,
    const gchar    *path
);

gboolean
wowam_fs_is_file(
    WowamFs        *fs,
    const gchar    *path
);

gboolean
wowam_fs_exists(
    WowamFs        *fs,
    const gchar    *path
);

gboolean
wowam_fs_make_directory(
    WowamFs        *fs,
    const gchar    *path,
    GError        **error
);

/* Reads a whole file.  Returns NULL with @error set on failure. */
gchar *
wowam_fs_read_file(
    WowamFs        *fs,
    const gchar    *path,
    GError        **error
);

/* Names of the immediate subdirectories of @path, sorted.  @pattern is an
 * optional shell glob such as "_*_"; NULL means all.  Returns a GPtrArray of
 * gchar *, empty when @path is not a directory. */
GPtrArray *
wowam_fs_list_directories(
    WowamFs        *fs,
    const gchar    *path,
    const gchar    *pattern,
    GError        **error
);

/* TRUE when a recoverable delete is available on the machine that owns the
 * installation.  Cached after the first call. */
gboolean
wowam_fs_has_trash(
    WowamFs    *fs
);

/* Deletes a directory tree, through trash when available. */
gboolean
wowam_fs_remove_tree(
    WowamFs        *fs,
    const gchar    *path,
    GError        **error
);

/* Extracts a locally downloaded archive into a directory on the
 * installation's machine. */
gboolean
wowam_fs_extract_archive(
    WowamFs        *fs,
    const gchar    *archive,
    const gchar    *destination,
    GError        **error
);

/* Makes the files that contribute to addon fingerprints readable locally and
 * returns the directory to read them from.  Locally that is @addons_dir
 * itself; remotely they are fetched in one stream. */
gchar *
wowam_fs_stage_addon_files(
    WowamFs        *fs,
    const gchar    *addons_dir,
    GError        **error
);

/* Directories that look like World of Warcraft installations, in the layouts
 * Steam, Lutris and Wine produce.  Returns a GPtrArray of gchar *. */
GPtrArray *
wowam_fs_discover_installations(
    WowamFs    *fs,
    GError    **error
);

G_END_DECLS

#endif /* WOWAM_FS_H */
