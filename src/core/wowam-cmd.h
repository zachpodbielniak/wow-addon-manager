/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-cmd.h - the commands */

#ifndef WOWAM_CMD_H
#define WOWAM_CMD_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

#include "wowam-types.h"
#include "core/wowam-app.h"

G_BEGIN_DECLS

/* Every command returns TRUE on success and sets @error otherwise.  Nothing
 * here exits the process, so the work directory and the ssh connection are
 * always torn down. */

gboolean
wowam_cmd_detect(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_flavors(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_search(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_info(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_install(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_update(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_outdated(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_list(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_remove(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_adopt(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_backup(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_restore(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_sync(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

gboolean
wowam_cmd_fingerprint(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

G_END_DECLS

#endif /* WOWAM_CMD_H */
