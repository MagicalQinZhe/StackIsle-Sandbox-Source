/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui-language.h"
#include "ui.h"

#include <stdlib.h>
#include <string.h>

#define WORKSPACE "/workspace"

typedef struct {
    char *name;
    gboolean directory;
} Entry;

typedef struct {
    AdwDialog *dialog;
    char *root;
    char *folder;
    char *mode;
    GtkStringList *model;
    GtkBitset *selected;
    gboolean multiple;
    GtkEntry *name;
    GtkLabel *path;
    GtkLabel *hint;
    GtkWidget *back;
    GtkWidget *accept;
    GPtrArray *entries;
    GStrv paths;
} Picker;

static void free_entry(gpointer data)
{
    Entry *entry = data;
    g_free(entry->name);
    g_free(entry);
}

static void setup_entry(GtkSignalListItemFactory *factory G_GNUC_UNUSED, GtkListItem *item,
                        gpointer data G_GNUC_UNUSED)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *icon = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 20);
    gtk_box_append(GTK_BOX(row), icon);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(row), label);
    GtkWidget *state = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(state), 18);
    gtk_box_append(GTK_BOX(row), state);
    gtk_list_item_set_child(item, row);
}

static void bind_entry(GtkSignalListItemFactory *factory G_GNUC_UNUSED, GtkListItem *item, Picker *picker)
{
    guint position = gtk_list_item_get_position(item);
    Entry *entry = g_ptr_array_index(picker->entries, position);
    GtkWidget *row = gtk_list_item_get_child(item);
    GtkImage *icon = GTK_IMAGE(gtk_widget_get_first_child(row));
    GtkLabel *label = GTK_LABEL(gtk_widget_get_next_sibling(GTK_WIDGET(icon)));
    GtkImage *state = GTK_IMAGE(gtk_widget_get_last_child(row));
    gtk_image_set_from_icon_name(icon, entry->directory ? "folder-symbolic" : "text-x-generic-symbolic");
    gtk_label_set_text(label, entry->name);
    gtk_image_set_from_icon_name(state, entry->directory ? "go-next-symbolic" :
        gtk_bitset_contains(picker->selected, position) ? "object-select-symbolic" : NULL);
}

static void free_picker(gpointer data)
{
    Picker *picker = data;
    g_clear_pointer(&picker->paths, g_strfreev);
    g_ptr_array_unref(picker->entries);
    gtk_bitset_unref(picker->selected);
    g_free(picker->mode);
    g_free(picker->folder);
    g_free(picker->root);
    g_free(picker);
}

static gboolean in_workspace(const Picker *picker, const char *path)
{
    gsize length = strlen(picker->root);
    return g_str_has_prefix(path, picker->root) &&
        (path[length] == '\0' || path[length] == '/');
}

static gboolean mode_is(Picker *picker, const char *mode)
{
    return g_str_equal(picker->mode, mode);
}

static gboolean valid_name(const char *name)
{
    return *name && !strchr(name, '/') && !g_str_equal(name, ".") &&
        !g_str_equal(name, "..") && strlen(name) <= 255;
}

static void update_accept(Picker *picker)
{
    gtk_widget_set_sensitive(picker->accept,
        mode_is(picker, "save") ? valid_name(gtk_editable_get_text(GTK_EDITABLE(picker->name))) :
        mode_is(picker, "folder") || !gtk_bitset_is_empty(picker->selected));
}

static gint compare_entries(gconstpointer a, gconstpointer b)
{
    const Entry *first = *(Entry *const *)a;
    const Entry *second = *(Entry *const *)b;
    if (first->directory != second->directory)
        return first->directory ? -1 : 1;
    return g_utf8_collate(first->name, second->name);
}

