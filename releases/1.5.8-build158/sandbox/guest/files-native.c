/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui-language.h"
#include <dsh-ui.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ATTRIBUTES "standard::name,standard::display-name,standard::type,standard::icon," \
    "standard::is-hidden,standard::size,time::modified"

typedef struct {
    GtkWindow *window;
    GtkRevealer *search_bar;
    GtkSearchEntry *search;
    GtkLabel *location, *summary;
    GtkButton *back, *forward, *search_button;
    GtkListView *list;
    GtkMultiSelection *selection;
    GListStore *entries;
    GtkCustomFilter *filter;
    GtkCustomSorter *sorter;
    GPtrArray *history, *clipboard;
    GFile *folder;
    GFileMonitor *monitor;
    GCancellable *scan;
    char *query;
    guint index, reload_id;
    gboolean hidden, date_sort, selecting, cut, busy;
} Files;

static void reload(Files *files);
static void open_entry(GtkListView *view, guint index, Files *files);

static void files_free(gpointer data) {
    Files *files = data;
    g_clear_handle_id(&files->reload_id, g_source_remove);
    if (files->scan)
        g_cancellable_cancel(files->scan);
    g_clear_object(&files->scan);
    g_clear_object(&files->monitor);
    g_clear_object(&files->folder);
    g_ptr_array_unref(files->history);
    g_ptr_array_unref(files->clipboard);
    g_free(files->query);
    g_free(files);
}

static void toast(Files *files, const char *text) {
    dsh_ui_toast_show(GTK_WIDGET(files->window), text);
}

static void count_visible(Files *files) {
    guint items = g_list_model_get_n_items(G_LIST_MODEL(files->selection));
    g_autofree char *count = g_strdup_printf(dsh_text("%u 项", "Items: %u"), items);
    gtk_label_set_text(files->summary, items ? count : dsh_text("没有可显示的文件", "No files to display"));
}

static void scan_directory(GTask *task, gpointer source G_GNUC_UNUSED, gpointer data,
                            GCancellable *cancel) {
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(data, ATTRIBUTES,
        G_FILE_QUERY_INFO_NONE, cancel, &error);
    g_autoptr(GPtrArray) entries = g_ptr_array_new_with_free_func(g_object_unref);
    if (enumerator) {
        GFileInfo *info;
        while ((info = g_file_enumerator_next_file(enumerator, cancel, &error)))
            g_ptr_array_add(entries, info);
    }
    if (error)
        g_task_return_error(task, g_steal_pointer(&error));
    else
        g_task_return_pointer(task, g_steal_pointer(&entries), (GDestroyNotify)g_ptr_array_unref);
}

static void directory_loaded(GObject *window, GAsyncResult *result, gpointer data G_GNUC_UNUSED) {
    Files *files = g_object_get_data(window, "dsh-files");
    if (!gtk_window_get_application(GTK_WINDOW(window)) || g_task_get_cancellable(G_TASK(result)) != files->scan)
        return;
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) entries = g_task_propagate_pointer(G_TASK(result), &error);
    g_clear_object(&files->scan);
    if (error) {
        gtk_label_set_text(files->summary, error->message);
        return;
    }
    g_list_store_splice(files->entries, 0, g_list_model_get_n_items(G_LIST_MODEL(files->entries)),
                        entries->pdata, entries->len);
    count_visible(files);
}

static gboolean reload_delayed(gpointer data) {
    Files *files = data;
    files->reload_id = 0;
    reload(files);
    return G_SOURCE_REMOVE;
}

static void folder_changed(GFileMonitor *monitor G_GNUC_UNUSED, GFile *file G_GNUC_UNUSED,
                           GFile *other G_GNUC_UNUSED, GFileMonitorEvent event G_GNUC_UNUSED, Files *files) {
    if (!files->reload_id)
        files->reload_id = g_timeout_add(120, reload_delayed, files);
}

static void reload(Files *files) {
    if (files->scan)
        g_cancellable_cancel(files->scan);
    g_clear_object(&files->scan);
    files->scan = g_cancellable_new();
    g_autoptr(GTask) task = g_task_new(files->window, files->scan, directory_loaded, NULL);
    g_task_set_task_data(task, g_object_ref(files->folder), g_object_unref);
    g_task_run_in_thread(task, scan_directory);
}

