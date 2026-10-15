/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-types.c - Error quark and version accessors */

#ifndef WOWAM_COMPILATION
#define WOWAM_COMPILATION
#endif
#include "wowam.h"

/**
 * wowam_error_quark:
 *
 * Returns the #GQuark for the wowam error domain.
 *
 * Returns: the error quark
 */
GQuark
wowam_error_quark(void)
{
	return g_quark_from_static_string("wowam-error-quark");
}

/**
 * wowam_get_version:
 * @major: (out) (optional): location for the major version
 * @minor: (out) (optional): location for the minor version
 * @micro: (out) (optional): location for the micro version
 *
 * Retrieves the version this binary was built from.  The values come from the
 * generated wowam-version.h, which the build derives from config.mk, so they
 * cannot drift from the version the build system reports.
 */
void
wowam_get_version(
    guint  *major,
    guint  *minor,
    guint  *micro
){
	if (NULL != major) {
		*major = WOWAM_VERSION_MAJOR;
	}

	if (NULL != minor) {
		*minor = WOWAM_VERSION_MINOR;
	}

	if (NULL != micro) {
		*micro = WOWAM_VERSION_MICRO;
	}
}

/**
 * wowam_get_version_string:
 *
 * Retrieves the version string this binary was built from.
 *
 * Returns: (transfer none): the version string
 */
const gchar *
wowam_get_version_string(void)
{
	return WOWAM_VERSION_STRING;
}
