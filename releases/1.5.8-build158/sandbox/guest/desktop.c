/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui-language.h"
#include "desktop-launch.h"

#include <X11/extensions/Xrandr.h>
#include <gdk/gdkx.h>
#include <gdk/gdkkeysyms.h>
#include <glib/gstdio.h>
#include <gio/gdesktopappinfo.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    GtkWidget *window, *layout, *pager, *previous, *next, *counter;
    GtkOverlay *surface;
    GtkWidget *menu_layer;
    GtkStack *stack;
    GtkCssProvider *style;
    GAppInfoMonitor *apps;
    GFileMonitor *profile, *language;
    GdkScreen *screen;
    DshLaunch *launch;
    GRegex *published;
    int pages, page, scale;
    guint rebuild_idle, scroll_at;
    gboolean browser_on_host;
} Desktop;

typedef struct {
    Desktop *desktop;
    GtkWidget *layer, *body, *notice, *action;
    GAppInfo *app;
    cairo_surface_t *glass;
    int glass_scale;
    int target;
    char *revision;
} Removal;

enum { MENU_RADIUS = 23 };

static const char *const builtin[] = {
    "dsh-browser.desktop", "dsh-files.desktop", "dsh-terminal.desktop", "dsh-preview.desktop",
    "dsh-components.desktop",
};
static const char *const hidden[] = {
    "chromium.desktop", "dsh-player.desktop", "libfm-pref-apps.desktop", "lxshortcut.desktop",
    "dev.tchx84.Portfolio.desktop", "org.gnome.Console.desktop", "openbox.desktop",
    "pcmanfm-desktop-pref.desktop", "pcmanfm.desktop", "tint2.desktop", "tint2conf.desktop",
    "uxterm.desktop", "xterm.desktop", NULL,
};

static void rebuild(Desktop *desktop);

static char *display_name(GAppInfo *app) {
    if (G_IS_DESKTOP_APP_INFO(app)) {
        // GDesktopAppInfo loads translations selected by the Linux process locale.
        // Read the desktop entry using the language selected by the host app.
        const char *path = g_desktop_app_info_get_filename(G_DESKTOP_APP_INFO(app));
        g_autoptr(GKeyFile) entry = g_key_file_new();
        if (path && g_key_file_load_from_file(entry, path, G_KEY_FILE_KEEP_TRANSLATIONS, NULL)) {
            char *name = g_key_file_get_locale_string(entry, "Desktop Entry", "Name",
                                                      dsh_desktop_locale(), NULL);
            if (name)
                return name;
        }
    }
    return g_strdup(g_app_info_get_display_name(app));
}

static const char desktop_ready_path[] = "/run/dsh-user/desktop-ready";

static void desktop_after_paint(GdkFrameClock *clock, GtkWidget *window) {
    if (!gtk_widget_get_mapped(window))
        return;
    g_signal_handlers_disconnect_by_func(clock, desktop_after_paint, window);
    gdk_display_sync(gtk_widget_get_display(window));
    g_autoptr(GError) error = NULL;
    if (!g_file_set_contents(desktop_ready_path, "1\n", 2, &error))
        g_warning("Could not report desktop readiness: %s", error->message);
}

static void close_menu(Desktop *desktop) {
    GtkWidget *layer = g_steal_pointer(&desktop->menu_layer);
    if (layer)
        gtk_widget_destroy(layer);
}

static void remove_action(GTask *task, gpointer source G_GNUC_UNUSED, gpointer data,
                          GCancellable *cancel) {
    char **arguments = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GSocketClient) client = g_socket_client_new();
    g_socket_client_set_timeout(client, 15);
    g_autofree char *path = g_build_filename(g_get_user_runtime_dir(), "app-launch.sock", NULL);
    g_autoptr(GSocketAddress) address = g_unix_socket_address_new(path);
    g_autoptr(GSocketConnection) conn = g_socket_client_connect(
        client, G_SOCKET_CONNECTABLE(address), cancel, &error);
    if (!conn)
        goto failed;
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(conn));
    for (char **part = arguments; *part; part++)
        if (!g_output_stream_write_all(out, *part, strlen(*part) + 1, NULL, cancel, &error))
            goto failed;
    GSocket *socket = g_socket_connection_get_socket(conn);
    if (!g_socket_shutdown(socket, FALSE, TRUE, &error))
        goto failed;
    GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(conn));
    char reply[8192];
    gsize size = 0;
    if (!g_input_stream_read_all(in, reply, sizeof(reply) - 1, &size, cancel, &error))
        goto failed;
    reply[size] = 0;
    g_strchomp(reply);
    {
        g_autoptr(JsonParser) parser = json_parser_new();
        if (size == sizeof(reply) - 1 || !json_parser_load_from_data(parser, reply, -1, NULL) ||
            !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser))) {
            g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED,
                "%s", *reply && size < sizeof(reply) - 1 ? reply : dsh_text("桌面服务返回了无效结果。", "The desktop service returned an invalid response."));
            return;
        }
        g_task_return_pointer(task, json_node_dup_object(json_parser_get_root(parser)),
                              (GDestroyNotify)json_object_unref);
    }
    return;
failed:
    g_task_return_error(task, g_steal_pointer(&error));
}

static void request_removal(Removal *menu, gboolean commit, GAsyncReadyCallback callback) {
    char **args = g_new0(char *, 4);
    args[0] = g_strdup(commit ? "--remove-app" : "--inspect-removal");
    args[1] = g_strdup(g_app_info_get_id(menu->app));
    args[2] = commit ? g_strdup(menu->revision) : NULL;
    gtk_widget_set_sensitive(menu->action, FALSE);
    g_autoptr(GTask) task = g_task_new(menu->layer, NULL, callback, NULL);
    g_task_set_task_data(task, args, (GDestroyNotify)g_strfreev);
    g_task_run_in_thread(task, remove_action);
}