static void load_folder(Files *files) {
    files->monitor = g_file_monitor_directory(files->folder, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (files->monitor)
        g_signal_connect(files->monitor, "changed", G_CALLBACK(folder_changed), files);
    reload(files);
}

static void show_folder(Files *files, GFile *folder, gboolean history) {
    if (history && (!files->folder || !g_file_equal(files->folder, folder))) {
        if (files->history->len > files->index + 1)
            g_ptr_array_set_size(files->history, files->index + 1);
        g_ptr_array_add(files->history, g_object_ref(folder));
        files->index = files->history->len - 1;
    }
    g_set_object(&files->folder, folder);
    g_clear_object(&files->monitor);
    g_autofree char *path = g_file_get_parse_name(folder);
    gtk_label_set_text(files->location, path);
    gtk_widget_set_sensitive(GTK_WIDGET(files->back), files->index > 0);
    gtk_widget_set_sensitive(GTK_WIDGET(files->forward), files->index + 1 < files->history->len);
    gtk_editable_set_text(GTK_EDITABLE(files->search), "");
    gtk_selection_model_unselect_all(GTK_SELECTION_MODEL(files->selection));
    g_list_store_remove_all(files->entries);
    gtk_label_set_text(files->summary, dsh_text("正在读取文件夹…", "Opening folder…"));
    if (gtk_widget_get_mapped(GTK_WIDGET(files->window)))
        load_folder(files);
}

static void navigate(GtkButton *button, Files *files) {
    if (button == files->back && files->index)
        files->index--;
    else if (button == files->forward && files->index + 1 < files->history->len)
        files->index++;
    else
        return;
    show_folder(files, g_ptr_array_index(files->history, files->index), FALSE);
}

static gboolean match(gpointer data, gpointer user) {
    GFileInfo *info = data;
    Files *files = user;
    if (!files->hidden && g_file_info_get_is_hidden(info))
        return FALSE;
    if (!files->query || !*files->query)
        return TRUE;
    g_autofree char *name = g_utf8_casefold(g_file_info_get_display_name(info), -1);
    return strstr(name, files->query) != NULL;
}

static int compare(gconstpointer a, gconstpointer b, gpointer data) {
    GFileInfo *left = (GFileInfo *)a, *right = (GFileInfo *)b;
    Files *files = data;
    gboolean first = g_file_info_get_file_type(left) == G_FILE_TYPE_DIRECTORY;
    gboolean second = g_file_info_get_file_type(right) == G_FILE_TYPE_DIRECTORY;
    if (first != second)
        return first ? GTK_ORDERING_SMALLER : GTK_ORDERING_LARGER;
    if (files->date_sort) {
        guint64 start = g_file_info_get_attribute_uint64(left, G_FILE_ATTRIBUTE_TIME_MODIFIED);
        guint64 end = g_file_info_get_attribute_uint64(right, G_FILE_ATTRIBUTE_TIME_MODIFIED);
        if (start != end)
            return start > end ? GTK_ORDERING_SMALLER : GTK_ORDERING_LARGER;
    }
    return gtk_ordering_from_cmpfunc(g_utf8_collate(g_file_info_get_display_name(left),
                                                   g_file_info_get_display_name(right)));
}

static void query_changed(GtkSearchEntry *search, Files *files) {
    g_free(files->query);
    files->query = g_utf8_casefold(gtk_editable_get_text(GTK_EDITABLE(search)), -1);
    gtk_filter_changed(GTK_FILTER(files->filter), GTK_FILTER_CHANGE_DIFFERENT);
    if (!files->scan)
        count_visible(files);
}

static void row_clicked(GtkButton *button G_GNUC_UNUSED, GtkListItem *item) {
    Files *files = g_object_get_data(G_OBJECT(item), "dsh-files");
    guint index = gtk_list_item_get_position(item);
    if (index == GTK_INVALID_LIST_POSITION)
        return;
    GtkSelectionModel *selection = GTK_SELECTION_MODEL(files->selection);
    if (!files->selecting)
        open_entry(files->list, index, files);
    else if (gtk_selection_model_is_selected(selection, index))
        gtk_selection_model_unselect_item(selection, index);
    else
        gtk_selection_model_select_item(selection, index, FALSE);
}

static void setup_row(GtkSignalListItemFactory *factory G_GNUC_UNUSED, GtkListItem *item,
                       gpointer data) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_size_request(row, -1, 56);
    gtk_widget_set_margin_start(row, 14);
    gtk_widget_set_margin_end(row, 14);
    GtkWidget *icon = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 28);
    gtk_box_append(GTK_BOX(row), icon);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(row), label);
    gtk_box_append(GTK_BOX(row), gtk_image_new_from_icon_name("go-next-symbolic"));
    GtkWidget *button = gtk_button_new();
    gtk_widget_add_css_class(button, "flat");
    gtk_button_set_child(GTK_BUTTON(button), row);
    gtk_list_item_set_child(item, button);
    g_object_set_data(G_OBJECT(item), "dsh-files", data);
    g_signal_connect(button, "clicked", G_CALLBACK(row_clicked), item);
}

