// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef DSH_UI_H
#define DSH_UI_H

#include <adwaita.h>

G_BEGIN_DECLS

void dsh_ui_reload_language(void);
const char *dsh_ui_localized_text(const char *chinese, const char *english);
gboolean dsh_ui_set_keyboard_accessory(GtkWindow *window, const char *const *keys);
void dsh_ui_keep_focused_input_visible(GtkWindow *window);
void dsh_ui_set_keyboard_overlay(GtkWindow *window, gboolean overlay);

AdwApplicationWindow *dsh_ui_window_new(GtkApplication *application, AdwNavigationView *navigation);
AdwNavigationView *dsh_ui_navigation_new(AdwNavigationPage *root);
AdwHeaderBar *dsh_ui_header_new(const char *title);
AdwNavigationPage *dsh_ui_page_new(const char *title, GtkWidget *content);
AdwNavigationPage *dsh_ui_page_new_with_header(const char *title, GtkWidget *content,
                                               GtkWidget *header);
GtkListView *dsh_ui_list_new(GtkStringList *model, gboolean shows_disclosure);
AdwPreferencesGroup *dsh_ui_form_new(const char *title);
AdwEntryRow *dsh_ui_entry_new(const char *title, const char *text);
AdwSwitchRow *dsh_ui_switch_new(const char *title, gboolean active);
GtkButton *dsh_ui_primary_button_new(const char *label);
AdwViewSwitcherBar *dsh_ui_tab_bar_new(AdwViewStack *stack);
AdwViewSwitcher *dsh_ui_floating_tabs_new(AdwViewStack *stack);
GtkWidget *dsh_ui_safe_area_bottom_new(GtkWidget *content);
GtkWidget *dsh_ui_safe_area_controls_new(GtkWidget *content);
GtkWidget *dsh_ui_keyboard_bottom_new(GtkWidget *content);
GtkWidget *dsh_ui_keyboard_content_new(GtkWidget *content);
GtkWidget *dsh_ui_safe_area_content_new(GtkWidget *content);
AdwToggleGroup *dsh_ui_segmented_new(const char *label, const char *const *options);
GtkSearchEntry *dsh_ui_search_new(const char *placeholder);
GtkCheckButton *dsh_ui_checkbox_new(const char *label, gboolean active);
AdwComboRow *dsh_ui_picker_new(const char *title, GtkStringList *model);
GtkScale *dsh_ui_slider_new(const char *label, double lower, double upper, double step);
AdwDialog *dsh_ui_sheet_new(const char *title, GtkWidget *content, const char *dismiss_label);
AdwAlertDialog *dsh_ui_confirmation_new(const char *title, const char *message,
                                        const char *action_label, const char *cancel_label,
                                        gboolean destructive);

AdwAlertDialog *dsh_ui_message_new(const char *title, const char *message, const char *dismiss_label);
AdwDialog *dsh_ui_menu_new(const char *title, GtkStringList *options, const char *dismiss_label);
int dsh_ui_menu_get_selected(AdwDialog *dialog);
gboolean dsh_ui_toast_show(GtkWidget *widget, const char *message);
AdwDialog *dsh_ui_workspace_picker_new(const char *mode, const char *title, const char *folder,
                                        const char *name, gboolean multiple, GError **error);
char **dsh_ui_workspace_picker_get_paths(AdwDialog *dialog);

GtkOverlay *dsh_ui_popup_host_new(GtkWidget *content);
GtkWidget *dsh_ui_popup_show(GtkWidget *anchor, GtkWidget *content);
GtkPopover *dsh_ui_popup_show_native(GtkWidget *anchor, GtkWidget *content);
void dsh_ui_popup_dismiss(GtkWidget *widget);
GtkListView *dsh_ui_popup_menu(GtkWidget *anchor, GtkStringList *options);
GtkButton *dsh_ui_dropdown_new(GtkSingleSelection *selection);

G_END_DECLS

#endif
