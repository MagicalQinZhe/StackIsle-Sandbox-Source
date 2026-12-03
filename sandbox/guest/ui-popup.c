/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui.h"

G_GNUC_INTERNAL void dsh_ui_install_style(GdkDisplay *display);

enum { MARGIN = 8, GAP = 6, MIN_WIDTH = 184, MAX_WIDTH = 360, MAX_HEIGHT = 360 };
enum { NATIVE_MENU_WIDTH = 236, NATIVE_EDGE_MARGIN = 12, NATIVE_GAP = 2 };

typedef struct {
    GtkOverlay *host;
    GtkWidget *anchor;
    GtkWidget *panel;
    GtkWidget *shield;
    gulong hide_handler;
} PopupHost;

static PopupHost *popup_host(GtkWidget *widget)
{
    for (; widget; widget = gtk_widget_get_parent(widget)) {
        PopupHost *host = g_object_get_data(G_OBJECT(widget), "dsh-popup-host");
        if (host)
            return host;
    }
    return NULL;
}

static void dismiss(PopupHost *host, gboolean restore_focus)
{
    if (!host->panel)
        return;
    g_autoptr(GtkWidget) anchor = g_steal_pointer(&host->anchor);
    GtkWidget *panel = g_steal_pointer(&host->panel);
    GtkWidget *shield = g_steal_pointer(&host->shield);
    g_clear_signal_handler(&host->hide_handler, anchor);
    gtk_overlay_remove_overlay(host->host, shield);
    gtk_overlay_remove_overlay(host->host, panel);
    if (restore_focus && gtk_widget_get_mapped(anchor))
        gtk_widget_grab_focus(anchor);
}

static void free_host(gpointer data)
{
    PopupHost *host = data;
    if (host->anchor) {
        g_clear_signal_handler(&host->hide_handler, host->anchor);
        g_object_unref(host->anchor);
    }
    g_free(host);
}

static void anchor_hidden(GtkWidget *anchor, PopupHost *host)
{
    (void) anchor;
    dismiss(host, FALSE);
}

static void shield_clicked(GtkGestureClick *gesture, int count, double x, double y, PopupHost *host)
{
    (void) count;
    (void) x;
    (void) y;
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    dismiss(host, TRUE);
}

static gboolean on_key(GtkEventControllerKey *keys, guint key, guint code,
                       GdkModifierType modifiers, PopupHost *host)
{
    (void) keys;
    (void) code;
    (void) modifiers;
    if (key != GDK_KEY_Escape || !host->panel)
        return FALSE;
    dismiss(host, TRUE);
    return TRUE;
}

static gboolean position_panel(GtkOverlay *overlay, GtkWidget *child, GdkRectangle *position,
                               PopupHost *host)
{
    if (child != host->panel)
        return FALSE;

    GtkWidget *frame = GTK_WIDGET(overlay);
    int width = gtk_widget_get_width(frame);
    int height = gtk_widget_get_height(frame);
    graphene_rect_t anchor;
    if (width <= MARGIN * 2 || height <= MARGIN * 2 ||
        !gtk_widget_compute_bounds(host->anchor, frame, &anchor))
        return FALSE;

    int natural_width, natural_height;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &natural_width, NULL, NULL);
    int anchor_start = CLAMP((int)anchor.origin.x, 0, width);
    int anchor_end = CLAMP((int)(anchor.origin.x + anchor.size.width), 0, width);
    int anchor_top = CLAMP((int)anchor.origin.y, 0, height);
    int anchor_bottom = CLAMP((int)(anchor.origin.y + anchor.size.height), 0, height);
    int preferred_width = MAX(MAX(natural_width, MIN_WIDTH), anchor_end - anchor_start);
    position->width = MIN(MIN(preferred_width, MAX_WIDTH), width - MARGIN * 2);

    gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, position->width,
                       NULL, &natural_height, NULL, NULL);
    int wanted_height = MIN(MAX_HEIGHT, natural_height);
    int below = MAX(0, height - MARGIN - GAP - anchor_bottom);
    int above = MAX(0, anchor_top - GAP - MARGIN);
    gboolean opens_below = below >= wanted_height || below >= above;
    int available = opens_below ? below : above;
    position->height = MIN(wanted_height, available);
    if (position->height < 1) {
        position->height = MIN(wanted_height, height - MARGIN * 2);
        position->y = MARGIN;
    } else {
        position->y = opens_below ? anchor_bottom + GAP : anchor_top - GAP - position->height;
    }
    gboolean rtl = gtk_widget_get_direction(host->anchor) == GTK_TEXT_DIR_RTL;
    int x = rtl ? anchor_end - position->width : anchor_start;
    if (!rtl && x + position->width > width - MARGIN)
        x = anchor_end - position->width;
    position->x = CLAMP(x, MARGIN, width - MARGIN - position->width);
    return TRUE;
}

