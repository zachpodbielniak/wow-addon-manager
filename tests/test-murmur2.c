/* test-murmur2.c - GTest suite for the CurseForge fingerprint helper.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * The expected hashes below were produced by transcribing the MurmurHash2
 * reference a second time, independently, in Python and comparing the two
 * implementations; they are regression anchors, not values published by
 * CurseForge.  See docs/fingerprinting.org for how to validate them against
 * the live API.
 */

#include "murmur2.h"

#include <glib/gstdio.h>
#include <string.h>

/* Hashes a NUL terminated string without touching it. */
static guint32
hash_string(
    const gchar    *text,
    guint32         seed
){
	return wowam_murmur2_hash((const guint8 *)text, strlen(text), seed);
}

/* Normalizes a copy of a NUL terminated string and hashes the result, which
 * is exactly what wowam does to an addon .toc file. */
static guint32
fingerprint_string(
    const gchar    *text
){
	g_autofree gchar *scratch = NULL;
	gsize length;

	scratch = g_strdup(text);
	length = wowam_murmur2_normalize((guint8 *)scratch, strlen(scratch));
	return wowam_murmur2_hash((const guint8 *)scratch, length,
	                          WOWAM_FINGERPRINT_SEED);
}

/* MurmurHash2 of an empty buffer with seed 0 is identically zero: the initial
 * state is 0 ^ 0, and every finalization step preserves zero.  This is the one
 * vector that can be derived from the algorithm by hand. */
static void
test_empty_seed_zero(void)
{
	g_assert_cmpuint(wowam_murmur2_hash(NULL, 0, 0), ==, 0);
	g_assert_cmpuint(hash_string("", 0), ==, 0);
}

/* Exercises the body loop (four byte blocks) and each tail length. */
static void
test_known_vectors(void)
{
	g_assert_cmpuint(hash_string("", 1), ==, 1540447798U);
	g_assert_cmpuint(hash_string("a", 1), ==, 626045324U);
	g_assert_cmpuint(hash_string("ab", 1), ==, 1692487918U);
	g_assert_cmpuint(hash_string("abc", 1), ==, 1621425345U);
	g_assert_cmpuint(hash_string("abcd", 1), ==, 3376380438U);
	g_assert_cmpuint(hash_string("hello", 1), ==, 2788266382U);
	g_assert_cmpuint(hash_string("hello world", 1), ==, 2213174766U);

	g_assert_cmpuint(hash_string("a", 0), ==, 2456313694U);
	g_assert_cmpuint(hash_string("abcd", 0), ==, 646393889U);
	g_assert_cmpuint(hash_string("hello", 0), ==, 3848350155U);
}

/* The four stripped bytes must be removed, and nothing else. */
static void
test_normalize_strips_whitespace(void)
{
	gchar buffer[] = "a b\tc\r\nd";
	gsize length;

	length = wowam_murmur2_normalize((guint8 *)buffer, strlen(buffer));
	g_assert_cmpuint(length, ==, 4);
	g_assert_cmpmem(buffer, length, "abcd", 4);
}

static void
test_normalize_keeps_other_bytes(void)
{
	gchar buffer[] = "\x01\x08\x0b\x0c\x0e\x1f!";
	gsize length;

	length = wowam_murmur2_normalize((guint8 *)buffer, strlen(buffer));
	g_assert_cmpuint(length, ==, 7);
	g_assert_cmpmem(buffer, length, "\x01\x08\x0b\x0c\x0e\x1f!", 7);
}

static void
test_normalize_all_whitespace(void)
{
	gchar buffer[] = " \t\r\n \t";
	gsize length;

	length = wowam_murmur2_normalize((guint8 *)buffer, strlen(buffer));
	g_assert_cmpuint(length, ==, 0);
}

/* A fingerprint must survive the two things that routinely change in a .toc
 * file without changing its content: line endings and indentation. */
static void
test_fingerprint_ignores_line_endings(void)
{
	g_assert_cmpuint(fingerprint_string("## Interface: 110007\n## Title: Test\n"),
	                 ==,
	                 fingerprint_string("## Interface: 110007\r\n## Title: Test\r\n"));

	g_assert_cmpuint(fingerprint_string("a b c"), ==, fingerprint_string("abc"));
	g_assert_cmpuint(fingerprint_string(" \t\r\n"), ==, fingerprint_string(""));
}

