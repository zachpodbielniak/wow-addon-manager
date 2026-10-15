/* wowam-state.h - configuration and the per-flavor addon record.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_STATE_H
#define WOWAM_STATE_H

#include <glib.h>

G_BEGIN_DECLS

/* One managed addon. */
typedef struct {
	gchar      *key;            /* state key, normally the slug */
	gint64      mod_id;
	gchar      *name;
	gchar      *slug;
	gint64      file_id;
	gchar      *file_name;
	gchar      *file_date;
	gchar      *display_name;
	gboolean    adopted;
	GPtrArray  *folders;        /* gchar * */
} WowamAddon;

void
wowam_addon_free(
    WowamAddon *addon
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamAddon, wowam_addon_free)

typedef struct _WowamState WowamState;

/* The configuration file, read once.  Missing file is not an error; every
 * getter then returns NULL. */
typedef struct _WowamConfig WowamConfig;

WowamConfig *
wowam_config_load(
    const gchar    *path,
    GError        **error
);

void
wowam_config_free(
    WowamConfig    *config
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamConfig, wowam_config_free)

const gchar *
wowam_config_get(
    WowamConfig    *config,
    const gchar    *key
);

/* The default configuration file path, honouring XDG_CONFIG_HOME. */
gchar *
wowam_config_default_path(void);

/* The directory state files live in, honouring XDG_STATE_HOME. */
gchar *
wowam_state_directory(void);

/* Where one flavor's state lives: local/ for this machine and
 * hosts/<host>/ for a remote one, so the same flavor on two machines never
 * shares a file. */
gchar *
wowam_state_path_for(
    const gchar    *host,
    const gchar    *flavor_directory
);

/* Loads a state file, or an empty state when it does not exist yet. */
WowamState *
wowam_state_load(
    const gchar    *path,
    GError        **error
);

void
wowam_state_free(
    WowamState *state
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamState, wowam_state_free)

void
wowam_state_set_metadata(
    WowamState     *state,
    const gchar    *flavor,
    const gchar    *flavor_directory,
    gint            game_version_type_id,
    const gchar    *host,
    const gchar    *wow_path
);

gboolean
wowam_state_save(
    WowamState     *state,
    GError        **error
);

guint
wowam_state_count(
    WowamState *state
);

/* Addons in insertion order.  Borrowed; valid until the state changes. */
GPtrArray *
wowam_state_addons(
    WowamState *state
);

WowamAddon *
wowam_state_lookup(
    WowamState     *state,
    const gchar    *key
);

WowamAddon *
wowam_state_lookup_by_mod_id(
    WowamState *state,
    gint64      mod_id
);

/* The addon that owns a folder under Interface/AddOns, or NULL. */
WowamAddon *
wowam_state_owner_of_folder(
    WowamState     *state,
    const gchar    *folder
);

/* Inserts or replaces an entry.  Takes ownership of @addon. */
void
wowam_state_put(
    WowamState *state,
    WowamAddon *addon
);

void
wowam_state_remove(
    WowamState     *state,
    const gchar    *key
);

G_END_DECLS

#endif /* WOWAM_STATE_H */
