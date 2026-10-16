/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* test-murmur2.c - GTest suite for the CurseForge fingerprint helper */

/* The expected hashes below were produced by transcribing the MurmurHash2
 * reference a second time, independently, in Python and comparing the two
 * implementations; they are regression anchors, not values published by
 * CurseForge.  See docs/fingerprinting.org for how to validate them against
 * the live API.
 */

#include "wowam.h"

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

/* Real values published by CurseForge, collected from the modules array of a
 * file record and verified against the file's own contents.  These are the
 * only vectors here that come from the service rather than from a second
 * implementation of the algorithm, which makes them the ones that would catch
 * a wrong aggregation rule.  See docs/fingerprinting.org. */
static void
test_combine_published_vectors(void)
{
	/* BrinyBest v1.8.1, file 8905566: BrinyBest.toc, BrinyBest.lua. */
	const guint32 brinybest[] = { 149395414U, 2622024983U };

	/* !BugGrabber v12.1.0, file 8907587: BugGrabber.lua, !BugGrabber.toc. */
	const guint32 buggrabber[] = { 2195024275U, 3073949906U };

	/* The MaxDps class modules, each a .toc plus main.lua. */
	const guint32 paladin[] = { 1204859565U, 3139367884U };
	const guint32 monk[] = { 543414905U, 4274600757U };
	const guint32 priest[] = { 2068699642U, 4140159625U };
	const guint32 warrior[] = { 3275201835U, 3736946770U };
	const guint32 hunter[] = { 1620463378U, 1913122894U };
	const guint32 druid[] = { 1762915957U, 3253221655U };

	g_assert_cmpuint(wowam_murmur2_combine(brinybest, 2), ==, 1812932048U);
	g_assert_cmpuint(wowam_murmur2_combine(buggrabber, 2), ==, 786183090U);
	g_assert_cmpuint(wowam_murmur2_combine(paladin, 2), ==, 4006448118U);
	g_assert_cmpuint(wowam_murmur2_combine(monk, 2), ==, 1012445340U);
	g_assert_cmpuint(wowam_murmur2_combine(priest, 2), ==, 2057874391U);
	g_assert_cmpuint(wowam_murmur2_combine(warrior, 2), ==, 2450601142U);
	g_assert_cmpuint(wowam_murmur2_combine(hunter, 2), ==, 1126040322U);
	g_assert_cmpuint(wowam_murmur2_combine(druid, 2), ==, 3038244075U);
}

/* The fold sorts its input, so the caller's order must not matter. */
static void
test_combine_is_order_independent(void)
{
	const guint32 forward[] = { 149395414U, 2622024983U };
	const guint32 backward[] = { 2622024983U, 149395414U };

	g_assert_cmpuint(wowam_murmur2_combine(forward, 2),
	                 ==,
	                 wowam_murmur2_combine(backward, 2));
}

/* Sorting must be unsigned.  These two values straddle 2^31, so treating them
 * as signed would reverse them and change the result. */
static void
test_combine_sorts_unsigned(void)
{
	const guint32 pair[] = { 1204859565U, 3139367884U };
	g_autofree gchar *unsigned_order = NULL;
	g_autofree gchar *signed_order = NULL;

	unsigned_order = g_strdup_printf("%u%u", 1204859565U, 3139367884U);
	signed_order = g_strdup_printf("%u%u", 3139367884U, 1204859565U);

	g_assert_cmpuint(wowam_murmur2_combine(pair, 2),
	                 ==,
	                 wowam_murmur2_hash((const guint8 *)unsigned_order,
	                                    strlen(unsigned_order),
	                                    WOWAM_FINGERPRINT_SEED));
	g_assert_cmpuint(wowam_murmur2_combine(pair, 2),
	                 !=,
	                 wowam_murmur2_hash((const guint8 *)signed_order,
	                                    strlen(signed_order),
	                                    WOWAM_FINGERPRINT_SEED));
}

