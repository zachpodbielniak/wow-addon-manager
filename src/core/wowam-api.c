/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-api.c - the CurseForge Core API */

/* Every endpoint here was observed in the shipped CurseForge client; see
 * docs/curseforge-api.org for which facts are observed, which are verified
 * against the live service, and which are inferred.
 */

#include "wowam.h"

#include <libsoup/soup.h>

#define REQUEST_TIMEOUT_SECONDS     (120)
#define DOWNLOAD_TIMEOUT_SECONDS    (600)
#define MAX_RETRIES                 (2)

/* libsoup 3 has no symbol for 429. */
#define STATUS_TOO_MANY_REQUESTS    (429)

struct _WowamApi {
	gchar          *base_url;
	gchar          *api_key;
	gchar          *user_agent;
	SoupSession    *session;
};

WowamApi *
wowam_api_new(
    const gchar    *base_url,
    const gchar    *api_key
){
	WowamApi *api;

	api = g_new0(WowamApi, 1);
	api->base_url = g_strdup((NULL != base_url && '\0' != base_url[0])
		? base_url
		: WOWAM_API_DEFAULT_BASE);
	api->api_key = g_strdup(api_key);
	api->user_agent = g_strdup_printf("%s/%s", WOWAM_PROGRAM_NAME, wowam_get_version_string());

	api->session = soup_session_new_with_options(
		"user-agent", api->user_agent,
		"timeout", REQUEST_TIMEOUT_SECONDS,
		NULL);

	return api;
}

void
wowam_api_free(
    WowamApi   *api
){
	if (NULL == api) {
		return;
	}

	g_clear_object(&api->session);
	g_free(api->base_url);
	g_free(api->api_key);
	g_free(api->user_agent);
	g_free(api);
}

/* Joins the base URL and a relative path, with query parameters escaped. */
static gchar *
build_url(
    WowamApi             *api,
    const gchar          *path,
    const gchar * const  *query
){
	g_autoptr(GString) out = NULL;
	gsize i;

	out = g_string_new(api->base_url);

	/* The base never ends in a slash and paths never start with one, but
	 * tolerate both rather than produce a double slash. */
	if ('/' == out->str[out->len - 1]) {
		g_string_truncate(out, out->len - 1);
	}

	g_string_append_c(out, '/');
	g_string_append(out, ('/' == path[0]) ? path + 1 : path);

	for (i = 0; NULL != query && NULL != query[i] && NULL != query[i + 1]; i += 2) {
		g_autofree gchar *key = NULL;
		g_autofree gchar *value = NULL;

		/* A NULL value means "omit this parameter". */
		if ('\0' == query[i + 1][0]) {
			continue;
		}

		key = g_uri_escape_string(query[i], NULL, FALSE);
		value = g_uri_escape_string(query[i + 1], NULL, FALSE);

		g_string_append_c(out, (NULL == strchr(out->str, '?')) ? '?' : '&');
		g_string_append_printf(out, "%s=%s", key, value);
	}

	return g_strdup(out->str);
}

/* Turns a non-2xx status into a message that says what to do about it. */
static void
set_status_error(
    const gchar    *base_url,
    const gchar    *method,
    const gchar    *path,
    guint           status,
    GError        **error
){
	switch (status) {
	case SOUP_STATUS_UNAUTHORIZED:
	case SOUP_STATUS_FORBIDDEN:
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_KEY_REJECTED,
		            "CurseForge rejected the API key (HTTP %u).  Check it at %s",
		            status, WOWAM_API_CONSOLE);
		break;

	case SOUP_STATUS_NOT_FOUND:
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "not found: %s /%s", method, path);
		break;

	case STATUS_TOO_MANY_REQUESTS:
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_RATE_LIMITED,
		            "rate limited by CurseForge (HTTP 429); wait and retry");
		break;

	case 0:
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_UNREACHABLE,
		            "could not reach %s", base_url);
		break;

	default:
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
		            "%s /%s failed with HTTP %u", method, path, status);
		break;
	}
}

