/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui-language.h"
#include "host-media.h"

#include <dsh-ui.h>
#include <dsh-gpu-image.h>
#include <gdk/x11/gdkx.h>
#include "host-client.h"

typedef enum { OPEN, CLOSE, STATUS, CONTROL, REGION, FRAME } Operation;

typedef struct {
    double bounds[4];
    double exclusions[2][4];
    guint count;
} Placement;

struct _DshMedia {
    GtkBox parent_instance;
    GtkButton *play;
    GtkScale *slider;
    GtkLabel *status;
    GtkStack *output;
    GtkWidget *controls;
    GtkGLArea *texture_view;
    GWeakRef occluder;
    gboolean video;
    gboolean preferred_texture;
    gboolean pending;
    gboolean close_requested;
    gboolean active;
    gboolean received_frame;
    guint timer;
    guint close_retries;
    gint64 status_at;
    gint64 open_until;
    gint64 first_frame_until;
    double duration;
    const char *control;
    double seconds;
    char *source;
    char *session;
    Placement last_placement;
};

typedef struct {
    DshMedia *media;
    GApplication *application;
    Operation operation;
    Placement placement;
} Request;

G_DEFINE_TYPE(DshMedia, dsh_media, GTK_TYPE_BOX)

static void send_request(DshMedia *self, Operation operation, JsonObject *arguments,
                         const Placement *placement);
static void set_output(DshMedia *self, gboolean texture);

static gboolean bounds(GtkWidget *target, GtkWidget *reference, double result[4], gboolean clip) {
    int width = gtk_widget_get_width(reference);
    int height = gtk_widget_get_height(reference);
    graphene_rect_t area;
    if (width <= 0 || height <= 0 || !gtk_widget_compute_bounds(target, reference, &area))
        return FALSE;
    double left = area.origin.x, top = area.origin.y;
    double right = left + area.size.width, bottom = top + area.size.height;
    if (clip) {
        left = MAX(0, left);
        top = MAX(0, top);
        right = MIN(width, right);
        bottom = MIN(height, bottom);
    }
    if (left < 0 || top < 0 || right > width || bottom > height || left >= right || top >= bottom)
        return FALSE;
    result[0] = left / width;
    result[1] = top / height;
    result[2] = (right - left) / width;
    result[3] = (bottom - top) / height;
    return TRUE;
}

static gboolean get_placement(DshMedia *self, Placement *placement) {
    GtkWidget *output = GTK_WIDGET(self->output);
    GtkWidget *root = GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(self)));
    if (!root || !bounds(output, root, placement->bounds, FALSE))
        return FALSE;
    g_autoptr(GtkWidget) occluder = g_weak_ref_get(&self->occluder);
    GtkWidget *widgets[] = {self->controls, occluder};
    for (guint i = 0; i < G_N_ELEMENTS(widgets); i++)
        if (widgets[i] && gtk_widget_get_mapped(widgets[i]) &&
            bounds(widgets[i], output, placement->exclusions[placement->count], TRUE))
            placement->count++;
    return TRUE;
}

static gboolean placement_equal(const Placement *a, const Placement *b) {
    for (guint i = 0; i < 4; i++)
        if (a->bounds[i] != b->bounds[i])
            return FALSE;
    if (a->count != b->count)
        return FALSE;
    for (guint i = 0; i < a->count; i++)
        for (guint j = 0; j < 4; j++)
            if (a->exclusions[i][j] != b->exclusions[i][j])
                return FALSE;
    return TRUE;
}

static JsonArray *rect_array(const double rect[4]) {
    JsonArray *array = json_array_new();
    for (guint i = 0; i < 4; i++)
        json_array_add_double_element(array, rect[i]);
    return array;
}

static void encode_placement(JsonObject *arguments, const Placement *placement) {
    JsonArray *exclusions = json_array_new();
    for (guint i = 0; i < placement->count; i++)
        json_array_add_array_element(exclusions, rect_array(placement->exclusions[i]));
    json_object_set_array_member(arguments, "rect", rect_array(placement->bounds));
    json_object_set_array_member(arguments, "exclusions", exclusions);
}

static void clear_session(DshMedia *self) {
    g_clear_pointer(&self->session, g_free);
    self->active = FALSE;
    self->duration = 0;
    gtk_widget_set_sensitive(GTK_WIDGET(self->slider), FALSE);
    gtk_button_set_label(self->play, dsh_text("播放", "Play"));
}

