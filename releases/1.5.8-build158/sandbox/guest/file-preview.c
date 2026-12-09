/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui-language.h"
#include <cmark.h>
#include <gtksourceview/gtksource.h>
#include <dsh-ui.h>
#include "gpu-image.h"

#define TEXT_LIMIT (512 * 1024)
#define IMAGE_LIMIT (64 * 1024 * 1024)

typedef struct {
    GtkWindow *window;
    GtkLabel *title;
    GtkScrolledWindow *view;
    GtkLabel *notice;
    GtkWidget *open_button;
    AdwDialog *choice;
    GCancellable *load;
    guint markdown_source;
} Preview;

typedef struct {
    char *name;
    char *type;
    char *text;
    const char *notice;
    cmark_node *document;
    GdkTexture *texture;
    DshGpuImage *shared_image;
} PreviewContent;

typedef struct {
    Preview *preview;
    GtkTextBuffer *buffer;
    cmark_node *document;
    cmark_node *next;
} MarkdownRender;

static void append_text(GtkTextBuffer *buffer, const char *text)
{
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_insert(buffer, &end, text, -1);
}

static void render_markdown(GtkTextBuffer *buffer, cmark_node *node)
{
    int offset = gtk_text_buffer_get_char_count(buffer);
    const char *tag = NULL;
    const char *after = NULL;
    switch (cmark_node_get_type(node)) {
    case CMARK_NODE_TEXT:
    case CMARK_NODE_HTML_INLINE:
        append_text(buffer, cmark_node_get_literal(node));
        return;
    case CMARK_NODE_SOFTBREAK:
        append_text(buffer, " ");
        return;
    case CMARK_NODE_LINEBREAK:
        append_text(buffer, "\n");
        return;
    case CMARK_NODE_CODE:
        tag = "code";
        append_text(buffer, cmark_node_get_literal(node));
        break;
    case CMARK_NODE_CODE_BLOCK:
    case CMARK_NODE_HTML_BLOCK:
        tag = "code";
        append_text(buffer, cmark_node_get_literal(node));
        after = "\n";
        break;
    case CMARK_NODE_HEADING:
        tag = cmark_node_get_heading_level(node) == 1 ? "heading" : "subheading";
        after = "\n\n";
        break;
    case CMARK_NODE_PARAGRAPH:
        after = cmark_node_get_type(cmark_node_parent(node)) == CMARK_NODE_ITEM ? "\n" : "\n\n";
        break;
    case CMARK_NODE_EMPH:
        tag = "emphasis";
        break;
    case CMARK_NODE_STRONG:
        tag = "strong";
        break;
    case CMARK_NODE_BLOCK_QUOTE:
        tag = "quote";
        break;
    case CMARK_NODE_LINK:
        tag = "link";
        break;
    case CMARK_NODE_IMAGE:
        append_text(buffer, "[Image: ");
        after = "]";
        break;
    case CMARK_NODE_LIST: {
        gboolean ordered = cmark_node_get_list_type(node) == CMARK_ORDERED_LIST;
        int number = cmark_node_get_list_start(node);
        for (cmark_node *item = cmark_node_first_child(node); item; item = cmark_node_next(item)) {
            g_autofree char *bullet = ordered ? g_strdup_printf("%d.  ", number++) : g_strdup("•  ");
            append_text(buffer, bullet);
            render_markdown(buffer, item);
        }
        append_text(buffer, "\n");
        return;
    }
    case CMARK_NODE_THEMATIC_BREAK:
        append_text(buffer, "──────────\n\n");
        return;
    default:
        break;
    }
    for (cmark_node *child = cmark_node_first_child(node); child; child = cmark_node_next(child))
        render_markdown(buffer, child);
    if (tag) {
        GtkTextIter start, end;
        gtk_text_buffer_get_iter_at_offset(buffer, &start, offset);
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_buffer_apply_tag_by_name(buffer, tag, &start, &end);
    }
    if (cmark_node_get_type(node) == CMARK_NODE_LINK) {
        const char *url = cmark_node_get_url(node);
        if (url && *url) {
            g_autofree char *destination = g_strdup_printf(" (%s)", url);
            append_text(buffer, destination);
        }
    }
    if (after)
        append_text(buffer, after);
}

