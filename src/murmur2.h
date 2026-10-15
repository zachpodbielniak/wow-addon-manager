/* murmur2.h - CurseForge addon fingerprinting.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_MURMUR2_H
#define WOWAM_MURMUR2_H

#include <glib.h>

G_BEGIN_DECLS

/* Seed CurseForge uses for addon file fingerprints. */
#define WOWAM_FINGERPRINT_SEED (1U)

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

G_END_DECLS

#endif /* WOWAM_MURMUR2_H */
