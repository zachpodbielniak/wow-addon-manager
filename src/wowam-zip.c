/* wowam-zip.c - reading addon archives.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * A ZIP reader rather than a dependency on libarchive, for two reasons: zlib
 * is the only thing needed to inflate a deflate stream, and the path
 * validation that keeps an archive from writing outside Interface/AddOns has
 * to happen here, before extraction, rather than being delegated.
 *
 * Only what addon archives actually use is implemented: stored and deflated
 * entries, read through the central directory, with Zip64 sizes honoured.
 */

#include "wowam-zip.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

#include <errno.h>
#include <string.h>
#include <zlib.h>

/* Signatures, little endian on disk. */
#define SIGNATURE_CENTRAL_DIRECTORY     (0x02014b50U)
#define SIGNATURE_END_OF_DIRECTORY      (0x06054b50U)
#define SIGNATURE_ZIP64_END             (0x06064b50U)
#define SIGNATURE_ZIP64_LOCATOR         (0x07064b50U)
#define SIGNATURE_LOCAL_HEADER          (0x04034b50U)

#define END_OF_DIRECTORY_SIZE           (22)
#define CENTRAL_ENTRY_SIZE              (46)
#define LOCAL_HEADER_SIZE               (30)
#define ZIP64_LOCATOR_SIZE              (20)

#define ZIP64_EXTRA_ID                  (0x0001)
#define ZIP64_MARKER_32                 (0xffffffffU)
#define ZIP64_MARKER_16                 (0xffffU)

#define METHOD_STORED                   (0)
#define METHOD_DEFLATE                  (8)

/* Comments may be up to 64 KiB, so the end record is within that of the end. */
#define MAX_COMMENT_SIZE                (65535)

#define INFLATE_CHUNK                   (65536)

struct _WowamZip {
	gchar      *path;
	guchar     *data;
	gsize       length;
	GMappedFile *mapping;
	GPtrArray  *entries;
};

static void
zip_entry_free(
    gpointer    data
){
	WowamZipEntry *entry = data;

	g_free(entry->name);
	g_free(entry);
}

/* Little endian readers.  Every one is bounds checked by its caller having
 * already verified the record fits. */
static guint16
read_u16(
    const guchar   *at
){
	return (guint16)((guint16)at[0] | ((guint16)at[1] << 8));
}

static guint32
read_u32(
    const guchar   *at
){
	return (guint32)at[0]
	     | ((guint32)at[1] << 8)
	     | ((guint32)at[2] << 16)
	     | ((guint32)at[3] << 24);
}

static guint64
read_u64(
    const guchar   *at
){
	return (guint64)read_u32(at) | ((guint64)read_u32(at + 4) << 32);
}

/* Finds the end of central directory record by scanning backwards, which is
 * the only way to locate it: it is at the end, but a trailing comment of
 * unknown length may follow the fixed part. */
static gboolean
find_end_record(
    WowamZip   *zip,
    gsize      *out_offset,
    GError    **error
){
	gsize limit;
	gsize i;

	if (zip->length < END_OF_DIRECTORY_SIZE) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
		            "%s is too small to be a zip archive", zip->path);
		return FALSE;
	}

	limit = zip->length - END_OF_DIRECTORY_SIZE;
	if (limit > MAX_COMMENT_SIZE) {
		limit = MAX_COMMENT_SIZE;
	}

	for (i = 0; i <= limit; i++) {
		gsize at = zip->length - END_OF_DIRECTORY_SIZE - i;

		if (SIGNATURE_END_OF_DIRECTORY == read_u32(zip->data + at)) {
			*out_offset = at;
			return TRUE;
		}
	}

	g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
	            "%s has no zip central directory", zip->path);
	return FALSE;
}

/* Replaces the 32 bit counts and offsets with the Zip64 ones when the end
 * record says they overflowed.  Addon archives are small, but a Zip64 header
 * costs little to honour and avoids a confusing failure if one appears. */
static gboolean
apply_zip64(
    WowamZip   *zip,
    gsize       end_offset,
    guint64    *entry_count,
    guint64    *directory_offset
){
	gsize locator;
	guint64 zip64_end;

	if (end_offset < ZIP64_LOCATOR_SIZE) {
		return TRUE;
	}

	locator = end_offset - ZIP64_LOCATOR_SIZE;
	if (SIGNATURE_ZIP64_LOCATOR != read_u32(zip->data + locator)) {
		return TRUE;
	}

	zip64_end = read_u64(zip->data + locator + 8);
	if (zip64_end + 56 > zip->length) {
		return FALSE;
	}

	if (SIGNATURE_ZIP64_END != read_u32(zip->data + zip64_end)) {
		return FALSE;
	}

	*entry_count = read_u64(zip->data + zip64_end + 32);
	*directory_offset = read_u64(zip->data + zip64_end + 48);
	return TRUE;
}

