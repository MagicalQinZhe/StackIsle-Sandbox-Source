/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui-language.h"
#include <dsh-gpu-image.h>
#include <dsh-host.h>
#include <dsh-media.h>
#include <dsh-ui.h>
#include <gdk/x11/gdkx.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

typedef struct {
    GtkWindow *window;
    AdwNavigationView *navigation;
} Demo;


static GtkLabel *label(const char *text, const char *style) {
    GtkLabel *item = GTK_LABEL(gtk_label_new(text));
    gtk_label_set_xalign(item, 0);
    gtk_label_set_wrap(item, TRUE);
    if (style)
        gtk_widget_add_css_class(GTK_WIDGET(item), style);
    return item;
}

static GtkBox *body(void) {
    GtkBox *box = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 20));
    gtk_widget_set_margin_start(GTK_WIDGET(box), 16);
    gtk_widget_set_margin_end(GTK_WIDGET(box), 16);
    gtk_widget_set_margin_top(GTK_WIDGET(box), 16);
    gtk_widget_set_margin_bottom(GTK_WIDGET(box), 16);
    return box;
}

static GtkWidget *scroll(GtkWidget *content) {
    GtkScrolledWindow *view = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(view, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(view, content);
    gtk_widget_set_vexpand(GTK_WIDGET(view), TRUE);
    return GTK_WIDGET(view);
}

static void push(Demo *demo, const char *title, GtkWidget *content) {
    adw_navigation_view_push(demo->navigation, dsh_ui_page_new(title, content));
}

enum { KEYBOARD_TOP, KEYBOARD_SCROLL, KEYBOARD_FLOAT };

static void floating_input_focus(GtkWindow *window, GParamSpec *property G_GNUC_UNUSED, GtkWidget *input) {
    GtkWidget *focus = gtk_window_get_focus(window);
    dsh_ui_set_keyboard_overlay(window, focus &&
        (focus == input || gtk_widget_is_ancestor(focus, input)));
}

static void open_keyboard_example(AdwActionRow *item, Demo *demo) {
    int style = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "keyboard-example"));
    GtkBox *layout = body();
    const char *title = adw_preferences_row_get_title(ADW_PREFERENCES_ROW(item));
    const char *subtitle = adw_action_row_get_subtitle(item);
    GtkWidget *description = GTK_WIDGET(label(subtitle, "dim-label"));
    if (style == KEYBOARD_TOP) {
        gtk_box_append(layout, GTK_WIDGET(dsh_ui_search_new(dsh_text("搜索项目", "Search Projects"))));
        gtk_box_append(layout, description);
        push(demo, title, GTK_WIDGET(layout));
        return;
    }
    GtkWidget *input = gtk_entry_new();
    gtk_widget_set_size_request(input, -1, 44);
    gtk_entry_set_placeholder_text(GTK_ENTRY(input), dsh_text("在此输入", "Enter text"));
    if (style == KEYBOARD_SCROLL) {
        gtk_box_append(layout, description);
        GtkWidget *space = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_vexpand(space, TRUE);
        gtk_widget_set_size_request(space, -1, 180);
        gtk_box_append(layout, space);
        gtk_box_append(layout, input);
        push(demo, title, scroll(GTK_WIDGET(layout)));
        return;
    }
    GtkOverlay *overlay = GTK_OVERLAY(gtk_overlay_new());
    gtk_box_append(layout, description);
    gtk_overlay_set_child(overlay, GTK_WIDGET(layout));
    GtkWidget *floating = dsh_ui_keyboard_bottom_new(input);
    gtk_widget_set_valign(floating, GTK_ALIGN_END);
    gtk_widget_set_margin_start(floating, 16);
    gtk_widget_set_margin_end(floating, 16);
    gtk_overlay_add_overlay(overlay, floating);
    g_signal_connect_object(demo->window, "notify::focus-widget", G_CALLBACK(floating_input_focus), input, 0);
    push(demo, title, GTK_WIDGET(overlay));
}

static AdwActionRow *row(AdwPreferencesGroup *group, const char *title, const char *subtitle,
                        const char *icon, GCallback callback, gpointer data) {
    AdwActionRow *item = ADW_ACTION_ROW(adw_action_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(item), title);
    adw_action_row_set_subtitle(item, subtitle);
    GtkWidget *image = gtk_image_new_from_icon_name(icon);
    gtk_image_set_pixel_size(GTK_IMAGE(image), 22);
    adw_action_row_add_prefix(item, image);
    if (callback) {
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(item), TRUE);
        adw_action_row_add_suffix(item, gtk_image_new_from_icon_name("go-next-symbolic"));
        g_signal_connect(item, "activated", callback, data);
    }
    adw_preferences_group_add(group, GTK_WIDGET(item));
    return item;
}

static void sample_gradient(cairo_t *cr, int width, int height) {
    cairo_pattern_t *pattern = cairo_pattern_create_linear(0, 0, width, height);
    cairo_pattern_add_color_stop_rgb(pattern, 0, .08, .21, .43);
    cairo_pattern_add_color_stop_rgb(pattern, 1, .17, .48, .70);
    cairo_set_source(cr, pattern);
    cairo_paint(cr);
    cairo_pattern_destroy(pattern);
}

static gboolean make_samples(const char *kind, const char *path, GError **error) {
    if (g_str_equal(kind, "md"))
        return g_file_set_contents(path, dsh_text("# 组件示例\n\n这份 Markdown 由示例应用交给系统文件服务预览。\n", "# Components\n\nThe demo opens this Markdown document through the built-in file service.\n"), -1, error);
    if (g_str_equal(kind, "png")) {
        cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 768, 480);
        cairo_t *cr = cairo_create(surface);
        sample_gradient(cr, 768, 480);
        const double colors[][3] = {{.92,.96,1}, {.46,.73,1}, {.33,.65,.91}, {.72,.92,.94}};
        for (guint i = 0; i < G_N_ELEMENTS(colors); i++) {
            cairo_set_source_rgb(cr, colors[i][0], colors[i][1], colors[i][2]);
            cairo_rectangle(cr, 252 + i % 2 * 144, 108 + i / 2 * 144, 120, 120);
            cairo_fill(cr);
        }
        cairo_destroy(cr);
        cairo_status_t status = cairo_surface_write_to_png(surface, path);
        cairo_surface_destroy(surface);
        if (status != CAIRO_STATUS_SUCCESS)
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", cairo_status_to_string(status));
        return status == CAIRO_STATUS_SUCCESS;
    }
    enum { RATE = 16000, LENGTH = RATE * 4 };
    const double notes[] = {392., 440., 523.25, 659.25};
    /* The RIFF header declares mono, 16-bit PCM at 16 kHz. */
    static const guint8 header[] = {
        'R','I','F','F', 0x24,0xf4,0x01,0, 'W','A','V','E', 'f','m','t',' ',
        16,0,0,0, 1,0,1,0, 0x80,0x3e,0,0, 0x00,0x7d,0,0, 2,0,16,0,
        'd','a','t','a', 0x00,0xf4,0x01,0,
    };
    g_autoptr(GByteArray) bytes = g_byte_array_sized_new(sizeof(header) + LENGTH * 2);
    g_byte_array_append(bytes, header, sizeof(header));
    for (guint i = 0; i < LENGTH; i++) {
        int index = i % RATE;
        double fade = MIN(1., MIN(index / 400., (RATE - index) / 1600.));
        gint16 pcm = GINT16_TO_LE((gint16)lround(4000 * fade * sin(2 * G_PI * notes[i / RATE] * index / RATE)));
        g_byte_array_append(bytes, (const guint8 *)&pcm, sizeof(pcm));
    }
    return g_file_set_contents(path, (const char *)bytes->data, bytes->len, error);
}

