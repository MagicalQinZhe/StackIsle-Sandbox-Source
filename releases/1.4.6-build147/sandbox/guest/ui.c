// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui.h"
#include <stdio.h>

#define SAFE_AREA_BOTTOM "/run/dsh-user/safe-area-bottom"

enum {
    BOTTOM_ACCESSORY_GAP = 4,
    TOAST_BOTTOM_MARGIN = 24,
};

static void update_bottom_insets(GtkWidget *wrapper)
{
    g_autofree char *values = NULL;
    int left = 0, right = 0, bottom = 0;
    if (g_file_get_contents(SAFE_AREA_BOTTOM, &values, NULL, NULL) &&
        sscanf(values, "%4d %4d %4d", &left, &right, &bottom) < 2)
        left = right = bottom = 0;
    int scale = gtk_widget_get_scale_factor(wrapper);
    int inset = (MAX(0, bottom) + scale - 1) / scale;
    if (g_object_get_data(G_OBJECT(wrapper), "dsh-safe-area-content")) {
        gtk_widget_set_margin_bottom(wrapper, inset);
        return;
    }
    GtkWidget *content = gtk_widget_get_first_child(wrapper);
    int gap = gtk_widget_has_css_class(content, "dsh-floating-tabs")
        ? MAX(TOAST_BOTTOM_MARGIN, inset) : inset + BOTTOM_ACCESSORY_GAP;
    GtkWidget *parent = gtk_widget_get_parent(wrapper);
    while (parent && !g_object_get_data(G_OBJECT(parent), "dsh-safe-area-content"))
        parent = gtk_widget_get_parent(parent);
    gtk_widget_set_margin_bottom(wrapper, MAX(0, gap - (parent ? inset : 0) -
                                              gtk_widget_get_margin_bottom(content)));
    left -= bottom;
    right -= bottom;
    left = (MAX(0, left) + scale - 1) / scale;
    right = (MAX(0, right) + scale - 1) / scale;
    gboolean rtl = gtk_widget_get_direction(wrapper) == GTK_TEXT_DIR_RTL;
    gtk_widget_set_margin_start(wrapper, rtl ? right : left);
    gtk_widget_set_margin_end(wrapper, rtl ? left : right);
}

static void bottom_insets_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                                  GFileMonitorEvent event, GtkWidget *wrapper)
{
    (void) monitor; (void) file; (void) other; (void) event;
    update_bottom_insets(wrapper);
}

