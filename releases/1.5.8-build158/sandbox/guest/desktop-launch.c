/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "desktop-launch.h"

#include <cairo-xlib.h>
#include <gdk/gdkx.h>
#include <gio/gfiledescriptorbased.h>
#include <gio/gunixinputstream.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/socket.h>
#include <unistd.h>

enum { ZOOM_MS = 230, RING_MS = 340, TIMEOUT_MS = 15000 };

struct DshLaunch {
    GtkWindow *desktop;
    GtkWidget *cover;
    GtkWidget *canvas;
    GSubprocess *probe;
    guint probe_watch, message_watch, timer, tick, ring_timer;
    int channel, width, height;
    char *socket_path;
    char *ticket;
    Window previous, candidate;
    gboolean accept_current, returning_home;
    gboolean animate, ready, full_frame_drawn;
    gint64 started, painted;
    cairo_surface_t *icon;
    cairo_surface_t *backdrop;
    Pixmap backdrop_pixmap;
    cairo_surface_t *frame;
    GdkPixbuf *splash;
    GCancellable *splash_load;
    GdkRectangle origin;
};

static double elapsed_ms(gint64 start) {
    return (g_get_monotonic_time() - start) / 1000.0;
}

static Window active_window(DshLaunch *launch) {
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GdkWindow *window = gdk_screen_get_active_window(gtk_widget_get_screen(GTK_WIDGET(launch->desktop)));
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (!window)
        return 0;
    Window xid = gdk_x11_window_get_xid(window);
    g_object_unref(window);
    return xid;
}

static gboolean release_after_unmap(gpointer data) {
    g_output_stream_close(g_subprocess_get_stdin_pipe(G_SUBPROCESS(data)), NULL, NULL);
    return G_SOURCE_REMOVE;
}

static void stop_probe(DshLaunch *launch, gboolean presenting) {
    g_clear_handle_id(&launch->probe_watch, g_source_remove);
    g_clear_pointer(&launch->frame, cairo_surface_destroy);
    launch->ready = launch->full_frame_drawn = FALSE;
    GSubprocess *probe = g_steal_pointer(&launch->probe);
    if (!probe)
        return;
    if (presenting)
        g_timeout_add_full(G_PRIORITY_DEFAULT, 40, release_after_unmap, probe, g_object_unref);
    else {
        release_after_unmap(probe);
        g_object_unref(probe);
    }
}

static void clear_backdrop(DshLaunch *launch) {
    g_clear_pointer(&launch->backdrop, cairo_surface_destroy);
    if (launch->backdrop_pixmap) {
        Display *display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(launch->cover));
        XFreePixmap(display, launch->backdrop_pixmap);
        launch->backdrop_pixmap = None;
    }
}

static void finish(DshLaunch *launch, gboolean presenting) {
    g_clear_handle_id(&launch->timer, g_source_remove);
    g_clear_handle_id(&launch->ring_timer, g_source_remove);
    if (launch->tick) {
        gtk_widget_remove_tick_callback(launch->canvas, launch->tick);
        launch->tick = 0;
    }
    gtk_widget_hide(launch->cover);
    if (presenting)
        gdk_display_flush(gtk_widget_get_display(launch->cover));
    stop_probe(launch, presenting);
    clear_backdrop(launch);
    g_clear_pointer(&launch->ticket, g_free);
    g_clear_pointer(&launch->icon, cairo_surface_destroy);
    if (launch->splash_load)
        g_cancellable_cancel(launch->splash_load);
    g_clear_object(&launch->splash_load);
    g_clear_object(&launch->splash);
}

void dsh_launch_cancel(DshLaunch *launch) {
    finish(launch, FALSE);
}

static double ease_out(double progress) {
    double remaining = 1 - CLAMP(progress, 0., 1.);
    return 1 - remaining * remaining * remaining;
}