/* Normalization folds whitespace away, so the fingerprint of a spaced string
 * must differ from its plain MurmurHash2 at the same seed. */
static void
test_fingerprint_differs_from_raw(void)
{
	g_assert_cmpuint(fingerprint_string("hello world"),
	                 !=,
	                 hash_string("hello world", WOWAM_FINGERPRINT_SEED));
	g_assert_cmpuint(fingerprint_string("hello world"), ==, 2824650221U);
}

/* The file helper must agree with hashing the same bytes in memory. */
static void
test_fingerprint_file(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	const gchar *contents = "## Interface: 110007\n## Title: Test\n";
	guint32 fingerprint;
	gint fd;

	fd = g_file_open_tmp("wowam-test-XXXXXX.toc", &path, &error);
	g_assert_no_error(error);
	g_assert_cmpint(fd, >=, 0);
	g_close(fd, NULL);

	g_file_set_contents(path, contents, -1, &error);
	g_assert_no_error(error);

	fingerprint = 0;
	g_assert_true(wowam_murmur2_fingerprint_file(path,
	                                             WOWAM_FINGERPRINT_SEED,
	                                             TRUE,
	                                             &fingerprint,
	                                             &error));
	g_assert_no_error(error);
	g_assert_cmpuint(fingerprint, ==, fingerprint_string(contents));

	/* Without normalization it must match a plain hash of the same bytes. */
	fingerprint = 0;
	g_assert_true(wowam_murmur2_fingerprint_file(path,
	                                             WOWAM_FINGERPRINT_SEED,
	                                             FALSE,
	                                             &fingerprint,
	                                             &error));
	g_assert_no_error(error);
	g_assert_cmpuint(fingerprint, ==,
	                 hash_string(contents, WOWAM_FINGERPRINT_SEED));

	g_assert_cmpint(g_unlink(path), ==, 0);
}

static void
test_fingerprint_file_missing(void)
{
	g_autoptr(GError) error = NULL;
	guint32 fingerprint;

	fingerprint = 0;
	g_assert_false(wowam_murmur2_fingerprint_file("/nonexistent/wowam/x.toc",
	                                             WOWAM_FINGERPRINT_SEED,
	                                             TRUE,
	                                             &fingerprint,
	                                             &error));
	g_assert_nonnull(error);
}

/* Hashing in one call must equal hashing the identical bytes again: catches
 * accidental reads past the buffer or dependence on uninitialized state. */
static void
test_hash_is_deterministic(void)
{
	g_autofree guint8 *buffer = NULL;
	gsize i;

	buffer = g_malloc(1024);
	for (i = 0; i < 1024; i++) {
		buffer[i] = (guint8)(i * 37 + 11);
	}

	for (i = 0; i <= 1024; i++) {
		g_assert_cmpuint(wowam_murmur2_hash(buffer, i, WOWAM_FINGERPRINT_SEED),
		                 ==,
		                 wowam_murmur2_hash(buffer, i, WOWAM_FINGERPRINT_SEED));
	}
}

int
main(
    int     argc,
    char  **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/murmur2/empty-seed-zero", test_empty_seed_zero);
	g_test_add_func("/murmur2/known-vectors", test_known_vectors);
	g_test_add_func("/murmur2/normalize/whitespace",
	                test_normalize_strips_whitespace);
	g_test_add_func("/murmur2/normalize/other-bytes",
	                test_normalize_keeps_other_bytes);
	g_test_add_func("/murmur2/normalize/all-whitespace",
	                test_normalize_all_whitespace);
	g_test_add_func("/murmur2/fingerprint/line-endings",
	                test_fingerprint_ignores_line_endings);
	g_test_add_func("/murmur2/fingerprint/differs-from-raw",
	                test_fingerprint_differs_from_raw);
	g_test_add_func("/murmur2/fingerprint/file", test_fingerprint_file);
	g_test_add_func("/murmur2/fingerprint/file-missing",
	                test_fingerprint_file_missing);
	g_test_add_func("/murmur2/deterministic", test_hash_is_deterministic);

	return g_test_run();
}