static void removed(GObject *object, GAsyncResult *result, gpointer data G_GNUC_UNUSED) {
    g_autoptr(GError) error = NULL;
    g_autoptr(JsonObject) reply = g_task_propagate_pointer(G_TASK(result), &error);
    Removal *menu = g_object_get_data(object, "dsh-removal");
    if (!menu || !gtk_widget_get_mapped(GTK_WIDGET(object)))
        return;
    if (reply && json_object_get_boolean_member_with_default(reply, "removed", FALSE)) {
        close_menu(menu->desktop);
    } else {
        gtk_label_set_text(GTK_LABEL(menu->notice), error ? error->message : dsh_text("删除未完成。请重新打开菜单。", "Could not delete the app. Open the menu again."));
        gtk_widget_show(menu->notice);
    }
}

static void remove_confirmed(GtkButton *button G_GNUC_UNUSED, gpointer data) {
    request_removal(data, TRUE, removed);
}

static void dismiss_menu(GtkButton *button G_GNUC_UNUSED, gpointer data) {
    close_menu(data);
}

static GtkWidget *menu_button(const char *text, int height, gboolean destructive) {
    GtkWidget *button = text ? gtk_button_new_with_label(text) : gtk_button_new();
    gtk_widget_set_size_request(button, -1, height);
    GtkStyleContext *style = gtk_widget_get_style_context(button);
    gtk_style_context_add_class(style, "app-menu-row");
    if (destructive)
        gtk_style_context_add_class(style, "app-menu-danger");
    return button;
}

static void removal_plan(GObject *object, GAsyncResult *result, gpointer data G_GNUC_UNUSED) {
    g_autoptr(GError) error = NULL;
    g_autoptr(JsonObject) plan = g_task_propagate_pointer(G_TASK(result), &error);
    Removal *menu = g_object_get_data(object, "dsh-removal");
    if (!menu || !gtk_widget_get_mapped(menu->layer))
        return;
    const char *project = plan ? json_object_get_string_member_with_default(plan, "project", NULL) : NULL;
    const char *private_data = plan ? json_object_get_string_member_with_default(plan, "data", NULL) : NULL;
    const char *revision = plan ? json_object_get_string_member_with_default(plan, "revision", NULL) : NULL;
    if (!project || !private_data || !revision) {
        gtk_label_set_text(GTK_LABEL(menu->notice), error ? error->message : dsh_text("无法读取应用的删除范围。", "Could not identify the files to delete."));
        gtk_widget_show(menu->notice);
        gtk_widget_set_sensitive(menu->action, TRUE);
        return;
    }
    gtk_widget_destroy(menu->action);
    menu->revision = g_strdup(revision);
    gtk_widget_set_halign(menu->body, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(menu->body, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(menu->body, 18);
    gtk_widget_set_margin_end(menu->body, 18);
    gtk_widget_set_margin_top(menu->body, 0);
    int width = gtk_widget_get_allocated_width(menu->desktop->window);
    gtk_widget_set_size_request(menu->body, MIN(width - 36, menu->target * 6), -1);
    gtk_style_context_remove_class(gtk_widget_get_style_context(menu->body), "app-menu-glass");
    gtk_style_context_add_class(gtk_widget_get_style_context(menu->layer), "app-menu-confirming");
    g_autofree char *name = display_name(menu->app);
    g_autofree char *title = g_strdup_printf(dsh_text("删除「%s」？", "Delete “%s”?"), name);
    GtkWidget *heading = gtk_label_new(title);
    gtk_label_set_line_wrap(GTK_LABEL(heading), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(heading), 28);
    gtk_label_set_xalign(GTK_LABEL(heading), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(heading), "app-menu-heading");
    gtk_box_pack_start(GTK_BOX(menu->body), heading, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(menu->body), heading, 0);
    gtk_widget_show(heading);
    g_autofree char *message = g_strdup_printf(dsh_text("将同时删除源码和应用数据。\n\n%s\n%s", "The source code and app data will be deleted.\n\n%s\n%s"), project, private_data);
    gtk_label_set_text(GTK_LABEL(menu->notice), message);
    gtk_widget_show(menu->notice);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(buttons), TRUE);
    GtkWidget *cancel = menu_button(dsh_text("取消", "Cancel"), menu->target, FALSE);
    menu->action = menu_button(dsh_text("永久删除", "Delete Permanently"), menu->target, TRUE);
    g_signal_connect(cancel, "clicked", G_CALLBACK(dismiss_menu), menu->desktop);
    g_signal_connect(menu->action, "clicked", G_CALLBACK(remove_confirmed), menu);
    gtk_container_add(GTK_CONTAINER(buttons), cancel);
    gtk_container_add(GTK_CONTAINER(buttons), menu->action);
    gtk_container_add(GTK_CONTAINER(menu->body), buttons);
    gtk_widget_show_all(buttons);
    gtk_widget_grab_focus(cancel);
}

static void inspect_removal(GtkButton *button G_GNUC_UNUSED, gpointer data) {
    request_removal(data, FALSE, removal_plan);
}

static void menu_destroyed(gpointer data) {
    Removal *menu = data;
    g_clear_pointer(&menu->glass, cairo_surface_destroy);
    g_object_unref(menu->app);
    g_free(menu->revision);
    g_free(menu);
}

static gboolean close_on_press(GtkWidget *backdrop G_GNUC_UNUSED, GdkEventButton *event G_GNUC_UNUSED,
                               gpointer data) {
    close_menu(data);
    return GDK_EVENT_STOP;
}

static gboolean close_on_escape(GtkWidget *window G_GNUC_UNUSED, GdkEventKey *event, gpointer data) {
    Desktop *desktop = data;
    if (!desktop->menu_layer || event->keyval != GDK_KEY_Escape)
        return GDK_EVENT_PROPAGATE;
    close_menu(desktop);
    return GDK_EVENT_STOP;
}

static cairo_surface_t *blur_menu_sample(cairo_surface_t *input, gboolean horizontal) {
    int width = cairo_image_surface_get_width(input);
    int height = cairo_image_surface_get_height(input);
    cairo_surface_t *result = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
    cairo_t *cr = cairo_create(result);
    static const double weights[] = {1. / 16, 4. / 16, 6. / 16, 4. / 16, 1. / 16};

    cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
    for (int i = 0; i < 5; i++) {
        int offset = i - 2;
        cairo_set_source_surface(cr, input, horizontal ? offset : 0, horizontal ? 0 : offset);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint_with_alpha(cr, weights[i]);
    }
    cairo_destroy(cr);
    return result;
}

static void sample_menu_background(Removal *menu) {
    Desktop *desktop = menu->desktop;
    int width = gtk_widget_get_allocated_width(desktop->window);
    int height = gtk_widget_get_allocated_height(desktop->window);
    int scale = MAX(6, (MAX(width, height) + 383) / 384);
    cairo_surface_t *sample = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
        (width + scale - 1) / scale, (height + scale - 1) / scale);
    cairo_t *cr = cairo_create(sample);
    // Capture the desktop once at reduced resolution, before the menu is visible.
    cairo_scale(cr, 1. / scale, 1. / scale);
    gtk_render_background(gtk_widget_get_style_context(desktop->window), cr, 0, 0, width, height);
    GtkAllocation layout;
    gtk_widget_get_allocation(desktop->layout, &layout);
    cairo_translate(cr, layout.x, layout.y);
    gtk_widget_draw(desktop->layout, cr);
    cairo_destroy(cr);
    cairo_surface_t *horizontal = blur_menu_sample(sample, TRUE);
    menu->glass = blur_menu_sample(horizontal, FALSE);
    menu->glass_scale = scale;
    cairo_surface_destroy(horizontal);
    cairo_surface_destroy(sample);
}