static void bind_row(GtkSignalListItemFactory *factory G_GNUC_UNUSED, GtkListItem *item,
                      gpointer data G_GNUC_UNUSED) {
    GFileInfo *info = gtk_list_item_get_item(item);
    GtkWidget *row = gtk_button_get_child(GTK_BUTTON(gtk_list_item_get_child(item)));
    GtkWidget *icon = gtk_widget_get_first_child(row);
    GIcon *source = g_file_info_get_icon(info);
    gtk_image_set_from_gicon(GTK_IMAGE(icon), source);
    gtk_label_set_text(GTK_LABEL(gtk_widget_get_next_sibling(icon)), g_file_info_get_display_name(info));
    gtk_widget_set_visible(gtk_widget_get_last_child(row),
        g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY);
}

static void file_opened(GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data) {
    g_autoptr(GtkWindow) window = data;
    Files *files = g_object_get_data(G_OBJECT(window), "dsh-files");
    g_autoptr(GError) error = NULL;
    if (!g_app_info_launch_default_for_uri_finish(result, &error) && gtk_window_get_application(window))
        toast(files, error->message);
}

static void open_entry(GtkListView *view G_GNUC_UNUSED, guint index, Files *files) {
    if (files->selecting || files->scan)
        return;
    g_autoptr(GFileInfo) info = g_list_model_get_item(G_LIST_MODEL(files->selection), index);
    if (!info)
        return;
    g_autoptr(GFile) file = g_file_get_child(files->folder, g_file_info_get_name(info));
    if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY)
        show_folder(files, file, TRUE);
    else {
        g_autofree char *uri = g_file_get_uri(file);
        g_app_info_launch_default_for_uri_async(uri, NULL, NULL, file_opened, g_object_ref(files->window));
    }
}

static GPtrArray *selected(Files *files) {
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_object_unref);
    g_autoptr(GtkBitset) choices = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(files->selection));
    GtkBitsetIter iter;
    guint index;
    for (gboolean valid = gtk_bitset_iter_init_first(&iter, choices, &index); valid;
         valid = gtk_bitset_iter_next(&iter, &index)) {
        g_autoptr(GFileInfo) entry = g_list_model_get_item(G_LIST_MODEL(files->selection), index);
        if (entry)
            g_ptr_array_add(paths, g_file_get_child(files->folder, g_file_info_get_name(entry)));
    }
    return paths;
}

typedef enum { NEW_FOLDER, RENAME, TRASH, PASTE_COPY, PASTE_MOVE } Mutation;
typedef struct {
    Mutation type;
    GFile *folder;
    GPtrArray *paths;
    char *name;
    GApplication *application;
} Job;

static void free_job(gpointer data) {
    Job *job = data;
    g_clear_object(&job->folder);
    g_clear_pointer(&job->paths, g_ptr_array_unref);
    g_clear_object(&job->application);
    g_free(job->name);
    g_free(job);
}