static void prepare_sample(GTask *task, gpointer source G_GNUC_UNUSED, gpointer data,
                           GCancellable *cancel G_GNUC_UNUSED) {
    const char *kind = data;
    g_autofree char *filename = g_strdup_printf("components.%s", kind);
    g_autofree char *folder = g_build_filename(g_get_user_cache_dir(), "dsh-sandbox", "components-demo", NULL);
    g_autofree char *path = g_build_filename(folder, filename, NULL);
    g_autoptr(GError) error = NULL;
    if (g_mkdir_with_parents(folder, 0700) < 0) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, dsh_text("无法创建示例文件夹。", "Could not create the sample folder."));
    } else if (g_file_test(path, G_FILE_TEST_IS_REGULAR) || make_samples(kind, path, &error)) {
        g_task_return_pointer(task, g_steal_pointer(&path), g_free);
    } else {
        g_task_return_error(task, g_steal_pointer(&error));
    }
}

static void sample_async(GtkWidget *target, const char *kind, GAsyncReadyCallback callback, gpointer data) {
    g_autoptr(GTask) task = g_task_new(target, NULL, callback, data);
    g_task_set_task_data(task, (gpointer)kind, NULL);
    g_task_run_in_thread(task, prepare_sample);
}

static void audio_ready(GObject *target, GAsyncResult *result, gpointer data G_GNUC_UNUSED) {
    g_autoptr(GError) error = NULL;
    g_autofree char *path = g_task_propagate_pointer(G_TASK(result), &error);
    GtkWidget *item = gtk_widget_get_first_child(GTK_WIDGET(target));
    if (!path) {
        gtk_label_set_text(GTK_LABEL(item), error->message);
        return;
    }
    gtk_box_remove(GTK_BOX(target), item);
    gtk_box_append(GTK_BOX(target), GTK_WIDGET(dsh_media_audio_new(path)));
}

static void open_audio(AdwActionRow *row_widget G_GNUC_UNUSED, gpointer data) {
    GtkBox *layout = body();
    gtk_box_append(layout, GTK_WIDGET(label(dsh_text("正在准备样片…", "Preparing sample…"), "dim-label")));
    push(data, dsh_text("音频播放", "Audio Playback"), GTK_WIDGET(layout));
    sample_async(GTK_WIDGET(layout), "wav", audio_ready, NULL);
}

static void texture_ready(GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data) {
    g_autoptr(GtkWidget) view = data;
    g_autoptr(GError) error = NULL;
    gboolean shared = FALSE;
    g_autoptr(GdkTexture) texture = dsh_gpu_load_texture_finish(result, &shared, &error);
    GtkLabel *caption = GTK_LABEL(gtk_widget_get_last_child(view));
    if (!texture) {
        gtk_label_set_text(caption, error ? error->message : dsh_text("图片加载失败。", "Could not load the image."));
        return;
    }
    GtkWidget *frame = gtk_widget_get_prev_sibling(GTK_WIDGET(caption));
    GtkPicture *picture = GTK_PICTURE(gtk_aspect_frame_get_child(GTK_ASPECT_FRAME(frame)));
    gtk_picture_set_paintable(picture, GDK_PAINTABLE(texture));
    g_autofree char *description = g_strdup_printf("%s · %d × %d", shared ? dsh_text("共享 DMA-BUF", "Shared DMA-BUF") : dsh_text("沙箱解码", "Sandbox decoding"),
        gdk_texture_get_width(texture), gdk_texture_get_height(texture));
    gtk_label_set_text(caption, description);
}

static void image_ready(GObject *target, GAsyncResult *result, gpointer data G_GNUC_UNUSED) {
    g_autoptr(GError) error = NULL;
    g_autofree char *path = g_task_propagate_pointer(G_TASK(result), &error);
    if (!path) {
        gtk_label_set_text(GTK_LABEL(gtk_widget_get_last_child(GTK_WIDGET(target))), error->message);
        return;
    }
    g_autoptr(GFile) file = g_file_new_for_path(path);
    dsh_gpu_load_texture_async(gtk_widget_get_display(GTK_WIDGET(target)), file, NULL, texture_ready,
                               g_object_ref(target));
}

static void texture_mode(GtkButton *button G_GNUC_UNUSED, DshMedia *player) {
    dsh_media_use_texture(player);
}

static void open_media(AdwActionRow *row_widget G_GNUC_UNUSED, gpointer data) {
    GtkBox *layout = body();
    gtk_box_append(layout, GTK_WIDGET(label(dsh_text("视频", "Video"), "heading")));
    DshMedia *player = dsh_media_video_new("sample", TRUE);
    gtk_box_append(layout, GTK_WIDGET(player));
    GtkWidget *texture = gtk_button_new_with_label(dsh_text("试用客体视频纹理", "Try Guest Video Texture"));
    g_signal_connect_object(texture, "clicked", G_CALLBACK(texture_mode), player, 0);
    gtk_box_append(layout, texture);
    GtkBox *image = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 8));
    gtk_box_append(image, GTK_WIDGET(label(dsh_text("图片", "Images"), "heading")));
    GtkWidget *frame = gtk_aspect_frame_new(.5, .5, 768. / 480., FALSE);
    GtkPicture *picture = GTK_PICTURE(gtk_picture_new());
    gtk_picture_set_alternative_text(picture, dsh_text("四块蓝色方形的示例图片", "Sample image with four blue squares"));
    gtk_picture_set_content_fit(picture, GTK_CONTENT_FIT_CONTAIN);
    gtk_aspect_frame_set_child(GTK_ASPECT_FRAME(frame), GTK_WIDGET(picture));
    gtk_box_append(image, frame);
    gtk_box_append(image, GTK_WIDGET(label(dsh_text("正在加载图片…", "Loading image…"), "dim-label")));
    gtk_box_append(layout, GTK_WIDGET(image));
    push(data, dsh_text("媒体组件", "Media Components"), GTK_WIDGET(layout));
    sample_async(GTK_WIDGET(image), "png", image_ready, NULL);
}

static void back(GtkButton *button G_GNUC_UNUSED, gpointer data) {
    Demo *demo = data;
    adw_navigation_view_pop(demo->navigation);
}

static void project_detail(GtkListView *list, guint index, gpointer data) {
    Demo *demo = data;
    GtkNoSelection *selection = GTK_NO_SELECTION(gtk_list_view_get_model(list));
    const char *name = gtk_string_list_get_string(GTK_STRING_LIST(gtk_no_selection_get_model(selection)), index);
    AdwPreferencesGroup *form = dsh_ui_form_new(dsh_text("项目信息", "Project Details"));
    adw_preferences_group_add(form, GTK_WIDGET(dsh_ui_entry_new(dsh_text("项目名称", "Project Name"), name)));
    adw_preferences_group_add(form, GTK_WIDGET(dsh_ui_switch_new(dsh_text("收藏项目", "Favorite Project"), FALSE)));
    GtkBox *layout = body();
    gtk_box_append(layout, GTK_WIDGET(form));
    GtkButton *button = dsh_ui_primary_button_new(dsh_text("返回列表", "Back to List"));
    g_signal_connect(button, "clicked", G_CALLBACK(back), demo);
    gtk_box_append(layout, GTK_WIDGET(button));
    push(demo, name, scroll(GTK_WIDGET(layout)));
}