static gboolean draw_menu_glass(GtkWidget *widget, cairo_t *cr, gpointer data) {
    Removal *menu = data;
    int x, y;
    if (menu->revision || !menu->glass ||
        !gtk_widget_translate_coordinates(widget, menu->desktop->window, 0, 0, &x, &y))
        return FALSE;

    int width = gtk_widget_get_allocated_width(widget);
    int height = gtk_widget_get_allocated_height(widget);
    double radius = MIN(MENU_RADIUS, MIN(width, height) / 2.0);
    cairo_save(cr);
    cairo_new_sub_path(cr);
    cairo_arc(cr, width - radius, radius, radius, -G_PI_2, 0);
    cairo_arc(cr, width - radius, height - radius, radius, 0, G_PI_2);
    cairo_arc(cr, radius, height - radius, radius, G_PI_2, G_PI);
    cairo_arc(cr, radius, radius, radius, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
    cairo_clip(cr);

    cairo_pattern_t *backdrop = cairo_pattern_create_for_surface(menu->glass);
    cairo_matrix_t matrix;
    double unit = 1. / menu->glass_scale;
    cairo_matrix_init(&matrix, unit, 0, 0, unit, x * unit, y * unit);
    cairo_pattern_set_matrix(backdrop, &matrix);
    cairo_pattern_set_filter(backdrop, CAIRO_FILTER_BILINEAR);
    cairo_pattern_set_extend(backdrop, CAIRO_EXTEND_PAD);
    cairo_set_source(cr, backdrop);
    cairo_paint(cr);
    cairo_pattern_destroy(backdrop);
    cairo_restore(cr);
    return FALSE;
}

static gboolean draw_remove_icon(GtkWidget *widget, cairo_t *cr, gpointer data G_GNUC_UNUSED) {
    GdkRGBA color;
    gtk_style_context_get_color(gtk_widget_get_style_context(widget), gtk_widget_get_state_flags(widget), &color);
    gdk_cairo_set_source_rgba(cr, &color);
    double x = gtk_widget_get_allocated_width(widget) / 2.;
    double y = gtk_widget_get_allocated_height(widget) / 2.;
    double radius = MIN(x, y) * .77;
    cairo_set_line_width(cr, MAX(1.5, radius * .16));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_arc(cr, x, y, radius, 0, 2 * G_PI);
    cairo_stroke(cr);
    cairo_move_to(cr, x - radius * .44, y);
    cairo_line_to(cr, x + radius * .44, y);
    cairo_stroke(cr);
    return FALSE;
}

static void begin_tile_press(GtkGesture *gesture, GdkEventSequence *sequence G_GNUC_UNUSED,
                             gpointer data G_GNUC_UNUSED) {
    GtkWidget *tile = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    g_object_set_data(G_OBJECT(tile), "dsh-held", NULL);
}

static void hold_tile(GtkGestureLongPress *gesture, double press_x G_GNUC_UNUSED,
                      double press_y G_GNUC_UNUSED, gpointer data) {
    Desktop *desktop = data;
    GtkWidget *tile = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    // Keep the hold consumed until the next contact, including a release routed back to GtkButton.
    g_object_set_data(G_OBJECT(tile), "dsh-held", GINT_TO_POINTER(TRUE));
    if (!gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED))
        return;
    GAppInfo *app = g_object_get_data(G_OBJECT(tile), "dsh-app");
    const char *id = g_app_info_get_id(app);
    if (!id || !g_regex_match(desktop->published, id, 0, NULL))
        return;
    int x, y;
    if (!gtk_widget_translate_coordinates(tile, desktop->window, 0, 0, &x, &y))
        return;
    close_menu(desktop);
    Removal *menu = g_new0(Removal, 1);
    menu->desktop = desktop;
    menu->app = g_object_ref(app);
    sample_menu_background(menu);
    menu->layer = gtk_overlay_new();
    desktop->menu_layer = menu->layer;
    g_object_set_data_full(G_OBJECT(menu->layer), "dsh-removal", menu, menu_destroyed);
    GtkWidget *backdrop = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(backdrop), FALSE);
    gtk_widget_add_events(backdrop, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(backdrop, "button-press-event", G_CALLBACK(close_on_press), desktop);
    gtk_container_add(GTK_CONTAINER(menu->layer), backdrop);
    double scale = MAX(1., MAX((double)desktop->scale / gtk_widget_get_scale_factor(tile),
                              gtk_widget_get_allocated_width(tile) / 88.0));
    menu->target = 44 * scale;
    menu->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6 * scale);
    GtkStyleContext *style = gtk_widget_get_style_context(menu->body);
    gtk_style_context_add_class(style, "app-context-menu");
    gtk_style_context_add_class(style, "app-menu-glass");
    g_signal_connect(menu->body, "draw", G_CALLBACK(draw_menu_glass), menu);
    gtk_widget_set_halign(menu->body, GTK_ALIGN_START);
    gtk_widget_set_valign(menu->body, GTK_ALIGN_START);
    int viewport = gtk_widget_get_allocated_width(desktop->window);
    int extent = MIN((int)(192 * scale), viewport - 24);
    gtk_widget_set_size_request(menu->body, extent, -1);
    gtk_widget_set_margin_start(menu->body, CLAMP(x, 12, viewport - extent - 12));
    int bottom = y + gtk_widget_get_allocated_height(tile);
    int room = gtk_widget_get_allocated_height(desktop->window);
    int height = menu->target + 18 * scale;
    gtk_widget_set_margin_top(menu->body, bottom + height + 14 <= room ? bottom + 6 : MAX(12, y - height - 6));
    gtk_overlay_add_overlay(GTK_OVERLAY(menu->layer), menu->body);
    menu->action = menu_button(NULL, menu->target, TRUE);
    GtkWidget *items = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10 * scale);
    GtkWidget *icon = gtk_drawing_area_new();
    gtk_widget_set_size_request(icon, 19 * scale, 19 * scale);
    g_signal_connect(icon, "draw", G_CALLBACK(draw_remove_icon), NULL);
    gtk_box_pack_start(GTK_BOX(items), icon, FALSE, FALSE, 0);
    GtkWidget *text = gtk_label_new(dsh_text("删除应用", "Delete App"));
    gtk_label_set_xalign(GTK_LABEL(text), 0);
    gtk_box_pack_start(GTK_BOX(items), text, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(menu->action), items);
    atk_object_set_name(gtk_widget_get_accessible(menu->action), dsh_text("删除应用", "Delete App"));
    menu->notice = gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(menu->notice), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(menu->notice), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(menu->notice), 30);
    gtk_label_set_xalign(GTK_LABEL(menu->notice), 0);
    gtk_label_set_selectable(GTK_LABEL(menu->notice), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(menu->notice), "app-menu-notice");
    gtk_widget_set_no_show_all(menu->notice, TRUE);
    g_signal_connect(menu->action, "clicked", G_CALLBACK(inspect_removal), menu);
    gtk_container_add(GTK_CONTAINER(menu->body), menu->action);
    gtk_container_add(GTK_CONTAINER(menu->body), menu->notice);
    gtk_overlay_add_overlay(desktop->surface, menu->layer);
    gtk_widget_show_all(menu->layer);
}