static gboolean copy_entry(GFile *source, GFile *target, GError **error) {
    if (g_file_query_file_type(source, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) != G_FILE_TYPE_DIRECTORY)
        return g_file_copy(source, target, G_FILE_COPY_NOFOLLOW_SYMLINKS, NULL, NULL, NULL, error);
    if (!g_file_make_directory(target, NULL, error))
        return FALSE;
    g_autoptr(GFileEnumerator) children = g_file_enumerate_children(source, "standard::name",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, error);
    if (!children)
        return FALSE;
    GFileInfo *info;
    while ((info = g_file_enumerator_next_file(children, NULL, error))) {
        g_autoptr(GFileInfo) item = info;
        const char *name = g_file_info_get_name(item);
        g_autoptr(GFile) child = g_file_get_child(source, name);
        g_autoptr(GFile) destination = g_file_get_child(target, name);
        if (!copy_entry(child, destination, error))
            return FALSE;
    }
    return !*error;
}

static void remove_stage(GFile *file) {
    if (g_file_query_file_type(file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) == G_FILE_TYPE_DIRECTORY) {
        g_autoptr(GFileEnumerator) children = g_file_enumerate_children(file, "standard::name",
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
        GFileInfo *info;
        while (children && (info = g_file_enumerator_next_file(children, NULL, NULL))) {
            g_autoptr(GFileInfo) entry = info;
            g_autoptr(GFile) child = g_file_get_child(file, g_file_info_get_name(entry));
            remove_stage(child);
        }
    }
    g_file_delete(file, NULL, NULL);
}

static void mutate(GTask *task, gpointer source G_GNUC_UNUSED, gpointer data,
                   GCancellable *cancel G_GNUC_UNUSED) {
    Job *job = data;
    g_autoptr(GError) error = NULL;
    if (job->type == NEW_FOLDER) {
        g_autoptr(GFile) folder = g_file_get_child_for_display_name(job->folder, job->name, &error);
        if (folder)
            g_file_make_directory(folder, NULL, &error);
    } else if (job->type == RENAME) {
        g_autoptr(GFile) renamed = g_file_set_display_name(g_ptr_array_index(job->paths, 0),
            job->name, NULL, &error);
    } else {
        g_autofree char *destination_path = job->folder ? g_file_get_path(job->folder) : NULL;
        g_autofree char *resolved_folder = destination_path ? realpath(destination_path, NULL) : NULL;
        g_autoptr(GFile) physical_folder = resolved_folder ? g_file_new_for_path(resolved_folder) : NULL;
        for (guint i = 0; !error && i < job->paths->len; i++) {
            GFile *file = g_ptr_array_index(job->paths, i);
            if (job->type == TRASH) {
                g_file_trash(file, NULL, &error);
                continue;
            }
            g_autofree char *name = g_file_get_basename(file);
            g_autoptr(GFile) target = g_file_get_child(job->folder, name);
            g_autofree char *path = g_file_get_path(file);
            g_autofree char *resolved = path ? realpath(path, NULL) : NULL;
            g_autoptr(GFile) physical_source = resolved ? g_file_new_for_path(resolved) : NULL;
            gboolean descendant = physical_folder && physical_source &&
                g_file_query_file_type(file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) == G_FILE_TYPE_DIRECTORY &&
                (g_file_equal(physical_folder, physical_source) || g_file_has_prefix(physical_folder, physical_source));
            if (g_file_equal(file, target) || g_file_has_prefix(target, file) || descendant) {
                g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, dsh_text("请选择另一个目标文件夹。", "Choose a different destination folder."));
                break;
            }
            if (job->type == PASTE_MOVE) {
                g_file_move(file, target, G_FILE_COPY_NOFOLLOW_SYMLINKS, NULL, NULL, NULL, &error);
            } else {
                g_autofree char *random = g_uuid_string_random();
                g_autofree char *name = g_strdup_printf(".dsh-copy-%s", random);
                g_autoptr(GFile) stage = g_file_get_child(job->folder, name);
                if (copy_entry(file, stage, &error))
                    g_file_move(stage, target, G_FILE_COPY_NOFOLLOW_SYMLINKS, NULL, NULL, NULL, &error);
                if (error)
                    remove_stage(stage);
            }
        }
    }
    if (error)
        g_task_return_error(task, g_steal_pointer(&error));
    else
        g_task_return_boolean(task, TRUE);
}

