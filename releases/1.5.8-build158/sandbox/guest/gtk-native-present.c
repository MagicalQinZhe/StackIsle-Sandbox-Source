/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <gdk/x11/gdkx.h>
#include <X11/Xatom.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

typedef int (*RunApplication)(GApplication *, int, char **);

/* The launcher prepends us for the GTK process. Restore its original loader
 * environment before the app starts child processes such as a terminal shell. */
__attribute__((constructor)) static void restore_child_preload(void)
{
    const char *previous = getenv("DSH_GTK_CHILD_PRELOAD");
    if (!previous)
        return;
    if (*previous)
        setenv("LD_PRELOAD", previous, 1);
    else
        unsetenv("LD_PRELOAD");
    unsetenv("DSH_GTK_CHILD_PRELOAD");
}

typedef struct {
    FILE *output;
    gint64 started;
    guint64 frame;
#ifdef DSH_GTK_PRESENT_BENCH
    Display *cover_display;
#endif
} PaintTrace;

#ifdef DSH_GTK_PRESENT_BENCH
static gboolean animate(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    (void)widget;
    (void)clock;
    GtkWidget *content = data;
    const gint64 elapsed = g_get_monotonic_time() -
        *(const gint64 *)g_object_get_data(G_OBJECT(content), "stackisle-bench-start");
    gtk_widget_set_opacity(content, elapsed < 6500000 ? 0.83 + (elapsed % 500000) * 0.0000003 : 1);
    return elapsed < 6500000;
}
static void animate_window(GtkWindow *window)
{
    typedef GtkWidget *(*GetAdwContent)(gpointer);
    GetAdwContent adw_content = (GetAdwContent)dlsym(RTLD_DEFAULT, "adw_application_window_get_content");
    const GType adw_window = g_type_from_name("AdwApplicationWindow");
    GtkWidget *content = adw_content && adw_window && g_type_is_a(G_OBJECT_TYPE(window), adw_window)
        ? adw_content(window) : gtk_window_get_child(window);
    if (!content)
        return;
    gint64 *started = g_new(gint64, 1);
    *started = g_get_monotonic_time();
    g_object_set_data_full(G_OBJECT(content), "stackisle-bench-start", started, g_free);
    gtk_widget_add_tick_callback(GTK_WIDGET(window), animate, g_object_ref(content), g_object_unref);
}

static void add_test_cover(PaintTrace *trace)
{
    if (g_strcmp0(g_getenv("DSH_GTK_BENCH_OCCLUDE"), "1") != 0)
        return;
    Display *display = XOpenDisplay(NULL);
    if (!display)
        return;
    trace->cover_display = display;
    const int screen = DefaultScreen(display);
    const int width = DisplayWidth(display, screen);
    const int height = DisplayHeight(display, screen);
    XSetWindowAttributes settings = {.override_redirect = True, .background_pixel = 0x304053};
    Window cover = XCreateWindow(display, RootWindow(display, screen), width * 2 / 3,
        height / 3, (unsigned)width / 5U, (unsigned)height / 8U, 0,
        CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &settings);
    XMapRaised(display, cover);
    XSync(display, False);
}
#endif

static void before_paint(GdkFrameClock *clock, gpointer data)
{
    (void)clock;
    PaintTrace *trace = data;
    trace->started = g_get_monotonic_time();
}

static void after_paint(GdkFrameClock *clock, gpointer data)
{
    PaintTrace *trace = data;
    if (!trace->started)
        return;
    const gint64 elapsed = g_get_monotonic_time() - trace->started;
    GdkFrameTimings *timings = gdk_frame_clock_get_current_timings(clock);
    const gint64 presented = timings ? gdk_frame_timings_get_presentation_time(timings) : 0;
    fprintf(trace->output, "paint,%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GUINT64_FORMAT "\n",
        g_get_real_time(), elapsed, presented, ++trace->frame);
    trace->started = 0;
}

static void close_trace(gpointer data)
{
    PaintTrace *trace = data;
#ifdef DSH_GTK_PRESENT_BENCH
    if (trace->cover_display)
        XCloseDisplay(trace->cover_display);
#endif
    fclose(trace->output);
    g_free(trace);
}

static void on_map(GtkWidget *widget, gpointer data)
{
    (void)data;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    GskRenderer *renderer = gtk_native_get_renderer(GTK_NATIVE(widget));
    GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
    if (!surface || !renderer || !clock || g_object_get_data(G_OBJECT(surface), "stackisle-present-configured"))
        return;
    g_object_set_data(G_OBJECT(surface), "stackisle-present-configured", GINT_TO_POINTER(1));

    gboolean requested = FALSE;
    int depth = 0;
    if (GDK_IS_X11_SURFACE(surface) && GSK_IS_GL_RENDERER(renderer)) {
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        Display *display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
        const Window id = gdk_x11_surface_get_xid(surface);
        G_GNUC_END_IGNORE_DEPRECATIONS
        XWindowAttributes attributes;
        if (XGetWindowAttributes(display, id, &attributes)) {
            depth = attributes.depth;
            if (depth == 24 && g_strcmp0(g_getenv("DSH_GTK_NATIVE_PRESENT"), "1") == 0) {
                const Atom property = XInternAtom(display, "_DSH_EXPORT_PRESENT", False);
                const unsigned long enabled = 1;
                XChangeProperty(display, id, property, XA_CARDINAL, 32, PropModeReplace,
                    (const unsigned char *)&enabled, 1);
                XFlush(display);
                requested = TRUE;
            }
        }
    }

    const char *path = g_getenv("DSH_GTK_PAINT_LOG");
    if (!path || !*path || g_object_get_data(G_OBJECT(clock), "stackisle-paint-trace"))
        return;
    FILE *output = fopen(path, "ae");
    if (!output)
        return;
    PaintTrace *trace = g_new0(PaintTrace, 1);
    trace->output = output;
    setvbuf(output, NULL, _IOLBF, 0);
    fprintf(output, "surface,%" G_GINT64_FORMAT ",%s,%d,%d\n", g_get_real_time(),
        G_OBJECT_TYPE_NAME(renderer), depth, requested);
    g_signal_connect(clock, "before-paint", G_CALLBACK(before_paint), trace);
    g_signal_connect(clock, "after-paint", G_CALLBACK(after_paint), trace);
    g_object_set_data_full(G_OBJECT(clock), "stackisle-paint-trace", trace, close_trace);
#ifdef DSH_GTK_PRESENT_BENCH
    if (g_strcmp0(g_getenv("DSH_GTK_BENCH_ANIMATE"), "1") == 0)
        animate_window(GTK_WINDOW(widget));
    add_test_cover(trace);
#endif
}

static void window_added(GtkApplication *application, GtkWindow *window, gpointer data)
{
    (void)application;
    (void)data;
    if (GTK_IS_APPLICATION_WINDOW(window))
        g_signal_connect_after(window, "map", G_CALLBACK(on_map), NULL);
}

int g_application_run(GApplication *application, int argc, char **argv)
{
    RunApplication run = (RunApplication)dlsym(RTLD_NEXT, "g_application_run");
    if (!run)
        return 1;
    if (!GTK_IS_APPLICATION(application))
        return run(application, argc, argv);
    const gulong handler = g_signal_connect(application, "window-added", G_CALLBACK(window_added), NULL);
    const int result = run(application, argc, argv);
    g_signal_handler_disconnect(application, handler);
    return result;
}