typedef struct {
    Desktop *desktop;
    GAppInfo *app;
} LaunchApp;

static gboolean launch_app(gpointer data) {
    LaunchApp *request = data;
    Desktop *desktop = request->desktop;
    g_autoptr(GAppInfo) app = request->app;
    g_free(request);
    const char *id = g_app_info_get_id(app);
    if (id && g_str_has_prefix(id, "dsh-user-") &&
        g_strcmp0(g_app_info_get_executable(app), "/usr/local/bin/dsh-gpu") == 0) {
        g_autofree char *command = g_strconcat("dsh-app-run ", g_app_info_get_commandline(app), NULL);
        GAppInfo *brokered = g_app_info_create_from_commandline(command, g_app_info_get_display_name(app),
            G_APP_INFO_CREATE_NONE, NULL);
        if (brokered) {
            g_object_unref(app);
            app = brokered;
        }
    }
    g_autoptr(GError) error = NULL;
    g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context(
        gtk_widget_get_display(desktop->window));
    if (!g_app_info_launch(app, NULL, G_APP_LAUNCH_CONTEXT(context), &error)) {
        dsh_launch_cancel(desktop->launch);
        GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(desktop->window), GTK_DIALOG_MODAL,
            GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, dsh_text("无法打开 %s", "Could not open %s"), g_app_info_get_display_name(app));
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", error->message);
        g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_widget_destroy), dialog);
        gtk_widget_show(dialog);
    }
    return G_SOURCE_REMOVE;
}