static void mutated(GObject *window, GAsyncResult *result, gpointer data G_GNUC_UNUSED) {
    Files *files = g_object_get_data(window, "dsh-files");
    Job *job = g_task_get_task_data(G_TASK(result));
    g_autoptr(GError) error = NULL;
    files->busy = FALSE;
    gboolean succeeded = g_task_propagate_boolean(G_TASK(result), &error);
    if (!gtk_window_get_application(GTK_WINDOW(window))) {
        g_application_release(job->application);
        return;
    }
    if (succeeded) {
        toast(files, dsh_text("操作已完成", "Done"));
        if (job->type == PASTE_MOVE)
            g_ptr_array_set_size(files->clipboard, 0);
    } else {
        toast(files, error->message);
    }
    reload(files);
    g_application_release(job->application);
}

static void start_job(Files *files, Job *job) {
    if (files->busy) {
        free_job(job);
        return;
    }
    files->busy = TRUE;
    job->application = G_APPLICATION(g_object_ref(gtk_window_get_application(files->window)));
    g_application_hold(job->application);
    g_autoptr(GTask) task = g_task_new(files->window, NULL, mutated, NULL);
    g_task_set_task_data(task, job, free_job);
    g_task_run_in_thread(task, mutate);
}

static void name_response(AdwAlertDialog *dialog, const char *response, Files *files) {
    if (!g_str_equal(response, "confirm"))
        return;
    GtkEditable *entry = g_object_get_data(G_OBJECT(dialog), "dsh-name");
    g_autofree char *name = g_strdup(gtk_editable_get_text(entry));
    if (!*g_strstrip(name) || strchr(name, '/') || g_str_equal(name, ".") || g_str_equal(name, "..")) {
        toast(files, dsh_text("请输入有效的文件名。", "Enter a valid file name."));
        return;
    }
    Job *job = g_object_steal_data(G_OBJECT(dialog), "dsh-job");
    job->name = g_steal_pointer(&name);
    start_job(files, job);
}

static void name_dialog(Files *files, GPtrArray *paths) {
    gboolean rename = paths != NULL;
    AdwAlertDialog *dialog = dsh_ui_confirmation_new(rename ? dsh_text("重命名", "Rename") : dsh_text("新建文件夹", "New Folder"),
        "", rename ? dsh_text("保存", "Save") : dsh_text("创建", "Create"), dsh_text("取消", "Cancel"), FALSE);
    GtkWidget *entry = gtk_entry_new();
    if (rename) {
        g_autofree char *name = g_file_get_basename(g_ptr_array_index(paths, 0));
        gtk_editable_set_text(GTK_EDITABLE(entry), name);
    }
    adw_alert_dialog_set_extra_child(dialog, entry);
    adw_dialog_set_focus(ADW_DIALOG(dialog), entry);
    Job *job = g_new0(Job, 1);
    *job = (Job){.type = rename ? RENAME : NEW_FOLDER, .folder = g_object_ref(files->folder), .paths = paths};
    g_object_set_data(G_OBJECT(dialog), "dsh-name", entry);
    g_object_set_data_full(G_OBJECT(dialog), "dsh-job", job, free_job);
    g_signal_connect(dialog, "response", G_CALLBACK(name_response), files);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(files->window));
}

static void trash_response(AdwAlertDialog *dialog, const char *response, Files *files) {
    if (g_str_equal(response, "confirm"))
        start_job(files, g_object_steal_data(G_OBJECT(dialog), "dsh-job"));
}

static void trash_dialog(Files *files, GPtrArray *paths) {
    AdwAlertDialog *dialog = dsh_ui_confirmation_new(dsh_text("移入废纸篓？", "Move to Trash?"), dsh_text("所选文件和文件夹将移入废纸篓。", "The selected files and folders will be moved to Trash."),
        dsh_text("移入废纸篓", "Move to Trash"), dsh_text("取消", "Cancel"), TRUE);
    Job *job = g_new0(Job, 1);
    *job = (Job){.type = TRASH, .paths = paths};
    g_object_set_data_full(G_OBJECT(dialog), "dsh-job", job, free_job);
    g_signal_connect(dialog, "response", G_CALLBACK(trash_response), files);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(files->window));
}