static void open_list(AdwActionRow *row_widget G_GNUC_UNUSED, gpointer data) {
    g_autoptr(GtkStringList) model = gtk_string_list_new(NULL);
    for (int i = 1; i <= 10000; i++) {
        char name[40];
        g_snprintf(name, sizeof(name), dsh_text("项目 %05d", "Project %05d"), i);
        gtk_string_list_append(model, name);
    }
    GtkListView *view = dsh_ui_list_new(model, TRUE);
    g_signal_connect(view, "activate", G_CALLBACK(project_detail), data);
    GtkBox *layout = body();
    gtk_box_append(layout, GTK_WIDGET(label(dsh_text("10,000 个项目", "10,000 Projects"), "title-2")));
    gtk_box_append(layout, scroll(GTK_WIDGET(view)));
    push(data, dsh_text("虚拟列表", "Virtualized List"), GTK_WIDGET(layout));
}

typedef struct {
    Demo *demo;
    AdwToggleGroup *segments;
    GtkSearchEntry *search;
    GtkLabel *matches, *status, *sizing;
    GtkCheckButton *checks[3];
    GtkSingleSelection *fonts;
    GtkScale *scale;
} Controls;

static void filter(Controls *controls) {
    const char *names[] = {dsh_text("备忘录", "Notes"), dsh_text("照片", "Photos"), dsh_text("阅读清单", "Reading List"), dsh_text("工作台", "Workbench")};
    const char *text = gtk_editable_get_text(GTK_EDITABLE(controls->search));
    guint segment = adw_toggle_group_get_active(controls->segments);
    g_autoptr(GString) matches = g_string_new(NULL);
    for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
        if ((!segment || segment == (i < 2 ? 1 : 2)) && strstr(names[i], text)) {
            if (matches->len)
                g_string_append(matches, " · ");
            g_string_append(matches, names[i]);
        }
    }
    gtk_label_set_text(controls->matches, matches->len ? matches->str : dsh_text("没有匹配的项目", "No matching projects"));
}

static void change_scope(AdwToggleGroup *group G_GNUC_UNUSED, GParamSpec *param G_GNUC_UNUSED, Controls *controls) {
    filter(controls);
}

static void change_query(GtkSearchEntry *entry G_GNUC_UNUSED, Controls *controls) {
    filter(controls);
}

static void change_size(GtkRange *scale, Controls *controls) {
    g_autofree char *value = g_strdup_printf(dsh_text("文字缩放 · %.0f%%", "Text Size · %.0f%%"), gtk_range_get_value(scale));
    gtk_label_set_text(controls->sizing, value);
}

static void reset_response(AdwAlertDialog *dialog G_GNUC_UNUSED, const char *response, Controls *controls) {
    if (g_str_equal(response, "confirm")) {
        adw_toggle_group_set_active(controls->segments, 0);
        gtk_editable_set_text(GTK_EDITABLE(controls->search), "");
        for (guint i = 0; i < G_N_ELEMENTS(controls->checks); i++)
            gtk_check_button_set_active(controls->checks[i], i < 2);
        gtk_single_selection_set_selected(controls->fonts, 0);
        gtk_range_set_value(GTK_RANGE(controls->scale), 100);
        gtk_label_set_text(controls->status, dsh_text("已重置示例状态", "Demo reset"));
    } else {
        gtk_label_set_text(controls->status, dsh_text("已取消重置", "Reset canceled"));
    }
}

static void reset_confirm(AdwActionRow *item G_GNUC_UNUSED, Controls *controls) {
    AdwAlertDialog *dialog = dsh_ui_confirmation_new(dsh_text("重置示例状态？", "Reset the Demo?"), dsh_text("此操作会清除当前演示状态。", "This clears the current demo state."),
        dsh_text("重置", "Reset"), dsh_text("取消", "Cancel"), TRUE);
    g_signal_connect(dialog, "response", G_CALLBACK(reset_response), controls);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(controls->demo->window));
}

static void sheet_closed(AdwDialog *dialog G_GNUC_UNUSED, GtkLabel *status) {
    gtk_label_set_text(status, dsh_text("分享设置已收起", "Sharing settings closed"));
}

static void open_sheet(AdwActionRow *item G_GNUC_UNUSED, Controls *controls) {
    GtkBox *layout = body();
    gtk_box_append(layout, GTK_WIDGET(label(dsh_text("周末计划", "Weekend Plans"), "title-2")));
    gtk_box_append(layout, GTK_WIDGET(label(dsh_text("在弹层中编辑设置，收起后继续当前页面。", "Edit settings here and return to the current page."), NULL)));
    AdwPreferencesGroup *form = dsh_ui_form_new(dsh_text("分享设置", "Sharing Settings"));
    adw_preferences_group_add(form, GTK_WIDGET(dsh_ui_switch_new(dsh_text("允许查看", "Allow Viewing"), TRUE)));
    gtk_box_append(layout, GTK_WIDGET(form));
    AdwDialog *dialog = dsh_ui_sheet_new(dsh_text("分享设置", "Sharing Settings"), GTK_WIDGET(layout), dsh_text("完成", "Done"));
    g_signal_connect_object(dialog, "closed", G_CALLBACK(sheet_closed), controls->status, 0);
    adw_dialog_present(dialog, GTK_WIDGET(controls->demo->window));
}

static void open_message(AdwActionRow *item G_GNUC_UNUSED, Demo *demo) {
    adw_dialog_present(ADW_DIALOG(dsh_ui_message_new(dsh_text("这是一条消息", "Demo Message"), dsh_text("关闭后继续当前页面。", "Close this dialog to return to the page."), dsh_text("关闭", "Close"))),
        GTK_WIDGET(demo->window));
}

static void open_toast(AdwActionRow *item G_GNUC_UNUSED, Demo *demo) {
    dsh_ui_toast_show(GTK_WIDGET(demo->window), dsh_text("已保存", "Saved"));
}

static void menu_activated(GtkListView *view, guint index, GtkLabel *status) {
    GtkNoSelection *selection = GTK_NO_SELECTION(gtk_list_view_get_model(view));
    gtk_label_set_text(status, gtk_string_list_get_string(GTK_STRING_LIST(gtk_no_selection_get_model(selection)), index));
}

static void open_actions(GtkButton *button, GtkLabel *status) {
    const char *names[] = {dsh_text("仅正文", "Text Only"), dsh_text("正文和图片", "Text and Images"), NULL};
    g_autoptr(GtkStringList) choices = gtk_string_list_new(names);
    GtkListView *menu = dsh_ui_popup_menu(GTK_WIDGET(button), choices);
    if (menu)
        g_signal_connect_object(menu, "activate", G_CALLBACK(menu_activated), status, 0);
}

static void custom_header(AdwActionRow *item G_GNUC_UNUSED, Demo *demo) {
    GtkCenterBox *header = GTK_CENTER_BOX(gtk_center_box_new());
    gtk_widget_add_css_class(GTK_WIDGET(header), "dsh-toolbar");
    GtkWidget *button = gtk_button_new_with_label(dsh_text("返回示例", "Back to Demo"));
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_set_size_request(button, -1, 44);
    g_signal_connect(button, "clicked", G_CALLBACK(back), demo);
    gtk_center_box_set_start_widget(header, button);
    gtk_center_box_set_center_widget(header, GTK_WIDGET(label(dsh_text("阅读预览", "Reading Preview"), "title")));
    AdwStatusPage *page = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_title(page, dsh_text("自定义标题栏", "Custom Title Bar"));
    adw_status_page_set_icon_name(page, "document-edit-symbolic");
    adw_status_page_set_description(page, dsh_text("应用可以在标题栏放返回、编辑或播放控件。", "Add navigation, editing, or playback controls to the title bar."));
    adw_navigation_view_push(demo->navigation,
        dsh_ui_page_new_with_header(dsh_text("自定义标题栏", "Custom Title Bar"), GTK_WIDGET(page), GTK_WIDGET(header)));
}