static GtkWidget *wrap_safe_area(GtkWidget *content, gboolean insets_content)
{
    GtkWidget *wrapper = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(content, TRUE);
    gtk_box_append(GTK_BOX(wrapper), content);
    g_object_set_data(G_OBJECT(wrapper), "dsh-safe-area-content", GINT_TO_POINTER(insets_content));
    update_bottom_insets(wrapper);
    g_signal_connect_swapped(wrapper, "map", G_CALLBACK(update_bottom_insets), wrapper);
    g_signal_connect_swapped(wrapper, "notify::scale-factor", G_CALLBACK(update_bottom_insets), wrapper);
    g_signal_connect_swapped(wrapper, "direction-changed", G_CALLBACK(update_bottom_insets), wrapper);
    g_autoptr(GFile) file = g_file_new_for_path(SAFE_AREA_BOTTOM);
    GFileMonitor *monitor = g_file_monitor_file(file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (monitor) {
        g_signal_connect_object(monitor, "changed", G_CALLBACK(bottom_insets_changed), wrapper, 0);
        g_object_set_data_full(G_OBJECT(wrapper), "dsh-safe-area-monitor", monitor, g_object_unref);
    }
    return wrapper;
}

/**
 * dsh_ui_safe_area_bottom_new:
 * @content: controls pinned to the bottom of an edge-to-edge window
 *
 * Returns: (transfer none): a wrapper that avoids the host bottom inset and corners
 */
GtkWidget *dsh_ui_safe_area_bottom_new(GtkWidget *content)
{
    return wrap_safe_area(content, FALSE);
}

/**
 * dsh_ui_safe_area_content_new:
 * @content: fullscreen content below the status bar
 *
 * Returns: (transfer none): a wrapper that keeps content above the home gesture area
 */
GtkWidget *dsh_ui_safe_area_content_new(GtkWidget *content)
{
    return wrap_safe_area(content, TRUE);
}

G_GNUC_INTERNAL void dsh_ui_install_style(GdkDisplay *display)
{
    if (g_object_get_data(G_OBJECT(display), "dsh-ui-style"))
        return;
    g_autoptr(GtkCssProvider) provider = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(provider, "/io/dsh/Sandbox/UI/ui.css");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_set_data(G_OBJECT(display), "dsh-ui-style", GINT_TO_POINTER(1));
}

static void update_title(AdwNavigationView *navigation, GParamSpec *property, GtkWindow *window)
{
    (void) property;
    AdwNavigationPage *page = adw_navigation_view_get_visible_page(navigation);
    gtk_window_set_title(window, page ? adw_navigation_page_get_title(page) : NULL);
}

/**
 * dsh_ui_window_new:
 * @application: the owning application
 * @navigation: the application's page stack
 *
 * Returns: (transfer none): the fullscreen window to present
 */
AdwApplicationWindow *dsh_ui_window_new(GtkApplication *application, AdwNavigationView *navigation)
{
    AdwApplicationWindow *window = ADW_APPLICATION_WINDOW(adw_application_window_new(application));
    dsh_ui_install_style(gtk_widget_get_display(GTK_WIDGET(window)));
    gtk_widget_add_css_class(GTK_WIDGET(window), "dsh-ui");
    AdwToastOverlay *overlay = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
    adw_toast_overlay_set_child(overlay, GTK_WIDGET(dsh_ui_popup_host_new(GTK_WIDGET(navigation))));
    adw_application_window_set_content(window, GTK_WIDGET(overlay));
    update_title(navigation, NULL, GTK_WINDOW(window));
    g_signal_connect_object(navigation, "notify::visible-page", G_CALLBACK(update_title), window, 0);
    gtk_window_fullscreen(GTK_WINDOW(window));
    return window;
}

/**
 * dsh_ui_navigation_new:
 * @root: the first page
 *
 * Returns: (transfer none): the page stack
 */
AdwNavigationView *dsh_ui_navigation_new(AdwNavigationPage *root)
{
    AdwNavigationView *navigation = ADW_NAVIGATION_VIEW(adw_navigation_view_new());
    adw_navigation_view_push(navigation, root);
    return navigation;
}

static void close_window(GtkButton *button, gpointer unused)
{
    (void) unused;
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(button));
    if (GTK_IS_WINDOW(root))
        gtk_window_close(GTK_WINDOW(root));
}

/**
 * dsh_ui_header_new:
 * @title: (nullable): a fixed title, or %NULL to follow the navigation page
 *
 * Returns: (transfer none): the system toolbar with a close action
 */
AdwHeaderBar *dsh_ui_header_new(const char *title)
{
    AdwHeaderBar *header = ADW_HEADER_BAR(adw_header_bar_new());
    dsh_ui_install_style(gtk_widget_get_display(GTK_WIDGET(header)));
    gtk_widget_add_css_class(GTK_WIDGET(header), "dsh-toolbar");
    adw_header_bar_set_show_start_title_buttons(header, FALSE);
    adw_header_bar_set_show_end_title_buttons(header, FALSE);
    if (title) {
        GtkWidget *label = gtk_label_new(title);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_add_css_class(label, "title");
        adw_header_bar_set_title_widget(header, label);
    }
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_set_tooltip_text(close, "Close");
    gtk_accessible_update_property(GTK_ACCESSIBLE(close), GTK_ACCESSIBLE_PROPERTY_LABEL, "Close", -1);
    g_signal_connect(close, "clicked", G_CALLBACK(close_window), NULL);
    adw_header_bar_pack_end(header, close);
    return header;
}

/**
 * dsh_ui_page_new:
 * @title: the navigation title
 * @content: the body of the page
 *
 * Returns: (transfer none): the page with a fixed toolbar
 */
AdwNavigationPage *dsh_ui_page_new(const char *title, GtkWidget *content)
{
    return dsh_ui_page_new_with_header(title, content, GTK_WIDGET(dsh_ui_header_new(NULL)));
}

/**
 * dsh_ui_page_new_with_header:
 * @title: the navigation title
 * @content: the body of the page
 * @header: (nullable): an application-supplied fixed top bar, or %NULL for immersive content
 *
 * Returns: (transfer none): the page to push on the navigation stack
 */
AdwNavigationPage *dsh_ui_page_new_with_header(const char *title, GtkWidget *content,
                                              GtkWidget *header)
{
    if (!header)
        return adw_navigation_page_new(content, title);

    AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    adw_toolbar_view_add_top_bar(toolbar, header);
    adw_toolbar_view_set_content(toolbar, content);
    return adw_navigation_page_new(GTK_WIDGET(toolbar), title);
}