static void close_session(DshMedia *self, GApplication *application);

static void status_received(DshMedia *self, JsonObject *reply) {
    const char *name = json_object_get_string_member_with_default(reply, "state", "closed");
    self->active = g_str_equal(name, "playing") || g_str_equal(name, "buffering");
    self->duration = json_object_get_double_member_with_default(reply, "duration", 0);
    double seconds = json_object_get_double_member_with_default(reply, "seconds", 0);
    const char *label = dsh_text("已暂停", "Paused");
    if (g_str_equal(name, "playing"))
        label = self->texture_view ? dsh_text("客体纹理播放中", "Playing in guest texture") : dsh_text("播放中", "Playing");
    else if (g_str_equal(name, "buffering"))
        label = dsh_text("正在缓冲", "Buffering");
    else if (g_str_equal(name, "ended"))
        label = dsh_text("播放完毕", "Playback finished");
    else if (g_str_equal(name, "failed"))
        label = dsh_text("播放失败", "Playback failed");
    const char *detail = json_object_get_string_member_with_default(reply, "error", "");
    gtk_button_set_label(self->play, self->active ? dsh_text("暂停", "Pause") : dsh_text("播放", "Play"));
    gtk_range_set_range(GTK_RANGE(self->slider), 0, MAX(1, self->duration));
    if (!self->control)
        gtk_range_set_value(GTK_RANGE(self->slider), seconds);
    gtk_widget_set_sensitive(GTK_WIDGET(self->slider), self->duration > 0 && !g_str_equal(name, "failed"));
    g_autofree char *text = g_strdup_printf(dsh_text("%s · %.1f / %.1f 秒", "%s · %.1f / %.1f s"), label, seconds, self->duration);
    gtk_label_set_text(self->status, g_str_equal(detail, "audio_interrupted")
                       ? dsh_text("音频已中断，请点击播放继续。", "Audio was interrupted. Tap Play to resume.") : text);
}

static void texture_received(DshMedia *self, JsonObject *reply) {
    if (!json_object_has_member(reply, "ticket")) {
        if (!self->received_frame && g_get_monotonic_time() > self->first_frame_until)
            set_output(self, FALSE);
        return;
    }
    gint64 transfer = json_object_get_int_member_with_default(reply, "transfer", 0);
    if (transfer == 16 || transfer == 18 || json_object_get_int_member_with_default(reply, "primaries", 0) == 9) {
        set_output(self, FALSE);
        return;
    }
    self->received_frame = dsh_gpu_video_view_submit(self->texture_view,
        json_object_get_int_member(reply, "ticket"), json_object_get_int_member(reply, "bytes"),
        json_object_get_int_member(reply, "width"), json_object_get_int_member(reply, "height"),
        json_object_get_int_member(reply, "depth"), json_object_get_int_member(reply, "y_pitch"),
        json_object_get_int_member(reply, "y_offset"), json_object_get_int_member(reply, "uv_pitch"),
        json_object_get_int_member(reply, "uv_offset"), json_object_get_int_member(reply, "matrix"),
        json_object_get_boolean_member(reply, "full_range"));
    if (!self->received_frame)
        set_output(self, FALSE);
}

static void request_done(GObject *object G_GNUC_UNUSED, GAsyncResult *result, gpointer data) {
    Request *request = data;
    DshMedia *self = request->media;
    g_autoptr(GError) error = NULL;
    g_autoptr(JsonNode) value = dsh_host_call_finish(result, &error);
    JsonObject *reply = value && JSON_NODE_HOLDS_OBJECT(value) ? json_node_get_object(value) : NULL;
    Operation operation = request->operation;
    self->pending = FALSE;
    if (operation == CLOSE) {
        if (g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_BUSY) && self->close_retries++ < 2) {
            close_session(self, request->application);
            goto done;
        }
        clear_session(self);
        self->close_requested = FALSE;
    }
    if (operation == OPEN && reply) {
        self->session = g_strdup(json_object_get_string_member_with_default(reply, "session", NULL));
        self->last_placement = request->placement;
        self->status_at = 0;
        self->first_frame_until = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
        self->received_frame = FALSE;
        self->active = self->session != NULL;
        if (self->active)
            gtk_button_set_label(self->play, dsh_text("暂停", "Pause"));
    }
    if (self->close_requested) {
        close_session(self, request->application);
        goto done;
    }
    if (reply) {
        if (operation == STATUS)
            status_received(self, reply);
        else if (operation == REGION)
            self->last_placement = request->placement;
        else if (operation == FRAME && self->texture_view)
            texture_received(self, reply);
    } else if (g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_SESSION_CLOSED)) {
        clear_session(self);
        self->open_until = 0;
        gtk_label_set_text(self->status, dsh_text("播放会话已关闭。", "The playback session closed."));
    } else if (self->texture_view && (g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_UNAVAILABLE) ||
               g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_UNSUPPORTED))) {
        set_output(self, FALSE);
    } else if (operation == OPEN && (!self->video ||
               !(g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_FOREGROUND_REQUIRED) ||
                 g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_BUSY)))) {
        self->open_until = 0;
        const char *message = error ? error->message : dsh_text("播放服务返回无效响应。", "The player returned an invalid response.");
        if (g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_DENIED))
            message = dsh_text("已取消播放。", "Playback canceled.");
        gtk_label_set_text(self->status, message);
    }
    gtk_widget_set_sensitive(GTK_WIDGET(self->play), TRUE);