static gboolean opens_host_browser(Desktop *desktop, GAppInfo *app) {
    if (!desktop->browser_on_host)
        return FALSE;
    const char *command = g_app_info_get_commandline(app);
    g_auto(GStrv) argv = NULL;
    if (!command || !g_shell_parse_argv(command, NULL, &argv, NULL))
        return FALSE;
    const char *launcher = argv[0];
    if (g_str_equal(launcher, "dsh-app-run") || g_str_equal(launcher, "/usr/local/bin/dsh-app-run"))
        launcher = argv[1];
    return g_strcmp0(launcher, "dsh-browser") == 0 ||
           g_strcmp0(launcher, "/usr/local/bin/dsh-browser") == 0;
}

static void open_tile(GtkButton *tile, gpointer data) {
    Desktop *desktop = data;
    if (g_object_get_data(G_OBJECT(tile), "dsh-held")) {
        g_autoptr(GdkEvent) event = gtk_get_current_event();
        if (event && (event->type == GDK_BUTTON_RELEASE || event->type == GDK_TOUCH_END))
            return;
    }
    GAppInfo *app = g_object_get_data(G_OBJECT(tile), "dsh-app");
    if (opens_host_browser(desktop, app)) {
        // A host browser has no X11 window to replace this cover.
        dsh_launch_cancel(desktop->launch);
    } else {
        GtkWidget *image = g_object_get_data(G_OBJECT(tile), "dsh-image");
        g_autofree char *splash = G_IS_DESKTOP_APP_INFO(app)
            ? g_desktop_app_info_get_string(G_DESKTOP_APP_INFO(app), "X-DSH-Splash") : NULL;
        dsh_launch_from_icon(desktop->launch, image, splash);
    }
    LaunchApp *request = g_new(LaunchApp, 1);
    *request = (LaunchApp){desktop, g_object_ref(app)};
    g_idle_add_full(G_PRIORITY_HIGH_IDLE, launch_app, request, NULL);
}

static GtkWidget *tile_new(Desktop *desktop, GAppInfo *app, int cell) {
    g_autofree char *title = display_name(app);
    GtkWidget *tile = gtk_button_new();
    gtk_widget_set_size_request(tile, cell, cell);
    gtk_style_context_add_class(gtk_widget_get_style_context(tile), "app-tile");
    atk_object_set_name(gtk_widget_get_accessible(tile), title);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, MAX(6, cell / 20));
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    GIcon *icon = g_app_info_get_icon(app);
    g_autoptr(GIcon) fallback = icon ? NULL : g_themed_icon_new("application-x-executable");
    GtkWidget *image = gtk_image_new_from_gicon(icon ? icon : fallback, GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(image), cell * 2 / 3);
    GtkWidget *label = gtk_label_new(title);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 14);
    gtk_container_add(GTK_CONTAINER(box), image);
    gtk_container_add(GTK_CONTAINER(box), label);
    gtk_container_add(GTK_CONTAINER(tile), box);
    g_object_set_data_full(G_OBJECT(tile), "dsh-app", g_object_ref(app), g_object_unref);
    g_object_set_data(G_OBJECT(tile), "dsh-image", image);
    g_signal_connect(tile, "clicked", G_CALLBACK(open_tile), desktop);
    GtkGesture *hold = gtk_gesture_long_press_new(tile);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(hold), GTK_PHASE_CAPTURE);
    g_signal_connect(hold, "begin", G_CALLBACK(begin_tile_press), NULL);
    g_signal_connect(hold, "pressed", G_CALLBACK(hold_tile), desktop);
    g_object_set_data_full(G_OBJECT(tile), "dsh-hold", hold, g_object_unref);
    return tile;
}

static void show_page(Desktop *desktop, int page, GtkStackTransitionType transition) {
    desktop->page = CLAMP(page, 0, desktop->pages - 1);
    g_autofree char *name = g_strdup_printf("%d", desktop->page);
    gtk_stack_set_visible_child_full(desktop->stack, name, transition);
    g_autofree char *counter = g_strdup_printf("%d / %d", desktop->page + 1, desktop->pages);
    gtk_label_set_text(GTK_LABEL(desktop->counter), counter);
    gtk_widget_set_sensitive(desktop->previous, desktop->page > 0);
    gtk_widget_set_sensitive(desktop->next, desktop->page + 1 < desktop->pages);
}

static int app_rank(GAppInfo *app) {
    for (guint i = 0; i < G_N_ELEMENTS(builtin); i++)
        if (g_strcmp0(g_app_info_get_id(app), builtin[i]) == 0)
            return i;
    return G_N_ELEMENTS(builtin);
}

static int compare_apps(gconstpointer first, gconstpointer second) {
    GAppInfo *a = (GAppInfo *)first, *b = (GAppInfo *)second;
    int rank = app_rank(a) - app_rank(b);
    if (rank)
        return rank;
    g_autofree char *left = g_utf8_casefold(g_app_info_get_display_name(a), -1);
    g_autofree char *right = g_utf8_casefold(g_app_info_get_display_name(b), -1);
    return g_utf8_collate(left, right);
}

static void clear_child(GtkWidget *child, gpointer data G_GNUC_UNUSED) {
    gtk_widget_destroy(child);
}

