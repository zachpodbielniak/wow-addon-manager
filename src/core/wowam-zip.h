/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-zip.h - reading addon archives */

#ifndef WOWAM_ZIP_H
#define WOWAM_ZIP_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

#include "wowam-types.h"

G_BEGIN_DECLS

struct _WowamZipEntry {
	gchar      *name;           /* path as stored, with / separators */
	gboolean    is_directory;
	guint16     method;         /* 0 stored, 8 deflate */
	guint64     compressed_size;
	guint64     uncompressed_size;
	guint64     local_offset;
	guint32     crc32;
};

WowamZip *
wowam_zip_open(
    const gchar    *path,
    GError        **error
);

void
wowam_zip_free(
    WowamZip   *zip
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamZip, wowam_zip_free)

/* The archive's entries, in central directory order.  Owned by @zip. */
const GPtrArray *
wowam_zip_entries(
    WowamZip   *zip
);

/* Rejects any entry that would be written outside an extraction directory:
 * an absolute path, a .. component, a backslash separator, or a drive
 * letter.  Checked before anything is written. */
gboolean
wowam_zip_validate_paths(
    WowamZip   *zip,
    GError    **error
);

/* The distinct first path components of entries that live in a directory,
 * sorted.  For an addon archive these are the folders it will create under
 * Interface/AddOns.  Returns a GPtrArray of gchar *. */
GPtrArray *
wowam_zip_top_level_directories(
    WowamZip   *zip
);

/* Extracts every entry under @destination, creating directories as needed
 * and overwriting existing files. */
gboolean
wowam_zip_extract(
    WowamZip       *zip,
    const gchar    *destination,
    GError        **error
);

G_END_DECLS

#endif /* WOWAM_ZIP_H */