static void setup_row(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer shows_disclosure)
{
    (void) factory;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(row), label);
    if (GPOINTER_TO_INT(shows_disclosure)) {
        GtkWidget *icon = gtk_image_new_from_icon_name("go-next-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 20);
        gtk_box_append(GTK_BOX(row), icon);
    }
    gtk_list_item_set_child(item, row);
}

static void bind_row(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer unused)
{
    (void) factory;
    (void) unused;
    GtkWidget *row = gtk_list_item_get_child(item);
    GtkStringObject *text = GTK_STRING_OBJECT(gtk_list_item_get_item(item));
    gtk_label_set_text(GTK_LABEL(gtk_widget_get_first_child(row)), gtk_string_object_get_string(text));
}

/**
 * dsh_ui_list_new:
 * @model: the titles displayed in the list
 * @shows_disclosure: whether rows lead to a detail page
 *
 * Returns: (transfer none): a virtualized single-tap list for a scrolled window
 */
GtkListView *dsh_ui_list_new(GtkStringList *model, gboolean shows_disclosure)
{
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(setup_row), GINT_TO_POINTER(shows_disclosure));
    g_signal_connect(factory, "bind", G_CALLBACK(bind_row), NULL);
    GtkNoSelection *selection = gtk_no_selection_new(g_object_ref(G_LIST_MODEL(model)));
    GtkWidget *list = gtk_list_view_new(GTK_SELECTION_MODEL(selection), factory);
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(list), TRUE);
    gtk_widget_add_css_class(list, "dsh-list");
    return GTK_LIST_VIEW(list);
}

/**
 * dsh_ui_form_new:
 * @title: the section title
 *
 * Returns: (transfer none): a grouped form section
 */
AdwPreferencesGroup *dsh_ui_form_new(const char *title)
{
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(group, title);
    gtk_widget_add_css_class(GTK_WIDGET(group), "dsh-form");
    return group;
}

/**
 * dsh_ui_entry_new:
 * @title: the field label
 * @text: the initial value
 *
 * Returns: (transfer none): an editable form row
 */
AdwEntryRow *dsh_ui_entry_new(const char *title, const char *text)
{
    AdwEntryRow *entry = ADW_ENTRY_ROW(adw_entry_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(entry), title);
    gtk_editable_set_text(GTK_EDITABLE(entry), text);
    return entry;
}

/**
 * dsh_ui_switch_new:
 * @title: the option label
 * @active: the initial setting
 *
 * Returns: (transfer none): a toggle row
 */
AdwSwitchRow *dsh_ui_switch_new(const char *title, gboolean active)
{
    AdwSwitchRow *row = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_switch_row_set_active(row, active);
    return row;
}

/**
 * dsh_ui_primary_button_new:
 * @label: the visible action label
 *
 * Returns: (transfer none): a prominent action button
 */
GtkButton *dsh_ui_primary_button_new(const char *label)
{
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(button, "dsh-primary");
    gtk_widget_add_css_class(button, "suggested-action");
    return GTK_BUTTON(button);
}

/**
 * dsh_ui_tab_bar_new:
 * @stack: app sections with labels and icons
 *
 * Returns: (transfer none): a bottom tab bar for the stack
 */
AdwViewSwitcherBar *dsh_ui_tab_bar_new(AdwViewStack *stack)
{
    AdwViewSwitcherBar *bar = ADW_VIEW_SWITCHER_BAR(adw_view_switcher_bar_new());
    adw_view_switcher_bar_set_stack(bar, stack);
    adw_view_switcher_bar_set_reveal(bar, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(bar), "dsh-tabs");
    return bar;
}

/**
 * dsh_ui_floating_tabs_new:
 * @stack: app sections with labels and icons
 *
 * Returns: (transfer none): a floating-style switcher to place at the bottom of a toolbar view
 */
