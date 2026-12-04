/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <adwaita.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <gmodule.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "gtk-app.h"

enum { MAX_REQUEST = 65536, MAX_ARGUMENTS = 66 };

typedef struct {
    GMainLoop *loop;
    int fd;
    ssize_t size;
    char *message;
} Standby;

static gboolean announce_ready(gpointer user_data)
{
    Standby *standby = user_data;
    if (send(standby->fd, "R", 1, MSG_NOSIGNAL) != 1)
        g_main_loop_quit(standby->loop);
    return G_SOURCE_REMOVE;
}

static gboolean receive_launch(int fd, GIOCondition condition G_GNUC_UNUSED, gpointer user_data)
{
    Standby *standby = user_data;
    standby->size = recv(fd, standby->message, MAX_REQUEST, MSG_TRUNC);
    g_main_loop_quit(standby->loop);
    return G_SOURCE_CONTINUE;
}

static int run_module(int argc, char **argv, const char *data_dir)
{
    if (argc < 1 || !g_path_is_absolute(argv[0]))
        return 2;
    g_autofree char *name = g_path_get_basename(argv[0]);
    g_set_prgname(name);
    GModule *module = g_module_open(argv[0], G_MODULE_BIND_LOCAL);
    int (*entry)(const DshGtkAppLaunch *);
    if (!module || !g_module_symbol(module, "dsh_gtk_app_v1", (gpointer *)&entry)) {
        g_printerr("DSH GTK app: %s\n", g_module_error());
        return 1;
    }
    const DshGtkAppLaunch launch = {.argc = argc, .argv = argv, .data_dir = data_dir};
    // An app can register GTypes and other callbacks for the life of the process.
    g_module_make_resident(module);
    return entry(&launch);
}

static int wait_for_launch(int fd)
{
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
        return 1;
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_autofree char *message = g_malloc(MAX_REQUEST);
    Standby standby = {.loop = loop, .fd = fd, .message = message};
    guint watch = g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR, receive_launch, &standby);
    guint ready = g_idle_add(announce_ready, &standby);
    g_main_loop_run(loop);
    g_source_remove(watch);
    if (g_main_context_find_source_by_id(NULL, ready))
        g_source_remove(ready);
    close(fd);

    if (standby.size <= 0 || standby.size > MAX_REQUEST || message[standby.size - 1])
        return standby.size == 0 ? 0 : 2;
    const char *data_dir = *message ? message : NULL;
    char *argv[MAX_ARGUMENTS + 1] = {0};
    int argc = 0;
    for (char *argument = message + strlen(message) + 1;
         argument < message + standby.size; argument += strlen(argument) + 1) {
        if (argc == MAX_ARGUMENTS)
            return 2;
        argv[argc++] = argument;
    }
    return run_module(argc, argv, data_dir);
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    if (strcmp(argv[1], "--standby") != 0) {
        adw_init();
        return run_module(argc - 1, argv + 1, g_getenv("DSH_APP_DATA_DIR"));
    }
    if (argc != 3)
        return 2;
    char *end;
    errno = 0;
    long fd = strtol(argv[2], &end, 10);
    if (errno || *end || fd < 3 || fd > G_MAXINT)
        return 2;
    adw_init();
    (void)adw_style_manager_get_default();
    return wait_for_launch((int)fd);
}