/* Pulls the real sizes out of a central directory entry's Zip64 extra field,
 * which is where they live once a 32 bit field is saturated. */
static void
apply_zip64_extra(
    const guchar   *extra,
    guint16         extra_length,
    WowamZipEntry  *entry,
    gboolean        need_uncompressed,
    gboolean        need_compressed,
    gboolean        need_offset
){
	guint16 at = 0;

	while (at + 4 <= extra_length) {
		guint16 id = read_u16(extra + at);
		guint16 size = read_u16(extra + at + 2);
		guint16 cursor = (guint16)(at + 4);

		if (cursor + size > extra_length) {
			return;
		}

		if (ZIP64_EXTRA_ID == id) {
			guint16 offset = cursor;

			if (need_uncompressed && offset + 8 <= cursor + size) {
				entry->uncompressed_size = read_u64(extra + offset);
				offset = (guint16)(offset + 8);
			}

			if (need_compressed && offset + 8 <= cursor + size) {
				entry->compressed_size = read_u64(extra + offset);
				offset = (guint16)(offset + 8);
			}

			if (need_offset && offset + 8 <= cursor + size) {
				entry->local_offset = read_u64(extra + offset);
			}

			return;
		}

		at = (guint16)(cursor + size);
	}
}

static gboolean
read_central_directory(
    WowamZip   *zip,
    GError    **error
){
	gsize end_offset = 0;
	guint64 entry_count;
	guint64 directory_offset;
	guint64 cursor;
	guint64 i;

	if (!find_end_record(zip, &end_offset, error)) {
		return FALSE;
	}

	entry_count = read_u16(zip->data + end_offset + 10);
	directory_offset = read_u32(zip->data + end_offset + 16);

	if (!apply_zip64(zip, end_offset, &entry_count, &directory_offset)) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
		            "%s has a malformed zip64 directory", zip->path);
		return FALSE;
	}

	cursor = directory_offset;
	for (i = 0; i < entry_count; i++) {
		WowamZipEntry *entry;
		guint16 name_length;
		guint16 extra_length;
		guint16 comment_length;
		guint32 compressed;
		guint32 uncompressed;
		guint32 local;
		const gchar *name;

		if (cursor + CENTRAL_ENTRY_SIZE > zip->length) {
			g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
			            "%s has a truncated central directory", zip->path);
			return FALSE;
		}

		if (SIGNATURE_CENTRAL_DIRECTORY != read_u32(zip->data + cursor)) {
			g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
			            "%s has a corrupt central directory entry", zip->path);
			return FALSE;
		}

		name_length = read_u16(zip->data + cursor + 28);
		extra_length = read_u16(zip->data + cursor + 30);
		comment_length = read_u16(zip->data + cursor + 32);

		if (cursor + CENTRAL_ENTRY_SIZE + name_length + extra_length
		    + comment_length > zip->length) {
			g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
			            "%s has a truncated central directory", zip->path);
			return FALSE;
		}

		compressed = read_u32(zip->data + cursor + 20);
		uncompressed = read_u32(zip->data + cursor + 24);
		local = read_u32(zip->data + cursor + 42);
		name = (const gchar *)(zip->data + cursor + CENTRAL_ENTRY_SIZE);

		entry = g_new0(WowamZipEntry, 1);
		entry->name = g_strndup(name, name_length);
		entry->method = read_u16(zip->data + cursor + 10);
		entry->crc32 = read_u32(zip->data + cursor + 16);
		entry->compressed_size = compressed;
		entry->uncompressed_size = uncompressed;
		entry->local_offset = local;
		entry->is_directory = (name_length > 0 && '/' == name[name_length - 1]);

		if (ZIP64_MARKER_32 == uncompressed
		    || ZIP64_MARKER_32 == compressed
		    || ZIP64_MARKER_32 == local) {
			apply_zip64_extra(zip->data + cursor + CENTRAL_ENTRY_SIZE + name_length,
			                  extra_length,
			                  entry,
			                  ZIP64_MARKER_32 == uncompressed,
			                  ZIP64_MARKER_32 == compressed,
			                  ZIP64_MARKER_32 == local);
		}

		g_ptr_array_add(zip->entries, entry);
		cursor += CENTRAL_ENTRY_SIZE + name_length + extra_length + comment_length;
	}

	return TRUE;
}