/* Runs one request, retrying a connection failure but never a refusal: a
 * second 403 tells us nothing the first did not. */
static GBytes *
send_request(
    WowamApi       *api,
    const gchar    *method,
    const gchar    *url,
    const gchar    *body,
    const gchar    *path,
    GError        **error
){
	gint attempt;

	for (attempt = 0; attempt <= MAX_RETRIES; attempt++) {
		g_autoptr(SoupMessage) message = NULL;
		g_autoptr(GError) local = NULL;
		GBytes *response;
		guint status;

		message = soup_message_new(method, url);
		if (NULL == message) {
			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
			            "malformed request URL: %s", url);
			return NULL;
		}

		soup_message_headers_replace(soup_message_get_request_headers(message),
		                             "Accept", "application/json");

		if (NULL != api->api_key) {
			soup_message_headers_replace(soup_message_get_request_headers(message),
			                             "x-api-key", api->api_key);
		}

		if (NULL != body) {
			g_autoptr(GBytes) payload = g_bytes_new(body, strlen(body));

			soup_message_set_request_body_from_bytes(message, "application/json",
			                                         payload);
		}

		wowam_debug("%s %s", method, url);
		response = soup_session_send_and_read(api->session, message, NULL, &local);
		status = soup_message_get_status(message);

		if (NULL != response && SOUP_STATUS_IS_SUCCESSFUL(status)) {
			return response;
		}

		g_clear_pointer(&response, g_bytes_unref);

		/* Only a transport failure is worth another attempt. */
		if (NULL != local && attempt < MAX_RETRIES) {
			wowam_debug("retrying after %s", local->message);
			g_usleep(G_USEC_PER_SEC);
			continue;
		}

		set_status_error(api->base_url, method, path, status, error);
		return NULL;
	}

	set_status_error(api->base_url, method, path, 0, error);
	return NULL;
}

static JsonNode *
parse_body(
    GBytes     *bytes,
    GError    **error
){
	g_autoptr(JsonParser) parser = NULL;
	const gchar *data;
	gsize length;

	data = g_bytes_get_data(bytes, &length);

	parser = json_parser_new();
	if (!json_parser_load_from_data(parser, data, (gssize)length, error)) {
		return NULL;
	}

	return json_node_copy(json_parser_get_root(parser));
}

JsonNode *
wowam_api_get(
    WowamApi             *api,
    const gchar          *path,
    const gchar * const  *query,
    GError              **error
){
	g_autofree gchar *url = NULL;
	g_autoptr(GBytes) bytes = NULL;

	g_return_val_if_fail(api != NULL, NULL);
	g_return_val_if_fail(path != NULL, NULL);

	url = build_url(api, path, query);
	bytes = send_request(api, "GET", url, NULL, path, error);
	if (NULL == bytes) {
		return NULL;
	}

	return parse_body(bytes, error);
}

JsonNode *
wowam_api_post(
    WowamApi       *api,
    const gchar    *path,
    const gchar    *body,
    GError        **error
){
	g_autofree gchar *url = NULL;
	g_autoptr(GBytes) bytes = NULL;

	g_return_val_if_fail(api != NULL, NULL);
	g_return_val_if_fail(path != NULL, NULL);
	g_return_val_if_fail(body != NULL, NULL);

	url = build_url(api, path, NULL);
	bytes = send_request(api, "POST", url, body, path, error);
	if (NULL == bytes) {
		return NULL;
	}

	return parse_body(bytes, error);
}

/* --------------------------------------------------------------------------
 * Batch downloads
 * -------------------------------------------------------------------------- */

/* One in flight download, plus what the completion callbacks need to retire
 * it and start the next one. */
typedef struct {
	WowamDownload  *item;
	GInputStream   *input;
	GOutputStream  *output;
	SoupMessage    *message;
} DownloadJob;

