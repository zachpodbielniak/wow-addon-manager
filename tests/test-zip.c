/* test-zip.c - GTest suite for the addon archive reader.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * The archives here are built by hand with the stored method, which keeps
 * the fixtures readable and exercises the central directory walk, the path
 * checks and the CRC verification.  The deflate path is covered by the
 * integration suite, whose mock server produces compressed archives.
 */

#include "wowam-zip.h"

#include <glib/gstdio.h>
#include <zlib.h>

#include <string.h>

typedef struct {
	const gchar    *name;
	const gchar    *contents;   /* NULL for a directory entry */
} Member;

static void
append_u16(
    GByteArray     *out,
    guint16         value
){
	guint8 bytes[2];

	bytes[0] = (guint8)(value & 0xff);
	bytes[1] = (guint8)((value >> 8) & 0xff);
	g_byte_array_append(out, bytes, 2);
}

static void
append_u32(
    GByteArray     *out,
    guint32         value
){
	guint8 bytes[4];

	bytes[0] = (guint8)(value & 0xff);
	bytes[1] = (guint8)((value >> 8) & 0xff);
	bytes[2] = (guint8)((value >> 16) & 0xff);
	bytes[3] = (guint8)((value >> 24) & 0xff);
	g_byte_array_append(out, bytes, 4);
}

/* Writes a stored-method zip holding @members and returns its path. */
static gchar *
write_archive(
    const Member   *members,
    gboolean        break_crc
){
	g_autoptr(GByteArray) out = NULL;
	g_autoptr(GArray) offsets = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	guint32 directory_offset;
	guint16 count = 0;
	gsize i;
	gint fd;

	out = g_byte_array_new();
	offsets = g_array_new(FALSE, FALSE, sizeof(guint32));

	for (i = 0; NULL != members[i].name; i++) {
		const gchar *contents = members[i].contents;
		gsize length = (NULL != contents) ? strlen(contents) : 0;
		guint32 checksum;
		guint32 offset = out->len;

		g_array_append_val(offsets, offset);

		checksum = (guint32)crc32(0L, Z_NULL, 0);
		if (length > 0) {
			checksum = (guint32)crc32(checksum, (const Bytef *)contents,
			                          (unsigned int)length);
		}

		if (break_crc) {
			checksum ^= 0xffffffffU;
		}

		append_u32(out, 0x04034b50U);           /* local header signature */
		append_u16(out, 20);                    /* version needed */
		append_u16(out, 0);                     /* flags */
		append_u16(out, 0);                     /* method: stored */
		append_u16(out, 0);                     /* time */
		append_u16(out, 0);                     /* date */
		append_u32(out, checksum);
		append_u32(out, (guint32)length);       /* compressed size */
		append_u32(out, (guint32)length);       /* uncompressed size */
		append_u16(out, (guint16)strlen(members[i].name));
		append_u16(out, 0);                     /* extra length */
		g_byte_array_append(out, (const guint8 *)members[i].name,
		                    (guint)strlen(members[i].name));

		if (length > 0) {
			g_byte_array_append(out, (const guint8 *)contents, (guint)length);
		}

		count++;
	}

	directory_offset = out->len;

	for (i = 0; i < count; i++) {
		const gchar *contents = members[i].contents;
		gsize length = (NULL != contents) ? strlen(contents) : 0;
		guint32 checksum;

		checksum = (guint32)crc32(0L, Z_NULL, 0);
		if (length > 0) {
			checksum = (guint32)crc32(checksum, (const Bytef *)contents,
			                          (unsigned int)length);
		}

		if (break_crc) {
			checksum ^= 0xffffffffU;
		}

		append_u32(out, 0x02014b50U);           /* central header signature */
		append_u16(out, 20);                    /* version made by */
		append_u16(out, 20);                    /* version needed */
		append_u16(out, 0);                     /* flags */
		append_u16(out, 0);                     /* method */
		append_u16(out, 0);                     /* time */
		append_u16(out, 0);                     /* date */
		append_u32(out, checksum);
		append_u32(out, (guint32)length);
		append_u32(out, (guint32)length);
		append_u16(out, (guint16)strlen(members[i].name));
		append_u16(out, 0);                     /* extra */
		append_u16(out, 0);                     /* comment */
		append_u16(out, 0);                     /* disk number */
		append_u16(out, 0);                     /* internal attributes */
		append_u32(out, 0);                     /* external attributes */
		append_u32(out, g_array_index(offsets, guint32, i));
		g_byte_array_append(out, (const guint8 *)members[i].name,
		                    (guint)strlen(members[i].name));
	}

	append_u32(out, 0x06054b50U);               /* end of directory */
	append_u16(out, 0);
	append_u16(out, 0);
	append_u16(out, count);
	append_u16(out, count);
	append_u32(out, out->len - directory_offset - 22);
	append_u32(out, directory_offset);
	append_u16(out, 0);                         /* comment length */

	fd = g_file_open_tmp("wowam-zip-XXXXXX.zip", &path, &error);
	g_assert_no_error(error);
	g_assert_cmpint(fd, >=, 0);
	g_close(fd, NULL);

	g_file_set_contents(path, (const gchar *)out->data, (gssize)out->len, &error);
	g_assert_no_error(error);

	return g_steal_pointer(&path);
}