static void close_search(GtkSearchEntry *entry, Files *files) {
    gtk_widget_grab_focus(GTK_WIDGET(files->search_button));
    gtk_revealer_set_reveal_child(files->search_bar, FALSE);
    gtk_editable_set_text(GTK_EDITABLE(entry), "");
}

static void search_clicked(GtkButton *button G_GNUC_UNUSED, Files *files) {
    if (gtk_revealer_get_reveal_child(files->search_bar)) {
        close_search(files->search, files);
        return;
    }
    gtk_revealer_set_reveal_child(files->search_bar, TRUE);
    gtk_widget_grab_focus(GTK_WIDGET(files->search));
}

static void focus_changed(GObject *object, GParamSpec *param G_GNUC_UNUSED, Files *files) {
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(object));
    GtkWidget *search = GTK_WIDGET(files->search);
    dsh_ui_set_keyboard_overlay(GTK_WINDOW(object), focus &&
        (focus == search || gtk_widget_is_ancestor(focus, search)));
    g_autofree char *filename = g_strdup_printf("files-editor-%ld", (long)getpid());
    g_autofree char *path = g_build_filename(g_get_user_runtime_dir(), filename, NULL);
    g_file_set_contents(path, GTK_IS_EDITABLE(focus) ? "1" : "0", 1, NULL);
}

static void action_clicked(GtkListView *list G_GNUC_UNUSED, guint index, Files *files) {
    enum {SELECT, NEW, RENAME_ONE, COPY, CUT, PASTE, DELETE,
          SORT, HIDDEN, WORKSPACE, HOME, ROOT, ADVANCED};
    if (index == SELECT) {
        files->selecting = !files->selecting;
        if (!files->selecting)
            gtk_selection_model_unselect_all(GTK_SELECTION_MODEL(files->selection));
        toast(files, files->selecting ? dsh_text("点选文件后可在菜单里复制、改名或移除。", "Select files, then use the menu to copy, rename, or remove them.") : dsh_text("已退出选择", "Selection cleared"));
    } else if (index == NEW) {
        name_dialog(files, NULL);
    } else if (index >= RENAME_ONE && index <= DELETE) {
        g_autoptr(GPtrArray) paths = selected(files);
        if (index == PASTE && files->clipboard->len) {
            Job *job = g_new0(Job, 1);
            *job = (Job){.type = files->cut ? PASTE_MOVE : PASTE_COPY, .folder = g_object_ref(files->folder),
                .paths = g_ptr_array_ref(files->clipboard)};
            start_job(files, job);
        } else if (index == RENAME_ONE && paths->len == 1) {
            name_dialog(files, g_steal_pointer(&paths));
        } else if (index == DELETE && paths->len) {
            trash_dialog(files, g_steal_pointer(&paths));
        } else if ((index == COPY || index == CUT) && paths->len && !files->busy) {
            g_ptr_array_unref(files->clipboard);
            files->clipboard = g_steal_pointer(&paths);
            files->cut = index == CUT;
            toast(files, dsh_text("请选择目标文件夹，再点按粘贴。", "Choose a destination folder, then tap Paste."));
        } else {
            toast(files, index == PASTE ? dsh_text("请先复制或剪切文件。", "Copy or cut files first.") : dsh_text("请选择要操作的文件。", "Select the files first."));
        }
    } else if (index == SORT) {
        files->date_sort = !files->date_sort;
        gtk_sorter_changed(GTK_SORTER(files->sorter), GTK_SORTER_CHANGE_DIFFERENT);
        toast(files, files->date_sort ? dsh_text("按修改时间排序", "Sort by Date Modified") : dsh_text("按名称排序", "Sort by Name"));
    } else if (index == HIDDEN) {
        files->hidden = !files->hidden;
        gtk_filter_changed(GTK_FILTER(files->filter), GTK_FILTER_CHANGE_DIFFERENT);
        count_visible(files);
        toast(files, files->hidden ? dsh_text("已显示隐藏文件", "Hidden files shown") : dsh_text("已隐藏点号开头的文件", "Dotfiles hidden"));
    } else if (index >= WORKSPACE && index <= ROOT) {
        const char *path = index == WORKSPACE ? "/workspace" : index == HOME ? g_get_home_dir() : "/";
        g_autoptr(GFile) place = g_file_new_for_path(path);
        show_folder(files, place, TRUE);
    } else if (index == ADVANCED) {
        g_autoptr(GError) error = NULL;
        g_autoptr(GSubprocess) process = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &error,
            "dsh-app-run", "dsh-mobile-app", "files-advanced", NULL);
        if (!process)
            toast(files, error->message);
    }
}

