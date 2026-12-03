/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <gtk/gtk.h>

typedef struct DshLaunch DshLaunch;

DshLaunch *dsh_launch_new(GtkWindow *desktop);
void dsh_launch_resize(DshLaunch *launch, int width, int height);
void dsh_launch_from_icon(DshLaunch *launch, GtkWidget *image, const char *splash_path);
void dsh_launch_cancel(DshLaunch *launch);
void dsh_launch_free(DshLaunch *launch);