static void
test_combine_edges(void)
{
	const guint32 one[] = { 12345U };
	g_autofree gchar *decimal = NULL;

	g_assert_cmpuint(wowam_murmur2_combine(NULL, 0), ==, 0);

	/* A single file folds to a hash of just that one decimal string. */
	decimal = g_strdup_printf("%u", 12345U);
	g_assert_cmpuint(wowam_murmur2_combine(one, 1),
	                 ==,
	                 wowam_murmur2_hash((const guint8 *)decimal,
	                                    strlen(decimal),
	                                    WOWAM_FINGERPRINT_SEED));
}

/* Builds a throwaway addon folder and returns its path. */
static gchar *
make_addon(
    const gchar    *name,
    const gchar    *toc_body,
    const gchar   **extra_files
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *toc = NULL;
	gsize i;

	root = g_dir_make_tmp("wowam-addon-XXXXXX", &error);
	g_assert_no_error(error);

	folder = g_build_filename(root, name, NULL);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);

	toc = g_strdup_printf("%s.toc", name);
	{
		g_autofree gchar *path = g_build_filename(folder, toc, NULL);

		g_file_set_contents(path, toc_body, -1, &error);
		g_assert_no_error(error);
	}

	for (i = 0; NULL != extra_files && NULL != extra_files[i]; i += 2) {
		g_autofree gchar *path = NULL;
		g_autofree gchar *parent = NULL;

		path = g_build_filename(folder, extra_files[i], NULL);
		parent = g_path_get_dirname(path);
		g_assert_cmpint(g_mkdir_with_parents(parent, 0755), ==, 0);
		g_file_set_contents(path, extra_files[i + 1], -1, &error);
		g_assert_no_error(error);
	}

	return g_steal_pointer(&folder);
}

/* The manifest walk must take the .toc and the files it lists, and ignore a
 * file that is present but unreferenced. */