static void menu_clicked(GtkButton *button, Files *files) {
    const char *labels[] = {files->selecting ? dsh_text("退出选择", "Done Selecting") : dsh_text("选择文件", "Select Files"), dsh_text("新建文件夹", "New Folder"), dsh_text("重命名", "Rename"),
        dsh_text("复制", "Copy"), dsh_text("剪切", "Cut"), dsh_text("粘贴", "Paste"), dsh_text("移入废纸篓", "Move to Trash"), files->date_sort ? dsh_text("按名称排序", "Sort by Name") : dsh_text("按修改时间排序", "Sort by Date Modified"),
        files->hidden ? dsh_text("隐藏点号文件", "Hide Dotfiles") : dsh_text("显示隐藏文件", "Show Hidden Files"), dsh_text("工作区", "Workspace"), dsh_text("主目录", "Home Folder"), dsh_text("Linux 根目录", "Linux Root"),
        dsh_text("废纸篓与设备管理", "Trash and Devices"), NULL};
    g_autoptr(GtkStringList) options = gtk_string_list_new(labels);
    GtkListView *menu = dsh_ui_popup_menu(GTK_WIDGET(button), options);
    if (menu)
        g_signal_connect(menu, "activate", G_CALLBACK(action_clicked), files);
}

static GtkButton *icon_button(const char *icon, const char *label, GCallback callback, Files *files) {
    GtkButton *button = GTK_BUTTON(gtk_button_new_from_icon_name(icon));
    gtk_widget_set_size_request(GTK_WIDGET(button), 44, 44);
    gtk_widget_add_css_class(GTK_WIDGET(button), "flat");
    gtk_widget_set_tooltip_text(GTK_WIDGET(button), label);
    g_signal_connect(button, "clicked", callback, files);
    return button;
}

static void load_initial_folder(GdkFrameClock *clock, GtkWidget *window) {
    g_signal_handlers_disconnect_by_func(clock, G_CALLBACK(load_initial_folder), window);
    Files *files = g_object_get_data(G_OBJECT(window), "dsh-files");
    if (gtk_widget_get_mapped(window) && !files->monitor && !files->scan)
        load_folder(files);
}

static void schedule_initial_folder(GtkWidget *window, gpointer data G_GNUC_UNUSED) {
    Files *files = g_object_get_data(G_OBJECT(window), "dsh-files");
    if (!files->monitor && !files->scan)
        g_signal_connect_object(gtk_widget_get_frame_clock(window), "after-paint",
                                G_CALLBACK(load_initial_folder), window, G_CONNECT_AFTER);
}

