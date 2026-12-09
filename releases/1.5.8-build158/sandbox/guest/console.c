#include "ui-language.h"
// SPDX-License-Identifier: GPL-2.0-or-later
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>
#include <gtk/gtk.h>
#include <vte/vte.h>
#include <dsh-ui.h>

typedef struct {
    GtkWindow *window;
    GtkNotebook *tabs;
    GtkWidget *search_row;
    GtkSearchEntry *entry;
    GtkWidget *initial_tab;
    double scale;
    unsigned next_tab;
} Console;

static VteTerminal *terminal_for_page(GtkWidget *page)
{
    GtkWidget *terminal = page ? gtk_widget_get_first_child(page) : NULL;
    return terminal ? VTE_TERMINAL(terminal) : NULL;
}

static VteTerminal *active_terminal(Console *console)
{
    int index = gtk_notebook_get_current_page(console->tabs);
    return index < 0 ? NULL : terminal_for_page(gtk_notebook_get_nth_page(console->tabs, index));
}

static void child_exited(VteTerminal *terminal, int status, Console *console)
{
    (void) status;
    GtkWidget *page = gtk_widget_get_parent(GTK_WIDGET(terminal));
    if (!page)
        return;
    int index = gtk_notebook_page_num(console->tabs, page);
    if (index >= 0)
        gtk_notebook_remove_page(console->tabs, index);
    if (gtk_notebook_get_n_pages(console->tabs) == 0)
        gtk_window_close(console->window);
}

static void spawn_finished(VteTerminal *terminal, GPid pid, GError *error, gpointer data)
{
    (void) pid;
    (void) data;
    if (terminal && error)
        vte_terminal_feed(terminal, error->message, -1);
}

static GtkWidget *append_tab(Console *console)
{
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_autofree char *number = g_strdup_printf("%u", ++console->next_tab);
    int index = gtk_notebook_append_page(console->tabs, page, gtk_label_new(number));
    gtk_notebook_set_tab_reorderable(console->tabs, page, TRUE);
    gtk_notebook_set_current_page(console->tabs, index);
    return page;
}

static void open_terminal(Console *console, GtkWidget *page)
{
    GtkWidget *terminal = vte_terminal_new();
    const GdkRGBA foreground = {0.92, 0.92, 0.92, 1};
    const GdkRGBA background = {0.04, 0.04, 0.04, 1};
    vte_terminal_set_color_foreground(VTE_TERMINAL(terminal), &foreground);
    vte_terminal_set_color_background(VTE_TERMINAL(terminal), &background);
    vte_terminal_set_font_scale(VTE_TERMINAL(terminal), console->scale);
    gtk_widget_set_vexpand(terminal, TRUE);
    gtk_box_append(GTK_BOX(page), terminal);
    g_signal_connect(terminal, "child-exited", G_CALLBACK(child_exited), console);
    char *command[] = {"/bin/bash", NULL};
    vte_terminal_spawn_async(VTE_TERMINAL(terminal), VTE_PTY_DEFAULT, "/workspace",
                             command, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL,
                             -1, NULL, spawn_finished, NULL);
    if (active_terminal(console) == VTE_TERMINAL(terminal) &&
        !gtk_widget_get_visible(console->search_row))
        gtk_widget_grab_focus(terminal);
}

static void new_tab(GtkButton *button, Console *console)
{
    (void) button;
    open_terminal(console, append_tab(console));
}

static void open_initial_tab(GdkFrameClock *clock, GtkWidget *window)
{
    g_signal_handlers_disconnect_by_func(clock, G_CALLBACK(open_initial_tab), window);
    Console *console = g_object_get_data(G_OBJECT(window), "dsh-console");
    if (gtk_widget_get_mapped(window) && console->initial_tab)
        open_terminal(console, g_steal_pointer(&console->initial_tab));
}

static void schedule_initial_tab(GtkWidget *window, Console *console)
{
    if (console->initial_tab)
        g_signal_connect_object(gtk_widget_get_frame_clock(window), "after-paint",
                               G_CALLBACK(open_initial_tab), window, G_CONNECT_AFTER);
}