/**
 * dsh_ui_popup_host_new:
 * @content: the window's normal content
 *
 * DshUI windows already provide a host. For a custom window, make this
 * widget the window's content before presenting it.
 *
 * Returns: (transfer none): a window-local host for anchored popups
 */
GtkOverlay *dsh_ui_popup_host_new(GtkWidget *content)
{
    GtkOverlay *overlay = GTK_OVERLAY(gtk_overlay_new());
    dsh_ui_install_style(gtk_widget_get_display(GTK_WIDGET(overlay)));
    gtk_overlay_set_child(overlay, content);
    PopupHost *host = g_new0(PopupHost, 1);
    host->host = overlay;
    g_object_set_data_full(G_OBJECT(overlay), "dsh-popup-host", host, free_host);
    g_signal_connect(overlay, "get-child-position", G_CALLBACK(position_panel), host);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), host);
    gtk_widget_add_controller(GTK_WIDGET(overlay), keys);
    return overlay;
}

static GtkScrolledWindow *popup_panel(GtkWidget *content)
{
    GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_widget_add_css_class(GTK_WIDGET(scroll), "dsh-anchored-popup");
    gtk_scrolled_window_set_policy(scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(scroll, TRUE);
    gtk_scrolled_window_set_propagate_natural_height(scroll, TRUE);
    gtk_scrolled_window_set_max_content_height(scroll, MAX_HEIGHT);
    gtk_scrolled_window_set_child(scroll, content);
    return scroll;
}

static gboolean unparent_native_popup(gpointer data)
{
    GtkWidget *popover = data;
    if (gtk_widget_get_parent(popover))
        gtk_widget_unparent(popover);
    return G_SOURCE_REMOVE;
}

static void native_popup_closed(GtkPopover *popover, gpointer unused)
{
    (void) unused;
    /* GTK can still be dispatching the key or button that closed this popup. */
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, unparent_native_popup,
                    g_object_ref(popover), g_object_unref);
}

static void fit_native_panel(GtkPopover *popover, GtkScrolledWindow *panel, GtkWidget *anchor)
{
    GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(anchor));
    graphene_rect_t bounds;
    const graphene_point_t origin = GRAPHENE_POINT_INIT(0, 0);
    graphene_point_t anchor_origin;
    if (!window || !gtk_widget_compute_bounds(anchor, window, &bounds) ||
        !gtk_widget_compute_point(anchor, window, &origin, &anchor_origin))
        return;

    int window_width = gtk_widget_get_width(window);
    int width = window_width - NATIVE_EDGE_MARGIN * 2;
    int height = gtk_widget_get_height(window);
    int above = (int)bounds.origin.y - MARGIN - NATIVE_GAP;
    int below = height - (int)(bounds.origin.y + bounds.size.height) - MARGIN - NATIVE_GAP;
    if (width < 1 || MAX(above, below) < 1)
        return;

    gtk_widget_set_size_request(GTK_WIDGET(panel), MIN(width, NATIVE_MENU_WIDTH), -1);
    gtk_scrolled_window_set_max_content_width(panel, MIN(width, MAX_WIDTH));
    int panel_width;
    gtk_widget_measure(GTK_WIDGET(panel), GTK_ORIENTATION_HORIZONTAL, -1,
                       NULL, &panel_width, NULL, NULL);
    GtkWidget *content = gtk_scrolled_window_get_child(panel);
    int natural_height;
    gtk_widget_measure(content, GTK_ORIENTATION_VERTICAL, panel_width,
                       NULL, &natural_height, NULL, NULL);
    gboolean opens_below = below >= natural_height || below >= above;
    gtk_popover_set_position(popover, opens_below ? GTK_POS_BOTTOM : GTK_POS_TOP);
    /* Anchor the panel's center so the trailing edge gets the intended inset. */
    GdkRectangle point = {
        .x = window_width - NATIVE_EDGE_MARGIN - panel_width / 2 - (int)anchor_origin.x,
        .y = (int)(bounds.origin.y - anchor_origin.y) + (opens_below ? NATIVE_GAP : -NATIVE_GAP),
        .width = 1,
        .height = (int)bounds.size.height,
    };
    gtk_popover_set_pointing_to(popover, &point);
    gtk_scrolled_window_set_max_content_height(panel, opens_below ? below : above);
}