/* Shared across one call to wowam_api_download_many(). */
typedef struct {
	SoupSession    *session;
	WowamDownload  *items;
	gsize           count;
	gsize           next;        /* the next item to start */
	guint           active;      /* requests in flight */
	guint           concurrency;
	GMainLoop      *loop;
} DownloadBatch;

static void start_next_download(DownloadBatch *batch);

static void
download_job_free(
    DownloadJob    *job
){
	g_clear_object(&job->input);
	g_clear_object(&job->output);
	g_clear_object(&job->message);
	g_free(job);
}

/* Retires one job: the batch is done when nothing is in flight and nothing
 * is left to start. */
static void
finish_download(
    DownloadBatch  *batch,
    DownloadJob    *job
){
	download_job_free(job);

	batch->active--;
	start_next_download(batch);

	if (0 == batch->active && batch->next >= batch->count) {
		g_main_loop_quit(batch->loop);
	}
}

static void
on_splice_finished(
    GObject        *source,
    GAsyncResult   *result,
    gpointer        user_data
){
	DownloadJob *job = user_data;
	DownloadBatch *batch = g_object_get_data(source, "wowam-batch");
	GError *local = NULL;

	if (g_output_stream_splice_finish(G_OUTPUT_STREAM(source), result,
	                                  &local) < 0) {
		g_propagate_error(&job->item->error, local);
	}

	finish_download(batch, job);
}

static void
on_send_finished(
    GObject        *source,
    GAsyncResult   *result,
    gpointer        user_data
){
	DownloadJob *job = user_data;
	DownloadBatch *batch = g_object_get_data(source, "wowam-batch");
	g_autoptr(GFile) file = NULL;
	GError *local = NULL;
	guint status;

	job->input = soup_session_send_finish(SOUP_SESSION(source), result, &local);
	if (NULL == job->input) {
		g_propagate_error(&job->item->error, local);
		finish_download(batch, job);
		return;
	}

	status = soup_message_get_status(job->message);
	if (!SOUP_STATUS_IS_SUCCESSFUL(status)) {
		g_set_error(&job->item->error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
		            "download failed with HTTP %u: %s", status,
		            job->item->url);
		finish_download(batch, job);
		return;
	}

	/* Opening the destination is a local syscall, so it stays synchronous;
	 * only the network half needs to overlap with the other downloads. */
	file = g_file_new_for_path(job->item->destination);
	job->output = G_OUTPUT_STREAM(g_file_replace(file, NULL, FALSE,
	                                             G_FILE_CREATE_NONE, NULL,
	                                             &local));
	if (NULL == job->output) {
		g_propagate_error(&job->item->error, local);
		finish_download(batch, job);
		return;
	}

	g_object_set_data(G_OBJECT(job->output), "wowam-batch", batch);
	g_output_stream_splice_async(job->output, job->input,
	                             G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE
	                             | G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET,
	                             G_PRIORITY_DEFAULT, NULL,
	                             on_splice_finished, job);
}

/* Starts items until @concurrency are in flight or the list runs out. */
static void
start_next_download(
    DownloadBatch  *batch
){
	while (batch->active < batch->concurrency && batch->next < batch->count) {
		WowamDownload *item = &batch->items[batch->next];
		DownloadJob *job;

		batch->next++;

		job = g_new0(DownloadJob, 1);
		job->item = item;
		job->message = soup_message_new(SOUP_METHOD_GET, item->url);

		if (NULL == job->message) {
			g_set_error(&item->error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
			            "malformed download URL: %s", item->url);
			download_job_free(job);
			continue;
		}

		batch->active++;
		wowam_debug("downloading %s", item->url);
		soup_session_send_async(batch->session, job->message,
		                        G_PRIORITY_DEFAULT, NULL,
		                        on_send_finished, job);
	}
}

