/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-murmur2.c - CurseForge addon fingerprinting */

/* CurseForge identifies an installed addon folder by hashing one of its files
 * with MurmurHash2 and asking the server which project owns that hash.  Two
 * details differ from a textbook MurmurHash2 call:
 *
 *   1. The byte stream is normalized first - every tab, line feed, carriage
 *      return and space is dropped - so that line-ending churn and trailing
 *      whitespace do not change the fingerprint.
 *   2. The seed is 1, not 0, and the length mixed into the initial state is
 *      the length *after* normalization.
 *
 * The MurmurHash2 round itself is the reference implementation by Austin
 * Appleby (public domain).
 */

#include "wowam.h"

#include <stdlib.h>
#include <string.h>

/* Mixing constants from the reference MurmurHash2. */
#define MURMUR2_MULTIPLIER  (0x5bd1e995U)
#define MURMUR2_ROTATION    (24)
#define MURMUR2_FINAL_SHIFT_1   (13)
#define MURMUR2_FINAL_SHIFT_2   (15)

/* Bytes stripped before hashing: tab, LF, CR, space. */
#define BYTE_TAB            (0x09)
#define BYTE_LINE_FEED      (0x0a)
#define BYTE_CARRIAGE_RET   (0x0d)
#define BYTE_SPACE          (0x20)

/* qsort comparator: ascending, unsigned.  CurseForge sorts the fingerprints
 * as unsigned values - treating them as signed int32 puts everything above
 * 2^31 first and produces a different folder fingerprint. */
static int
compare_fingerprints(
    const void     *left,
    const void     *right
){
	guint32 a;
	guint32 b;

	a = *(const guint32 *)left;
	b = *(const guint32 *)right;

	if (a < b) {
		return -1;
	}

	if (a > b) {
		return 1;
	}

	return 0;
}

/* TRUE when @name ends in a dot followed by one of @extensions, compared
 * case insensitively. */
static gboolean
extension_matches(
    const gchar          *name,
    const gchar * const  *extensions
){
	const gchar *dot;
	gsize i;

	dot = strrchr(name, '.');
	if (NULL == dot || '\0' == dot[1]) {
		return FALSE;
	}

	for (i = 0; NULL != extensions[i]; i++) {
		if (0 == g_ascii_strcasecmp(dot + 1, extensions[i])) {
			return TRUE;
		}
	}

	return FALSE;
}

/**
 * wowam_murmur2_normalize:
 * @data: (array length=length) (inout): buffer to normalize in place
 * @length: number of bytes in @data
 *
 * Removes every whitespace byte CurseForge ignores (tab, line feed, carriage
 * return, space) by compacting @data towards its start.  The buffer is
 * rewritten in place; bytes past the returned length are left as garbage and
 * must not be read.
 *
 * Returns: the number of bytes retained at the start of @data
 */
gsize
wowam_murmur2_normalize(
    guint8     *data,
    gsize       length
){
	gsize read_index;
	gsize write_index;

	g_return_val_if_fail(data != NULL || length == 0, 0);

	/* Single forward pass: copy every byte that is not stripped whitespace
	 * down over the gap left by the bytes already dropped.  write_index can
	 * never run ahead of read_index, so overlapping copies are safe. */
	write_index = 0;
	for (read_index = 0; read_index < length; read_index++) {
		switch (data[read_index]) {
		case BYTE_TAB:
		case BYTE_LINE_FEED:
		case BYTE_CARRIAGE_RET:
		case BYTE_SPACE:
			continue;

		default:
			break;
		}

		data[write_index] = data[read_index];
		write_index++;
	}

	return write_index;
}

/**
 * wowam_murmur2_hash:
 * @data: (array length=length): bytes to hash
 * @length: number of bytes in @data
 * @seed: initial hash state; CurseForge uses %WOWAM_FINGERPRINT_SEED
 *
 * Computes the 32 bit MurmurHash2 of @data.  The input is read as a stream of
 * little endian 32 bit words regardless of host byte order, so the result is
 * identical on x86_64 and aarch64.
 *
 * Returns: the MurmurHash2 of @data
 */
