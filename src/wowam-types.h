/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-types.h - Forward declarations and common types */

#ifndef WOWAM_TYPES_H
#define WOWAM_TYPES_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>
#include <glib-object.h>

G_BEGIN_DECLS

/* ---- Plain struct forward declarations ----
 *
 * These are plain structs rather than GObjects: each has one owner, a single
 * lifetime bounded by one run of one command, and no need for properties,
 * signals or introspection.  Each has a free function registered with
 * G_DEFINE_AUTOPTR_CLEANUP_FUNC in its own header, so g_autoptr works
 * without the type system. */

typedef struct _WowamApi        WowamApi;
typedef struct _WowamDownload   WowamDownload;
typedef struct _WowamApp        WowamApp;
typedef struct _WowamConfig     WowamConfig;
typedef struct _WowamFs         WowamFs;
typedef struct _WowamState      WowamState;
typedef struct _WowamZip        WowamZip;

/* ---- Records with value semantics ---- */

typedef struct _WowamAddon      WowamAddon;
typedef struct _WowamFlavor     WowamFlavor;
typedef struct _WowamZipEntry   WowamZipEntry;

G_END_DECLS

#endif /* WOWAM_TYPES_H */
