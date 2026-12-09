/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define DSH_TYPE_MEDIA (dsh_media_get_type())
G_DECLARE_FINAL_TYPE(DshMedia, dsh_media, DSH, MEDIA, GtkBox)

/* Audio accepts /workspace paths and HTTPS. Video accepts "sample" or HTTPS.
 * Both components close their session when unmapped. */
DshMedia *dsh_media_audio_new(const char *source);
DshMedia *dsh_media_video_new(const char *source, gboolean overlay_controls);
void dsh_media_start(DshMedia *media);
void dsh_media_stop(DshMedia *media);
void dsh_media_use_texture(DshMedia *media);
/* Host video leaves room for this mapped widget wherever it covers the video. */
void dsh_media_set_occluder(DshMedia *media, GtkWidget *widget);

G_END_DECLS