/**
 * dsh_ui_popup_show_native:
 * @anchor: mapped trigger for the popup
 * @content: unparented content to display
 *
 * Presents the standard anchored panel in a native popup surface when an
 * embedded foreign surface would cover a window-local overlay.
 * The caller handles outside presses on its window, including touch events.
 *
 * Returns: (transfer none) (nullable): the displayed native popup
 */
GtkPopover *dsh_ui_popup_show_native(GtkWidget *anchor, GtkWidget *content)
{
    if (!gtk_widget_get_mapped(anchor) || gtk_widget_get_parent(content))
        return NULL;
    dsh_ui_install_style(gtk_widget_get_display(anchor));
    GtkPopover *popover = GTK_POPOVER(gtk_popover_new());
    gtk_widget_add_css_class(GTK_WIDGET(popover), "dsh-native-popup");
    gtk_popover_set_has_arrow(popover, FALSE);
    gtk_popover_set_autohide(popover, FALSE);
    gtk_widget_set_halign(GTK_WIDGET(popover), GTK_ALIGN_CENTER);
    GtkScrolledWindow *panel = popup_panel(content);
    gtk_popover_set_child(popover, GTK_WIDGET(panel));
    gtk_widget_set_parent(GTK_WIDGET(popover), anchor);
    fit_native_panel(popover, panel, anchor);
    g_signal_connect_after(popover, "closed", G_CALLBACK(native_popup_closed), NULL);
    gtk_popover_popup(popover);
    return popover;
}

/**
 * dsh_ui_popup_show:
 * @anchor: a mapped trigger inside the popup host
 * @content: an unparented widget to scroll if the available space is limited
 *
 * The window-local popup closes when the user taps outside or presses
 * Escape. Listen to the returned widget's "unmap" signal to restore a
 * borrowed child or release any application state.
 *
 * Returns: (transfer none) (nullable): the displayed popup
 */
GtkWidget *dsh_ui_popup_show(GtkWidget *anchor, GtkWidget *content)
{
    PopupHost *host = popup_host(anchor);
    if (!host || !gtk_widget_get_mapped(anchor) || gtk_widget_get_parent(content))
        return NULL;

    dismiss(host, FALSE);
    host->anchor = g_object_ref(anchor);
    host->hide_handler = g_signal_connect(anchor, "unmap", G_CALLBACK(anchor_hidden), host);
    host->shield = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkGesture *outside = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(outside), 0);
    g_signal_connect(outside, "pressed", G_CALLBACK(shield_clicked), host);
    gtk_widget_add_controller(host->shield, GTK_EVENT_CONTROLLER(outside));
    gtk_overlay_add_overlay(host->host, host->shield);

    host->panel = GTK_WIDGET(popup_panel(content));
    gtk_overlay_add_overlay(host->host, host->panel);
    gtk_widget_child_focus(host->panel, GTK_DIR_TAB_FORWARD);
    return host->panel;
}