done:
    if (request->application) {
        g_application_release(request->application);
        g_object_unref(request->application);
    }
    g_object_unref(self);
    g_free(request);
}

static void issue(DshMedia *self, Operation operation, JsonObject *arguments,
                  const Placement *placement, GApplication *application) {
    static const char *const commands[] = {"open", "close", "status", "control", "region", "texture.frame"};
    Request *request = g_new0(Request, 1);
    request->media = g_object_ref(self);
    request->operation = operation;
    if (application) {
        request->application = g_object_ref(application);
        g_application_hold(application);
    }
    if (placement)
        request->placement = *placement;
    if (self->session)
        json_object_set_string_member(arguments, "session", self->session);
    g_autofree char *method = g_strconcat(self->video ? "media." : "audio.", commands[operation], NULL);
    self->pending = TRUE;
    dsh_host_call_async(method, arguments, NULL, request_done, request);
}

static GApplication *get_application(DshMedia *self) {
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(self));
    if (!root || !GTK_IS_WINDOW(root))
        return NULL;
    return G_APPLICATION(gtk_window_get_application(GTK_WINDOW(root)));
}

static void send_request(DshMedia *self, Operation operation, JsonObject *arguments,
                         const Placement *placement) {
    issue(self, operation, arguments, placement, get_application(self));
}

static void close_session(DshMedia *self, GApplication *application) {
    if (self->pending)
        return;
    if (!self->session) {
        self->close_requested = FALSE;
        return;
    }
    g_autoptr(JsonObject) arguments = json_object_new();
    issue(self, CLOSE, arguments, NULL, application);
}

static gboolean tick(gpointer data) {
    DshMedia *self = DSH_MEDIA(data);
    if (self->pending)
        return G_SOURCE_CONTINUE;
    gint64 now = g_get_monotonic_time();
    Placement placement = {0};
    gboolean placed = !self->video || get_placement(self, &placement);
    g_autoptr(JsonObject) arguments = json_object_new();
    if (!self->session) {
        if (self->open_until <= now) {
            if (self->open_until)
                gtk_label_set_text(self->status, dsh_text("宿主播放器暂不可用。", "The host player is unavailable."));
            self->open_until = 0;
            self->timer = 0;
            return G_SOURCE_REMOVE;
        }
        GtkNative *root = gtk_widget_get_native(GTK_WIDGET(self));
        GdkSurface *surface = root ? gtk_native_get_surface(root) : NULL;
        if (placed && surface && GDK_IS_X11_SURFACE(surface)) {
            G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            json_object_set_int_member(arguments, "window", gdk_x11_surface_get_xid(surface));
            G_GNUC_END_IGNORE_DEPRECATIONS
            json_object_set_string_member(arguments, "source", self->source);
            if (self->video) {
                encode_placement(arguments, &placement);
                json_object_set_string_member(arguments, "output", self->texture_view ? "texture" : "host");
            }
            send_request(self, OPEN, arguments, &placement);
        }
    } else if (self->control) {
        json_object_set_string_member(arguments, "action", self->control);
        if (g_str_equal(self->control, "seek"))
            json_object_set_double_member(arguments, "seconds", self->seconds);
        self->control = NULL;
        self->status_at = 0;
        send_request(self, CONTROL, arguments, NULL);
    } else if (self->video && placed && !placement_equal(&placement, &self->last_placement)) {
        encode_placement(arguments, &placement);
        send_request(self, REGION, arguments, &placement);
    } else if (self->status_at <= now) {
        self->status_at = now + 500 * G_TIME_SPAN_MILLISECOND;
        send_request(self, STATUS, arguments, NULL);
    } else if (self->texture_view && self->active && gtk_widget_get_realized(GTK_WIDGET(self->texture_view))) {
        send_request(self, FRAME, arguments, NULL);
    }
    return G_SOURCE_CONTINUE;
}