static void find_text(GtkSearchEntry *entry, Console *console)
{
    VteTerminal *terminal = active_terminal(console);
    if (!terminal)
        return;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    g_autofree char *pattern = g_regex_escape_string(text, -1);
    VteRegex *regex = *text ? vte_regex_new_for_search(pattern, -1, PCRE2_MULTILINE, NULL) : NULL;
    vte_terminal_search_set_regex(terminal, regex, 0);
    if (regex) {
        vte_regex_unref(regex);
        vte_terminal_search_set_wrap_around(terminal, TRUE);
        vte_terminal_search_find_next(terminal);
    }
}

static void tab_changed(GtkNotebook *notebook, GtkWidget *page, unsigned index, Console *console)
{
    (void) notebook;
    (void) page;
    (void) index;
    if (gtk_widget_get_visible(console->search_row)) {
        find_text(console->entry, console);
        gtk_widget_grab_focus(GTK_WIDGET(console->entry));
    }
}

static void show_find(GtkButton *button, Console *console)
{
    (void) button;
    gtk_widget_set_visible(console->search_row, TRUE);
    gtk_widget_grab_focus(GTK_WIDGET(console->entry));
}

static gboolean search_has_focus(Console *console)
{
    GtkWidget *focus = gtk_window_get_focus(console->window);
    GtkWidget *entry = GTK_WIDGET(console->entry);
    return focus && (focus == entry || gtk_widget_is_ancestor(focus, entry));
}

static void keyboard_focus_changed(GtkWindow *window, GParamSpec *property G_GNUC_UNUSED,
                                   Console *console)
{
    static const char *const keys[] = {"Tab", "Left", "Up", "Down", "Right", NULL};
    gboolean searching = search_has_focus(console);
    dsh_ui_set_keyboard_overlay(window, searching);
    dsh_ui_set_keyboard_accessory(window, searching ? NULL : keys);
}

static void hide_find(GtkButton *button G_GNUC_UNUSED, Console *console)
{
    gtk_widget_set_visible(console->search_row, FALSE);
    VteTerminal *terminal = active_terminal(console);
    if (terminal)
        gtk_widget_grab_focus(GTK_WIDGET(terminal));
}

static void zoom(Console *console, double step)
{
    console->scale = CLAMP(console->scale + step, 0.65, 2.4);
    for (int i = 0; i < gtk_notebook_get_n_pages(console->tabs); i++) {
        VteTerminal *terminal = terminal_for_page(gtk_notebook_get_nth_page(console->tabs, i));
        if (terminal)
            vte_terminal_set_font_scale(terminal, console->scale);
    }
    const char *directory = g_get_user_config_dir();
    g_autofree char *path = g_build_filename(directory, "dsh-console.ini", NULL);
    g_autoptr(GKeyFile) settings = g_key_file_new();
    g_key_file_set_double(settings, "terminal", "font-scale", console->scale);
    if (g_mkdir_with_parents(directory, 0700) == 0)
        g_key_file_save_to_file(settings, path, NULL);
}