WowamZip *
wowam_zip_open(
    const gchar    *path,
    GError        **error
){
	g_autoptr(WowamZip) zip = NULL;

	g_return_val_if_fail(path != NULL, NULL);

	zip = g_new0(WowamZip, 1);
	zip->path = g_strdup(path);
	zip->entries = g_ptr_array_new_with_free_func(zip_entry_free);

	/* Mapping avoids reading a whole archive into the heap and makes the
	 * random access the central directory needs cheap. */
	zip->mapping = g_mapped_file_new(path, FALSE, error);
	if (NULL == zip->mapping) {
		return NULL;
	}

	zip->data = (guchar *)g_mapped_file_get_contents(zip->mapping);
	zip->length = g_mapped_file_get_length(zip->mapping);

	if (!read_central_directory(zip, error)) {
		return NULL;
	}

	return g_steal_pointer(&zip);
}

void
wowam_zip_free(
    WowamZip   *zip
){
	if (NULL == zip) {
		return;
	}

	if (NULL != zip->mapping) {
		g_mapped_file_unref(zip->mapping);
	}

	if (NULL != zip->entries) {
		g_ptr_array_unref(zip->entries);
	}

	g_free(zip->path);
	g_free(zip);
}

const GPtrArray *
wowam_zip_entries(
    WowamZip   *zip
){
	g_return_val_if_fail(zip != NULL, NULL);

	return zip->entries;
}

/* TRUE when a stored path would land outside the extraction directory. */
static gboolean
path_escapes(
    const gchar    *name
){
	g_auto(GStrv) parts = NULL;
	gsize i;

	if ('\0' == name[0]) {
		return TRUE;
	}

	/* Absolute, or a Windows drive or UNC path. */
	if ('/' == name[0] || '\\' == name[0]) {
		return TRUE;
	}

	if (NULL != strchr(name, '\\')) {
		return TRUE;
	}

	if (g_ascii_isalpha(name[0]) && ':' == name[1]) {
		return TRUE;
	}

	parts = g_strsplit(name, "/", -1);
	for (i = 0; NULL != parts[i]; i++) {
		if (0 == g_strcmp0(parts[i], "..")) {
			return TRUE;
		}
	}

	return FALSE;
}

gboolean
wowam_zip_validate_paths(
    WowamZip   *zip,
    GError    **error
){
	guint i;

	g_return_val_if_fail(zip != NULL, FALSE);

	for (i = 0; i < zip->entries->len; i++) {
		const WowamZipEntry *entry = g_ptr_array_index(zip->entries, i);

		if (path_escapes(entry->name)) {
			g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
			            "refusing archive with unsafe path: %s", entry->name);
			return FALSE;
		}
	}

	return TRUE;
}

GPtrArray *
wowam_zip_top_level_directories(
    WowamZip   *zip
){
	g_autoptr(GHashTable) seen = NULL;
	GPtrArray *names;
	guint i;

	g_return_val_if_fail(zip != NULL, NULL);

	seen = g_hash_table_new(g_str_hash, g_str_equal);
	names = g_ptr_array_new_with_free_func(g_free);

	for (i = 0; i < zip->entries->len; i++) {
		const WowamZipEntry *entry = g_ptr_array_index(zip->entries, i);
		const gchar *slash;
		g_autofree gchar *head = NULL;

		/* An entry without a separator is a loose file at the archive root,
		 * which is not an addon folder. */
		slash = strchr(entry->name, '/');
		if (NULL == slash || slash == entry->name) {
			continue;
		}

		head = g_strndup(entry->name, (gsize)(slash - entry->name));
		if (g_hash_table_contains(seen, head)) {
			continue;
		}

		g_ptr_array_add(names, g_strdup(head));
		g_hash_table_add(seen, g_ptr_array_index(names, names->len - 1));
	}

	g_ptr_array_sort_values(names, (GCompareFunc)g_strcmp0);
	return names;
}

