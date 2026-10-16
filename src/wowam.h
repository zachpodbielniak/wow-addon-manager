/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam.h - Umbrella header for the wowam addon manager */

#ifndef WOWAM_H
#define WOWAM_H

/**
 * SECTION:wowam
 * @title: Wowam
 * @short_description: World of Warcraft addon management over the CurseForge API
 *
 * To use the core, include only this header:
 * |[<!-- language="C" -->
 * #include <wowam.h>
 * ]|
 *
 * The core owns every reusable operation; src/main.c is a thin command line
 * over it, and the test binaries link the same objects.
 */

#define WOWAM_INSIDE

/* Common types, errors and version */
#include "wowam-types.h"
#include "wowam-error.h"
#include "wowam-version.h"

/* Core: output, filesystem access, archives, fingerprinting */
#include "core/wowam-log.h"
#include "core/wowam-format.h"
#include "core/wowam-fs.h"
#include "core/wowam-zip.h"
#include "core/wowam-backup.h"
#include "core/wowam-murmur2.h"

/* Core: domain and transport */
#include "core/wowam-flavor.h"
#include "core/wowam-state.h"
#include "core/wowam-api.h"

/* Core: composition and the commands themselves */
#include "core/wowam-app.h"
#include "core/wowam-cmd.h"

#undef WOWAM_INSIDE

#endif /* WOWAM_H */
