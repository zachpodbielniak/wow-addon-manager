/* wowam-cmd.h - the commands.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_CMD_H
#define WOWAM_CMD_H

#include "wowam-app.h"

#include <glib.h>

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
wowam_cmd_fingerprint(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

G_END_DECLS

#endif /* WOWAM_CMD_H */