guint32
wowam_murmur2_hash(
    const guint8   *data,
    gsize           length,
    guint32         seed
){
	const guint32 multiplier = MURMUR2_MULTIPLIER;
	guint32 hash;
	guint32 block;

	g_return_val_if_fail(data != NULL || length == 0, 0);

	/* The length is folded into the initial state, which is why normalizing
	 * before hashing changes the result rather than just skipping bytes. */
	hash = seed ^ (guint32)length;

	/* Body: consume four bytes at a time, assembled little endian by hand so
	 * the hash does not depend on host endianness or pointer alignment. */
	while (length >= 4) {
		block = (guint32)data[0]
		      | ((guint32)data[1] << 8)
		      | ((guint32)data[2] << 16)
		      | ((guint32)data[3] << 24);

		block *= multiplier;
		block ^= block >> MURMUR2_ROTATION;
		block *= multiplier;

		hash *= multiplier;
		hash ^= block;

		data += 4;
		length -= 4;
	}

	/* Tail: fold the remaining one to three bytes in, most significant
	 * first, then mix once.  Deliberate fallthrough, as in the reference. */
	switch (length) {
	case 3:
		hash ^= (guint32)data[2] << 16;
		/* fall through */

	case 2:
		hash ^= (guint32)data[1] << 8;
		/* fall through */

	case 1:
		hash ^= (guint32)data[0];
		hash *= multiplier;
		break;

	default:
		break;
	}

	/* Finalization: force the last few bytes to avalanche. */
	hash ^= hash >> MURMUR2_FINAL_SHIFT_1;
	hash *= multiplier;
	hash ^= hash >> MURMUR2_FINAL_SHIFT_2;

	return hash;
}

/**
 * wowam_murmur2_fingerprint_file:
 * @path: (type filename): file to fingerprint
 * @seed: hash seed; CurseForge uses %WOWAM_FINGERPRINT_SEED
 * @normalize: %TRUE to strip whitespace bytes first, as CurseForge does
 * @out_fingerprint: (out): location for the resulting fingerprint
 * @error: (nullable): return location for a #GError
 *
 * Reads @path into memory, optionally normalizes it, and hashes it.  The whole
 * file is buffered because the length has to be known before the first mixing
 * round; addon .toc files are a few kilobytes, so this is not a concern.
 *
 * Returns: %TRUE on success, %FALSE with @error set on failure
 */
gboolean
wowam_murmur2_fingerprint_file(
    const gchar    *path,
    guint32         seed,
    gboolean        normalize,
    guint32        *out_fingerprint,
    GError        **error
){
	g_autofree gchar *contents = NULL;
	gsize length;

	g_return_val_if_fail(path != NULL, FALSE);
	g_return_val_if_fail(out_fingerprint != NULL, FALSE);

	length = 0;
	if (!g_file_get_contents(path, &contents, &length, error)) {
		return FALSE;
	}

	if (normalize) {
		length = wowam_murmur2_normalize((guint8 *)contents, length);
	}

	*out_fingerprint = wowam_murmur2_hash((const guint8 *)contents, length, seed);
	return TRUE;
}

/**
 * wowam_murmur2_combine:
 * @fingerprints: (array length=count): per-file fingerprints, in any order
 * @count: number of entries in @fingerprints
 *
 * Folds the fingerprints of the files in one addon folder into the single
 * value CurseForge publishes for that folder in a file record's modules
 * array.  The fingerprints are sorted ascending as unsigned values, their
 * decimal representations are concatenated with no separator, and that byte
 * string is hashed with %WOWAM_FINGERPRINT_SEED.
 *
 * Sorting is why the caller may pass them in any order, and it is also why
 * this is not simply a hash of the directory: the result does not depend on
 * directory iteration order, which differs between filesystems.
 *
 * Returns: the folder fingerprint, or 0 when @count is 0
 */
guint32
wowam_murmur2_combine(
    const guint32  *fingerprints,
    gsize           count
){
	g_autoptr(GString) joined = NULL;
	g_autofree guint32 *sorted = NULL;
	gsize i;

	g_return_val_if_fail(fingerprints != NULL || count == 0, 0);

	if (0 == count) {
		return 0;
	}

	/* Sort a copy: the caller's array is const, and callers reuse it. */
	sorted = g_new(guint32, count);
	memcpy(sorted, fingerprints, count * sizeof(guint32));
	qsort(sorted, count, sizeof(guint32), compare_fingerprints);

	joined = g_string_new(NULL);
	for (i = 0; i < count; i++) {
		g_string_append_printf(joined, "%u", sorted[i]);
	}

	return wowam_murmur2_hash((const guint8 *)joined->str,
	                          joined->len,
	                          WOWAM_FINGERPRINT_SEED);
}