AdwViewSwitcher *dsh_ui_floating_tabs_new(AdwViewStack *stack)
{
    AdwViewSwitcher *bar = ADW_VIEW_SWITCHER(adw_view_switcher_new());
    dsh_ui_install_style(gtk_widget_get_display(GTK_WIDGET(bar)));
    adw_view_switcher_set_stack(bar, stack);
    adw_view_switcher_set_policy(bar, ADW_VIEW_SWITCHER_POLICY_NARROW);
    gtk_widget_add_css_class(GTK_WIDGET(bar), "dsh-floating-tabs");
    gtk_widget_set_halign(GTK_WIDGET(bar), GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(GTK_WIDGET(bar), 12);
    gtk_widget_set_margin_end(GTK_WIDGET(bar), 12);
    return bar;
}

/**
 * dsh_ui_segmented_new:
 * @label: the accessible name of the control
 * @options: (array zero-terminated=1) (element-type utf8): short labels in display order
 *
 * Returns: (transfer none): a single-choice control with its first option selected
 */
AdwToggleGroup *dsh_ui_segmented_new(const char *label, const char *const *options)
{
    AdwToggleGroup *group = ADW_TOGGLE_GROUP(adw_toggle_group_new());
    gtk_widget_add_css_class(GTK_WIDGET(group), "dsh-segmented");
    gtk_accessible_update_property(GTK_ACCESSIBLE(group), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    adw_toggle_group_set_homogeneous(group, TRUE);
    adw_toggle_group_set_can_shrink(group, TRUE);
    for (const char *const *option = options; *option; option++) {
        AdwToggle *toggle = adw_toggle_new();
        adw_toggle_set_label(toggle, *option);
        adw_toggle_group_add(group, toggle);
    }
    return group;
}

/**
 * dsh_ui_search_new:
 * @placeholder: search hint and accessible name
 *
 * Returns: (transfer none): a search entry with a clear affordance
 */
GtkSearchEntry *dsh_ui_search_new(const char *placeholder)
{
    GtkWidget *entry = gtk_search_entry_new();
    gtk_widget_add_css_class(entry, "dsh-search");
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(entry), placeholder);
    gtk_accessible_update_property(GTK_ACCESSIBLE(entry), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   placeholder, -1);
    return GTK_SEARCH_ENTRY(entry);
}

/**
 * dsh_ui_checkbox_new:
 * @label: the option label
 * @active: the initial checked state
 *
 * Returns: (transfer none): a checkbox for independent selections
 */
GtkCheckButton *dsh_ui_checkbox_new(const char *label, gboolean active)
{
    GtkWidget *button = gtk_check_button_new_with_label(label);
    gtk_widget_add_css_class(button, "dsh-checkbox");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(button), active);
    return GTK_CHECK_BUTTON(button);
}

/**
 * dsh_ui_picker_new:
 * @title: the field label
 * @model: the available options
 *
 * Returns: (transfer none): an inline form row for a single choice
 */
AdwComboRow *dsh_ui_picker_new(const char *title, GtkStringList *model)
{
    AdwComboRow *row = ADW_COMBO_ROW(adw_combo_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_combo_row_set_model(row, G_LIST_MODEL(model));
    return row;
}

/**
 * dsh_ui_slider_new:
 * @label: the accessible name of the control
 * @lower: minimum value
 * @upper: maximum value
 * @step: positive value increment
 *
 * Returns: (transfer none): a horizontal range control
 */
GtkScale *dsh_ui_slider_new(const char *label, double lower, double upper, double step)
{
    g_return_val_if_fail(lower < upper && step > 0, NULL);
    GtkWidget *slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lower, upper, step);
    gtk_widget_add_css_class(slider, "dsh-slider");
    gtk_accessible_update_property(GTK_ACCESSIBLE(slider), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return GTK_SCALE(slider);
}

static void dismiss_sheet(GtkButton *button, AdwDialog *dialog)
{
    (void) button;
    adw_dialog_close(dialog);
}

/**
 * dsh_ui_sheet_new:
 * @title: the sheet title
 * @content: the sheet body
 * @dismiss_label: localized label for the dismiss button
 *
 * Returns: (transfer none): a bottom sheet, to present on a widget in the app window
 */
AdwDialog *dsh_ui_sheet_new(const char *title, GtkWidget *content, const char *dismiss_label)
{
    AdwDialog *dialog = adw_dialog_new();
    adw_dialog_set_title(dialog, title);
    adw_dialog_set_presentation_mode(dialog, ADW_DIALOG_BOTTOM_SHEET);
    AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    dsh_ui_install_style(gtk_widget_get_display(GTK_WIDGET(toolbar)));
    AdwHeaderBar *header = ADW_HEADER_BAR(adw_header_bar_new());
    gtk_widget_add_css_class(GTK_WIDGET(header), "dsh-toolbar");
    adw_header_bar_set_show_start_title_buttons(header, FALSE);
    adw_header_bar_set_show_end_title_buttons(header, FALSE);
    GtkWidget *dismiss = gtk_button_new_with_label(dismiss_label);
    gtk_widget_add_css_class(dismiss, "flat");
    g_signal_connect_object(dismiss, "clicked", G_CALLBACK(dismiss_sheet), dialog, 0);
    adw_header_bar_pack_end(header, dismiss);
    adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(header));
    adw_toolbar_view_set_content(toolbar, content);
    adw_dialog_set_child(dialog, dsh_ui_safe_area_content_new(GTK_WIDGET(toolbar)));
    return dialog;
}