static void capture_backdrop(DshLaunch *launch) {
    GdkWindow *window = gtk_widget_get_window(GTK_WIDGET(launch->desktop));
    if (!window || launch->width <= 0 || launch->height <= 0)
        return;
    GdkWindow *root = gdk_screen_get_root_window(gtk_widget_get_screen(GTK_WIDGET(launch->desktop)));
    Display *display = gdk_x11_get_default_xdisplay();
    Window root_xid = gdk_x11_window_get_xid(root);
    GdkVisual *visual = gdk_window_get_visual(root);
    int scale = gdk_window_get_scale_factor(window);
    int width = launch->width * scale, height = launch->height * scale;
    // Keep the desktop in a server-side pixmap while the real window maps.
    launch->backdrop_pixmap = XCreatePixmap(display, root_xid, width, height, gdk_visual_get_depth(visual));
    XGCValues values = {.subwindow_mode = IncludeInferiors, .graphics_exposures = False};
    GC copy = XCreateGC(display, launch->backdrop_pixmap, GCSubwindowMode | GCGraphicsExposures, &values);
    XCopyArea(display, root_xid, launch->backdrop_pixmap, copy, 0, 0, width, height, 0, 0);
    XFreeGC(display, copy);
    launch->backdrop = cairo_xlib_surface_create(display, launch->backdrop_pixmap,
        gdk_x11_visual_get_xvisual(visual), width, height);
    cairo_surface_set_device_scale(launch->backdrop, scale, scale);
}

static double zoom_progress(DshLaunch *launch, double elapsed) {
    return launch->animate && launch->icon ? ease_out(elapsed / ZOOM_MS) : 1;
}

static void paint_content(DshLaunch *launch, cairo_t *cr, double progress) {
    GdkRectangle from = launch->origin;
    double x = from.x * (1 - progress), y = from.y * (1 - progress);
    double width = from.width + (launch->width - from.width) * progress;
    double height = from.height + (launch->height - from.height) * progress;
    cairo_save(cr);
    cairo_rectangle(cr, x, y, width, height);
    cairo_clip(cr);
    gtk_render_background(gtk_widget_get_style_context(launch->cover), cr, x, y, width, height);
    if (launch->frame) {
        // The application updates the redirected pixmap outside Cairo.
        cairo_surface_mark_dirty(launch->frame);
        cairo_translate(cr, x, y);
        cairo_scale(cr, width / cairo_xlib_surface_get_width(launch->frame),
                    height / cairo_xlib_surface_get_height(launch->frame));
        cairo_set_source_surface(cr, launch->frame, 0, 0);
        cairo_paint(cr);
    } else if (launch->splash) {
        int image_width = gdk_pixbuf_get_width(launch->splash);
        int image_height = gdk_pixbuf_get_height(launch->splash);
        double scale = MAX(width / image_width, height / image_height);
        cairo_translate(cr, x + (width - image_width * scale) / 2, y + (height - image_height * scale) / 2);
        cairo_scale(cr, scale, scale);
        gdk_cairo_set_source_pixbuf(cr, launch->splash, 0, 0);
        cairo_paint_with_alpha(cr, MIN(1., progress * 2));
    }
    cairo_restore(cr);
}

static GdkRectangle ring_bounds(DshLaunch *launch) {
    int width = launch->width, height = launch->height;
    int diameter = CLAMP(width * .09, 32, 66);
    int size = CLAMP(MIN(width, height) * .21, 48, 224);
    int center_y = height / 2 + (launch->icon ? size / 2 + diameter : 0);
    return (GdkRectangle){(width - diameter) / 2, center_y - diameter / 2, diameter, diameter};
}

static gboolean draw(GtkWidget *widget G_GNUC_UNUSED, cairo_t *cr, gpointer data) {
    DshLaunch *launch = data;
    int width = launch->width, height = launch->height;
    double elapsed = elapsed_ms(launch->started);
    double progress = zoom_progress(launch, elapsed);
    if (progress < 1 && launch->backdrop) {
        cairo_set_source_surface(cr, launch->backdrop, 0, 0);
        cairo_paint(cr);
    }
    paint_content(launch, cr, progress);
    if (launch->ready && progress >= 1)
        launch->full_frame_drawn = TRUE;
    if (!launch->frame && launch->icon && (!launch->splash || progress < 1)) {
        GdkRectangle from = launch->origin;
        double scale = 1 + (MAX(1., CLAMP(MIN(width, height) * .21, 48, 224) /
                                MAX(from.width, from.height)) - 1) * progress;
        double x = from.x + from.width / 2.0;
        double y = from.y + from.height / 2.0;
        x += (width / 2.0 - x) * progress;
        y += (height / 2.0 - y) * progress;
        cairo_save(cr);
        cairo_translate(cr, x - from.width * scale / 2, y - from.height * scale / 2);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, launch->icon, 0, 0);
        cairo_paint_with_alpha(cr, launch->splash ? 1 - progress : 1);
        cairo_restore(cr);
    }
    if (launch->ready || elapsed < RING_MS)
        return FALSE;
    GdkRectangle ring = ring_bounds(launch);
    double x = ring.x + ring.width / 2.0, y = ring.y + ring.height / 2.0;
    double radius = ring.width * .38;
    cairo_set_line_width(cr, MAX(3., ring.width / 13.));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_source_rgba(cr, .72, .81, 1, .22);
    cairo_arc(cr, x, y, radius, 0, 2 * G_PI);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, .83, .90, 1);
    cairo_arc(cr, x, y, radius, 0, 1.8);
    cairo_stroke(cr);
    return FALSE;
}