/* Appends every file under @path whose extension is listed in @extensions to
 * @files, as newly allocated absolute paths.  Recurses when asked. */
static gboolean
collect_files(
    const gchar          *path,
    const gchar * const  *extensions,
    gboolean              recursive,
    GPtrArray            *files,
    GError              **error
){
	g_autoptr(GDir) dir = NULL;
	const gchar *name;

	dir = g_dir_open(path, 0, error);
	if (NULL == dir) {
		return FALSE;
	}

	while (NULL != (name = g_dir_read_name(dir))) {
		g_autofree gchar *child = g_build_filename(path, name, NULL);

		if (g_file_test(child, G_FILE_TEST_IS_DIR)) {
			if (recursive) {
				if (!collect_files(child, extensions, recursive, files, error)) {
					return FALSE;
				}
			}

			continue;
		}

		if (extension_matches(name, extensions)) {
			g_ptr_array_add(files, g_steal_pointer(&child));
		}
	}

	return TRUE;
}

/**
 * wowam_murmur2_fingerprint_folder:
 * @path: (type filename): an addon folder, e.g. Interface/AddOns/DBM-Core
 * @extensions: (array zero-terminated=1): lower case extensions without a
 *   dot; %NULL for %WOWAM_FINGERPRINT_EXTENSIONS
 * @recursive: %TRUE to descend into subdirectories
 * @out_fingerprint: (out): location for the folder fingerprint
 * @out_file_count: (out) (optional): how many files contributed
 * @error: (nullable): return location for a #GError
 *
 * Computes the fingerprint CurseForge publishes for an addon folder: every
 * contributing file is fingerprinted on its own, and the results are folded
 * together by wowam_murmur2_combine().
 *
 * A folder with no contributing files yields a fingerprint of 0 and a count
 * of 0, which callers should treat as "do not ask the server about this one"
 * rather than as a real fingerprint.
 *
 * Returns: %TRUE on success, %FALSE with @error set on failure
 */
gboolean
wowam_murmur2_fingerprint_folder(
    const gchar          *path,
    const gchar * const  *extensions,
    gboolean              recursive,
    guint32              *out_fingerprint,
    gsize                *out_file_count,
    GError              **error
){
	static const gchar * const defaults[] = WOWAM_FINGERPRINT_EXTENSIONS;
	g_autoptr(GPtrArray) files = NULL;
	g_autofree guint32 *fingerprints = NULL;
	guint i;

	g_return_val_if_fail(path != NULL, FALSE);
	g_return_val_if_fail(out_fingerprint != NULL, FALSE);

	if (NULL == extensions) {
		extensions = defaults;
	}

	files = g_ptr_array_new_with_free_func(g_free);
	if (!collect_files(path, extensions, recursive, files, error)) {
		return FALSE;
	}

	if (NULL != out_file_count) {
		*out_file_count = files->len;
	}

	if (0 == files->len) {
		*out_fingerprint = 0;
		return TRUE;
	}

	fingerprints = g_new0(guint32, files->len);
	for (i = 0; i < files->len; i++) {
		const gchar *file = g_ptr_array_index(files, i);

		if (!wowam_murmur2_fingerprint_file(file,
		                                   WOWAM_FINGERPRINT_SEED,
		                                   TRUE,
		                                   &fingerprints[i],
		                                   error)) {
			return FALSE;
		}
	}

	*out_fingerprint = wowam_murmur2_combine(fingerprints, files->len);
	return TRUE;
}

/* Extension lists used by the manifest walk below. */
static const gchar * const xml_extension[] = { "xml", NULL };
static const gchar * const toc_extension[] = { "toc", NULL };

/* Files the game loads without being asked, so they contribute to an addon's
 * fingerprint even though no .toc lists them.  Matched case insensitively
 * against the folder's top level. */
static const gchar * const implicit_files[] = { "Bindings.xml", NULL };

/* Records every file under @path in @index, keyed by its lower cased path
 * relative to the addon folder and valued by the path as it is really
 * spelled.  @prefix is the directory being scanned, relative to the addon
 * folder, or "" for the folder itself.
 *
 * The index exists because .toc and .xml references are written for Windows,
 * where lookups ignore case: an addon may list Themes\\waypointRegistry.lua
 * for a file actually named WaypointRegistry.lua.  Resolving references with
 * a plain stat() therefore drops real files on a case sensitive filesystem,
 * and a fingerprint computed from a short file set matches nothing. */
