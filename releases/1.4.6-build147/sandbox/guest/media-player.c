/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui-language.h"
#include <dsh-ui.h>
#include <dsh-media.h>

static void activate(GtkApplication *app, gpointer data G_GNUC_UNUSED) {
    GtkWindow *window = gtk_application_get_active_window(app);
    if (window) {
        gtk_window_present(window);
        return;
    }
    DshMedia *player = dsh_media_video_new("sample", FALSE);
    GtkWidget *content = GTK_WIDGET(player);
    gtk_widget_set_margin_top(content, 16);
    gtk_widget_set_margin_start(content, 16);
    gtk_widget_set_margin_end(content, 16);
    AdwNavigationPage *page = dsh_ui_page_new(dsh_text("播放器", "Player"), dsh_ui_safe_area_bottom_new(content));
    window = GTK_WINDOW(dsh_ui_window_new(app, dsh_ui_navigation_new(page)));
    gtk_window_set_title(window, dsh_text("播放器", "Player"));
    gtk_window_present(window);
    dsh_media_start(player);
}

int main(int argc, char **argv) {
    g_autoptr(AdwApplication) app = adw_application_new("io.dsh.Sandbox.Player", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