static gboolean animate(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    DshLaunch *launch = data;
    gint64 now = gdk_frame_clock_get_frame_time(clock);
    if (launch->full_frame_drawn) {
        if (active_window(launch) == launch->candidate) {
            launch->tick = 0;
            finish(launch, TRUE);
            return G_SOURCE_REMOVE;
        }
        stop_probe(launch, FALSE);
    }
    if (launch->ready || (launch->animate && launch->icon && elapsed_ms(launch->started) < ZOOM_MS)) {
        if (now - launch->painted >= 15 * G_TIME_SPAN_MILLISECOND) {
            gtk_widget_queue_draw(widget);
            launch->painted = now;
        }
        return G_SOURCE_CONTINUE;
    }
    /* The frame clock can skip past the deadline. Repaint the full cover
     * so the loading indicator's partial redraw can't leave it mid-zoom. */
    gtk_widget_queue_draw(widget);
    launch->tick = 0;
    return G_SOURCE_REMOVE;
}

static gboolean show_ring(gpointer data) {
    DshLaunch *launch = data;
    launch->ring_timer = 0;
    if (!launch->ready) {
        GdkRectangle ring = ring_bounds(launch);
        gtk_widget_queue_draw_area(launch->canvas, ring.x, ring.y, ring.width, ring.height);
    }
    return G_SOURCE_REMOVE;
}

static gboolean frame_ready(int fd, GIOCondition condition G_GNUC_UNUSED, gpointer data) {
    DshLaunch *launch = data;
    launch->probe_watch = 0;
    char reply[128];
    ssize_t bytes = read(fd, reply, sizeof(reply) - 1);
    if (bytes <= 0 || reply[0] != '1' || active_window(launch) != launch->candidate) {
        stop_probe(launch, FALSE);
        return G_SOURCE_REMOVE;
    }
    /* Keep the backing pixmap redirected across the unmap. Once the zoom
     * ends, the prepared application can be shown without repainting it
     * into the full-size cover first. */
    if (zoom_progress(launch, elapsed_ms(launch->started)) >= 1.) {
        finish(launch, TRUE);
        return G_SOURCE_REMOVE;
    }
    reply[bytes] = '\0';
    Pixmap pixmap;
    unsigned long visual_id;
    int width, height, x, y;
    int scale = gtk_widget_get_scale_factor(launch->cover);
    // Dialogs keep their native geometry when the launch window goes away.
    if (sscanf(reply, "1 %lu %lu %d %d %d %d", &pixmap, &visual_id, &width, &height, &x, &y) == 6 &&
        x == 0 && y == 0 && width == launch->width * scale && height == launch->height * scale) {
        GdkVisual *visual = gdk_x11_screen_lookup_visual(gtk_widget_get_screen(launch->cover), visual_id);
        if (visual)
            launch->frame = cairo_xlib_surface_create(gdk_x11_get_default_xdisplay(), pixmap,
                gdk_x11_visual_get_xvisual(visual), width, height);
    }
    launch->ready = TRUE;
    gtk_widget_queue_draw(launch->canvas);
    return G_SOURCE_REMOVE;
}

static void watch_frame(DshLaunch *launch) {
    g_autofree char *window = g_strdup_printf("%lu", launch->candidate);
    launch->probe = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE,
                                     NULL, "dsh-launch-frame", window, NULL);
    if (!launch->probe)
        return;
    GInputStream *stream = g_subprocess_get_stdout_pipe(launch->probe);
    int fd = g_file_descriptor_based_get_fd(G_FILE_DESCRIPTOR_BASED(stream));
    launch->probe_watch = g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR, frame_ready, launch);
}