/**
 * wowam_download_clear:
 * @download: the item to release
 *
 * Frees the strings and any error @download owns and zeroes them, leaving
 * the struct itself alone.
 */
void
wowam_download_clear(
    WowamDownload  *download
){
	if (NULL == download) {
		return;
	}

	g_clear_pointer(&download->url, g_free);
	g_clear_pointer(&download->destination, g_free);
	g_clear_error(&download->error);
}

/**
 * wowam_api_download_many:
 * @api: the API handle, for its user agent
 * @downloads: (array length=count) (inout): the items to fetch
 * @count: how many items
 * @concurrency: how many to have in flight; 0 and 1 both mean one at a time
 * @error: (nullable): return location for a #GError
 *
 * Fetches every item, overlapping up to @concurrency of them.  One session
 * serves the whole batch so that connections to the same CDN host are
 * reused, and its connection limits are raised to match @concurrency -
 * libsoup's default of two per host would otherwise cap the batch below
 * what was asked for.
 *
 * A failed item sets that item's #WowamDownload.error and does not disturb
 * the others; callers inspect each item afterwards.
 *
 * Returns: %TRUE when the batch ran, %FALSE with @error set when it could
 *   not be started at all
 */
gboolean
wowam_api_download_many(
    WowamApi       *api,
    WowamDownload  *downloads,
    gsize           count,
    guint           concurrency,
    GError        **error
){
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(GMainContext) context = NULL;
	g_autoptr(GMainLoop) loop = NULL;
	DownloadBatch batch;

	g_return_val_if_fail(api != NULL, FALSE);
	g_return_val_if_fail(downloads != NULL || count == 0, FALSE);

	if (0 == count) {
		return TRUE;
	}

	if (concurrency < 1) {
		concurrency = 1;
	}

	/* A private context so the batch cannot be disturbed by, or disturb,
	 * anything else attached to the default one. */
	context = g_main_context_new();
	g_main_context_push_thread_default(context);

	/* A separate session, as in wowam_api_download(): downloads are larger,
	 * want a longer timeout, and must not carry the API key to a CDN. */
	session = soup_session_new_with_options(
		"user-agent", api->user_agent,
		"timeout", DOWNLOAD_TIMEOUT_SECONDS,
		"max-conns", (guint)concurrency,
		"max-conns-per-host", (guint)concurrency,
		NULL);

	loop = g_main_loop_new(context, FALSE);

	batch.session = session;
	batch.items = downloads;
	batch.count = count;
	batch.next = 0;
	batch.active = 0;
	batch.concurrency = concurrency;
	batch.loop = loop;

	g_object_set_data(G_OBJECT(session), "wowam-batch", &batch);

	start_next_download(&batch);

	/* Everything may have failed before reaching the loop - a malformed URL
	 * never starts a request - in which case there is nothing to wait for. */
	if (batch.active > 0) {
		g_main_loop_run(loop);
	}

	g_main_context_pop_thread_default(context);

	(void)error;
	return TRUE;
}

gboolean
wowam_api_download(
    WowamApi       *api,
    const gchar    *url,
    const gchar    *destination,
    GError        **error
){
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(GInputStream) input = NULL;
	g_autoptr(GFile) file = NULL;
	g_autoptr(GFileOutputStream) output = NULL;
	guint status;

	g_return_val_if_fail(api != NULL, FALSE);
	g_return_val_if_fail(url != NULL, FALSE);
	g_return_val_if_fail(destination != NULL, FALSE);

	message = soup_message_new(SOUP_METHOD_GET, url);
	if (NULL == message) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
		            "malformed download URL: %s", url);
		return FALSE;
	}

	/* A separate session: downloads are larger, want a longer timeout, and
	 * must not carry the API key to a CDN host. */
	session = soup_session_new_with_options(
		"user-agent", api->user_agent,
		"timeout", DOWNLOAD_TIMEOUT_SECONDS,
		NULL);

	wowam_debug("downloading %s", url);

	input = soup_session_send(session, message, NULL, error);
	if (NULL == input) {
		return FALSE;
	}

	status = soup_message_get_status(message);
	if (!SOUP_STATUS_IS_SUCCESSFUL(status)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
		            "download failed with HTTP %u: %s", status, url);
		return FALSE;
	}

	file = g_file_new_for_path(destination);
	output = g_file_replace(file, NULL, FALSE, G_FILE_CREATE_NONE, NULL, error);
	if (NULL == output) {
		return FALSE;
	}

	if (g_output_stream_splice(G_OUTPUT_STREAM(output), input,
	                           G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE
	                           | G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET,
	                           NULL, error) < 0) {
		return FALSE;
	}

	return TRUE;
}