static void configure_markdown(GtkTextBuffer *buffer)
{
    gtk_text_buffer_create_tag(buffer, "heading", "weight", PANGO_WEIGHT_BOLD, "scale", 1.65, NULL);
    gtk_text_buffer_create_tag(buffer, "subheading", "weight", PANGO_WEIGHT_BOLD, "scale", 1.28, NULL);
    gtk_text_buffer_create_tag(buffer, "strong", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(buffer, "emphasis", "style", PANGO_STYLE_ITALIC, NULL);
    gtk_text_buffer_create_tag(buffer, "quote", "left-margin", 26, "style", PANGO_STYLE_ITALIC, NULL);
    gtk_text_buffer_create_tag(buffer, "code", "family", "monospace", NULL);
    gtk_text_buffer_create_tag(buffer, "link", "underline", PANGO_UNDERLINE_SINGLE, NULL);
}

static gboolean render_markdown_slice(gpointer data)
{
    MarkdownRender *render = data;
    gint64 deadline = g_get_monotonic_time() + 5000;
    while (render->next) {
        render_markdown(render->buffer, render->next);
        render->next = cmark_node_next(render->next);
        if (render->next && g_get_monotonic_time() >= deadline)
            return G_SOURCE_CONTINUE;
    }
    render->preview->markdown_source = 0;
    return G_SOURCE_REMOVE;
}

static void free_markdown_render(gpointer data)
{
    MarkdownRender *render = data;
    cmark_node_free(render->document);
    g_object_unref(render->buffer);
    g_free(render);
}

static void start_markdown(Preview *preview, GtkTextBuffer *buffer, cmark_node *document)
{
    configure_markdown(buffer);
    MarkdownRender *render = g_new0(MarkdownRender, 1);
    render->preview = preview;
    render->buffer = g_object_ref(buffer);
    render->document = document;
    render->next = cmark_node_first_child(document);
    if (render_markdown_slice(render)) {
        preview->markdown_source = g_idle_add_full(G_PRIORITY_LOW, render_markdown_slice,
                                                   render, free_markdown_render);
    } else {
        free_markdown_render(render);
    }
}

static GtkWidget *text_view(const char *text, const char *name, const char *type, gboolean markdown)
{
    GtkSourceLanguage *language = markdown ? NULL : gtk_source_language_manager_guess_language(
        gtk_source_language_manager_get_default(), name, type);
    gboolean code = language && !g_str_equal(gtk_source_language_get_id(language), "text");
    GtkTextView *view;
    if (code) {
        g_autoptr(GtkSourceBuffer) buffer = gtk_source_buffer_new_with_language(language);
        gboolean dark = FALSE;
        g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, NULL);
        GtkSourceStyleScheme *scheme = gtk_source_style_scheme_manager_get_scheme(
            gtk_source_style_scheme_manager_get_default(), dark ? "Adwaita-dark" : "Adwaita");
        gtk_source_buffer_set_style_scheme(buffer, scheme);
        gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer), text, -1);
        view = GTK_TEXT_VIEW(gtk_source_view_new_with_buffer(buffer));
        gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(view), TRUE);
        gtk_text_view_set_monospace(view, TRUE);
    } else {
        view = GTK_TEXT_VIEW(gtk_text_view_new());
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
        if (!markdown)
            gtk_text_buffer_set_text(buffer, text, -1);
    }
    gtk_text_view_set_editable(view, FALSE);
    gtk_text_view_set_cursor_visible(view, FALSE);
    gtk_text_view_set_wrap_mode(view, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(view, 16);
    gtk_text_view_set_right_margin(view, 16);
    gtk_text_view_set_top_margin(view, 16);
    gtk_text_view_set_bottom_margin(view, 20);
    gtk_text_view_set_pixels_below_lines(view, 3);
    gtk_widget_add_css_class(GTK_WIDGET(view), "preview-document");
    return GTK_WIDGET(view);
}

static GtkWidget *image_view(GdkTexture *texture)
{
    GtkWidget *picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
    gtk_widget_set_margin_start(picture, 12);
    gtk_widget_set_margin_end(picture, 12);
    gtk_widget_set_margin_top(picture, 12);
    gtk_widget_set_margin_bottom(picture, 12);
    return picture;
}

static void set_content(Preview *preview, GtkWidget *content, const char *notice)
{
    gtk_scrolled_window_set_child(preview->view, content);
    gtk_label_set_text(preview->notice, notice ? notice : "");
    gtk_widget_set_visible(GTK_WIDGET(preview->notice), notice != NULL);
}

static void cancel_pending(Preview *preview)
{
    if (preview->load)
        g_cancellable_cancel(preview->load);
    g_clear_object(&preview->load);
    g_clear_handle_id(&preview->markdown_source, g_source_remove);
}

static void free_preview(gpointer data)
{
    Preview *preview = data;
    cancel_pending(preview);
    g_free(preview);
}

static gboolean closing_preview(GtkWindow *window, gpointer data)
{
    Preview *preview = data;
    cancel_pending(preview);
    (void) window;
    if (preview->choice)
        adw_dialog_force_close(preview->choice);
    return FALSE;
}

