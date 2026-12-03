/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef DSH_GTK_APP_H
#define DSH_GTK_APP_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int argc;
    char **argv;           /* argv[0] is the absolute module path. */
    const char *data_dir;  /* Published app data directory, or NULL. */
} DshGtkAppLaunch;

/* Export this entry point from an ARM64 Linux shared library. */
int dsh_gtk_app_v1(const DshGtkAppLaunch *launch);

#ifdef __cplusplus
}
#endif
#endif