static void draw_immersive(GtkDrawingArea *canvas G_GNUC_UNUSED, cairo_t *cr,
                           int width, int height, gpointer data G_GNUC_UNUSED) {
    sample_gradient(cr, width, height);
}

static void immersive(AdwActionRow *item G_GNUC_UNUSED, Demo *demo) {
    GtkWidget *canvas = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(canvas), draw_immersive, NULL, NULL);
    GtkOverlay *overlay = GTK_OVERLAY(gtk_overlay_new());
    gtk_overlay_set_child(overlay, canvas);
    AdwStatusPage *caption = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_title(caption, dsh_text("沉浸式画布", "Immersive Canvas"));
    adw_status_page_set_icon_name(caption, "view-fullscreen-symbolic");
    gtk_widget_set_valign(GTK_WIDGET(caption), GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(GTK_WIDGET(caption), "osd");
    gtk_overlay_add_overlay(overlay, GTK_WIDGET(caption));
    GtkButton *button = dsh_ui_primary_button_new(dsh_text("退出沉浸模式", "Exit Immersive Mode"));
    gtk_widget_set_halign(GTK_WIDGET(button), GTK_ALIGN_CENTER);
    gtk_widget_set_valign(GTK_WIDGET(button), GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(GTK_WIDGET(button), 32);
    gtk_overlay_add_overlay(overlay, GTK_WIDGET(button));
    g_signal_connect(button, "clicked", G_CALLBACK(back), demo);
    adw_navigation_view_push(demo->navigation,
        dsh_ui_page_new_with_header(dsh_text("沉浸模式", "Immersive Mode"), GTK_WIDGET(overlay), NULL));
}

static void open_controls(AdwActionRow *item G_GNUC_UNUSED, gpointer data) {
    Controls *controls = g_new0(Controls, 1);
    controls->demo = data;
    const char *scopes[] = {dsh_text("全部", "All"), dsh_text("常用", "Favorites"), dsh_text("其他", "Other"), NULL};
    controls->segments = dsh_ui_segmented_new(dsh_text("项目范围", "Project Filter"), scopes);
    controls->search = dsh_ui_search_new(dsh_text("搜索项目", "Search Projects"));
    controls->matches = label("", "dim-label");
    GtkBox *selection = body();
    gtk_widget_set_margin_bottom(GTK_WIDGET(selection), 108);
    gtk_box_append(selection, GTK_WIDGET(label(dsh_text("筛选项目", "Filter Projects"), "heading")));
    gtk_box_append(selection, GTK_WIDGET(controls->segments));
    gtk_box_append(selection, GTK_WIDGET(controls->search));
    gtk_box_append(selection, GTK_WIDGET(controls->matches));
    g_signal_connect(controls->segments, "notify::active", G_CALLBACK(change_scope), controls);
    g_signal_connect(controls->search, "search-changed", G_CALLBACK(change_query), controls);
    filter(controls);
    GtkBox *checklist = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    gtk_box_append(checklist, GTK_WIDGET(label(dsh_text("包含内容 · 可多选", "Include Content · Select Any"), "heading")));
    const char *checks[] = {dsh_text("正文", "Text"), dsh_text("图片", "Images"), dsh_text("注释", "Notes")};
    for (guint i = 0; i < G_N_ELEMENTS(checks); i++) {
        controls->checks[i] = dsh_ui_checkbox_new(checks[i], i < 2);
        gtk_box_append(checklist, GTK_WIDGET(controls->checks[i]));
    }
    gtk_box_append(selection, GTK_WIDGET(checklist));
    AdwPreferencesGroup *reading = dsh_ui_form_new(dsh_text("阅读设置", "Reading Settings"));
    const char *fonts[] = {dsh_text("跟随系统", "System"), dsh_text("无衬线", "Sans Serif"), dsh_text("衬线", "Serif"), NULL};
    g_autoptr(GtkSingleSelection) fonts_selection = gtk_single_selection_new(G_LIST_MODEL(gtk_string_list_new(fonts)));
    controls->fonts = fonts_selection;
    AdwActionRow *font = row(reading, dsh_text("字体", "Font"), "", "font-select-symbolic", NULL, NULL);
    adw_action_row_add_suffix(font, GTK_WIDGET(dsh_ui_dropdown_new(controls->fonts)));
    controls->scale = dsh_ui_slider_new(dsh_text("文字缩放", "Text Size"), 80, 160, 5);
    gtk_range_set_value(GTK_RANGE(controls->scale), 100);
    controls->sizing = label(dsh_text("文字缩放 · 100%", "Text Size · 100%"), "dim-label");
    g_signal_connect(controls->scale, "value-changed", G_CALLBACK(change_size), controls);
    gtk_box_append(selection, GTK_WIDGET(reading));
    gtk_box_append(selection, GTK_WIDGET(controls->sizing));
    gtk_box_append(selection, GTK_WIDGET(controls->scale));
    GtkBox *presentation = body();
    gtk_widget_set_margin_bottom(GTK_WIDGET(presentation), 108);
    controls->status = label("", "dim-label");
    AdwPreferencesGroup *dialogs = dsh_ui_form_new(dsh_text("弹层", "Overlays"));
    row(dialogs, dsh_text("底部弹层", "Bottom Sheet"), dsh_text("保留当前页面上下文", "Keep the current page in view"), "view-more-symbolic", G_CALLBACK(open_sheet), controls);
    row(dialogs, dsh_text("对话框", "Dialog"), dsh_text("查看一条信息", "Show a message"), "dialog-information-symbolic", G_CALLBACK(open_message), data);
    AdwActionRow *menu = row(dialogs, dsh_text("操作菜单", "Action Menu"), "", "open-menu-symbolic", NULL, NULL);
    GtkWidget *trigger = gtk_button_new_from_icon_name("view-more-symbolic");
    gtk_widget_set_size_request(trigger, 44, 44);
    gtk_widget_set_valign(trigger, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(trigger, dsh_text("选择导出范围", "Choose What to Export"));
    gtk_widget_add_css_class(trigger, "flat");
    g_signal_connect(trigger, "clicked", G_CALLBACK(open_actions), controls->status);
    adw_action_row_add_suffix(menu, trigger);
    row(dialogs, "Toast", dsh_text("短暂提示，页面仍可操作", "Show a brief message while keeping the page interactive"), "dialog-information-symbolic", G_CALLBACK(open_toast), data);
    row(dialogs, dsh_text("二次确认", "Confirmation"), dsh_text("支持取消和破坏性操作", "Confirm or cancel a destructive action"), "dialog-warning-symbolic", G_CALLBACK(reset_confirm), controls);
    gtk_box_append(presentation, GTK_WIDGET(dialogs));
    AdwPreferencesGroup *navigation = dsh_ui_form_new(dsh_text("窗口内导航", "In-App Navigation"));
    row(navigation, dsh_text("自定义标题栏", "Custom Title Bar"), dsh_text("由应用决定控件与位置", "Apps choose their own controls and layout"), "document-edit-symbolic", G_CALLBACK(custom_header), data);
    row(navigation, dsh_text("沉浸模式", "Immersive Mode"), dsh_text("内容从页面顶端开始绘制", "Draw content from the top of the page"), "view-fullscreen-symbolic", G_CALLBACK(immersive), data);
    gtk_box_append(presentation, GTK_WIDGET(navigation));
    gtk_box_append(presentation, GTK_WIDGET(controls->status));
    AdwViewStack *stack = ADW_VIEW_STACK(adw_view_stack_new());
    adw_view_stack_add_titled_with_icon(stack, scroll(GTK_WIDGET(selection)),
        "controls", dsh_text("选择控件", "Selection Controls"), "preferences-system-symbolic");
    adw_view_stack_add_titled_with_icon(stack, scroll(GTK_WIDGET(presentation)),
        "presentation", dsh_text("弹层与导航", "Overlays and Navigation"), "view-grid-symbolic");
    AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    adw_toolbar_view_set_extend_content_to_bottom_edge(toolbar, TRUE);
    adw_toolbar_view_set_content(toolbar, GTK_WIDGET(stack));
    GtkWidget *tabs = GTK_WIDGET(dsh_ui_floating_tabs_new(stack));
    gtk_widget_set_size_request(tabs, 244, -1);
    adw_toolbar_view_add_bottom_bar(toolbar, dsh_ui_safe_area_bottom_new(tabs));
    g_object_set_data_full(G_OBJECT(toolbar), "controls", controls, g_free);
    push(data, dsh_text("更多控件", "More Controls"), GTK_WIDGET(toolbar));
}

static void open_keyboard_examples(AdwActionRow *item G_GNUC_UNUSED, Demo *demo) {
    GtkBox *layout = body();
    AdwPreferencesGroup *group = dsh_ui_form_new(dsh_text("软键盘", "Software Keyboard"));
    row(group, dsh_text("顶部搜索", "Top Search"),
        dsh_text("输入框可见时保留原布局", "Keep the layout when the field is visible"),
        "edit-find-symbolic", G_CALLBACK(open_keyboard_example), demo);
    AdwActionRow *scrolling = row(group, dsh_text("滚动表单", "Scrolling Form"),
        dsh_text("点按底部字段，页面缩到键盘上方", "Tap the bottom field to reflow above the keyboard"),
        "view-list-symbolic", G_CALLBACK(open_keyboard_example), demo);
    g_object_set_data(G_OBJECT(scrolling), "keyboard-example", GINT_TO_POINTER(KEYBOARD_SCROLL));
    AdwActionRow *floating = row(group, dsh_text("浮动输入栏", "Floating Input"),
        dsh_text("只有输入栏随键盘上移", "Move the input bar above the keyboard"),
        "input-keyboard-symbolic", G_CALLBACK(open_keyboard_example), demo);
    g_object_set_data(G_OBJECT(floating), "keyboard-example", GINT_TO_POINTER(KEYBOARD_FLOAT));
    gtk_box_append(layout, GTK_WIDGET(group));
    push(demo, dsh_text("软键盘", "Software Keyboard"), GTK_WIDGET(layout));
}

typedef struct {
    GtkWidget *page, *refresh, *locate, *dropdown, *sample, *stream;
    GtkLabel *status, *location, *motion;
    GtkStringList *sensors;
    GtkSingleSelection *selection;
    gboolean location_available;
    gboolean stream_available, reading_motion;
    gboolean busy;
    guint available[4], count;
    char *motion_session;
    gint64 motion_sequence;
    guint motion_timer;
} Devices;

static const char *const sensor_ids[] = {"accelerometer", "gyroscope", "magnetometer", "device_motion"};

static void update_devices(Devices *page) {
    gboolean idle = !page->busy && !page->motion_session;
    gboolean selected = gtk_single_selection_get_selected(page->selection) < page->count;
    gtk_widget_set_sensitive(page->refresh, idle);
    gtk_widget_set_sensitive(page->locate, idle && page->location_available);
    gtk_widget_set_sensitive(page->dropdown, idle && page->count > 0);
    gtk_widget_set_sensitive(page->sample, idle && selected);
    gtk_widget_set_sensitive(page->stream, page->motion_timer || (idle && selected && page->stream_available));
}

static void sensor_changed(GtkSingleSelection *selection G_GNUC_UNUSED, GParamSpec *param G_GNUC_UNUSED,
                           Devices *page) {
    update_devices(page);
}

static void show_capabilities(Devices *page, JsonObject *reply) {
    JsonObject *services = json_object_get_object_member(reply, "services");
    JsonObject *locate = services && json_object_has_member(services, "location.current")
        ? json_object_get_object_member(services, "location.current") : NULL;
    JsonObject *motion = services && json_object_has_member(services, "motion.sample")
        ? json_object_get_object_member(services, "motion.sample") : NULL;
    JsonObject *stream = services && json_object_has_member(services, "motion.start")
        ? json_object_get_object_member(services, "motion.start") : NULL;
    JsonObject *sensors = motion && json_object_has_member(motion, "sensors")
        ? json_object_get_object_member(motion, "sensors") : NULL;
    gboolean connected = json_object_get_boolean_member_with_default(reply, "connected", FALSE);
    page->location_available = connected && locate &&
        json_object_get_boolean_member_with_default(locate, "available", FALSE);
    page->stream_available = connected && stream &&
        json_object_get_boolean_member_with_default(stream, "available", FALSE);
    page->count = 0;
    const char *available[G_N_ELEMENTS(sensor_ids) + 1] = {NULL};
    const char *sensor_names[] = {dsh_text("加速度计", "Accelerometer"), dsh_text("陀螺仪", "Gyroscope"), dsh_text("磁力计", "Magnetometer"), dsh_text("姿态与重力", "Orientation and Gravity")};
    for (guint i = 0; connected && sensors && i < G_N_ELEMENTS(sensor_ids); i++) {
        if (json_object_get_boolean_member_with_default(sensors, sensor_ids[i], FALSE)) {
            available[page->count] = sensor_names[i];
            page->available[page->count++] = i;
        }
    }
    gtk_string_list_splice(page->sensors, 0, g_list_model_get_n_items(G_LIST_MODEL(page->sensors)), available);
    gtk_label_set_text(page->status, connected ? dsh_text("位置和传感器读取需要在宿主前台确认。", "Confirm location and sensor access on the host device.") : dsh_text("宿主设备服务未连接。", "Device services are disconnected."));
    gtk_label_set_text(page->location, page->location_available ? "" : dsh_text("当前定位不可用。", "Location is currently unavailable."));
    gtk_label_set_text(page->motion, page->count ? "" : dsh_text("当前没有可用的运动传感器。", "No motion sensors are available."));
}

static void show_motion(GtkLabel *label_widget, JsonObject *latest, const char *heading) {
    const struct { const char *key, *label, *unit; } fields[] = {
        {"acceleration_g", dsh_text("加速度", "Acceleration"), "g"}, {"rotation_rad_s", dsh_text("角速度", "Angular Velocity"), "rad/s"},
        {"magnetic_microtesla", dsh_text("磁场", "Magnetic Field"), "μT"}, {"attitude_rad", dsh_text("姿态", "Orientation"), "rad"},
        {"gravity_g", dsh_text("重力", "Gravity"), "g"}, {"user_acceleration_g", dsh_text("线性加速度", "Linear Acceleration"), "g"},
    };
    g_autoptr(GString) message = g_string_new(heading);
    for (guint i = 0; latest && i < G_N_ELEMENTS(fields); i++) {
        if (!json_object_has_member(latest, fields[i].key))
            continue;
        JsonArray *vector = json_object_get_array_member(latest, fields[i].key);
        if (vector && json_array_get_length(vector) >= 3)
            g_string_append_printf(message, "\n%s  %.3f / %.3f / %.3f %s", fields[i].label,
                json_array_get_double_element(vector, 0), json_array_get_double_element(vector, 1),
                json_array_get_double_element(vector, 2), fields[i].unit);
    }
    gtk_label_set_text(label_widget, message->str);
}

static void stop_motion(Devices *page) {
    g_clear_handle_id(&page->motion_timer, g_source_remove);
    if (page->motion_session && !page->reading_motion) {
        g_autoptr(JsonObject) args = json_object_new();
        json_object_set_string_member(args, "session", page->motion_session);
        dsh_host_call_async("motion.stop", args, NULL, NULL, NULL);
        g_clear_pointer(&page->motion_session, g_free);
    }
    gtk_button_set_label(GTK_BUTTON(page->stream), dsh_text("开始采集", "Start Capture"));
    update_devices(page);
}

static void motion_unmap(GtkWidget *widget G_GNUC_UNUSED, Devices *page) {
    stop_motion(page);
}

static void motion_read_reply(GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data) {
    g_autoptr(GtkWidget) widget = data;
    Devices *page = g_object_get_data(G_OBJECT(widget), "dsh-devices");
    g_autoptr(GError) error = NULL;
    g_autoptr(JsonNode) value = dsh_host_call_finish(result, &error);
    page->reading_motion = FALSE;
    if (!page->motion_timer) {
        stop_motion(page);
    } else if (value && JSON_NODE_HOLDS_OBJECT(value)) {
        JsonObject *reply = json_node_get_object(value);
        page->motion_sequence = json_object_get_int_member(reply, "sequence");
        if (json_object_has_member(reply, "sample")) {
            g_autofree char *sequence = g_strdup_printf("%" G_GINT64_FORMAT, page->motion_sequence);
            g_autofree char *title = g_strdup_printf(dsh_text("实时采集 · 第 %s 帧", "Live Capture · Frame %s"), sequence);
            show_motion(page->motion, json_object_get_object_member(reply, "sample"), title);
        }
    } else if (!g_error_matches(error, DSH_HOST_ERROR, DSH_HOST_BUSY)) {
        gtk_label_set_text(page->motion, dsh_text("持续采集已结束。", "Live capture ended."));
        stop_motion(page);
    }
}

static gboolean poll_motion(gpointer data) {
    Devices *page = data;
    if (!page->reading_motion) {
        g_autoptr(JsonObject) args = json_object_new();
        json_object_set_string_member(args, "session", page->motion_session);
        json_object_set_int_member(args, "after_sequence", page->motion_sequence);
        page->reading_motion = TRUE;
        dsh_host_call_async("motion.read", args, NULL, motion_read_reply, g_object_ref(page->page));
    }
    return G_SOURCE_CONTINUE;
}

typedef struct {
    GtkWidget *page;
    GtkLabel *output;
    const char *operation;
} DeviceCall;

static void device_reply(GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data) {
    g_autofree DeviceCall *call = data;
    g_autoptr(GtkWidget) widget = call->page;
    Devices *page = g_object_get_data(G_OBJECT(widget), "dsh-devices");
    g_autoptr(GError) error = NULL;
    g_autoptr(JsonNode) value = dsh_host_call_finish(result, &error);
    JsonObject *reply = value && JSON_NODE_HOLDS_OBJECT(value) ? json_node_get_object(value) : NULL;
    if (!reply) {
        gtk_label_set_text(call->output, error ? error->message : dsh_text("宿主返回的数据不完整。", "The host returned incomplete data."));
    } else if (g_str_equal(call->operation, "capabilities")) {
        show_capabilities(page, reply);
    } else if (g_str_equal(call->operation, "location.current")) {
        g_autofree char *position = g_strdup_printf(dsh_text("纬度 %.6f · 经度 %.6f\n%s · 水平精度 %.0f 米", "Latitude %.6f · Longitude %.6f\n%s · Horizontal Accuracy %.0f m"),
            json_object_get_double_member(reply, "latitude"), json_object_get_double_member(reply, "longitude"),
            json_object_get_boolean_member(reply, "approximate") ? dsh_text("大致位置", "Approximate Location") : dsh_text("精确位置", "Precise Location"),
            json_object_get_double_member(reply, "horizontal_accuracy_m"));
        gtk_label_set_text(call->output, position);
    } else if (g_str_equal(call->operation, "motion.start")) {
        page->motion_session = g_strdup(json_object_get_string_member_with_default(reply, "session", NULL));
        if (page->motion_session && gtk_widget_get_mapped(widget)) {
            page->motion_sequence = 0;
            page->motion_timer = g_timeout_add(33, poll_motion, page);
            gtk_button_set_label(GTK_BUTTON(page->stream), dsh_text("停止采集", "Stop Capture"));
            gtk_label_set_text(page->motion, dsh_text("正在实时采集，请转动手机。", "Capturing live. Rotate the device to see changes."));
        } else {
            stop_motion(page);
        }
    } else {
        JsonArray *samples = json_object_get_array_member(reply, "samples");
        guint count = samples ? json_array_get_length(samples) : 0;
        g_autofree char *heading = g_strdup_printf(dsh_text("%u 个样本", "Samples: %u"), count);
        show_motion(call->output, count ? json_array_get_object_element(samples, count - 1) : NULL, heading);
    }
    page->busy = FALSE;
    update_devices(page);
}

static void device_request(GtkButton *button, Devices *page) {
    const char *operation = "capabilities";
    GtkLabel *output = page->status;
    g_autoptr(JsonObject) args = NULL;
    if (GTK_WIDGET(button) == page->locate) {
        operation = "location.current";
        output = page->location;
    } else if (GTK_WIDGET(button) == page->sample || GTK_WIDGET(button) == page->stream) {
        gboolean streaming = GTK_WIDGET(button) == page->stream;
        if (streaming && page->motion_session) {
            stop_motion(page);
            gtk_label_set_text(page->motion, dsh_text("已停止采集。", "Capture stopped."));
            return;
        }
        guint index = gtk_single_selection_get_selected(page->selection);
        if (index >= page->count)
            return;
        operation = streaming ? "motion.start" : "motion.sample";
        output = page->motion;
        args = json_object_new();
        json_object_set_string_member(args, "sensor", sensor_ids[page->available[index]]);
        if (streaming) {
            GtkNative *root = gtk_widget_get_native(page->page);
            GdkSurface *surface = root ? gtk_native_get_surface(root) : NULL;
            if (!surface || !GDK_IS_X11_SURFACE(surface))
                return;
            G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            json_object_set_int_member(args, "window", gdk_x11_surface_get_xid(surface));
            G_GNUC_END_IGNORE_DEPRECATIONS
            json_object_set_int_member(args, "rate_hz", 60);
        } else {
            json_object_set_int_member(args, "samples", 6);
        }
    }
    page->busy = TRUE;
    gtk_label_set_text(output, output == page->status ? dsh_text("正在检测宿主能力…", "Checking device capabilities…") : dsh_text("等待宿主确认…", "Waiting for approval on the host…"));
    update_devices(page);
    DeviceCall *call = g_new(DeviceCall, 1);
    *call = (DeviceCall){g_object_ref(page->page), output, operation};
    dsh_host_call_async(operation, args, NULL, device_reply, call);
}

static void open_devices(AdwActionRow *item G_GNUC_UNUSED, gpointer data) {
    Devices *page = g_new0(Devices, 1);
    GtkBox *layout = body();
    page->page = GTK_WIDGET(layout);
    g_object_set_data_full(G_OBJECT(layout), "dsh-devices", page, g_free);
    page->status = label("", "dim-label");
    page->refresh = gtk_button_new_with_label(dsh_text("重新检测", "Check Again"));
    gtk_widget_set_halign(page->refresh, GTK_ALIGN_START);
    gtk_box_append(layout, GTK_WIDGET(page->status));
    gtk_box_append(layout, page->refresh);
    AdwPreferencesGroup *location = dsh_ui_form_new(dsh_text("位置", "Location"));
    page->locate = GTK_WIDGET(dsh_ui_primary_button_new(dsh_text("读取当前位置", "Get Current Location")));
    AdwActionRow *locate = row(location, dsh_text("当前位置", "Current Location"), "", "find-location-symbolic", NULL, NULL);
    adw_action_row_add_suffix(locate, page->locate);
    gtk_box_append(layout, GTK_WIDGET(location));
    page->location = label("", "dim-label");
    gtk_box_append(layout, GTK_WIDGET(page->location));

    AdwPreferencesGroup *movement = dsh_ui_form_new(dsh_text("运动传感器", "Motion Sensors"));
    page->sensors = gtk_string_list_new(NULL);
    g_autoptr(GtkSingleSelection) selection = gtk_single_selection_new(G_LIST_MODEL(page->sensors));
    page->selection = selection;
    page->dropdown = GTK_WIDGET(dsh_ui_dropdown_new(selection));
    adw_action_row_add_suffix(row(movement, dsh_text("传感器", "Sensor"), "", "view-list-symbolic", NULL, NULL), page->dropdown);
    page->sample = GTK_WIDGET(dsh_ui_primary_button_new(dsh_text("采样", "Sample")));
    adw_action_row_add_suffix(row(movement, dsh_text("读取 6 个样本", "Read 6 Samples"), "", "media-record-symbolic", NULL, NULL), page->sample);
    page->stream = GTK_WIDGET(dsh_ui_primary_button_new(dsh_text("开始采集", "Start Capture")));
    adw_action_row_add_suffix(row(movement, dsh_text("持续采集", "Live Capture"), dsh_text("实时显示最新数据", "Display the latest readings"), "media-record-symbolic", NULL, NULL),
                             page->stream);
    gtk_box_append(layout, GTK_WIDGET(movement));
    page->motion = label("", "dim-label");
    gtk_box_append(layout, GTK_WIDGET(page->motion));
    g_signal_connect(page->refresh, "clicked", G_CALLBACK(device_request), page);
    g_signal_connect(page->locate, "clicked", G_CALLBACK(device_request), page);
    g_signal_connect(page->sample, "clicked", G_CALLBACK(device_request), page);
    g_signal_connect(page->stream, "clicked", G_CALLBACK(device_request), page);
    g_signal_connect(page->page, "unmap", G_CALLBACK(motion_unmap), page);
    g_signal_connect(selection, "notify::selected", G_CALLBACK(sensor_changed), page);
    push(data, dsh_text("宿主设备服务", "Device Services"), scroll(GTK_WIDGET(layout)));
    device_request(GTK_BUTTON(page->refresh), page);
}

typedef struct {
    Demo *demo;
    GtkWidget *layout;
    GtkLabel *result;
    GtkPicture *picture;
} FileDemo;

static void selection_done(AdwDialog *dialog, GtkLabel *status) {
    g_auto(GStrv) paths = dsh_ui_workspace_picker_get_paths(dialog);
    guint count = g_strv_length(paths);
    if (!count) {
        gtk_label_set_text(status, dsh_text("已取消选择", "Selection canceled"));
        return;
    }
    if (g_object_get_data(G_OBJECT(dialog), "dsh-demo-save")) {
        g_autoptr(GError) error = NULL;
        if (!g_file_set_contents(paths[0], dsh_text("# 组件示例\n\n这份 Markdown 由示例应用交给系统文件服务预览。\n", "# Components\n\nThe demo opens this Markdown document through the built-in file service.\n"), -1, &error)) {
            gtk_label_set_text(status, error->message);
            return;
        }
    }
    g_autofree char *name = g_filename_display_basename(paths[0]);
    g_autofree char *selected = count == 1 ? g_strdup(name) : g_strdup_printf(dsh_text("已选择 %u 个文件", "Selected files: %u"), count);
    gtk_label_set_text(status, selected);
}

static void choose(AdwActionRow *item, FileDemo *files) {
    const char *mode = g_object_get_data(G_OBJECT(item), "dsh-demo-mode");
    gboolean save = g_str_equal(mode, "save");
    g_autoptr(GError) error = NULL;
    AdwDialog *dialog = dsh_ui_workspace_picker_new(mode, adw_preferences_row_get_title(ADW_PREFERENCES_ROW(item)),
        "/workspace", save ? "components.md" : "", g_str_equal(mode, "open"), &error);
    if (!dialog) {
        gtk_label_set_text(files->result, error->message);
        return;
    }
    g_object_set_data(G_OBJECT(dialog), "dsh-demo-save", GINT_TO_POINTER(save));
    g_signal_connect_object(dialog, "closed", G_CALLBACK(selection_done), files->result, 0);
    adw_dialog_present(dialog, GTK_WIDGET(files->demo->window));
}

typedef struct {
    GtkWidget *layout;
    char *path;
    gboolean thumbnail;
} FileCall;

static void file_call_free(FileCall *call) {
    g_object_unref(call->layout);
    g_free(call->path);
    g_free(call);
}

static void file_reply(GObject *source, GAsyncResult *result, gpointer data) {
    FileCall *call = data;
    FileDemo *files = g_object_get_data(G_OBJECT(call->layout), "dsh-demo-files");
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    if (!reply) {
        gtk_label_set_text(files->result, error->message);
    } else if (call->thumbnail) {
        const char *path;
        g_variant_get(reply, "(&s)", &path);
        gtk_picture_set_filename(files->picture, path);
        gtk_widget_set_visible(GTK_WIDGET(files->picture), TRUE);
        gtk_label_set_text(files->result, dsh_text("缩略图 · 384 × 240", "Thumbnail · 384 × 240"));
    } else {
        gtk_label_set_text(files->result, dsh_text("已在 Preview 中打开示例文档", "Sample opened in Preview"));
    }
    file_call_free(call);
}

static void file_bus(GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data) {
    FileCall *call = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_finish(result, &error);
    if (!bus) {
        FileDemo *files = g_object_get_data(G_OBJECT(call->layout), "dsh-demo-files");
        gtk_label_set_text(files->result, error->message);
        file_call_free(call);
        return;
    }
    GVariant *args = call->thumbnail ? g_variant_new("(su)", call->path, 384u) : g_variant_new("(s)", call->path);
    g_dbus_connection_call(bus, "io.dsh.Sandbox.Files", "/io/dsh/Sandbox/Files", "io.dsh.Sandbox.Files",
        call->thumbnail ? "Thumbnail" : "Preview", args,
        G_VARIANT_TYPE(call->thumbnail ? "(s)" : "()"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, file_reply, call);
}

static void sample_for_files(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GError) error = NULL;
    g_autofree char *path = g_task_propagate_pointer(G_TASK(result), &error);
    FileDemo *files = g_object_get_data(source, "dsh-demo-files");
    if (!path) {
        gtk_label_set_text(files->result, error->message);
        return;
    }
    FileCall *call = g_new(FileCall, 1);
    *call = (FileCall){GTK_WIDGET(g_object_ref(source)), g_steal_pointer(&path), GPOINTER_TO_INT(data)};
    g_bus_get(G_BUS_TYPE_SESSION, NULL, file_bus, call);
}

static void file_sample(AdwActionRow *row_widget, FileDemo *files) {
    gboolean thumbnail = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row_widget), "dsh-demo-thumbnail"));
    gtk_label_set_text(files->result, thumbnail ? dsh_text("生成缩略图…", "Creating thumbnail…") : dsh_text("正在打开预览…", "Opening preview…"));
    sample_async(files->layout, thumbnail ? "png" : "md", sample_for_files, GINT_TO_POINTER(thumbnail));
}

