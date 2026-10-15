/* wowam-flavor.h - World of Warcraft flavors.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_FLAVOR_H
#define WOWAM_FLAVOR_H

#include "wowam-fs.h"

#include <glib.h>

G_BEGIN_DECLS

/* Identifiers observed in the CurseForge client's own game manifest. */
#define WOWAM_WOW_GAME_ID       (1)
#define WOWAM_WOW_CLASS_ID      (1)

/* Name of the per-flavor marker file, from the agent's kWoWFlavorInfoFile. */
#define WOWAM_FLAVOR_INFO_FILE  ".flavor.info"

typedef struct {
	gchar      *directory;     /* _retail_, _classic_era_, ... */
	gchar      *key;           /* retail, classic_era, ... or NULL */
	gchar      *product;       /* .flavor.info product code, or NULL */
	gint        type_id;       /* gameVersionTypeId, or 0 when unknown */
	gboolean    known;
	gboolean    ambiguous;     /* directory reused across expansions */
	gboolean    from_product;  /* key came from .flavor.info, not the name */
} WowamFlavor;

void
wowam_flavor_free(
    WowamFlavor    *flavor
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamFlavor, wowam_flavor_free)

/* All the flavor directory names wowam recognises, for error messages. */
gchar *
wowam_flavor_known_directories(void);

/* The gameVersionTypeId for a flavor key, or 0 when there is none. */
gint
wowam_flavor_type_id_for_key(
    const gchar    *key
);

/* Every _*_ directory in an installation, described.  Returns a GPtrArray of
 * WowamFlavor *. */
GPtrArray *
wowam_flavor_detect(
    WowamFs        *fs,
    const gchar    *wow_path,
    GError        **error
);

/* Picks the one flavor to act on.  @requested may be a flavor key, a
 * directory name, or NULL to accept a single installed flavor.  Fails with a
 * useful message when nothing or more than one thing matches. */
WowamFlavor *
wowam_flavor_resolve(
    WowamFs        *fs,
    const gchar    *wow_path,
    const gchar    *requested,
    GError        **error
);

G_END_DECLS

#endif /* WOWAM_FLAVOR_H */