static gchar *
make_temp_directory(void)
{
	g_autoptr(GError) error = NULL;
	gchar *path;

	path = g_dir_make_tmp("wowam-extract-XXXXXX", &error);
	g_assert_no_error(error);
	return path;
}

static void
test_reads_central_directory(void)
{
	static const Member members[] = {
		{ "DBM-Core/", NULL },
		{ "DBM-Core/DBM-Core.toc", "## Interface: 110007\n" },
		{ "DBM-Core/DBM-Core.lua", "-- core\n" },
		{ NULL, NULL }
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamZip) zip = NULL;
	const GPtrArray *entries;

	path = write_archive(members, FALSE);
	zip = wowam_zip_open(path, &error);
	g_assert_no_error(error);
	g_assert_nonnull(zip);

	entries = wowam_zip_entries(zip);
	g_assert_cmpuint(entries->len, ==, 3);

	{
		const WowamZipEntry *first = g_ptr_array_index(entries, 0);

		g_assert_cmpstr(first->name, ==, "DBM-Core/");
		g_assert_true(first->is_directory);
	}

	g_assert_cmpint(g_unlink(path), ==, 0);
}

/* The folder list is what uninstalling later depends on, so it has to come
 * out of the archive rather than from a name. */
static void
test_top_level_directories(void)
{
	static const Member members[] = {
		{ "DBM-Core/DBM-Core.toc", "a\n" },
		{ "DBM-Core/Locales/enUS.lua", "b\n" },
		{ "DBM-Raids/DBM-Raids.toc", "c\n" },
		{ "LICENSE", "d\n" },
		{ NULL, NULL }
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamZip) zip = NULL;
	g_autoptr(GPtrArray) folders = NULL;

	path = write_archive(members, FALSE);
	zip = wowam_zip_open(path, &error);
	g_assert_no_error(error);

	folders = wowam_zip_top_level_directories(zip);

	/* Two folders, sorted; the loose LICENSE at the root is not one. */
	g_assert_cmpuint(folders->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(folders, 0), ==, "DBM-Core");
	g_assert_cmpstr(g_ptr_array_index(folders, 1), ==, "DBM-Raids");

	g_assert_cmpint(g_unlink(path), ==, 0);
}