static void
test_addon_follows_the_manifest(void)
{
	const gchar *extra[] = {
		"Core.lua", "-- core\n",
		"Orphan.lua", "-- never listed\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 toc_fingerprint;
	guint32 core_fingerprint;
	guint32 expected;
	guint32 actual;
	gsize count;
	guint32 pair[2];

	folder = make_addon("Thing", "## Interface: 110007\nCore.lua\n", extra);

	{
		g_autofree gchar *path = g_build_filename(folder, "Thing.toc", NULL);

		g_assert_true(wowam_murmur2_fingerprint_file(path, WOWAM_FINGERPRINT_SEED,
		                                             TRUE, &toc_fingerprint, &error));
		g_assert_no_error(error);
	}
	{
		g_autofree gchar *path = g_build_filename(folder, "Core.lua", NULL);

		g_assert_true(wowam_murmur2_fingerprint_file(path, WOWAM_FINGERPRINT_SEED,
		                                             TRUE, &core_fingerprint, &error));
		g_assert_no_error(error);
	}

	pair[0] = toc_fingerprint;
	pair[1] = core_fingerprint;
	expected = wowam_murmur2_combine(pair, 2);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_addon(folder, &actual, &count, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(count, ==, 2);
	g_assert_cmpuint(actual, ==, expected);
}

/* An entry carrying a load condition does not contribute, nor does one that
 * does not exist, so only the .toc itself is left.  Excluding conditional
 * entries is what CurseForge does; counting Retail.lua here would make every
 * addon that uses a load condition unrecognisable. */
static void
test_addon_handles_toc_syntax(void)
{
	const gchar *extra[] = {
		"Retail.lua", "-- retail\n",
		"Plain.lua", "-- plain\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 fingerprint;
	gsize count;

	folder = make_addon("Cond",
	                    "## Interface: 110007\n"
	                    "\n"
	                    "Plain.lua\n"
	                    "Retail.lua [AllowLoadGameType standard]\n"
	                    "Locale\\[TextLocale].lua [AllowLoadTextLocale deDE]\n"
	                    "Missing.lua\n"
	                    "## Title: ignored\n",
	                    extra);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_addon(folder, &fingerprint, &count, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(count, ==, 2);
}

/* Script and Include elements pull in further files, and a reference that
 * climbs out of the addon folder is ignored rather than followed. */
static void
test_addon_follows_xml_includes(void)
{
	const gchar *extra[] = {
		"embeds.xml",
			"<Ui>\n"
			"<Script file=\"Libs\\Lib.lua\"/>\n"
			"<Include file=\"..\\FrameXML\\UI.xsd\"/>\n"
			"</Ui>\n",
		"Libs/Lib.lua", "-- lib\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 fingerprint;
	gsize count;

	folder = make_addon("Embed", "## Interface: 110007\nembeds.xml\n", extra);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_addon(folder, &fingerprint, &count, &error));
	g_assert_no_error(error);

	/* Embed.toc, embeds.xml and Libs/Lib.lua; the .xsd escapes the folder. */
	g_assert_cmpuint(count, ==, 3);
}

/* A reference is resolved the way Windows resolves it, ignoring case.  Real
 * addons rely on this - TomTom lists Themes\\waypointThemeRegistry.lua for a
 * file named WaypointThemeRegistry.lua - and a case sensitive lookup drops
 * the file, which changes the fingerprint to one that matches nothing. */
static void
test_addon_resolves_case_insensitively(void)
{
	const gchar *extra[] = {
		"Themes/WaypointRegistry.lua", "-- registry\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 fingerprint;
	gsize count;

	folder = make_addon("Case",
	                    "## Interface: 110007\n"
	                    "Themes\\waypointregistry.LUA\n",
	                    extra);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_addon(folder, &fingerprint, &count, &error));
	g_assert_no_error(error);

	/* Case.toc and Themes/WaypointRegistry.lua. */
	g_assert_cmpuint(count, ==, 2);
}

/* Only a self closing element with file=" and no spaces around the equals is
 * a reference.  CurseForge accepts no more than that, so a file named by a
 * looser spelling is absent from the published fingerprint and must be left
 * out here as well. */
static void
test_addon_requires_strict_reference_syntax(void)
{
	const gchar *extra[] = {
		"embeds.xml",
			"<Ui>\n"
			"<Script file=\"Good.lua\"/>\n"
			"<Script file = \"Spaced.lua\"/>\n"
			"<Script file=\"Closed.lua\"></Script>\n"
			"</Ui>\n",
		"Good.lua", "-- good\n",
		"Spaced.lua", "-- spaced\n",
		"Closed.lua", "-- closed\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 fingerprint;
	gsize count;

	folder = make_addon("Strict", "## Interface: 110007\nembeds.xml\n", extra);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_addon(folder, &fingerprint, &count, &error));
	g_assert_no_error(error);

	/* Strict.toc, embeds.xml and Good.lua only. */
	g_assert_cmpuint(count, ==, 3);
}

/* Markup inside an XML comment is not a reference.  Addons disable an Include
 * by commenting it out, and the game never loads what it names. */
static void
test_addon_ignores_commented_references(void)
{
	const gchar *extra[] = {
		"embeds.xml",
			"<Ui>\n"
			"<Script file=\"Live.lua\"/>\n"
			"<!-- <Script file=\"Dead.lua\"/> -->\n"
			"</Ui>\n",
		"Live.lua", "-- live\n",
		"Dead.lua", "-- dead\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 fingerprint;
	gsize count;

	folder = make_addon("Commented", "## Interface: 110007\nembeds.xml\n", extra);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_addon(folder, &fingerprint, &count, &error));
	g_assert_no_error(error);

	/* Commented.toc, embeds.xml and Live.lua. */
	g_assert_cmpuint(count, ==, 3);
}

/* Bindings.xml is loaded by the game without any .toc listing it, so it
 * contributes; and a bundled library's own .toc is never loaded, so neither
 * it nor the files only it lists contribute. */
static void
test_addon_implicit_and_nested_manifests(void)
{
	const gchar *extra[] = {
		"Bindings.xml", "<Bindings/>\n",
		"Libs/Inner/Inner.toc", "## Interface: 110007\nOnly.lua\n",
		"Libs/Inner/Only.lua", "-- only the nested toc lists this\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 fingerprint;
	gsize count;

	folder = make_addon("Implicit", "## Interface: 110007\n", extra);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_addon(folder, &fingerprint, &count, &error));
	g_assert_no_error(error);

	/* Implicit.toc and Bindings.xml; nothing under Libs/Inner. */
	g_assert_cmpuint(count, ==, 2);
}

/* The extension rule is the other candidate, and it selects by extension
 * regardless of what the .toc says. */
static void
test_folder_selects_by_extension(void)
{
	const gchar *extra[] = {
		"Core.lua", "-- core\n",
		"Orphan.lua", "-- never listed\n",
		"README.md", "# notes\n",
		NULL, NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = NULL;
	guint32 fingerprint;
	gsize count;

	folder = make_addon("Ext", "## Interface: 110007\nCore.lua\n", extra);

	count = 0;
	g_assert_true(wowam_murmur2_fingerprint_folder(folder, NULL, TRUE,
	                                              &fingerprint, &count, &error));
	g_assert_no_error(error);

	/* Ext.toc, Core.lua and Orphan.lua; README.md is not a listed extension. */
	g_assert_cmpuint(count, ==, 3);
}

static void
test_folder_without_contributors(void)
{
	const gchar *extra[] = { NULL, NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *empty = NULL;
	guint32 fingerprint;
	gsize count;

	(void)extra;

	root = g_dir_make_tmp("wowam-empty-XXXXXX", &error);
	g_assert_no_error(error);
	empty = g_build_filename(root, "Nothing", NULL);
	g_assert_cmpint(g_mkdir_with_parents(empty, 0755), ==, 0);

	fingerprint = 1;
	count = 1;
	g_assert_true(wowam_murmur2_fingerprint_addon(empty, &fingerprint, &count, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(count, ==, 0);
	g_assert_cmpuint(fingerprint, ==, 0);

	fingerprint = 1;
	count = 1;
	g_assert_true(wowam_murmur2_fingerprint_folder(empty, NULL, TRUE,
	                                              &fingerprint, &count, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(count, ==, 0);
	g_assert_cmpuint(fingerprint, ==, 0);
}

static void
test_addon_missing_folder(void)
{
	g_autoptr(GError) error = NULL;
	guint32 fingerprint;

	g_assert_false(wowam_murmur2_fingerprint_addon("/nonexistent/wowam/Addon",
	                                              &fingerprint, NULL, &error));
	g_assert_nonnull(error);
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
	g_test_add_func("/combine/published-vectors", test_combine_published_vectors);
	g_test_add_func("/combine/order-independent", test_combine_is_order_independent);
	g_test_add_func("/combine/sorts-unsigned", test_combine_sorts_unsigned);
	g_test_add_func("/combine/edges", test_combine_edges);
	g_test_add_func("/addon/follows-manifest", test_addon_follows_the_manifest);
	g_test_add_func("/addon/toc-syntax", test_addon_handles_toc_syntax);
	g_test_add_func("/addon/xml-includes", test_addon_follows_xml_includes);
	g_test_add_func("/addon/case-insensitive",
	                test_addon_resolves_case_insensitively);
	g_test_add_func("/addon/strict-references",
	                test_addon_requires_strict_reference_syntax);
	g_test_add_func("/addon/commented-references",
	                test_addon_ignores_commented_references);
	g_test_add_func("/addon/implicit-and-nested",
	                test_addon_implicit_and_nested_manifests);
	g_test_add_func("/addon/missing-folder", test_addon_missing_folder);
	g_test_add_func("/folder/by-extension", test_folder_selects_by_extension);
	g_test_add_func("/folder/no-contributors", test_folder_without_contributors);

	return g_test_run();
}