static void
index_folder(
    const gchar    *path,
    const gchar    *prefix,
    GHashTable     *index
){
	g_autoptr(GDir) dir = NULL;
	const gchar *name;

	dir = g_dir_open(path, 0, NULL);
	if (NULL == dir) {
		return;
	}

	while (NULL != (name = g_dir_read_name(dir))) {
		g_autofree gchar *child = g_build_filename(path, name, NULL);
		g_autofree gchar *relative = NULL;
		g_autofree gchar *key = NULL;

		relative = ('\0' == prefix[0])
			? g_strdup(name)
			: g_strconcat(prefix, "/", name, NULL);

		if (g_file_test(child, G_FILE_TEST_IS_DIR)) {
			index_folder(child, relative, index);
			continue;
		}

		if (!g_file_test(child, G_FILE_TEST_IS_REGULAR)) {
			continue;
		}

		/* First spelling wins; a case insensitive filesystem cannot present
		 * two entries that differ only in case anyway.  The key is built
		 * before the insert: C does not order argument evaluation, so
		 * stealing the value in the same call can leave the key reading a
		 * pointer that has already been cleared. */
		key = g_ascii_strdown(relative, -1);
		if (!g_hash_table_contains(index, key)) {
			g_hash_table_insert(index,
			                    g_steal_pointer(&key),
			                    g_steal_pointer(&relative));
		}
	}
}

/* Converts a reference as written in a .toc or .xml - Windows separators,
 * possibly with . and .. components - into a path relative to the addon
 * folder.  @base is the directory the referring file lives in, relative to
 * the addon folder, or "" for the folder itself.  Returns NULL when the
 * reference climbs above the addon folder, which addons do when they point
 * at Blizzard's own FrameXML. */
static gchar *
resolve_reference(
    const gchar    *base,
    const gchar    *reference
){
	g_autofree gchar *combined = NULL;
	g_auto(GStrv) parts = NULL;
	g_autoptr(GPtrArray) stack = NULL;
	gchar *slashed;
	gsize i;

	if ('\0' == reference[0]) {
		return NULL;
	}

	combined = ('\0' == base[0])
		? g_strdup(reference)
		: g_strconcat(base, "/", reference, NULL);

	/* .toc and .xml both use Windows separators. */
	for (slashed = combined; '\0' != *slashed; slashed++) {
		if ('\\' == *slashed) {
			*slashed = '/';
		}
	}

	stack = g_ptr_array_new();
	parts = g_strsplit(combined, "/", -1);

	for (i = 0; NULL != parts[i]; i++) {
		if ('\0' == parts[i][0] || 0 == g_strcmp0(parts[i], ".")) {
			continue;
		}

		if (0 == g_strcmp0(parts[i], "..")) {
			if (0 == stack->len) {
				/* Escapes the addon folder; not ours to fingerprint. */
				return NULL;
			}

			g_ptr_array_remove_index(stack, stack->len - 1);
			continue;
		}

		g_ptr_array_add(stack, parts[i]);
	}

	if (0 == stack->len) {
		return NULL;
	}

	g_ptr_array_add(stack, NULL);
	return g_strjoinv("/", (gchar **)stack->pdata);
}

/* Appends every path referenced by an .xml through a Script or Include
 * element.  The shape accepted is deliberately narrow:
 *
 *     <Script file="Core.lua"/>
 *
 * - the element name, one or more spaces, file="...", optional spaces, and a
 * self closing bracket.  CurseForge accepts no more than that, and matching
 * it exactly matters in both directions.  An addon that writes
 * <Script file = "x.lua"/> or <Script file="x.lua"></Script> has that file
 * left out of its published fingerprint, so counting it here would make the
 * folder unrecognisable; see docs/fingerprinting.org.
 *
 * Commented out markup is skipped, because the game never loads it. */