static void open_files(AdwActionRow *item G_GNUC_UNUSED, gpointer data) {
    FileDemo *files = g_new0(FileDemo, 1);
    files->demo = data;
    GtkBox *layout = body();
    files->layout = GTK_WIDGET(layout);
    g_object_set_data_full(G_OBJECT(layout), "dsh-demo-files", files, g_free);
    AdwPreferencesGroup *group = dsh_ui_form_new(dsh_text("系统文件服务", "System File Services"));
    const char *const operations[][4] = {
        {"open", dsh_text("打开文件", "Open File"), dsh_text("支持选择多个文件", "Select multiple files"), "document-open-symbolic"},
        {"folder", dsh_text("选择文件夹", "Choose Folder"), dsh_text("返回工作区内的目录", "Choose a folder within the workspace"), "folder-open-symbolic"},
        {"save", dsh_text("另存为", "Save As"), dsh_text("把示例文档写入选定位置", "Save a sample document to the selected location"), "document-save-as-symbolic"},
    };
    for (guint i = 0; i < G_N_ELEMENTS(operations); i++) {
        AdwActionRow *op = row(group, operations[i][1], operations[i][2], operations[i][3], G_CALLBACK(choose), files);
        g_object_set_data(G_OBJECT(op), "dsh-demo-mode", (gpointer)operations[i][0]);
    }
    row(group, dsh_text("预览文档", "Preview Document"), dsh_text("用内置 Preview 打开 Markdown", "Open Markdown in the built-in Preview app"), "view-reveal-symbolic", G_CALLBACK(file_sample), files);
    AdwActionRow *thumbnail = row(group, dsh_text("生成缩略图", "Create Thumbnail"), dsh_text("通过系统缓存读取示例图片", "Load a sample image from the system cache"),
        "image-x-generic-symbolic", G_CALLBACK(file_sample), files);
    g_object_set_data(G_OBJECT(thumbnail), "dsh-demo-thumbnail", GINT_TO_POINTER(TRUE));
    gtk_box_append(layout, GTK_WIDGET(group));
    files->result = label(dsh_text("选择一项操作。", "Choose an action."), "dim-label");
    gtk_box_append(layout, GTK_WIDGET(files->result));
    files->picture = GTK_PICTURE(gtk_picture_new());
    gtk_widget_set_size_request(GTK_WIDGET(files->picture), -1, 144);
    gtk_widget_set_visible(GTK_WIDGET(files->picture), FALSE);
    gtk_box_append(layout, GTK_WIDGET(files->picture));
    push(data, dsh_text("文件服务", "File Services"), scroll(GTK_WIDGET(layout)));
}