static gboolean show_folder(Picker *picker, const char *path, GError **error)
{
    g_autofree char *resolved = realpath(path, NULL);
    if (!resolved || !in_workspace(picker, resolved)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                            "The folder is unavailable in the workspace.");
        return FALSE;
    }
    g_autoptr(GDir) dir = g_dir_open(resolved, 0, error);
    if (!dir)
        return FALSE;

    g_ptr_array_set_size(picker->entries, 0);
    for (const char *name; (name = g_dir_read_name(dir));) {
        if (name[0] == '.' || !g_utf8_validate(name, -1, NULL))
            continue;
        g_autofree char *child = g_build_filename(resolved, name, NULL);
        if (g_file_test(child, G_FILE_TEST_IS_SYMLINK)) {
            g_autofree char *target = realpath(child, NULL);
            if (!target || !in_workspace(picker, target))
                continue;
        }
        gboolean directory = g_file_test(child, G_FILE_TEST_IS_DIR);
        if (!directory && (mode_is(picker, "folder") ||
                           !g_file_test(child, G_FILE_TEST_IS_REGULAR)))
            continue;
        Entry *entry = g_new0(Entry, 1);
        entry->name = g_strdup(name);
        entry->directory = directory;
        g_ptr_array_add(picker->entries, entry);
    }
    g_ptr_array_sort(picker->entries, compare_entries);
    g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < picker->entries->len; ++i) {
        Entry *entry = g_ptr_array_index(picker->entries, i);
        g_ptr_array_add(names, g_strdup(entry->name));
    }
    g_ptr_array_add(names, NULL);
    g_free(picker->folder);
    picker->folder = g_steal_pointer(&resolved);
    gtk_bitset_remove_all(picker->selected);
    gtk_string_list_splice(picker->model, 0,
        g_list_model_get_n_items(G_LIST_MODEL(picker->model)), (const char *const *)names->pdata);
    gtk_label_set_text(picker->path, picker->folder);
    gtk_widget_set_sensitive(picker->back, !g_str_equal(picker->root, picker->folder));
    gtk_label_set_text(picker->hint, picker->entries->len ? "" : dsh_text("此文件夹为空", "This folder is empty"));
    update_accept(picker);
    return TRUE;
}

static void navigate(Picker *picker, const char *path)
{
    g_autoptr(GError) error = NULL;
    if (!show_folder(picker, path, &error))
        gtk_label_set_text(picker->hint, error->message);
}

static void go_up(GtkButton *button, Picker *picker)
{
    (void) button;
    g_autofree char *parent = g_path_get_dirname(picker->folder);
    navigate(picker, parent);
}

static void refresh_entry(Picker *picker, guint position)
{
    Entry *entry = g_ptr_array_index(picker->entries, position);
    const char *items[] = {entry->name, NULL};
    gtk_string_list_splice(picker->model, position, 1, items);
}

static void activate_entry(GtkListView *view, guint position, Picker *picker)
{
    (void) view;
    if (position >= picker->entries->len)
        return;
    Entry *entry = g_ptr_array_index(picker->entries, position);
    if (entry->directory) {
        g_autofree char *path = g_build_filename(picker->folder, entry->name, NULL);
        navigate(picker, path);
    } else if (mode_is(picker, "save")) {
        gtk_editable_set_text(GTK_EDITABLE(picker->name), entry->name);
    } else {
        if (gtk_bitset_contains(picker->selected, position)) {
            gtk_bitset_remove(picker->selected, position);
        } else {
            if (!picker->multiple && !gtk_bitset_is_empty(picker->selected)) {
                guint previous = gtk_bitset_get_minimum(picker->selected);
                gtk_bitset_remove_all(picker->selected);
                refresh_entry(picker, previous);
            }
            gtk_bitset_add(picker->selected, position);
        }
        refresh_entry(picker, position);
        update_accept(picker);
    }
}

static void name_changed(GtkEditable *name, Picker *picker)
{
    (void) name;
    update_accept(picker);
}

static void finish(Picker *picker, GPtrArray *paths)
{
    g_ptr_array_add(paths, NULL);
    picker->paths = (GStrv)g_ptr_array_steal(paths, NULL);
    adw_dialog_close(picker->dialog);
}

static gboolean add_path(Picker *picker, GPtrArray *paths, const char *path, gboolean directory)
{
    g_autofree char *resolved = realpath(path, NULL);
    if (!resolved || !in_workspace(picker, resolved) ||
        !g_file_test(resolved, directory ? G_FILE_TEST_IS_DIR : G_FILE_TEST_IS_REGULAR)) {
        gtk_label_set_text(picker->hint, dsh_text("工作区内无法访问所选项目。", "The selected item is unavailable in the workspace."));
        return FALSE;
    }
    g_ptr_array_add(paths, g_steal_pointer(&resolved));
    return TRUE;
}