static gboolean check(gpointer data) {
    DshLaunch *launch = data;
    Window active = active_window(launch);
    GdkWindow *desktop = gtk_widget_get_window(GTK_WIDGET(launch->desktop));
    Window home = desktop ? gdk_x11_window_get_xid(desktop) : 0;
    double elapsed = elapsed_ms(launch->started);
    if (elapsed >= TIMEOUT_MS && ((active && active != home) || launch->returning_home)) {
        launch->timer = 0;
        finish(launch, active && active != home);
        return G_SOURCE_REMOVE;
    }
    if (elapsed >= TIMEOUT_MS) {
        launch->returning_home = TRUE;
        stop_probe(launch, FALSE);
        g_autoptr(GSubprocess) show = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL, "dsh-show-desktop", "1", NULL);
        return G_SOURCE_CONTINUE;
    }
    Window candidate = active && active != home &&
        (active != launch->previous || launch->accept_current) ? active : 0;
    if (candidate != launch->candidate) {
        stop_probe(launch, FALSE);
        launch->candidate = candidate;
        if (candidate) {
            gdk_window_raise(gtk_widget_get_window(launch->cover));
            watch_frame(launch);
        }
    }
    return G_SOURCE_CONTINUE;
}

void dsh_launch_resize(DshLaunch *launch, int width, int height) {
    gboolean resized = width != launch->width || height != launch->height;
    launch->width = width;
    launch->height = height;
    if (gtk_widget_get_visible(launch->cover)) {
        gtk_window_move(GTK_WINDOW(launch->cover), 0, 0);
        gtk_window_resize(GTK_WINDOW(launch->cover), width, height);
        if (resized) {
            clear_backdrop(launch);
            stop_probe(launch, FALSE);
            launch->candidate = 0;
        }
    }
}

static void begin(DshLaunch *launch, const char *ticket, Window previous) {
    launch->ticket = g_strdup(ticket);
    launch->previous = previous ? previous : active_window(launch);
    launch->candidate = 0;
    launch->started = g_get_monotonic_time();
    launch->painted = 0;
    launch->ready = launch->full_frame_drawn = FALSE;
    launch->accept_current = launch->returning_home = FALSE;
    g_object_get(gtk_widget_get_settings(launch->cover), "gtk-enable-animations", &launch->animate, NULL);
    if (launch->animate && launch->icon)
        capture_backdrop(launch);
    gtk_window_move(GTK_WINDOW(launch->cover), 0, 0);
    gtk_window_resize(GTK_WINDOW(launch->cover), launch->width, launch->height);
    gtk_widget_show_all(launch->cover);
    if (launch->animate && launch->icon)
        launch->tick = gtk_widget_add_tick_callback(launch->canvas, animate, launch, NULL);
    launch->ring_timer = g_timeout_add(RING_MS, show_ring, launch);
    launch->timer = g_timeout_add(25, check, launch);
}

static void load_splash(GTask *task, gpointer source G_GNUC_UNUSED, gpointer data, GCancellable *cancel) {
    g_autofree char *path = realpath(data, NULL);
    if (!path || !g_str_has_prefix(path, "/workspace/")) {
        g_task_return_pointer(task, NULL, NULL);
        return;
    }
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        g_task_return_pointer(task, NULL, NULL);
        return;
    }
    g_autoptr(GInputStream) stream = g_unix_input_stream_new(fd, TRUE);
    struct stat info;
    g_autofree char *descriptor = g_strdup_printf("/proc/self/fd/%d", fd);
    g_autofree char *opened = realpath(descriptor, NULL);
    unsigned char signature[8];
    GdkPixbuf *image = NULL;
    if (opened && g_str_has_prefix(opened, "/workspace/") &&
        !fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_size <= 2 * 1024 * 1024 &&
        pread(fd, signature, sizeof(signature), 0) == sizeof(signature) &&
        (!memcmp(signature, "\x89PNG\r\n\x1a\n", 8) ||
         (signature[0] == 0xff && signature[1] == 0xd8 && signature[2] == 0xff))) {
        image = gdk_pixbuf_new_from_stream_at_scale(stream, 960, 1440, TRUE, cancel, NULL);
    }
    g_task_return_pointer(task, image, image ? g_object_unref : NULL);
}

static void splash_ready(GObject *source, GAsyncResult *result, gpointer data G_GNUC_UNUSED) {
    DshLaunch *launch = g_object_get_data(source, "dsh-launch");
    GTask *task = G_TASK(result);
    if (!launch || g_task_get_cancellable(task) != launch->splash_load)
        return;
    g_clear_object(&launch->splash_load);
    /* Once the default launch page has settled, keep it stable until handoff. */
    if (!launch->ready && elapsed_ms(launch->started) < ZOOM_MS) {
        launch->splash = g_task_propagate_pointer(task, NULL);
        gtk_widget_queue_draw(launch->canvas);
    }
}