typedef struct {
    AdwEntryRow *name;
    AdwSwitchRow *favorite;
    GtkLabel *status;
} Overview;

static void apply_changes(GtkButton *button, Overview *form) {
    g_autofree char *name = g_strdup(gtk_editable_get_text(GTK_EDITABLE(form->name)));
    if (!*g_strstrip(name)) {
        gtk_label_set_text(form->status, dsh_text("请输入项目名称", "Enter a project name"));
        gtk_widget_grab_focus(GTK_WIDGET(form->name));
        return;
    }
    g_autofree char *text = g_strdup_printf("%s · %s", name,
        adw_switch_row_get_active(form->favorite) ? dsh_text("已收藏", "Favorited") : dsh_text("未收藏", "Not favorited"));
    gtk_label_set_text(form->status, text);
    dsh_ui_toast_show(GTK_WIDGET(button), dsh_text("已应用更改", "Changes applied"));
}

static void activate(GtkApplication *app, gpointer data G_GNUC_UNUSED) {
    GtkWindow *window = gtk_application_get_active_window(app);
    if (window) {
        gtk_window_present(window);
        return;
    }
    Demo *demo = g_new0(Demo, 1);
    GtkBox *layout = body();
    AdwStatusPage *intro = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_title(intro, dsh_text("系统组件", "System Components"));
    adw_status_page_set_icon_name(intro, "applications-graphics-symbolic");
    adw_status_page_set_description(intro, dsh_text("试试表单、导航、媒体和文件操作。", "Explore forms, navigation, media, and file actions."));
    gtk_widget_add_css_class(GTK_WIDGET(intro), "compact");
    gtk_box_append(layout, GTK_WIDGET(intro));
    Overview *form = g_new0(Overview, 1);
    g_object_set_data_full(G_OBJECT(layout), "dsh-demo-overview", form, g_free);
    AdwPreferencesGroup *settings = dsh_ui_form_new(dsh_text("表单控件", "Form Controls"));
    form->name = dsh_ui_entry_new(dsh_text("项目名称", "Project Name"), dsh_text("周末计划", "Weekend Plans"));
    form->favorite = dsh_ui_switch_new(dsh_text("收藏项目", "Favorite Project"), TRUE);
    adw_preferences_group_add(settings, GTK_WIDGET(form->name));
    adw_preferences_group_add(settings, GTK_WIDGET(form->favorite));
    gtk_box_append(layout, GTK_WIDGET(settings));
    GtkButton *apply = dsh_ui_primary_button_new(dsh_text("应用更改", "Apply Changes"));
    g_signal_connect(apply, "clicked", G_CALLBACK(apply_changes), form);
    gtk_box_append(layout, GTK_WIDGET(apply));
    form->status = label(dsh_text("修改名称或收藏状态后，点按应用。", "Edit the name or favorite status, then tap Apply."), "dim-label");
    gtk_box_append(layout, GTK_WIDGET(form->status));
    AdwPreferencesGroup *examples = dsh_ui_form_new(dsh_text("交互示例", "Interactive Demos"));
    row(examples, dsh_text("软键盘", "Software Keyboard"),
        dsh_text("顶部搜索、滚动表单和浮动输入栏", "Top search, scrolling forms, and floating input"),
        "input-keyboard-symbolic", G_CALLBACK(open_keyboard_examples), demo);
    row(examples, dsh_text("更多控件", "More Controls"), dsh_text("底部标签、复选框、弹层和自定义标题栏", "Tabs, checkboxes, overlays, and custom title bars"), "preferences-system-symbolic", G_CALLBACK(open_controls), demo);
    row(examples, dsh_text("虚拟列表", "Virtualized List"), dsh_text("10,000 项 · 点按任一行查看详情", "10,000 items · Tap a row to see its details"), "view-list-symbolic", G_CALLBACK(open_list), demo);
    row(examples, dsh_text("文件服务", "File Services"), dsh_text("打开、另存、预览与缩略图", "Open, save, preview, and create thumbnails"), "folder-symbolic", G_CALLBACK(open_files), demo);
    row(examples, dsh_text("媒体组件", "Media Components"), dsh_text("图片纹理和视频内播放控件", "Image textures and in-video controls"), "applications-multimedia-symbolic", G_CALLBACK(open_media), demo);
    row(examples, dsh_text("音频播放", "Audio Playback"), dsh_text("由宿主播放工作区样片", "Play a workspace sample through the host"), "audio-x-generic-symbolic", G_CALLBACK(open_audio), demo);
    row(examples, dsh_text("宿主设备服务", "Device Services"), dsh_text("定位和运动传感器", "Location and motion sensors"), "find-location-symbolic", G_CALLBACK(open_devices), demo);
    gtk_box_append(layout, GTK_WIDGET(examples));
    demo->navigation = dsh_ui_navigation_new(dsh_ui_page_new(dsh_text("组件示例", "Components"), scroll(GTK_WIDGET(layout))));
    demo->window = GTK_WINDOW(dsh_ui_window_new(app, demo->navigation));
    g_object_set_data_full(G_OBJECT(demo->window), "dsh-components", demo, g_free);
    gtk_window_present(demo->window);
}

static int run_application(int argc, char **argv) {
    dsh_reload_language();
    g_autoptr(AdwApplication) app = adw_application_new("io.dsh.Sandbox.Components", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}

#ifdef DSH_GTK_MODULE
#include "gtk-app.h"
int dsh_gtk_app_v1(const DshGtkAppLaunch *launch)
{
    return run_application(launch->argc, launch->argv);
}
#else
int main(int argc, char **argv)
{
    return run_application(argc, argv);
}
#endif
