/* murmur2.c - CurseForge addon fingerprinting.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * CurseForge identifies an installed addon folder by hashing one of its files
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

#include "murmur2.h"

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