static void
collect_xml_references(
    const gchar    *contents,
    gsize           length,
    GPtrArray      *references
){
	const gchar *end = contents + length;
	const gchar *cursor;

	for (cursor = contents; cursor < end; cursor++) {
		const gchar *start;
		gsize remaining;

		if ('<' != *cursor) {
			continue;
		}

		remaining = (gsize)(end - cursor);

		/* Addons routinely disable an Include by wrapping it in a comment;
		 * the file it names then contributes nothing. */
		if (remaining >= 4 && 0 == strncmp(cursor, "<!--", 4)) {
			const gchar *close;

			close = g_strstr_len(cursor + 4, (gssize)(remaining - 4), "-->");
			if (NULL == close) {
				/* Unterminated: nothing after it can be a reference. */
				return;
			}

			cursor = close + 2;
			continue;
		}

		if (remaining > 7 && 0 == g_ascii_strncasecmp(cursor, "<Script", 7)) {
			cursor += 7;
		} else if (remaining > 8 && 0 == g_ascii_strncasecmp(cursor, "<Include", 8)) {
			cursor += 8;
		} else {
			continue;
		}

		/* At least one space has to separate the name from the attribute. */
		if (cursor >= end || !g_ascii_isspace(*cursor)) {
			cursor--;
			continue;
		}

		while (cursor < end && g_ascii_isspace(*cursor)) {
			cursor++;
		}

		/* No spaces are tolerated around the equals sign or the quote. */
		if ((gsize)(end - cursor) < 6 || 0 != g_ascii_strncasecmp(cursor, "file=\"", 6)) {
			cursor--;
			continue;
		}

		cursor += 6;
		start = cursor;
		while (cursor < end && '"' != *cursor) {
			cursor++;
		}

		if (cursor >= end) {
			return;
		}

		{
			g_autofree gchar *value = g_strndup(start, (gsize)(cursor - start));
			const gchar *tail = cursor + 1;

			while (tail < end && g_ascii_isspace(*tail)) {
				tail++;
			}

			/* Only a self closing element counts. */
			if ((gsize)(end - tail) >= 2 && 0 == strncmp(tail, "/>", 2)) {
				if ('\0' != value[0]) {
					g_ptr_array_add(references, g_steal_pointer(&value));
				}

				cursor = tail + 1;
			}
		}
	}
}

/* Adds one referenced file to the ordered set, then, when it is an .xml,
 * everything it references in turn.  Already seen paths and paths that do not
 * exist are skipped, which is how conditional and platform specific entries
 * in a .toc take care of themselves. */
static void
add_reference(
    const gchar    *root,
    GHashTable     *index,
    const gchar    *relative,
    GHashTable     *seen,
    GPtrArray      *ordered
){
	g_autofree gchar *key = NULL;
	g_autofree gchar *full = NULL;
	g_autofree gchar *contents = NULL;
	g_autoptr(GPtrArray) references = NULL;
	g_autofree gchar *base = NULL;
	const gchar *actual;
	const gchar *last_slash;
	gsize length;
	guint i;

	key = g_ascii_strdown(relative, -1);
	if (g_hash_table_contains(seen, key)) {
		return;
	}

	/* Resolve the reference the way the game does, ignoring case, and carry
	 * on with the name the file really has so the read below succeeds. */
	actual = g_hash_table_lookup(index, key);
	if (NULL == actual) {
		return;
	}

	relative = actual;
	full = g_build_filename(root, relative, NULL);

	g_hash_table_add(seen, g_steal_pointer(&key));
	g_ptr_array_add(ordered, g_strdup(relative));

	/* Only .xml files pull in further files. */
	if (!extension_matches(relative, xml_extension)) {
		return;
	}

	if (!g_file_get_contents(full, &contents, &length, NULL)) {
		return;
	}

	last_slash = strrchr(relative, '/');
	base = (NULL == last_slash)
		? g_strdup("")
		: g_strndup(relative, (gsize)(last_slash - relative));

	references = g_ptr_array_new_with_free_func(g_free);
	collect_xml_references(contents, length, references);

	for (i = 0; i < references->len; i++) {
		g_autofree gchar *child = NULL;

		child = resolve_reference(base, g_ptr_array_index(references, i));
		if (NULL != child) {
			add_reference(root, index, child, seen, ordered);
		}
	}
}

