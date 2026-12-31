// A window with a sidebar, for a look at it on a real compositor: none of the usual applications has one.
#include <adwaita.h>
#include <initializer_list>

static GtkWidget* pane(GtkWidget* content) {
    auto* view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), content);
    return view;
}
int main(int argc, char** argv) {
    auto* app = adw_application_new("dev.lumen.Sidebar", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication* a, gpointer) {
        auto* window = adw_application_window_new(a);
        gtk_window_set_default_size(GTK_WINDOW(window), 760, 480);
        auto* list = gtk_list_box_new();
        gtk_widget_add_css_class(list, "navigation-sidebar");
        for (const char* place : {"Home", "Documents", "Downloads", "Music", "Pictures", "Videos"}) {
            auto* label = gtk_label_new(place);
            gtk_label_set_xalign(GTK_LABEL(label), 0);
            gtk_list_box_append(GTK_LIST_BOX(list), label);
        }
        auto* text = gtk_text_view_new();
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(text)), "The page stays solid.", -1);
        auto* split = adw_navigation_split_view_new();
        adw_navigation_split_view_set_sidebar(ADW_NAVIGATION_SPLIT_VIEW(split), adw_navigation_page_new(pane(list), "Places"));
        adw_navigation_split_view_set_content(ADW_NAVIGATION_SPLIT_VIEW(split), adw_navigation_page_new(pane(text), "Page"));
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), split);
        gtk_window_present(GTK_WINDOW(window));
    }), nullptr);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