static void free_content(gpointer data)
{
    PreviewContent *content = data;
    g_free(content->name);
    g_free(content->type);
    g_free(content->text);
    g_clear_pointer(&content->document, cmark_node_free);
    g_clear_object(&content->texture);
    g_clear_pointer(&content->shared_image, dsh_gpu_image_free);
    g_free(content);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(PreviewContent, free_content)

static void read_content(GTask *task, gpointer window, gpointer data, GCancellable *cancel)
{
    (void)window;
    GFile *file = data;
    PreviewContent *content = g_new0(PreviewContent, 1);
    g_autofree char *path = g_file_get_path(file);
    g_autoptr(GFileInfo) info = path ? g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        G_FILE_QUERY_INFO_NONE, cancel, NULL) : NULL;
    if (!info || g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR) {
        content->notice = dsh_text("请选择要预览的本地文件。", "Choose a local file to preview.");
        goto done;
    }

    const char *type = g_file_info_get_content_type(info);
    if (type && g_str_has_prefix(type, "image/")) {
        if (g_file_info_get_size(info) > IMAGE_LIMIT) {
            content->notice = "Images larger than 64 MiB cannot be previewed.";
        } else if (!g_cancellable_is_cancelled(cancel)) {
            if (!g_object_get_data(G_OBJECT(task), "decode-locally"))
                content->shared_image = dsh_gpu_image_load(file, cancel);
            if (!content->shared_image && !g_cancellable_is_cancelled(cancel))
                content->texture = gdk_texture_new_from_file(file, NULL);
            if (!content->texture && !content->shared_image)
                content->notice = dsh_text("无法解码此图片。", "This image could not be decoded.");
        }
        goto done;
    }

    {
        g_autoptr(GFileInputStream) stream = g_file_read(file, cancel, NULL);
        g_autofree char *bytes = g_malloc(TEXT_LIMIT + 1);
        gsize length = 0;
        if (!stream || !g_input_stream_read_all(G_INPUT_STREAM(stream), bytes, TEXT_LIMIT + 1,
                                                &length, cancel, NULL)) {
            content->notice = dsh_text("无法读取此文件。", "This file could not be read.");
            goto done;
        }
        if (memchr(bytes, '\0', length)) {
            content->notice = dsh_text("此文件格式无法预览。", "This file format cannot be previewed.");
            goto done;
        }
        content->name = g_filename_display_basename(path);
        content->type = g_strdup(type);
        content->text = g_utf8_make_valid(bytes, MIN(length, TEXT_LIMIT));
        g_autofree char *lower_name = g_ascii_strdown(content->name, -1);
        gboolean markdown = g_strcmp0(type, "text/markdown") == 0 ||
            g_str_has_suffix(lower_name, ".md") || g_str_has_suffix(lower_name, ".markdown");
        if (markdown && !g_cancellable_is_cancelled(cancel))
            content->document = cmark_parse_document(content->text, strlen(content->text), CMARK_OPT_DEFAULT);
        if (length > TEXT_LIMIT)
            content->notice = dsh_text("仅预览文件的前 512 KiB。", "Preview shows the first 512 KiB.");
    }

done:
    g_task_return_pointer(task, content, free_content);
}

static void content_ready(GObject *window, GAsyncResult *result, gpointer unused)
{
    (void)unused;
    GTask *task = G_TASK(result);
    g_autoptr(PreviewContent) content = g_task_propagate_pointer(task, NULL);
    Preview *preview = g_object_get_data(window, "preview");
    if (!content || !preview || !gtk_widget_get_visible(GTK_WIDGET(window)) ||
        g_task_get_cancellable(task) != preview->load)
        return;
    if (content->shared_image) {
        content->texture = dsh_gpu_image_texture(content->shared_image,
            gtk_widget_get_display(GTK_WIDGET(window)));
        if (!content->texture) {
            g_autoptr(GTask) retry = g_task_new(window, preview->load, content_ready, NULL);
            g_object_set_data(G_OBJECT(retry), "decode-locally", GINT_TO_POINTER(1));
            g_task_set_task_data(retry, g_object_ref(g_task_get_task_data(task)), g_object_unref);
            g_task_run_in_thread(retry, read_content);
            return;
        }
    }
    g_clear_object(&preview->load);
    GtkWidget *widget = NULL;
    if (content->texture) {
        widget = image_view(content->texture);
    } else if (content->text) {
        widget = text_view(content->text, content->name, content->type, content->document != NULL);
    }
    set_content(preview, widget, content->notice);
    if (content->document)
        start_markdown(preview, gtk_text_view_get_buffer(GTK_TEXT_VIEW(widget)),
                       g_steal_pointer(&content->document));
}

static void open_file(Preview *preview, GFile *file)
{
    cancel_pending(preview);
    g_autofree char *path = g_file_get_path(file);
    g_autofree char *name = path ? g_filename_display_basename(path) : g_file_get_parse_name(file);
    gtk_label_set_text(preview->title, name);
    gtk_window_set_title(preview->window, name);
    set_content(preview, NULL, dsh_text("正在加载…", "Loading…"));
    preview->load = g_cancellable_new();
    g_autoptr(GTask) task = g_task_new(preview->window, preview->load, content_ready, NULL);
    g_task_set_task_data(task, g_object_ref(file), g_object_unref);
    g_task_run_in_thread(task, read_content);
}