static void
test_extracts_contents(void)
{
	static const Member members[] = {
		{ "Addon/", NULL },
		{ "Addon/Addon.toc", "## Interface: 110007\nAddon.lua\n" },
		{ "Addon/Sub/Deep.lua", "-- deep\n" },
		{ NULL, NULL }
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *destination = NULL;
	g_autofree gchar *toc = NULL;
	g_autofree gchar *deep = NULL;
	g_autofree gchar *contents = NULL;
	g_autoptr(WowamZip) zip = NULL;

	path = write_archive(members, FALSE);
	destination = make_temp_directory();

	zip = wowam_zip_open(path, &error);
	g_assert_no_error(error);
	g_assert_true(wowam_zip_extract(zip, destination, &error));
	g_assert_no_error(error);

	toc = g_build_filename(destination, "Addon", "Addon.toc", NULL);
	deep = g_build_filename(destination, "Addon", "Sub", "Deep.lua", NULL);

	g_assert_true(g_file_test(toc, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(deep, G_FILE_TEST_IS_REGULAR));

	g_file_get_contents(toc, &contents, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(contents, ==, "## Interface: 110007\nAddon.lua\n");

	g_assert_cmpint(g_unlink(path), ==, 0);
}

/* A stored CRC is the only integrity check a member carries, and a silently
 * truncated addon is worse than a failed install. */
static void
test_rejects_bad_checksum(void)
{
	static const Member members[] = {
		{ "Addon/Addon.toc", "## Interface: 110007\n" },
		{ NULL, NULL }
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *destination = NULL;
	g_autoptr(WowamZip) zip = NULL;

	path = write_archive(members, TRUE);
	destination = make_temp_directory();

	zip = wowam_zip_open(path, &error);
	g_assert_no_error(error);

	g_assert_false(wowam_zip_extract(zip, destination, &error));
	g_assert_nonnull(error);
	g_assert_true(NULL != strstr(error->message, "checksum"));

	g_assert_cmpint(g_unlink(path), ==, 0);
}

/* Every shape of path that would write outside the extraction directory has
 * to be refused before anything is written. */
static void
test_refuses_unsafe_paths(void)
{
	static const Member traversal[] = {
		{ "../escaped/pwned.toc", "nope\n" }, { NULL, NULL }
	};
	static const Member nested_traversal[] = {
		{ "Addon/../../escaped.lua", "nope\n" }, { NULL, NULL }
	};
	static const Member absolute[] = {
		{ "/etc/passwd", "nope\n" }, { NULL, NULL }
	};
	static const Member backslash[] = {
		{ "Addon\\..\\escaped.lua", "nope\n" }, { NULL, NULL }
	};
	static const Member drive[] = {
		{ "C:/Windows/system32.lua", "nope\n" }, { NULL, NULL }
	};
	const Member *cases[] = { traversal, nested_traversal, absolute, backslash, drive };
	gsize i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *path = NULL;
		g_autofree gchar *destination = NULL;
		g_autoptr(WowamZip) zip = NULL;

		path = write_archive(cases[i], FALSE);
		destination = make_temp_directory();

		zip = wowam_zip_open(path, &error);
		g_assert_no_error(error);

		g_assert_false(wowam_zip_validate_paths(zip, &error));
		g_assert_nonnull(error);
		g_assert_true(NULL != strstr(error->message, "unsafe path"));

		/* And extraction must refuse on its own, not rely on the caller
		 * having validated first. */
		g_clear_error(&error);
		g_assert_false(wowam_zip_extract(zip, destination, &error));
		g_assert_nonnull(error);

		g_assert_cmpint(g_unlink(path), ==, 0);
	}
}

static void
test_rejects_rubbish(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamZip) zip = NULL;
	gint fd;

	fd = g_file_open_tmp("wowam-not-a-zip-XXXXXX", &path, &error);
	g_assert_no_error(error);
	g_close(fd, NULL);

	g_file_set_contents(path, "this is not a zip archive at all", -1, &error);
	g_assert_no_error(error);

	zip = wowam_zip_open(path, &error);
	g_assert_null(zip);
	g_assert_nonnull(error);

	g_assert_cmpint(g_unlink(path), ==, 0);
}

static void
test_missing_file(void)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(WowamZip) zip = NULL;

	zip = wowam_zip_open("/nonexistent/wowam/addon.zip", &error);
	g_assert_null(zip);
	g_assert_nonnull(error);
}

int
main(
    int     argc,
    char  **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/zip/central-directory", test_reads_central_directory);
	g_test_add_func("/zip/top-level-directories", test_top_level_directories);
	g_test_add_func("/zip/extract", test_extracts_contents);
	g_test_add_func("/zip/bad-checksum", test_rejects_bad_checksum);
	g_test_add_func("/zip/unsafe-paths", test_refuses_unsafe_paths);
	g_test_add_func("/zip/rubbish", test_rejects_rubbish);
	g_test_add_func("/zip/missing-file", test_missing_file);

	return g_test_run();
}
