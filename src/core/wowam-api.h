/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-api.h - the CurseForge Core API */

#ifndef WOWAM_API_H
#define WOWAM_API_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>
#include <json-glib/json-glib.h>

#include "wowam-types.h"

G_BEGIN_DECLS

#define WOWAM_API_DEFAULT_BASE  "https://api.curseforge.com"
#define WOWAM_API_CONSOLE       "https://console.curseforge.com"

/* The website, whose own download route serves files the Core API refuses
 * because their author disabled third party API distribution. */
#define WOWAM_WEB_DEFAULT_BASE  "https://www.curseforge.com"

/* That route, relative to the website base: the mod id then the file id. */
#define WOWAM_WEB_DOWNLOAD_PATH \
	"/api/v1/mods/%" G_GINT64_FORMAT "/files/%" G_GINT64_FORMAT "/download"

/* sortField=2 is Popularity in the Core API's sort enumeration. */
#define WOWAM_SORT_POPULARITY   (2)

WowamApi *
wowam_api_new(
    const gchar    *base_url,
    const gchar    *api_key
);

void
wowam_api_free(
    WowamApi   *api
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamApi, wowam_api_free)

/* GET a path relative to the base URL.  @query is a NULL terminated array of
 * alternating keys and values, or NULL.  Returns the parsed response body. */
JsonNode *
wowam_api_get(
    WowamApi             *api,
    const gchar          *path,
    const gchar * const  *query,
    GError              **error
);

JsonNode *
wowam_api_post(
    WowamApi       *api,
    const gchar    *path,
    const gchar    *body,
    GError        **error
);

/* One item of a batch download.  @url and @destination are set by the
 * caller; @error is set by wowam_api_download_many() when that item failed
 * and is left %NULL when it succeeded. */
struct _WowamDownload {
	gchar      *url;
	gchar      *destination;
	GError     *error;
};

/* Frees what a #WowamDownload owns, without freeing the struct itself, so an
 * array of them can be stack or block allocated. */
void
wowam_download_clear(
    WowamDownload  *download
);

/* Fetches every item, at most @concurrency at a time; 0 and 1 both mean one
 * at a time.  Per item failures are reported in each item's @error and do
 * not stop the rest, because one addon whose author blocked API downloads
 * must not cancel everything else in the batch.
 *
 * Returns %FALSE only when the batch could not be run at all. */
gboolean
wowam_api_download_many(
    WowamApi       *api,
    WowamDownload  *downloads,
    gsize           count,
    guint           concurrency,
    GError        **error
);

/* Downloads a URL to a local path.  No API key is sent: file downloads come
 * from the CDN, not the API. */
gboolean
wowam_api_download(
    WowamApi       *api,
    const gchar    *url,
    const gchar    *destination,
    GError        **error
);

/* --------------------------------------------------------------------------
 * Reading response bodies
 * -------------------------------------------------------------------------- */

/* The "data" member of a response, as an object or an array.  Returns NULL
 * rather than failing when the shape is not what was expected. */
JsonObject *
wowam_json_data_object(
    JsonNode   *node
);

JsonArray *
wowam_json_data_array(
    JsonNode   *node
);

const gchar *
wowam_json_string(
    JsonObject     *object,
    const gchar    *member
);

gint64
wowam_json_int(
    JsonObject     *object,
    const gchar    *member
);

gboolean
wowam_json_bool(
    JsonObject     *object,
    const gchar    *member
);

JsonArray *
wowam_json_array(
    JsonObject     *object,
    const gchar    *member
);

JsonObject *
wowam_json_object(
    JsonObject     *object,
    const gchar    *member
);

G_END_DECLS

#endif /* WOWAM_API_H */
