/* wowam-api.h - the CurseForge Core API.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_API_H
#define WOWAM_API_H

#include <glib.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

#define WOWAM_API_DEFAULT_BASE  "https://api.curseforge.com"
#define WOWAM_API_CONSOLE       "https://console.curseforge.com"

/* sortField=2 is Popularity in the Core API's sort enumeration. */
#define WOWAM_SORT_POPULARITY   (2)

typedef struct _WowamApi WowamApi;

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