/**
 * dsh_ui_confirmation_new:
 * @title: the question heading
 * @message: the effect of confirmation
 * @action_label: localized label for the confirm button
 * @cancel_label: localized label for the cancel button
 * @destructive: whether confirming is destructive
 *
 * Returns: (transfer none): a dialog with "confirm" and "cancel" responses
 */
AdwAlertDialog *dsh_ui_confirmation_new(const char *title, const char *message,
                                       const char *action_label, const char *cancel_label,
                                       gboolean destructive)
{
    AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(title, message));
    adw_alert_dialog_add_response(dialog, "cancel", cancel_label);
    adw_alert_dialog_add_response(dialog, "confirm", action_label);
    adw_alert_dialog_set_response_appearance(dialog, "confirm",
        destructive ? ADW_RESPONSE_DESTRUCTIVE : ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(dialog, "cancel");
    adw_alert_dialog_set_close_response(dialog, "cancel");
    return dialog;
}

/**
 * dsh_ui_message_new:
 * @title: dialog heading
 * @message: dialog message
 * @dismiss_label: localized label for the dismiss action
 *
 * Returns: (transfer none): a message dialog to present inside the app window
 */
AdwAlertDialog *dsh_ui_message_new(const char *title, const char *message, const char *dismiss_label)
{
    AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(title, message));
    adw_alert_dialog_add_response(dialog, "dismiss", dismiss_label);
    adw_alert_dialog_set_default_response(dialog, "dismiss");
    adw_alert_dialog_set_close_response(dialog, "dismiss");
    return dialog;
}

static void menu_selected(GtkListView *view, guint position, AdwDialog *dialog)
{
    (void) view;
    g_object_set_data(G_OBJECT(dialog), "dsh-menu-selected", GUINT_TO_POINTER(position + 1));
    adw_dialog_close(dialog);
}

/**
 * dsh_ui_menu_new:
 * @title: menu heading
 * @options: the actions in display order
 * @dismiss_label: localized label for cancellation
 *
 * Present the menu on a widget in your #AdwApplicationWindow or #AdwWindow.
 * Read the selected index from the dialog's "closed" signal.
 *
 * Returns: (transfer none): an in-window menu
 */
AdwDialog *dsh_ui_menu_new(const char *title, GtkStringList *options, const char *dismiss_label)
{
    GtkListView *list = dsh_ui_list_new(options, FALSE);
    GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_scrolled_window_set_min_content_height(scroll, 56);
    gtk_scrolled_window_set_max_content_height(scroll, 340);
    gtk_scrolled_window_set_propagate_natural_height(scroll, TRUE);
    gtk_scrolled_window_set_policy(scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(scroll, GTK_WIDGET(list));
    AdwDialog *menu = dsh_ui_sheet_new(title, GTK_WIDGET(scroll), dismiss_label);
    g_signal_connect_object(list, "activate", G_CALLBACK(menu_selected), menu, 0);
    return menu;
}

/**
 * dsh_ui_menu_get_selected:
 * @dialog: a menu created with dsh_ui_menu_new()
 *
 * Returns: the activated option's zero-based index, or -1 on dismissal
 */
int dsh_ui_menu_get_selected(AdwDialog *dialog)
{
    return (int)GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(dialog), "dsh-menu-selected")) - 1;
}

/**
 * dsh_ui_toast_show:
 * @widget: any widget in the application's window
 * @message: brief status text
 *
 * Returns: whether the window provided a toast overlay
 */
gboolean dsh_ui_toast_show(GtkWidget *widget, const char *message)
{
    GtkWidget *overlay = gtk_widget_get_ancestor(widget, ADW_TYPE_TOAST_OVERLAY);
    if (!overlay) {
        GtkRoot *root = gtk_widget_get_root(widget);
        if (ADW_IS_APPLICATION_WINDOW(root))
            overlay = adw_application_window_get_content(ADW_APPLICATION_WINDOW(root));
        else if (ADW_IS_WINDOW(root))
            overlay = adw_window_get_content(ADW_WINDOW(root));
    }
    if (!ADW_IS_TOAST_OVERLAY(overlay))
        return FALSE;
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(overlay), adw_toast_new(message));
    return TRUE;
}
