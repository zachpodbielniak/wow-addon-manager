/* wowam-zip.h - reading addon archives.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_ZIP_H
#define WOWAM_ZIP_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct _WowamZip WowamZip;

typedef struct {
	gchar      *name;           /* path as stored, with / separators */
	gboolean    is_directory;
	guint16     method;         /* 0 stored, 8 deflate */
	guint64     compressed_size;
	guint64     uncompressed_size;
	guint64     local_offset;
	guint32     crc32;
} WowamZipEntry;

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
