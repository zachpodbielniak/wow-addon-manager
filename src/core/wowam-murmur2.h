/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-murmur2.h - CurseForge addon fingerprinting */

#ifndef WOWAM_MURMUR2_H
#define WOWAM_MURMUR2_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

#include "wowam-types.h"

G_BEGIN_DECLS

/* Seed CurseForge uses for addon file fingerprints. */
#define WOWAM_FINGERPRINT_SEED (1U)

/* File extensions that contribute to an addon folder's fingerprint, as
 * determined by matching published fingerprints; see
 * docs/fingerprinting.org.  NULL terminated, lower case, no leading dot. */
#define WOWAM_FINGERPRINT_EXTENSIONS { "toc", "lua", NULL }

gsize
wowam_murmur2_normalize(
    guint8     *data,
    gsize       length
);

guint32
wowam_murmur2_hash(
    const guint8   *data,
    gsize           length,
    guint32         seed
);

gboolean
wowam_murmur2_fingerprint_file(
    const gchar    *path,
    guint32         seed,
    gboolean        normalize,
    guint32        *out_fingerprint,
    GError        **error
);

guint32
wowam_murmur2_combine(
    const guint32  *fingerprints,
    gsize           count
);

gboolean
wowam_murmur2_fingerprint_folder(
    const gchar          *path,
    const gchar * const  *extensions,
    gboolean              recursive,
    guint32              *out_fingerprint,
    gsize                *out_file_count,
    GError              **error
);

gboolean
wowam_murmur2_fingerprint_addon(
    const gchar  *path,
    guint32      *out_fingerprint,
    gsize        *out_file_count,
    GError      **error
);

G_END_DECLS

#endif /* WOWAM_MURMUR2_H */