/* --------------------------------------------------------------------------
 * Reading response bodies
 * -------------------------------------------------------------------------- */

JsonObject *
wowam_json_data_object(
    JsonNode   *node
){
	JsonObject *root;

	if (NULL == node || !JSON_NODE_HOLDS_OBJECT(node)) {
		return NULL;
	}

	root = json_node_get_object(node);
	return wowam_json_object(root, "data");
}

JsonArray *
wowam_json_data_array(
    JsonNode   *node
){
	JsonObject *root;

	if (NULL == node || !JSON_NODE_HOLDS_OBJECT(node)) {
		return NULL;
	}

	root = json_node_get_object(node);
	return wowam_json_array(root, "data");
}

const gchar *
wowam_json_string(
    JsonObject     *object,
    const gchar    *member
){
	JsonNode *node;

	if (NULL == object || !json_object_has_member(object, member)) {
		return NULL;
	}

	node = json_object_get_member(object, member);
	if (!JSON_NODE_HOLDS_VALUE(node)) {
		return NULL;
	}

	if (G_TYPE_STRING != json_node_get_value_type(node)) {
		return NULL;
	}

	return json_node_get_string(node);
}

gint64
wowam_json_int(
    JsonObject     *object,
    const gchar    *member
){
	JsonNode *node;
	GType type;

	if (NULL == object || !json_object_has_member(object, member)) {
		return 0;
	}

	node = json_object_get_member(object, member);
	if (!JSON_NODE_HOLDS_VALUE(node)) {
		return 0;
	}

	/* Download counts come back as floating point often enough that reading
	 * them as integers has to tolerate it. */
	type = json_node_get_value_type(node);
	if (G_TYPE_DOUBLE == type) {
		return (gint64)json_node_get_double(node);
	}

	if (G_TYPE_INT64 == type || G_TYPE_INT == type) {
		return json_node_get_int(node);
	}

	return 0;
}

gboolean
wowam_json_bool(
    JsonObject     *object,
    const gchar    *member
){
	JsonNode *node;

	if (NULL == object || !json_object_has_member(object, member)) {
		return FALSE;
	}

	node = json_object_get_member(object, member);
	if (!JSON_NODE_HOLDS_VALUE(node)
	    || G_TYPE_BOOLEAN != json_node_get_value_type(node)) {
		return FALSE;
	}

	return json_node_get_boolean(node);
}

JsonArray *
wowam_json_array(
    JsonObject     *object,
    const gchar    *member
){
	JsonNode *node;

	if (NULL == object || !json_object_has_member(object, member)) {
		return NULL;
	}

	node = json_object_get_member(object, member);
	if (!JSON_NODE_HOLDS_ARRAY(node)) {
		return NULL;
	}

	return json_node_get_array(node);
}

JsonObject *
wowam_json_object(
    JsonObject     *object,
    const gchar    *member
){
	JsonNode *node;

	if (NULL == object || !json_object_has_member(object, member)) {
		return NULL;
	}

	node = json_object_get_member(object, member);
	if (!JSON_NODE_HOLDS_OBJECT(node)) {
		return NULL;
	}

	return json_node_get_object(node);
}