static void rebuild(Desktop *desktop) {
    dsh_reload_language();
    close_menu(desktop);
    GdkWindow *root = gdk_screen_get_root_window(desktop->screen);
    int width = gdk_window_get_width(root), height = gdk_window_get_height(root);
    int factor = gdk_window_get_scale_factor(root);
    int bottom = 0, top = 0, left = 0, right = 0;
    g_autofree char *insets = NULL;
    if (g_file_get_contents("/run/dsh-user/safe-area-bottom", &insets, NULL, NULL))
        sscanf(insets, "%*4d %*4d %4d %*4d %4d %4d %4d", &bottom, &top, &left, &right);
    bottom = CLAMP((bottom + factor - 1) / factor, 0, height / 2);
    top = CLAMP((top + factor - 1) / factor, 0, height / 2);
    left = CLAMP((left + factor - 1) / factor, 0, width / 3);
    right = CLAMP((right + factor - 1) / factor, 0, width / 3);
    gtk_widget_set_margin_bottom(desktop->layout, bottom);
    gtk_widget_set_margin_top(desktop->layout, top);
    gtk_widget_set_margin_start(desktop->layout, left);
    gtk_widget_set_margin_end(desktop->layout, right);
    g_autoptr(JsonParser) profile = json_parser_new();
    if (json_parser_load_from_file(profile, "/run/dsh-user/display-profile.json", NULL)) {
        JsonNode *node = json_parser_get_root(profile);
        if (node && JSON_NODE_HOLDS_OBJECT(node))
            desktop->scale = CLAMP(json_object_get_int_member_with_default(
                json_node_get_object(node), "scale", 1), 1, 4);
    }
    gtk_window_move(GTK_WINDOW(desktop->window), 0, 0);
    gtk_window_resize(GTK_WINDOW(desktop->window), width, height);
    dsh_launch_resize(desktop->launch, width, height);
    int short_edge = MIN(width - left - right, height - top - bottom);
    int margin = MAX(12, short_edge / 32);
    int cell = CLAMP(short_edge / 5, 86, 218);
    int columns = MAX(1, (width - left - right - 2 * margin) / cell);
    int rows = MAX(1, (height - top - bottom - 2 * margin - 54) / cell);
    int capacity = columns * rows;
    gtk_container_set_border_width(GTK_CONTAINER(desktop->layout), margin);
    int font = MAX(13, cell / 6);
    g_autofree char *css = g_strdup_printf(
        "#dsh-desktop, #dsh-launch-cover {background:linear-gradient(155deg,#203449,#111d2c);}"
        ".app-tile {padding:0;border:none;border-radius:18px;box-shadow:none;background:transparent;"
        "color:#eef4fa;font-size:%dpx;}"
        ".app-tile:hover,.app-tile:focus {background:rgba(165,204,236,.10);}"
        ".app-tile:active {background:rgba(165,204,236,.22);}"
        ".app-pager label {font-size:%dpx;color:#eef4fa;}"
        ".app-context-menu {color:#edf3fa;background-color:#27364a;border-radius:%dpx;"
        "border:1px solid rgba(213,230,250,.22);padding:5px;box-shadow:0 6px 15px rgba(4,9,15,.45);}"
        ".app-context-menu.app-menu-glass {background-color:transparent;"
        "background-image:linear-gradient(153deg,rgba(58,78,101,.54),rgba(18,31,47,.58));"
        "border-color:rgba(228,241,255,.27);"
        "box-shadow:inset 0 1px rgba(241,248,255,.12),0 8px 20px rgba(4,9,15,.44);}"
        ".app-context-menu button.app-menu-row {color:#edf3fa;background:none;border:none;border-radius:12px;"
        "padding:0 14px;box-shadow:none;text-shadow:none;font-weight:500;font-size:%dpx;}"
        ".app-context-menu button.app-menu-danger {color:#ff969d;}"
        ".app-context-menu button.app-menu-row:hover,.app-context-menu button.app-menu-row:focus "
        "{background-color:rgba(213,230,250,.10);}"
        ".app-context-menu button.app-menu-row:active {background-color:rgba(213,230,250,.18);}"
        ".app-menu-confirming {background-color:rgba(7,14,24,.55);}"
        ".app-menu-confirming .app-context-menu {padding:16px;}"
        ".app-context-menu .app-menu-heading {color:#f0f5ff;font-weight:700;font-size:%dpx;}"
        ".app-context-menu .app-menu-notice {color:#bacadd;font-size:%dpx;}",
        font, MAX(13, font - 2), MENU_RADIUS, MAX(16, font + 1), MAX(16, font + 2), MAX(13, font - 2));
    gtk_css_provider_load_from_data(desktop->style, css, -1, NULL);
    gtk_container_foreach(GTK_CONTAINER(desktop->stack), clear_child, NULL);
    GList *apps = g_list_sort(g_app_info_get_all(), compare_apps);
    GtkWidget *grid = NULL;
    int visible = 0;
    for (GList *item = apps; item; item = item->next) {
        GAppInfo *app = item->data;
        const char *id = g_app_info_get_id(app);
        if (!g_app_info_should_show(app) || (id && g_strv_contains(hidden, id)))
            continue;
        int index = visible % capacity;
        if (index == 0) {
            grid = gtk_grid_new();
            gtk_widget_set_halign(grid, GTK_ALIGN_START);
            gtk_widget_set_valign(grid, GTK_ALIGN_START);
            g_autofree char *name = g_strdup_printf("%d", visible / capacity);
            gtk_stack_add_named(desktop->stack, grid, name);
        }
        GtkWidget *tile = tile_new(desktop, app, cell);
        gtk_grid_attach(GTK_GRID(grid), tile, index % columns, index / columns, 1, 1);
        visible++;
    }
    g_list_free_full(apps, g_object_unref);
    if (!grid)
        gtk_stack_add_named(desktop->stack, gtk_grid_new(), "0");
    gtk_widget_show_all(GTK_WIDGET(desktop->stack));
    desktop->pages = MAX(1, (visible + capacity - 1) / capacity);
    gtk_widget_set_visible(desktop->pager, desktop->pages > 1);
    show_page(desktop, desktop->page, GTK_STACK_TRANSITION_TYPE_NONE);
}