static void schedule(DshMedia *self) {
    if (!self->timer)
        self->timer = g_timeout_add(self->texture_view ? 34 : self->video ? 120 : 250, tick, self);
}

void dsh_media_start(DshMedia *self) {
    g_return_if_fail(DSH_IS_MEDIA(self));
    if (self->session && !self->close_requested) {
        self->control = "play";
        return;
    }
    if (self->video && self->preferred_texture && !self->texture_view) {
        self->texture_view = dsh_gpu_video_view_new();
        gtk_stack_add_named(self->output, GTK_WIDGET(self->texture_view), "texture");
        gtk_stack_set_visible_child(self->output, GTK_WIDGET(self->texture_view));
    }
    self->open_until = g_get_monotonic_time() + 16 * G_TIME_SPAN_SECOND;
    gtk_label_set_text(self->status, dsh_text("正在打开…", "Opening…"));
    schedule(self);
}

void dsh_media_stop(DshMedia *self) {
    g_return_if_fail(DSH_IS_MEDIA(self));
    self->control = NULL;
    self->open_until = 0;
    self->close_requested = TRUE;
    self->close_retries = 0;
    g_clear_handle_id(&self->timer, g_source_remove);
    close_session(self, get_application(self));
}

static void set_output(DshMedia *self, gboolean texture) {
    dsh_media_stop(self);
    self->preferred_texture = texture;
    if (!texture && self->texture_view) {
        gtk_stack_set_visible_child_name(self->output, "host");
        gtk_stack_remove(self->output, GTK_WIDGET(self->texture_view));
        self->texture_view = NULL;
    }
    dsh_media_start(self);
    if (!texture)
        gtk_label_set_text(self->status, dsh_text("共享纹理不可用，正在切换到宿主视频。", "Shared texture unavailable. Switching to host video."));
}

void dsh_media_use_texture(DshMedia *self) {
    g_return_if_fail(DSH_IS_MEDIA(self) && self->video);
    if (!self->preferred_texture)
        set_output(self, TRUE);
}

void dsh_media_set_occluder(DshMedia *self, GtkWidget *widget) {
    g_return_if_fail(DSH_IS_MEDIA(self));
    g_weak_ref_set(&self->occluder, widget);
}

static void toggle(GtkButton *button G_GNUC_UNUSED, DshMedia *self) {
    if (self->session && !self->close_requested)
        self->control = self->active ? "pause" : "play";
    else if (!self->pending)
        dsh_media_start(self);
}

static gboolean seek(GtkRange *range G_GNUC_UNUSED, GtkScrollType scroll G_GNUC_UNUSED,
                     double seconds, DshMedia *self) {
    if (self->session && self->duration > 0 && !self->close_requested) {
        self->control = "seek";
        self->seconds = CLAMP(seconds, 0, self->duration);
        return FALSE;
    }
    return TRUE;
}

static void placeholder(GtkDrawingArea *area G_GNUC_UNUSED, cairo_t *cr,
                        int width G_GNUC_UNUSED, int height G_GNUC_UNUSED,
                        gpointer data G_GNUC_UNUSED) {
    cairo_set_source_rgb(cr, .05, .08, .12);
    cairo_paint(cr);
}

static void unmapped(GtkWidget *widget) {
    dsh_media_stop(DSH_MEDIA(widget));
    GTK_WIDGET_CLASS(dsh_media_parent_class)->unmap(widget);
}

static void finalize(GObject *object) {
    DshMedia *self = DSH_MEDIA(object);
    g_clear_handle_id(&self->timer, g_source_remove);
    g_weak_ref_clear(&self->occluder);
    g_free(self->source);
    g_free(self->session);
    G_OBJECT_CLASS(dsh_media_parent_class)->finalize(object);
}

static void dsh_media_class_init(DshMediaClass *klass) {
    GTK_WIDGET_CLASS(klass)->unmap = unmapped;
    G_OBJECT_CLASS(klass)->finalize = finalize;
}