static void save_target(Picker *picker, const char *target)
{
    g_autoptr(GPtrArray) paths = g_ptr_array_new_with_free_func(g_free);
    if (g_file_test(target, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) {
        if (!add_path(picker, paths, target, FALSE))
            return;
    } else {
        g_autofree char *parent = realpath(picker->folder, NULL);
        if (!parent || !in_workspace(picker, parent))
            return;
        g_ptr_array_add(paths, g_build_filename(parent, gtk_editable_get_text(GTK_EDITABLE(picker->name)), NULL));
    }
    finish(picker, paths);
}

static void replace_file(AdwAlertDialog *alert, const char *response, AdwDialog *dialog)
{
    (void) response;
    Picker *picker = g_object_get_data(G_OBJECT(dialog), "dsh-workspace-picker");
    save_target(picker, g_object_get_data(G_OBJECT(alert), "dsh-replace-path"));
}

static void accept(GtkWidget *button, Picker *picker)
{
    (void) button;
    if (!gtk_widget_get_sensitive(picker->accept))
        return;
    if (mode_is(picker, "save")) {
        g_autofree char *target = g_build_filename(picker->folder,
            gtk_editable_get_text(GTK_EDITABLE(picker->name)), NULL);
        if (g_file_test(target, G_FILE_TEST_IS_DIR)) {
            gtk_label_set_text(picker->hint, dsh_text("已有同名文件夹。", "A folder with this name already exists."));
        } else if (g_file_test(target, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) {
            AdwAlertDialog *alert = dsh_ui_confirmation_new(
                dsh_text("替换现有文件？", "Replace Existing File?"), gtk_editable_get_text(GTK_EDITABLE(picker->name)),
                dsh_text("替换", "Replace"), dsh_text("取消", "Cancel"), TRUE);
            g_object_set_data_full(G_OBJECT(alert), "dsh-replace-path",
                                   g_steal_pointer(&target), g_free);
            g_signal_connect_object(alert, "response::confirm", G_CALLBACK(replace_file), picker->dialog, 0);
            adw_dialog_present(ADW_DIALOG(alert), GTK_WIDGET(picker->dialog));
        } else {
            save_target(picker, target);
        }
        return;
    }

    g_autoptr(GPtrArray) paths = g_ptr_array_new_with_free_func(g_free);
    if (mode_is(picker, "folder")) {
        if (!add_path(picker, paths, picker->folder, TRUE))
            return;
    } else {
        GtkBitsetIter iter;
        guint index;
        for (gboolean next = gtk_bitset_iter_init_first(&iter, picker->selected, &index);
             next; next = gtk_bitset_iter_next(&iter, &index)) {
            Entry *entry = g_ptr_array_index(picker->entries, index);
            if (entry->directory)
                continue;
            g_autofree char *path = g_build_filename(picker->folder, entry->name, NULL);
            if (!add_path(picker, paths, path, FALSE))
                return;
        }
        if (!paths->len)
            return;
    }
    finish(picker, paths);
}

/**
 * dsh_ui_workspace_picker_new:
 * @mode: "open", "save" or "folder"
 * @title: (nullable): dialog title, or %NULL for the mode's default title
 * @folder: starting directory inside /workspace
 * @name: initial filename for save
 * @multiple: allow multiple files in open mode
 * @error: return location for an error
 *
 * Present this dialog on a widget inside an #AdwApplicationWindow or
 * #AdwWindow. Read the selected paths from its #AdwDialog::closed signal.
 *
 * Returns: (transfer none): a workspace file picker
 */
AdwDialog *dsh_ui_workspace_picker_new(const char *mode, const char *title,
                                        const char *folder, const char *name,
                                        gboolean multiple, GError **error)
{
    dsh_reload_language();
    if (!g_str_equal(mode, "open") && !g_str_equal(mode, "save") && !g_str_equal(mode, "folder")) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid file picker mode.");
        return NULL;
    }

    Picker *picker = g_new0(Picker, 1);
    picker->root = realpath(WORKSPACE, NULL);
    picker->mode = g_strdup(mode);
    picker->entries = g_ptr_array_new_with_free_func(free_entry);
    picker->selected = gtk_bitset_new_empty();
    picker->multiple = multiple;
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(body, "dsh-ui");
    if (!title || !*title)
        title = mode_is(picker, "save") ? dsh_text("另存为", "Save As") : mode_is(picker, "folder") ? dsh_text("选择文件夹", "Choose Folder") : dsh_text("打开文件", "Open File");
    picker->dialog = dsh_ui_sheet_new(title, body, dsh_text("取消", "Cancel"));
    g_object_set_data_full(G_OBJECT(picker->dialog), "dsh-workspace-picker", picker, free_picker);
    adw_dialog_set_content_width(picker->dialog, 560);
    adw_dialog_set_content_height(picker->dialog, 680);

    GtkWidget *location = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    picker->back = gtk_button_new_from_icon_name("go-previous-symbolic");
    gtk_widget_set_tooltip_text(picker->back, dsh_text("上一级文件夹", "Parent Folder"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(picker->back), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   dsh_text("上一级文件夹", "Parent Folder"), -1);
    gtk_widget_add_css_class(picker->back, "flat");
    picker->path = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_ellipsize(picker->path, PANGO_ELLIPSIZE_START);
    gtk_label_set_xalign(picker->path, 0);
    gtk_box_append(GTK_BOX(location), picker->back);
    gtk_box_append(GTK_BOX(location), GTK_WIDGET(picker->path));
    gtk_widget_set_margin_start(location, 12);
    gtk_widget_set_margin_end(location, 12);
    gtk_box_append(GTK_BOX(body), location);

    picker->model = gtk_string_list_new(NULL);
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(setup_entry), NULL);
    g_signal_connect(factory, "bind", G_CALLBACK(bind_entry), picker);
    GtkNoSelection *selection = gtk_no_selection_new(G_LIST_MODEL(picker->model));
    GtkListView *view = GTK_LIST_VIEW(gtk_list_view_new(GTK_SELECTION_MODEL(selection), factory));
    gtk_list_view_set_single_click_activate(view, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(view), "dsh-list");
    gtk_widget_add_css_class(GTK_WIDGET(view), "dsh-picker-list");
    GtkWidget *scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroller, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), GTK_WIDGET(view));
    gtk_box_append(GTK_BOX(body), scroller);

    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(footer, "dsh-picker-footer");
    if (mode_is(picker, "save")) {
        picker->name = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(picker->name, dsh_text("文件名", "File Name"));
        gtk_editable_set_text(GTK_EDITABLE(picker->name), name);
        gtk_box_append(GTK_BOX(footer), GTK_WIDGET(picker->name));
        g_signal_connect(picker->name, "activate", G_CALLBACK(accept), picker);
        g_signal_connect(picker->name, "changed", G_CALLBACK(name_changed), picker);
    }
    picker->hint = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_wrap(picker->hint, TRUE);
    gtk_label_set_xalign(picker->hint, 0);
    gtk_widget_add_css_class(GTK_WIDGET(picker->hint), "dim-label");
    gtk_box_append(GTK_BOX(footer), GTK_WIDGET(picker->hint));
    picker->accept = GTK_WIDGET(dsh_ui_primary_button_new(
        mode_is(picker, "save") ? dsh_text("保存", "Save") : mode_is(picker, "folder") ? dsh_text("选择文件夹", "Choose Folder") : dsh_text("打开", "Open")));
    gtk_box_append(GTK_BOX(footer), picker->accept);
    gtk_box_append(GTK_BOX(body), dsh_ui_safe_area_bottom_new(footer));

    if (!picker->root)
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The workspace is unavailable.");
    if (!picker->root || !show_folder(picker, folder, error)) {
        g_object_unref(g_object_ref_sink(picker->dialog));
        return NULL;
    }
    g_signal_connect(picker->back, "clicked", G_CALLBACK(go_up), picker);
    g_signal_connect(picker->accept, "clicked", G_CALLBACK(accept), picker);
    g_signal_connect(view, "activate", G_CALLBACK(activate_entry), picker);
    return picker->dialog;
}

/**
 * dsh_ui_workspace_picker_get_paths:
 * @dialog: a workspace picker
 *
 * Returns: (transfer full) (array zero-terminated=1) (element-type filename):
 *   the selected paths, or an empty array after cancelling
 */
char **dsh_ui_workspace_picker_get_paths(AdwDialog *dialog)
{
    Picker *picker = g_object_get_data(G_OBJECT(dialog), "dsh-workspace-picker");
    return picker && picker->paths ? g_strdupv(picker->paths) : g_new0(char*, 1);
}