static gboolean rebuild_later(gpointer data) {
    Desktop *desktop = data;
    desktop->rebuild_idle = 0;
    rebuild(desktop);
    return G_SOURCE_REMOVE;
}

static void queue_rebuild(Desktop *desktop) {
    if (!desktop->rebuild_idle)
        desktop->rebuild_idle = g_idle_add(rebuild_later, desktop);
}

static void refresh_profile(Desktop *desktop) {
    if (!g_file_test("/run/dsh-user", G_FILE_TEST_IS_DIR))
        return;
    GdkWindow *root = gdk_screen_get_root_window(desktop->screen);
    Display *display = gdk_x11_display_get_xdisplay(gdk_window_get_display(root));
    Window xid = gdk_x11_window_get_xid(root);
    XRRScreenResources *resources = XRRGetScreenResourcesCurrent(display, xid);
    int millimeters = 0;
    if (resources) {
        for (int i = 0; i < resources->noutput; i++) {
            XRROutputInfo *output = XRRGetOutputInfo(display, resources, resources->outputs[i]);
            if (!output)
                continue;
            if (output->connection == RR_Connected && strcmp(output->name, "Virtual-1") == 0)
                millimeters = output->mm_width;
            XRRFreeOutputInfo(output);
            if (millimeters)
                break;
        }
        XRRFreeScreenResources(resources);
    }
    int factor = gdk_window_get_scale_factor(root);
    int width = gdk_window_get_width(root) * factor;
    int height = gdk_window_get_height(root) * factor;
    int scale = millimeters ? CLAMP((int)(width * 25.4 / (96 * millimeters) + .5), 1, 4) : 1;
    g_autoptr(JsonObject) profile = json_object_new();
    json_object_set_int_member(profile, "widthPx", width);
    json_object_set_int_member(profile, "heightPx", height);
    json_object_set_int_member(profile, "scale", scale);
    json_object_set_double_member(profile, "logicalWidth", (double)width / scale);
    json_object_set_double_member(profile, "logicalHeight", (double)height / scale);
    json_object_set_string_member(profile, "orientation", width > height ? "landscape" : "portrait");
    json_object_set_string_member(profile, "input", "touch");
    json_object_set_int_member(profile, "recommendedTouchTargetLogical", 44);
    g_autoptr(JsonNode) node = json_node_new(JSON_NODE_OBJECT);
    json_node_set_object(node, profile);
    g_autoptr(JsonGenerator) generator = json_generator_new();
    json_generator_set_root(generator, node);
    g_autofree char *json = json_generator_to_data(generator, NULL);
    int gtk_scale = MIN(MIN(2, scale), MAX(1, width / 370));
    int browser_scale = MIN(100 * scale, MIN(width, 339 * scale) * 100 / 508);
    char number[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(number, sizeof(number), "%.3g", browser_scale / 100.0);
    g_autofree char *scales = g_strdup_printf("%d %s\n", gtk_scale, number);
    g_file_set_contents("/run/dsh-user/display-profile.json", json, -1, NULL);
    g_file_set_contents("/run/dsh-user/launcher-scales", scales, -1, NULL);
}

static void display_changed(GdkScreen *screen G_GNUC_UNUSED, gpointer data) {
    refresh_profile(data);
    queue_rebuild(data);
}

static void apps_changed(GAppInfoMonitor *monitor G_GNUC_UNUSED, gpointer data) {
    queue_rebuild(data);
}

static void profile_changed(GFileMonitor *monitor G_GNUC_UNUSED, GFile *file G_GNUC_UNUSED,
                            GFile *other G_GNUC_UNUSED, GFileMonitorEvent event G_GNUC_UNUSED, gpointer data) {
    queue_rebuild(data);
}

static void turn(Desktop *desktop, int direction) {
    show_page(desktop, desktop->page + direction, GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
}

static void previous_page(GtkButton *button G_GNUC_UNUSED, gpointer data) {
    turn(data, -1);
}

static void next_page(GtkButton *button G_GNUC_UNUSED, gpointer data) {
    turn(data, 1);
}

static void swipe_update(GtkGestureDrag *gesture, double x, double y, gpointer data) {
    Desktop *desktop = data;
    if (desktop->pages > 1 && ABS(x) >= 24 && ABS(x) > ABS(y))
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void swipe_end(GtkGestureDrag *gesture G_GNUC_UNUSED, double x, double y, gpointer data) {
    Desktop *desktop = data;
    if (desktop->pages > 1 && ABS(x) >= 48 && ABS(x) > ABS(y))
        turn(desktop, x < 0 ? 1 : -1);
}

static gboolean scroll(GtkWidget *window G_GNUC_UNUSED, GdkEventScroll *event, gpointer data) {
    Desktop *desktop = data;
    if (desktop->pages <= 1)
        return FALSE;
    int offset = 0;
    switch (event->direction) {
    case GDK_SCROLL_UP: case GDK_SCROLL_LEFT: offset = -1; break;
    case GDK_SCROLL_DOWN: case GDK_SCROLL_RIGHT: offset = 1; break;
    case GDK_SCROLL_SMOOTH: {
        double value = ABS(event->delta_x) > ABS(event->delta_y) ? event->delta_x : event->delta_y;
        if (ABS(value) >= .15 && event->time - desktop->scroll_at > 250) {
            offset = value > 0 ? 1 : -1;
            desktop->scroll_at = event->time;
        }
        break;
    }
    }
    if (offset)
        turn(desktop, offset);
    return TRUE;
}

int main(int argc, char **argv) {
    g_unlink(desktop_ready_path);
    gtk_init(&argc, &argv);
    Desktop desktop = {.scale = 1};
    g_autofree char *browser_backend = NULL;
    desktop.browser_on_host =
        g_file_get_contents("/usr/local/share/dsh-sandbox/browser-backend", &browser_backend, NULL, NULL) &&
        g_str_equal(g_strstrip(browser_backend), "webkit");
    desktop.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(desktop.window, "dsh-desktop");
    gtk_window_set_title(GTK_WINDOW(desktop.window), dsh_text("栈屿桌面", "StackIsle Desktop"));
    gtk_window_set_type_hint(GTK_WINDOW(desktop.window), GDK_WINDOW_TYPE_HINT_DESKTOP);
    gtk_window_set_decorated(GTK_WINDOW(desktop.window), FALSE);
    g_signal_connect(desktop.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    desktop.screen = gtk_widget_get_screen(desktop.window);
    desktop.style = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(desktop.screen, GTK_STYLE_PROVIDER(desktop.style),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_autoptr(GtkCssProvider) wallpaper = gtk_css_provider_new();
    if (gtk_css_provider_load_from_path(wallpaper, "/usr/local/share/stackisle/desktop/desktop.css", NULL))
        gtk_style_context_add_provider(gtk_widget_get_style_context(desktop.window),
            GTK_STYLE_PROVIDER(wallpaper), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    desktop.layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    desktop.surface = GTK_OVERLAY(gtk_overlay_new());
    gtk_container_add(GTK_CONTAINER(desktop.window), GTK_WIDGET(desktop.surface));
    gtk_container_add(GTK_CONTAINER(desktop.surface), desktop.layout);
    g_signal_connect(desktop.window, "key-press-event", G_CALLBACK(close_on_escape), &desktop);
    desktop.stack = GTK_STACK(gtk_stack_new());
    gtk_stack_set_transition_duration(desktop.stack, 180);
    gtk_stack_set_homogeneous(desktop.stack, FALSE);
    gtk_box_pack_start(GTK_BOX(desktop.layout), GTK_WIDGET(desktop.stack), TRUE, TRUE, 0);
    desktop.pager = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(desktop.pager, GTK_ALIGN_CENTER);
    gtk_widget_set_no_show_all(desktop.pager, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(desktop.pager), "app-pager");
    desktop.previous = gtk_button_new_from_icon_name("go-previous-symbolic", GTK_ICON_SIZE_BUTTON);
    desktop.next = gtk_button_new_from_icon_name("go-next-symbolic", GTK_ICON_SIZE_BUTTON);
    desktop.counter = gtk_label_new(NULL);
    gtk_container_add(GTK_CONTAINER(desktop.pager), desktop.previous);
    gtk_container_add(GTK_CONTAINER(desktop.pager), desktop.counter);
    gtk_container_add(GTK_CONTAINER(desktop.pager), desktop.next);
    gtk_widget_show(desktop.previous);
    gtk_widget_show(desktop.counter);
    gtk_widget_show(desktop.next);
    gtk_box_pack_end(GTK_BOX(desktop.layout), desktop.pager, FALSE, FALSE, 0);
    g_signal_connect(desktop.previous, "clicked", G_CALLBACK(previous_page), &desktop);
    g_signal_connect(desktop.next, "clicked", G_CALLBACK(next_page), &desktop);
    desktop.published = g_regex_new("\\Adsh-user-[a-z0-9][a-z0-9-]{0,47}\\.desktop\\z", 0, 0, NULL);
    desktop.launch = dsh_launch_new(GTK_WINDOW(desktop.window));
    desktop.apps = g_app_info_monitor_get();
    g_signal_connect(desktop.apps, "changed", G_CALLBACK(apps_changed), &desktop);
    g_autoptr(GFile) profile = g_file_new_for_path("/run/dsh-user/display-profile.json");
    desktop.profile = g_file_monitor_file(profile, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (desktop.profile)
        g_signal_connect(desktop.profile, "changed", G_CALLBACK(profile_changed), &desktop);
    g_autoptr(GFile) language = g_file_new_for_path(DSH_UI_LANGUAGE_FILE);
    desktop.language = g_file_monitor_file(language, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (desktop.language)
        g_signal_connect(desktop.language, "changed", G_CALLBACK(profile_changed), &desktop);
    g_signal_connect(desktop.screen, "size-changed", G_CALLBACK(display_changed), &desktop);
    g_autoptr(GtkGesture) swipe = gtk_gesture_drag_new(desktop.window);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(swipe), GTK_PHASE_CAPTURE);
    g_signal_connect(swipe, "drag-update", G_CALLBACK(swipe_update), &desktop);
    g_signal_connect(swipe, "drag-end", G_CALLBACK(swipe_end), &desktop);
    gtk_widget_add_events(desktop.window, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(desktop.window, "scroll-event", G_CALLBACK(scroll), &desktop);
    refresh_profile(&desktop);
    rebuild(&desktop);
    gtk_widget_realize(desktop.window);
    g_signal_connect(gtk_widget_get_frame_clock(desktop.window), "after-paint", G_CALLBACK(desktop_after_paint),
                     desktop.window);
    gtk_widget_show_all(desktop.window);
    gtk_main();
    g_clear_handle_id(&desktop.rebuild_idle, g_source_remove);
    dsh_launch_free(desktop.launch);
    g_object_unref(desktop.style);
    g_object_unref(desktop.apps);
    g_clear_object(&desktop.profile);
    g_clear_object(&desktop.language);
    g_regex_unref(desktop.published);
    return 0;
}