/**
 * dsh_ui_popup_dismiss:
 * @widget: the popup returned by dsh_ui_popup_show() or one of its children
 */
void dsh_ui_popup_dismiss(GtkWidget *widget)
{
    PopupHost *host = popup_host(widget);
    if (host && host->panel &&
        (widget == host->panel || gtk_widget_is_ancestor(widget, host->panel)))
        dismiss(host, TRUE);
}

static void activate_menu(GtkListView *list, guint position, gpointer unused)
{
    (void) position;
    (void) unused;
    dsh_ui_popup_dismiss(GTK_WIDGET(list));
}

/**
 * dsh_ui_popup_menu:
 * @anchor: the menu button or other trigger
 * @options: the action labels in display order
 *
 * Connect to the returned list's "activate" signal for the selected index.
 *
 * Returns: (transfer none) (nullable): the menu's option list
 */
GtkListView *dsh_ui_popup_menu(GtkWidget *anchor, GtkStringList *options)
{
    GtkListView *list = dsh_ui_list_new(options, FALSE);
    if (!dsh_ui_popup_show(anchor, GTK_WIDGET(list))) {
        g_object_unref(g_object_ref_sink(list));
        return NULL;
    }
    g_signal_connect_after(list, "activate", G_CALLBACK(activate_menu), NULL);
    return list;
}

static void update_dropdown_label(GtkSingleSelection *selection, GParamSpec *property, GtkLabel *label)
{
    (void) property;
    gpointer selected = gtk_single_selection_get_selected_item(selection);
    gtk_label_set_text(label, GTK_IS_STRING_OBJECT(selected) ?
        gtk_string_object_get_string(GTK_STRING_OBJECT(selected)) : "—");
}

static void select_dropdown(GtkListView *list, guint position, GtkSingleSelection *selection)
{
    gtk_single_selection_set_selected(selection, position);
    dsh_ui_popup_dismiss(GTK_WIDGET(list));
}

static void open_dropdown(GtkButton *button, GtkSingleSelection *selection)
{
    GListModel *options = gtk_single_selection_get_model(selection);
    if (!GTK_IS_STRING_LIST(options) || !g_list_model_get_n_items(options))
        return;
    GtkListView *list = dsh_ui_list_new(GTK_STRING_LIST(options), FALSE);
    gtk_list_view_set_model(list, GTK_SELECTION_MODEL(selection));
    if (!dsh_ui_popup_show(GTK_WIDGET(button), GTK_WIDGET(list))) {
        g_object_unref(g_object_ref_sink(list));
        return;
    }
    g_signal_connect_object(list, "activate", G_CALLBACK(select_dropdown), selection, 0);
}

/**
 * dsh_ui_dropdown_new:
 * @selection: a single selection backed by a #GtkStringList
 *
 * Read and update the chosen index on @selection. The drop-down shows the
 * current choice and opens its options inside the same window.
 *
 * Returns: (transfer none): a drop-down button
 */
GtkButton *dsh_ui_dropdown_new(GtkSingleSelection *selection)
{
    GtkButton *button = GTK_BUTTON(gtk_button_new());
    gtk_widget_add_css_class(GTK_WIDGET(button), "dsh-dropdown");
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkLabel *label = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(label, 0);
    gtk_widget_set_hexpand(GTK_WIDGET(label), TRUE);
    gtk_box_append(GTK_BOX(content), GTK_WIDGET(label));
    gtk_box_append(GTK_BOX(content), gtk_image_new_from_icon_name("pan-down-symbolic"));
    gtk_button_set_child(button, content);
    g_object_set_data_full(G_OBJECT(button), "dsh-dropdown-selection", g_object_ref(selection), g_object_unref);
    g_signal_connect_object(selection, "notify::selected-item", G_CALLBACK(update_dropdown_label), label, 0);
    g_signal_connect_object(button, "clicked", G_CALLBACK(open_dropdown), selection, 0);
    update_dropdown_label(selection, NULL, label);
    return button;
}
