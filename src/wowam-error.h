/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-error.h - Error domain and codes */

#ifndef WOWAM_ERROR_H
#define WOWAM_ERROR_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

G_BEGIN_DECLS

/**
 * WOWAM_ERROR:
 *
 * Error domain for wowam operations.  Errors in this domain will be from the
 * #WowamError enumeration.
 *
 * Failures that originate inside GLib keep their own domain - a failed
 * g_file_get_contents() stays a %G_FILE_ERROR - so that the cause is not
 * obscured.  This domain is for the failures wowam itself decides on.
 */
#define WOWAM_ERROR (wowam_error_quark())

GQuark wowam_error_quark(void);

/**
 * WowamError:
 * @WOWAM_ERROR_USAGE: A command was given the wrong arguments.
 * @WOWAM_ERROR_CONFIG_PARSE: The configuration or state file is not valid YAML.
 * @WOWAM_ERROR_NO_API_KEY: No CurseForge API key is configured.
 * @WOWAM_ERROR_API_KEY_REJECTED: CurseForge refused the API key.
 * @WOWAM_ERROR_API_REQUEST: An API request failed for another reason.
 * @WOWAM_ERROR_API_UNREACHABLE: The API host could not be reached.
 * @WOWAM_ERROR_RATE_LIMITED: CurseForge is rate limiting this key.
 * @WOWAM_ERROR_NOT_FOUND: A project, file or installation does not exist.
 * @WOWAM_ERROR_AMBIGUOUS: Several candidates matched where one was needed.
 * @WOWAM_ERROR_HOST_UNREACHABLE: The ssh destination could not be reached.
 * @WOWAM_ERROR_REMOTE_COMMAND: A command on the remote machine failed.
 * @WOWAM_ERROR_ARCHIVE: An addon archive is malformed or unsafe.
 * @WOWAM_ERROR_CHECKSUM: A download did not match its published checksum.
 * @WOWAM_ERROR_NOT_DISTRIBUTABLE: The project forbids API downloads of a file.
 * @WOWAM_ERROR_GENERAL: General error.
 *
 * Error codes for the %WOWAM_ERROR domain, grouped by subsystem.
 */
typedef enum
{
	WOWAM_ERROR_USAGE = 1,

	/* Configuration and state */
	WOWAM_ERROR_CONFIG_PARSE,

	/* CurseForge API */
	WOWAM_ERROR_NO_API_KEY,
	WOWAM_ERROR_API_KEY_REJECTED,
	WOWAM_ERROR_API_REQUEST,
	WOWAM_ERROR_API_UNREACHABLE,
	WOWAM_ERROR_RATE_LIMITED,

	/* Resolution */
	WOWAM_ERROR_NOT_FOUND,
	WOWAM_ERROR_AMBIGUOUS,

	/* Remote installations */
	WOWAM_ERROR_HOST_UNREACHABLE,
	WOWAM_ERROR_REMOTE_COMMAND,

	/* Archives and downloads */
	WOWAM_ERROR_ARCHIVE,
	WOWAM_ERROR_CHECKSUM,
	WOWAM_ERROR_NOT_DISTRIBUTABLE,

	WOWAM_ERROR_GENERAL,
} WowamError;

G_END_DECLS

#endif /* WOWAM_ERROR_H */