/* Inflates or copies one entry's bytes out of the mapping. */
static gboolean
extract_entry_data(
    WowamZip             *zip,
    const WowamZipEntry  *entry,
    GOutputStream        *output,
    GError              **error
){
	const guchar *source;
	guint16 name_length;
	guint16 extra_length;
	guint64 data_offset;
	z_stream stream;
	g_autofree guchar *buffer = NULL;
	guint32 running_crc;
	int status;

	if (entry->local_offset + LOCAL_HEADER_SIZE > zip->length) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
		            "%s: entry %s points past the end", zip->path, entry->name);
		return FALSE;
	}

	source = zip->data + entry->local_offset;
	if (SIGNATURE_LOCAL_HEADER != read_u32(source)) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
		            "%s: entry %s has no local header", zip->path, entry->name);
		return FALSE;
	}

	name_length = read_u16(source + 26);
	extra_length = read_u16(source + 28);
	data_offset = entry->local_offset + LOCAL_HEADER_SIZE + name_length + extra_length;

	if (data_offset + entry->compressed_size > zip->length) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
		            "%s: entry %s is truncated", zip->path, entry->name);
		return FALSE;
	}

	source = zip->data + data_offset;
	running_crc = (guint32)crc32(0L, Z_NULL, 0);

	if (METHOD_STORED == entry->method) {
		running_crc = (guint32)crc32(running_crc, source,
		                             (unsigned int)entry->compressed_size);

		if (!g_output_stream_write_all(output, source, entry->compressed_size,
		                              NULL, NULL, error)) {
			return FALSE;
		}
	} else if (METHOD_DEFLATE == entry->method) {
		memset(&stream, 0, sizeof(stream));

		/* A negative window size selects raw deflate, which is what a zip
		 * member holds: there is no zlib wrapper around it. */
		if (Z_OK != inflateInit2(&stream, -MAX_WBITS)) {
			g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
			            "could not start decompression for %s", entry->name);
			return FALSE;
		}

		buffer = g_malloc(INFLATE_CHUNK);
		stream.next_in = (Bytef *)source;
		stream.avail_in = (unsigned int)entry->compressed_size;

		do {
			gsize produced;

			stream.next_out = buffer;
			stream.avail_out = INFLATE_CHUNK;
			status = inflate(&stream, Z_NO_FLUSH);

			if (Z_OK != status && Z_STREAM_END != status && Z_BUF_ERROR != status) {
				inflateEnd(&stream);
				g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
				            "%s: entry %s is corrupt", zip->path, entry->name);
				return FALSE;
			}

			produced = INFLATE_CHUNK - stream.avail_out;
			if (produced > 0) {
				running_crc = (guint32)crc32(running_crc, buffer,
				                             (unsigned int)produced);

				if (!g_output_stream_write_all(output, buffer, produced,
				                               NULL, NULL, error)) {
					inflateEnd(&stream);
					return FALSE;
				}
			}

			if (Z_STREAM_END == status) {
				break;
			}

			if (0 == produced && 0 == stream.avail_in) {
				break;
			}
		} while (TRUE);

		inflateEnd(&stream);
	} else {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
		            "%s: entry %s uses unsupported compression method %u",
		            zip->path, entry->name, (guint)entry->method);
		return FALSE;
	}

	/* The stored CRC is the only integrity check a zip member carries, and a
	 * silently truncated addon is worse than a failed install. */
	if (running_crc != entry->crc32) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
		            "%s: entry %s failed its checksum", zip->path, entry->name);
		return FALSE;
	}

	return TRUE;
}

gboolean
wowam_zip_extract(
    WowamZip       *zip,
    const gchar    *destination,
    GError        **error
){
	guint i;

	g_return_val_if_fail(zip != NULL, FALSE);
	g_return_val_if_fail(destination != NULL, FALSE);

	if (!wowam_zip_validate_paths(zip, error)) {
		return FALSE;
	}

	for (i = 0; i < zip->entries->len; i++) {
		const WowamZipEntry *entry = g_ptr_array_index(zip->entries, i);
		g_auto(GStrv) parts = NULL;
		g_autofree gchar *relative = NULL;
		g_autofree gchar *target = NULL;
		g_autofree gchar *parent = NULL;
		g_autoptr(GFile) file = NULL;
		g_autoptr(GFileOutputStream) output = NULL;

		/* Entries always use / regardless of the packaging platform, and
		 * validate_paths has already refused anything that could escape, so
		 * the components can be joined natively without further checks. */
		parts = g_strsplit(entry->name, "/", -1);
		relative = g_build_filenamev(parts);
		target = g_build_filename(destination, relative, NULL);

		if (entry->is_directory) {
			if (0 != g_mkdir_with_parents(target, 0755)) {
				g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
				            "could not create %s", target);
				return FALSE;
			}

			continue;
		}

		parent = g_path_get_dirname(target);
		if (0 != g_mkdir_with_parents(parent, 0755)) {
			g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
			            "could not create %s", parent);
			return FALSE;
		}

		file = g_file_new_for_path(target);
		output = g_file_replace(file, NULL, FALSE, G_FILE_CREATE_NONE, NULL, error);
		if (NULL == output) {
			return FALSE;
		}

		if (!extract_entry_data(zip, entry, G_OUTPUT_STREAM(output), error)) {
			return FALSE;
		}

		if (!g_output_stream_close(G_OUTPUT_STREAM(output), NULL, error)) {
			return FALSE;
		}
	}

	return TRUE;
}