void dsh_launch_from_icon(DshLaunch *launch, GtkWidget *image, const char *splash_path) {
    finish(launch, FALSE);
    GdkRectangle *origin = &launch->origin;
    origin->width = gtk_widget_get_allocated_width(image);
    origin->height = gtk_widget_get_allocated_height(image);
    if (origin->width > 0 && origin->height > 0 &&
        gtk_widget_translate_coordinates(image, GTK_WIDGET(launch->desktop), 0, 0, &origin->x, &origin->y)) {
        int scale = gtk_widget_get_scale_factor(image);
        launch->icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, origin->width * scale, origin->height * scale);
        cairo_surface_set_device_scale(launch->icon, scale, scale);
        cairo_t *context = cairo_create(launch->icon);
        gtk_widget_draw(image, context);
        cairo_destroy(context);
    }
    begin(launch, NULL, 0);
    if (splash_path && *splash_path && launch->icon) {
        launch->splash_load = g_cancellable_new();
        g_autoptr(GTask) task = g_task_new(launch->cover, launch->splash_load, splash_ready, NULL);
        g_task_set_task_data(task, g_strdup(splash_path), g_free);
        g_task_run_in_thread(task, load_splash);
    }
}

static gboolean receive(int fd, GIOCondition condition G_GNUC_UNUSED, gpointer data) {
    DshLaunch *launch = data;
    char message[81];
    ssize_t size = recv(fd, message, sizeof(message) - 1, MSG_DONTWAIT);
    if (size <= 0)
        return G_SOURCE_CONTINUE;
    message[size] = '\0';
    g_auto(GStrv) parts = g_strsplit(message, ":", 3);
    if (g_str_equal(parts[0], "start") && parts[1] && strlen(parts[1]) == 16) {
        finish(launch, FALSE);
        begin(launch, parts[1], parts[2] ? g_ascii_strtoull(parts[2], NULL, 10) : 0);
    } else if (g_str_equal(parts[0], "cancel")) {
        finish(launch, FALSE);
    } else if (parts[1] && launch->ticket && g_str_equal(parts[1], launch->ticket)) {
        if (g_str_equal(parts[0], "finish"))
            launch->accept_current = TRUE;
        if (g_str_equal(parts[0], "failed"))
            finish(launch, FALSE);
    }
    return G_SOURCE_CONTINUE;
}

DshLaunch *dsh_launch_new(GtkWindow *desktop) {
    DshLaunch *launch = g_new0(DshLaunch, 1);
    launch->desktop = desktop;
    launch->cover = gtk_window_new(GTK_WINDOW_POPUP);
    g_object_set_data(G_OBJECT(launch->cover), "dsh-launch", launch);
    gtk_widget_set_name(launch->cover, "dsh-launch-cover");
    gtk_window_set_accept_focus(GTK_WINDOW(launch->cover), FALSE);
    launch->canvas = gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(launch->cover), launch->canvas);
    g_signal_connect(launch->canvas, "draw", G_CALLBACK(draw), launch);
    launch->channel = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    if (runtime && launch->channel >= 0) {
        struct sockaddr_un address = {.sun_family = AF_UNIX};
        g_autofree char *path = g_build_filename(runtime, "launch-transition.sock", NULL);
        if (g_strlcpy(address.sun_path, path, sizeof(address.sun_path)) < sizeof(address.sun_path)) {
            g_unlink(path);
            if (bind(launch->channel, (struct sockaddr *)&address, sizeof(address)) == 0) {
                launch->socket_path = g_steal_pointer(&path);
                launch->message_watch = g_unix_fd_add(launch->channel, G_IO_IN, receive, launch);
            }
        }
    }
    return launch;
}

void dsh_launch_free(DshLaunch *launch) {
    finish(launch, FALSE);
    g_clear_handle_id(&launch->message_watch, g_source_remove);
    if (launch->channel >= 0)
        close(launch->channel);
    if (launch->socket_path)
        g_unlink(launch->socket_path);
    g_free(launch->socket_path);
    g_object_set_data(G_OBJECT(launch->cover), "dsh-launch", NULL);
    gtk_widget_destroy(launch->cover);
    g_free(launch);
}