static void dsh_media_init(DshMedia *self) {
    g_weak_ref_init(&self->occluder, NULL);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(self), GTK_ORIENTATION_VERTICAL);
    gtk_box_set_spacing(GTK_BOX(self), 10);
    self->play = dsh_ui_primary_button_new(dsh_text("播放", "Play"));
    self->slider = GTK_SCALE(gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, .1));
    gtk_scale_set_draw_value(self->slider, FALSE);
    gtk_widget_set_sensitive(GTK_WIDGET(self->slider), FALSE);
    self->status = GTK_LABEL(gtk_label_new(dsh_text("准备播放", "Ready to Play")));
    gtk_label_set_xalign(self->status, 0);
    gtk_label_set_wrap(self->status, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(self->status), "dim-label");
    g_signal_connect(self->play, "clicked", G_CALLBACK(toggle), self);
    g_signal_connect(self->slider, "change-value", G_CALLBACK(seek), self);
}

static void dismiss(GtkButton *button, gpointer data G_GNUC_UNUSED) {
    dsh_ui_popup_dismiss(GTK_WIDGET(button));
}

static void show_details(GtkButton *button, DshMedia *self) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *label = gtk_label_new(dsh_text("打开弹层时继续播放。", "Keep playing while the sheet is open."));
    GtkWidget *close = gtk_button_new_with_label(dsh_text("关闭", "Close"));
    gtk_widget_set_size_request(close, -1, 44);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), close);
    g_signal_connect(close, "clicked", G_CALLBACK(dismiss), NULL);
    dsh_media_set_occluder(self, dsh_ui_popup_show(GTK_WIDGET(button), box));
}

DshMedia *dsh_media_audio_new(const char *source) {
    g_return_val_if_fail(source && *source, NULL);
    DshMedia *self = g_object_new(DSH_TYPE_MEDIA, NULL);
    self->source = g_strdup(source);
    gtk_box_append(GTK_BOX(self), GTK_WIDGET(self->play));
    gtk_box_append(GTK_BOX(self), GTK_WIDGET(self->slider));
    gtk_box_append(GTK_BOX(self), GTK_WIDGET(self->status));
    return self;
}

DshMedia *dsh_media_video_new(const char *source, gboolean overlay_controls) {
    g_return_val_if_fail(source && *source, NULL);
    DshMedia *self = g_object_new(DSH_TYPE_MEDIA, NULL);
    self->source = g_strdup(source);
    self->video = TRUE;
    self->output = GTK_STACK(gtk_stack_new());
    GtkWidget *video = gtk_drawing_area_new();
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(video), 135);
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(video), 180);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(video), placeholder, NULL, NULL);
    gtk_stack_add_named(self->output, video, "host");
    GtkOverlay *layers = GTK_OVERLAY(gtk_overlay_new());
    gtk_overlay_set_child(layers, GTK_WIDGET(self->output));
    GtkAspectFrame *frame = GTK_ASPECT_FRAME(gtk_aspect_frame_new(.5, .5, 16.0 / 9, FALSE));
    gtk_aspect_frame_set_child(frame, GTK_WIDGET(layers));
    gtk_widget_set_hexpand(GTK_WIDGET(frame), TRUE);
    gtk_box_append(GTK_BOX(self), GTK_WIDGET(frame));

    GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *details = gtk_button_new_with_label(dsh_text("弹窗", "Show Dialog"));
    gtk_widget_set_size_request(details, -1, 44);
    g_signal_connect(details, "clicked", G_CALLBACK(show_details), self);
    gtk_widget_set_hexpand(GTK_WIDGET(self->play), TRUE);
    gtk_box_append(GTK_BOX(controls), GTK_WIDGET(self->play));
    gtk_box_append(GTK_BOX(controls), details);
    if (overlay_controls) {
        self->controls = controls;
        gtk_widget_add_css_class(controls, "osd");
        gtk_widget_set_halign(controls, GTK_ALIGN_END);
        gtk_widget_set_valign(controls, GTK_ALIGN_END);
        gtk_widget_set_margin_end(controls, 10);
        gtk_widget_set_margin_bottom(controls, 10);
        gtk_widget_set_size_request(controls, 144, 44);
        gtk_overlay_add_overlay(layers, controls);
    } else {
        gtk_box_append(GTK_BOX(self), controls);
    }
    gtk_box_append(GTK_BOX(self), GTK_WIDGET(self->slider));
    gtk_box_append(GTK_BOX(self), GTK_WIDGET(self->status));
    return self;
}