static void file_chosen(AdwDialog *dialog, GtkWindow *window)
{
    Preview *preview = g_object_get_data(G_OBJECT(window), "preview");
    preview->choice = NULL;
    gtk_widget_set_sensitive(preview->open_button, TRUE);
    g_auto(GStrv) paths = dsh_ui_workspace_picker_get_paths(dialog);
    if (paths[0] && gtk_widget_get_visible(GTK_WIDGET(window))) {
        g_autoptr(GFile) file = g_file_new_for_path(paths[0]);
        open_file(preview, file);
    }
}

static void choose_file(GtkButton *button, gpointer data)
{
    Preview *preview = data;
    if (preview->choice)
        return;

    g_autoptr(GError) error = NULL;
    preview->choice = dsh_ui_workspace_picker_new(
        "open", NULL, "/workspace", "", FALSE, &error);
    if (!preview->choice) {
        gtk_label_set_text(preview->notice, error->message);
        gtk_widget_set_visible(GTK_WIDGET(preview->notice), TRUE);
        return;
    }
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
    g_signal_connect_object(preview->choice, "closed", G_CALLBACK(file_chosen), preview->window, 0);
    adw_dialog_present(preview->choice, GTK_WIDGET(preview->window));
}

static Preview *show_window(GtkApplication *app)
{
    GtkWindow *window = gtk_application_get_active_window(app);
    if (window) {
        gtk_window_present(window);
        return g_object_get_data(G_OBJECT(window), "preview");
    }
    Preview *preview = g_new0(Preview, 1);
    preview->window = GTK_WINDOW(adw_application_window_new(app));
    dsh_ui_keep_focused_input_visible(preview->window);
    g_object_set_data_full(G_OBJECT(preview->window), "preview", preview, free_preview);
    g_signal_connect(preview->window, "close-request", G_CALLBACK(closing_preview), preview);
    gtk_window_set_title(preview->window, dsh_text("文件预览", "Preview"));

    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    AdwHeaderBar *header = dsh_ui_header_new(dsh_text("文件预览", "Preview"));
    adw_header_bar_set_show_back_button(header, FALSE);
    preview->title = GTK_LABEL(adw_header_bar_get_title_widget(header));
    GtkWidget *open = gtk_button_new_from_icon_name("document-open-symbolic");
    preview->open_button = open;
    gtk_widget_add_css_class(open, "flat");
    gtk_widget_set_tooltip_text(open, dsh_text("打开文件", "Open File"));
    gtk_widget_set_size_request(open, 44, 44);
    g_signal_connect(open, "clicked", G_CALLBACK(choose_file), preview);
    adw_header_bar_pack_start(header, open);
    gtk_box_append(GTK_BOX(body), GTK_WIDGET(header));

    preview->view = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(preview->view, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(GTK_WIDGET(preview->view), TRUE);
    gtk_box_append(GTK_BOX(body), GTK_WIDGET(preview->view));
    preview->notice = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_wrap(preview->notice, TRUE);
    gtk_widget_set_margin_start(GTK_WIDGET(preview->notice), 16);
    gtk_widget_set_margin_end(GTK_WIDGET(preview->notice), 16);
    GtkWidget *footer = dsh_ui_safe_area_bottom_new(GTK_WIDGET(preview->notice));
    g_object_bind_property(preview->notice, "visible", footer, "visible", G_BINDING_SYNC_CREATE);
    gtk_box_append(GTK_BOX(body), footer);
    set_content(preview, NULL, dsh_text("打开文件以预览。", "Open a file to preview it."));
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(preview->window), dsh_ui_safe_area_controls_new(body));
    gtk_window_fullscreen(preview->window);
    gtk_window_present(preview->window);
    return preview;
}

static void activate(GtkApplication *app, gpointer data)
{
    (void) data;
    show_window(app);
}

static void open_application(GtkApplication *app, GFile **files, int count, const char *hint, gpointer data)
{
    (void) hint;
    (void) data;
    if (count > 0)
        open_file(show_window(app), files[0]);
}

static void setup_styles(GApplication *app, gpointer data)
{
    (void) app;
    (void) data;
    g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, ".preview-document { font-size: 16px; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

static int run_application(int argc, char **argv)
{
    dsh_reload_language();
    g_autoptr(AdwApplication) app = adw_application_new("io.dsh.Sandbox.Preview", G_APPLICATION_HANDLES_OPEN);
    g_signal_connect(app, "startup", G_CALLBACK(setup_styles), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(open_application), NULL);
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