static gboolean key_pressed(GtkEventControllerKey *controller, unsigned key, unsigned code,
                            GdkModifierType modifiers, Console *console)
{
    (void) controller;
    (void) code;
    VteTerminal *terminal = active_terminal(console);
    if ((modifiers & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) {
        switch (gdk_keyval_to_lower(key)) {
        case GDK_KEY_v: {
            if (search_has_focus(console))
                gtk_widget_activate_action(gtk_window_get_focus(console->window), "clipboard.paste", NULL);
            else if (terminal)
                vte_terminal_paste_clipboard(terminal);
            return TRUE;
        }
        case GDK_KEY_c:
            if (terminal)
                vte_terminal_copy_clipboard_format(terminal, VTE_FORMAT_TEXT);
            return TRUE;
        case GDK_KEY_t:
            new_tab(NULL, console);
            return TRUE;
        case GDK_KEY_f:
            show_find(NULL, console);
            return TRUE;
        }
    }
    if (key == GDK_KEY_Escape && gtk_widget_get_visible(console->search_row)) {
        hide_find(NULL, console);
        return TRUE;
    }
    if ((modifiers & GDK_CONTROL_MASK) &&
        (key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_minus)) {
        zoom(console, key == GDK_KEY_minus ? -0.1 : 0.1);
        return TRUE;
    }
    return FALSE;
}

static GtkWidget *button(const char *icon, const char *label, GCallback callback, Console *console)
{
    GtkWidget *item = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(item, "flat");
    gtk_widget_set_size_request(item, 44, 44);
    gtk_widget_set_tooltip_text(item, label);
    g_signal_connect(item, "clicked", callback, console);
    return item;
}

static void activate(GtkApplication *app, Console *console)
{
    if (console->window) {
        gtk_window_present(console->window);
        return;
    }
    console->window = GTK_WINDOW(gtk_application_window_new(app));
    g_object_add_weak_pointer(G_OBJECT(console->window), (gpointer *) &console->window);
    g_object_set_data(G_OBJECT(console->window), "dsh-console", console);
    console->tabs = GTK_NOTEBOOK(gtk_notebook_new());
    console->entry = dsh_ui_search_new(dsh_text("查找", "Find"));
    g_autofree char *path = g_build_filename(g_get_user_config_dir(), "dsh-console.ini", NULL);
    g_autoptr(GKeyFile) settings = g_key_file_new();
    g_key_file_load_from_file(settings, path, G_KEY_FILE_NONE, NULL);
    double scale = g_key_file_get_double(settings, "terminal", "font-scale", NULL);
    console->scale = scale >= 0.65 && scale <= 2.4 ? scale : 1.0;

    AdwHeaderBar *header = dsh_ui_header_new(dsh_text("终端", "Console"));
    adw_header_bar_set_show_back_button(header, FALSE);
    adw_header_bar_pack_start(header, button("tab-new-symbolic", dsh_text("新建标签页", "New tab"), G_CALLBACK(new_tab), console));
    adw_header_bar_pack_start(header, button("edit-find-symbolic", dsh_text("查找", "Find"), G_CALLBACK(show_find), console));
    gtk_widget_add_css_class(GTK_WIDGET(header), "dsh-toolbar-dark");
    gtk_widget_add_css_class(GTK_WIDGET(console->window), "dsh-console");
    console->search_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(console->search_row, "dsh-console-search");
    gtk_widget_set_visible(console->search_row, FALSE);
    gtk_widget_set_size_request(GTK_WIDGET(console->entry), -1, 44);
    gtk_widget_set_hexpand(GTK_WIDGET(console->entry), TRUE);
    gtk_box_append(GTK_BOX(console->search_row), GTK_WIDGET(console->entry));
    gtk_box_append(GTK_BOX(console->search_row), button("window-close-symbolic", dsh_text("关闭", "Close"),
                                                      G_CALLBACK(hide_find), console));
    g_signal_connect(console->entry, "search-changed", G_CALLBACK(find_text), console);
    g_signal_connect(console->window, "notify::focus-widget", G_CALLBACK(keyboard_focus_changed), console);
    keyboard_focus_changed(console->window, NULL, console);
    g_signal_connect(console->tabs, "switch-page", G_CALLBACK(tab_changed), console);
    gtk_widget_set_vexpand(GTK_WIDGET(console->tabs), TRUE);
    console->initial_tab = append_tab(console);

    GtkBox *layout = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    gtk_box_append(layout, GTK_WIDGET(header));
    gtk_box_append(layout, console->search_row);
    gtk_box_append(layout, GTK_WIDGET(console->tabs));
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(key_pressed), console);
    gtk_widget_add_controller(GTK_WIDGET(console->window), keys);
    gtk_window_set_title(console->window, dsh_text("终端", "Console"));
    gtk_window_set_child(console->window,
        dsh_ui_safe_area_controls_new(
            dsh_ui_safe_area_content_new(dsh_ui_keyboard_content_new(GTK_WIDGET(layout)))));
    gtk_window_fullscreen(console->window);
    g_signal_connect(console->window, "map", G_CALLBACK(schedule_initial_tab), console);
    gtk_window_present(console->window);
}

int main(int argc, char **argv)
{
    Console console = {0};
    g_set_prgname("org.gnome.Console");
    g_autoptr(AdwApplication) app = adw_application_new("org.gnome.Console", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), &console);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