static void activate(GtkApplication *app, gpointer data G_GNUC_UNUSED) {
    GtkWindow *window = gtk_application_get_active_window(app);
    if (window) {
        gtk_window_present(window);
        return;
    }
    Files *files = g_new0(Files, 1);
    files->history = g_ptr_array_new_with_free_func(g_object_unref);
    files->clipboard = g_ptr_array_new_with_free_func(g_object_unref);
    GtkBox *layout = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    AdwHeaderBar *header = dsh_ui_header_new(dsh_text("文件", "Files"));
    files->back = icon_button("go-previous-symbolic", dsh_text("上一个文件夹", "Previous Folder"), G_CALLBACK(navigate), files);
    files->forward = icon_button("go-next-symbolic", dsh_text("下一个文件夹", "Next Folder"), G_CALLBACK(navigate), files);
    adw_header_bar_pack_start(header, GTK_WIDGET(files->back));
    adw_header_bar_pack_start(header, GTK_WIDGET(files->forward));
    adw_header_bar_pack_end(header, GTK_WIDGET(icon_button("open-menu-symbolic", dsh_text("更多文件操作", "More File Actions"), G_CALLBACK(menu_clicked), files)));
    files->search_button = icon_button("edit-find-symbolic", dsh_text("搜索", "Search"), G_CALLBACK(search_clicked), files);
    adw_header_bar_pack_end(header, GTK_WIDGET(files->search_button));
    files->search_bar = GTK_REVEALER(gtk_revealer_new());
    gtk_revealer_set_transition_type(files->search_bar, GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    files->search = dsh_ui_search_new(dsh_text("搜索文件", "Search Files"));
    gtk_widget_set_margin_start(GTK_WIDGET(files->search), 12);
    gtk_widget_set_margin_end(GTK_WIDGET(files->search), 12);
    gtk_widget_set_margin_top(GTK_WIDGET(files->search), 4);
    gtk_widget_set_margin_bottom(GTK_WIDGET(files->search), 4);
    gtk_revealer_set_child(files->search_bar, GTK_WIDGET(files->search));
    g_signal_connect(files->search, "search-changed", G_CALLBACK(query_changed), files);
    g_signal_connect(files->search, "stop-search", G_CALLBACK(close_search), files);
    gtk_box_append(layout, GTK_WIDGET(files->search_bar));
    files->location = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_ellipsize(files->location, PANGO_ELLIPSIZE_START);
    gtk_widget_add_css_class(GTK_WIDGET(files->location), "heading");
    gtk_widget_set_margin_top(GTK_WIDGET(files->location), 8);
    gtk_widget_set_margin_bottom(GTK_WIDGET(files->location), 8);
    gtk_box_append(layout, GTK_WIDGET(files->location));

    files->entries = g_list_store_new(G_TYPE_FILE_INFO);
    files->filter = gtk_custom_filter_new(match, files, NULL);
    files->sorter = gtk_custom_sorter_new(compare, files, NULL);
    GtkFilterListModel *filtered = gtk_filter_list_model_new(G_LIST_MODEL(files->entries), GTK_FILTER(files->filter));
    GtkSortListModel *sorted = gtk_sort_list_model_new(G_LIST_MODEL(filtered), GTK_SORTER(files->sorter));
    files->selection = gtk_multi_selection_new(G_LIST_MODEL(sorted));
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(setup_row), files);
    g_signal_connect(factory, "bind", G_CALLBACK(bind_row), NULL);
    files->list = GTK_LIST_VIEW(gtk_list_view_new(GTK_SELECTION_MODEL(files->selection), factory));
    gtk_list_view_set_show_separators(files->list, TRUE);
    g_signal_connect(files->list, "activate", G_CALLBACK(open_entry), files);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(files->list));
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_append(layout, scroll);
    files->summary = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_ellipsize(files->summary, PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(GTK_WIDGET(files->summary), "dim-label");
    gtk_widget_set_margin_top(GTK_WIDGET(files->summary), 10);
    gtk_box_append(layout, dsh_ui_safe_area_bottom_new(GTK_WIDGET(files->summary)));
    AdwNavigationPage *page = dsh_ui_page_new_with_header(dsh_text("文件", "Files"), GTK_WIDGET(layout), GTK_WIDGET(header));
    files->window = GTK_WINDOW(dsh_ui_window_new(app, dsh_ui_navigation_new(page)));
    g_object_set_data_full(G_OBJECT(files->window), "dsh-files", files, files_free);
    g_signal_connect(files->window, "notify::focus-widget", G_CALLBACK(focus_changed), files);
    g_autoptr(GFile) workspace = g_file_new_for_path("/workspace");
    show_folder(files, workspace, TRUE);
    g_signal_connect(files->window, "map", G_CALLBACK(schedule_initial_folder), NULL);
    gtk_window_present(files->window);
}

int main(int argc, char **argv) {
    g_set_prgname("dsh-files-mobile");
    g_autoptr(AdwApplication) app =
        adw_application_new("io.dsh.Sandbox.FilesMobile", G_APPLICATION_DEFAULT_FLAGS);
    g_application_set_inactivity_timeout(G_APPLICATION(app), 15000);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