/* Walks one .toc: the file itself, then every path it lists, in order. */
static void
add_toc(
    const gchar    *root,
    GHashTable     *index,
    const gchar    *toc_name,
    GHashTable     *seen,
    GPtrArray      *ordered
){
	g_autofree gchar *full = NULL;
	g_autofree gchar *contents = NULL;
	g_auto(GStrv) lines = NULL;
	gsize i;

	add_reference(root, index, toc_name, seen, ordered);

	full = g_build_filename(root, toc_name, NULL);
	if (!g_file_get_contents(full, &contents, NULL, NULL)) {
		return;
	}

	lines = g_strsplit_set(contents, "\r\n", -1);
	for (i = 0; NULL != lines[i]; i++) {
		g_autofree gchar *trimmed = NULL;
		g_autofree gchar *resolved = NULL;

		trimmed = g_strdup(lines[i]);
		g_strstrip(trimmed);

		/* Blank lines separate sections; '#' introduces metadata. */
		if ('\0' == trimmed[0] || '#' == trimmed[0]) {
			continue;
		}

		/* Modern .toc files qualify entries with load conditions, as in
		 * "retail.lua [AllowLoadGameType standard]", and name whole families
		 * of files with a placeholder, as in "Locale\\[TextLocale].lua".
		 * Neither contributes: CurseForge takes a conditional entry to be a
		 * file it cannot resolve, so the published fingerprint is computed
		 * without it. */
		if (NULL != strchr(trimmed, '[')) {
			continue;
		}

		resolved = resolve_reference("", trimmed);
		if (NULL != resolved) {
			add_reference(root, index, resolved, seen, ordered);
		}
	}
}

/**
 * wowam_murmur2_fingerprint_addon:
 * @path: (type filename): an addon folder, e.g. Interface/AddOns/DBM-Core
 * @out_fingerprint: (out): location for the folder fingerprint
 * @out_file_count: (out) (optional): how many files contributed
 * @error: (nullable): return location for a #GError
 *
 * Computes an addon folder's fingerprint from its manifests: every .toc in
 * the folder, every path those .toc files list, and - following Script and
 * Include elements - every path reachable from the .xml files among them.
 * The resulting set is folded by wowam_murmur2_combine().
 *
 * This is the file set that matched the most published fingerprints when
 * measured against a real installation; see docs/fingerprinting.org for the
 * measurement and for the alternative that
 * wowam_murmur2_fingerprint_folder() implements.
 *
 * Returns: %TRUE on success, %FALSE with @error set on failure
 */
gboolean
wowam_murmur2_fingerprint_addon(
    const gchar  *path,
    guint32      *out_fingerprint,
    gsize        *out_file_count,
    GError      **error
){
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GHashTable) index = NULL;
	g_autoptr(GHashTable) seen = NULL;
	g_autoptr(GPtrArray) ordered = NULL;
	g_autoptr(GPtrArray) tocs = NULL;
	g_autofree guint32 *fingerprints = NULL;
	const gchar *name;
	gsize j;
	guint i;

	g_return_val_if_fail(path != NULL, FALSE);
	g_return_val_if_fail(out_fingerprint != NULL, FALSE);

	dir = g_dir_open(path, 0, error);
	if (NULL == dir) {
		return FALSE;
	}

	/* Collect the .toc files first and in a stable order, so the set does not
	 * depend on directory iteration order.  Only the folder's own top level
	 * is considered: a bundled library ships its own .toc, but the game never
	 * loads it, so it contributes nothing. */
	tocs = g_ptr_array_new_with_free_func(g_free);
	while (NULL != (name = g_dir_read_name(dir))) {
		g_autofree gchar *child = g_build_filename(path, name, NULL);

		if (!g_file_test(child, G_FILE_TEST_IS_REGULAR)) {
			continue;
		}

		if (extension_matches(name, toc_extension)) {
			g_ptr_array_add(tocs, g_strdup(name));
		}
	}

	g_ptr_array_sort_values(tocs, (GCompareFunc)g_ascii_strcasecmp);

	index = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	index_folder(path, "", index);

	seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	ordered = g_ptr_array_new_with_free_func(g_free);

	for (i = 0; i < tocs->len; i++) {
		add_toc(path, index, g_ptr_array_index(tocs, i), seen, ordered);
	}

	/* The game loads these on its own, so they count even when unlisted. */
	for (j = 0; NULL != implicit_files[j]; j++) {
		add_reference(path, index, implicit_files[j], seen, ordered);
	}

	if (NULL != out_file_count) {
		*out_file_count = ordered->len;
	}

	if (0 == ordered->len) {
		*out_fingerprint = 0;
		return TRUE;
	}

	fingerprints = g_new0(guint32, ordered->len);
	for (i = 0; i < ordered->len; i++) {
		g_autofree gchar *full = NULL;

		full = g_build_filename(path, g_ptr_array_index(ordered, i), NULL);
		if (!wowam_murmur2_fingerprint_file(full,
		                                   WOWAM_FINGERPRINT_SEED,
		                                   TRUE,
		                                   &fingerprints[i],
		                                   error)) {
			return FALSE;
		}
	}

	*out_fingerprint = wowam_murmur2_combine(fingerprints, ordered->len);
	return TRUE;
}
