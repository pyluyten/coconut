#define main coconut_main
#include "coconut.c"
#undef main
#include <glib/gstdio.h>

static gboolean contains_label(GtkWidget *widget, const char *text) {
    if (GTK_IS_LABEL(widget) && g_str_equal(gtk_label_get_text(GTK_LABEL(widget)), text))
        return TRUE;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child))
        if (contains_label(child, text)) return TRUE;
    return FALSE;
}

static GtkWidget *find_button(GtkWidget *widget, const char *label) {
    if (GTK_IS_BUTTON(widget) && contains_label(widget, label)) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_button(child, label);
        if (found) return found;
    }
    return NULL;
}

static void respond(const char *label) {
    GListModel *windows = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        g_autoptr(GtkWindow) dialog = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(dialog) != window) continue;
        GtkWidget *b = find_button(GTK_WIDGET(dialog), label);
        if (!b) continue;
        g_signal_emit_by_name(b, "clicked");
        while (g_main_context_iteration(NULL, FALSE)) {}
        return;
    }
    g_error("Missing dialog action: %s", label);
}

static void shortcut(guint key, gboolean shift) {
    g_assert_true(keys(NULL, key, 0, GDK_CONTROL_MASK | (shift ? GDK_SHIFT_MASK : 0), NULL));
}

static void pump_events(int milliseconds) {
    gint64 end = g_get_monotonic_time() + milliseconds * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}

int main(void) {
    gtk_init();
    gtk_source_init();
    g_autofree char *dir = g_dir_make_tmp("coconut-XXXXXX", NULL);
    g_assert_nonnull(dir);
    state_path = g_build_filename(dir, "settings.ini", NULL);
    state = g_key_file_new();
    docs = g_ptr_array_new();
    g_autoptr(GtkApplication) app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    activate(app);
    g_assert_false(open_here(GDK_BUTTON_PRIMARY, 0));
    g_assert_true(open_here(GDK_BUTTON_PRIMARY, GDK_CONTROL_MASK));
    g_assert_true(open_here(GDK_BUTTON_SECONDARY, 0));
    g_autofree char *path = g_build_filename(dir, "sample.md", NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_assert_true(g_file_set_contents(path, "été", -1, NULL));
    open_file(file);
    Document *first = active;
    open_file(file);
    g_assert_cmpuint(docs->len, ==, 1);
    file_actions(first);
    respond("☆ Add to favourites");
    g_assert_true(g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL));
    g_assert_true(favourite(first));
    home();
    GtkWidget *recent = gtk_widget_get_last_child(dashboard);
    g_assert_true(contains_label(gtk_widget_get_prev_sibling(recent), "sample.md"));
    g_assert_false(contains_label(recent, "sample.md"));
    focus_doc(first);
    shortcut(GDK_KEY_d, FALSE);
    g_assert_false(favourite(first));
    gtk_text_buffer_insert_at_cursor(first->buffer, "# ", -1);
    home();
    g_assert_true(contains_label(gtk_widget_get_first_child(dashboard), "# été"));
    g_assert_true(contains_label(gtk_widget_get_last_child(dashboard), "• sample.md"));
    focus_doc(first);
    save(first);
    g_autofree char *saved = NULL;
    g_assert_true(g_file_get_contents(path, &saved, NULL, NULL));
    g_assert_cmpstr(saved, ==, "# été");
    home();
    g_assert_false(keys(NULL, GDK_KEY_Tab, 0, GDK_CONTROL_MASK, NULL));
    shortcut(GDK_KEY_t, FALSE);
    g_assert_cmpuint(docs->len, ==, 2);
    Document *second = active;
    GtkWidget *card = g_object_ref_sink(preview(second, NULL, TRUE));
    int empty_height, multiline_height;
    gtk_widget_measure(card, GTK_ORIENTATION_VERTICAL, -1, NULL, &empty_height, NULL, NULL);
    g_object_unref(card);
    gtk_text_buffer_set_text(second->buffer, "Été\n2\n3\n4\n5\n6\n7\n8\n9\n10\nété", -1);
    card = g_object_ref_sink(preview(second, NULL, TRUE));
    gtk_widget_measure(card, GTK_ORIENTATION_VERTICAL, -1, NULL, &multiline_height, NULL, NULL);
    g_assert_cmpint(multiline_height, ==, empty_height);
    g_assert_true(contains_label(card, "6"));
    g_assert_false(contains_label(card, "7"));
    GtkWidget *sample = gtk_widget_get_first_child(gtk_button_get_child(GTK_BUTTON(card)));
    set_sample(sample, "\n  \nTitle\n\nOne\nTwo\nThree\nFour\nFive\nSix");
    g_assert_true(contains_label(card, "Five"));
    g_assert_false(contains_label(card, "Six"));
    g_object_unref(card);
    g_assert_true(gtk_widget_has_css_class(second->title, "flat"));
    shortcut(GDK_KEY_f, FALSE);
    gtk_editable_set_text(GTK_EDITABLE(query), "été");
    GtkTextIter left, right;
    g_assert_true(gtk_text_buffer_get_selection_bounds(second->buffer, &left, &right));
    g_assert_cmpint(gtk_text_iter_get_line(&left), ==, 0);
    shortcut(GDK_KEY_f, FALSE);
    g_assert_true(gtk_text_buffer_get_selection_bounds(second->buffer, &left, &right));
    g_assert_cmpint(gtk_text_iter_get_line(&left), ==, 10);
    shortcut(GDK_KEY_f, FALSE);
    g_assert_true(active == second);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(all_columns), TRUE);
    shortcut(GDK_KEY_f, TRUE);
    g_assert_true(active == first);
    shortcut(GDK_KEY_f, FALSE);
    g_assert_true(active == second);
    gtk_editable_set_text(GTK_EDITABLE(query), "missing");
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(status)), ==, "No matches");
    g_assert_true(keys(NULL, GDK_KEY_Escape, 0, 0, NULL));
    g_assert_false(gtk_widget_get_visible(search_bar));
    gtk_text_buffer_set_text(second->buffer, "", 0);
    gtk_text_buffer_set_modified(second->buffer, FALSE);
    shortcut(GDK_KEY_plus, FALSE);
    g_assert_cmpint(second->width, ==, 680);
    shortcut(GDK_KEY_minus, FALSE);
    g_assert_cmpint(second->width, ==, 600);
    g_assert_cmpint(first->width, ==, 0);
    shortcut(GDK_KEY_Page_Up, TRUE);
    g_assert_true(active == second && docs->pdata[0] == second);
    g_assert_true(gtk_widget_get_first_child(columns) == second->column);
    shortcut(GDK_KEY_Page_Down, TRUE);
    g_assert_true(active == second && docs->pdata[1] == second);
    g_assert_true(gtk_widget_get_last_child(columns) == second->column);
    pump_events(200);
    GtkWidget *grip = gtk_widget_get_last_child(first->column);
    int gap = gtk_widget_get_width(grip) + gtk_box_get_spacing(GTK_BOX(columns));
    g_print("Column gap %d px, preview height %d px\n", gap, multiline_height);
    g_assert_cmpint(gap, <=, 10);
    drag_begin(NULL, 0, 0, second);
    drag_update(NULL, 90, 0, second);
    g_assert_cmpint(second->width, ==, second->drag_width + 90);
    GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll));
    int page = gtk_adjustment_get_page_size(adj);
    g_assert_cmpint(page, >, 0);
    resize_column(second, page);
    pump_events(300);
    g_assert_cmpfloat(gtk_adjustment_get_value(adj), >, 0);
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adj) + page,
                                   gtk_adjustment_get_upper(adj), 2);
    shortcut(GDK_KEY_Page_Up, FALSE);
    g_assert_true(active == first);
    gtk_text_buffer_insert_at_cursor(first->buffer, "unsaved", -1);
    close_doc(first);
    respond("Cancel");
    g_assert_cmpuint(docs->len, ==, 2);
    close_doc(first);
    respond("Discard");
    g_assert_cmpuint(docs->len, ==, 1);
    g_assert_true(active == second);
    g_autofree char *unchanged = NULL;
    g_assert_true(g_file_get_contents(path, &unchanged, NULL, NULL));
    g_assert_cmpstr(unchanged, ==, saved);
    close_doc(active);
    g_assert_null(active);
    for (int i = 0; i < 100 && !contains_label(dashboard, "# été"); i++)
        pump_events(10);
    g_assert_true(contains_label(dashboard, "# été"));
    g_assert_false(contains_label(dashboard, "New"));
    g_assert_true(keys(NULL, GDK_KEY_F1, 0, 0, NULL));
    GListModel *windows = gtk_window_get_toplevels();
    gboolean found_help = FALSE;
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        g_autoptr(GtkWindow) help = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(help) != window) continue;
        if (!contains_label(GTK_WIDGET(help), "Move column")) continue;
        g_assert_true(contains_label(GTK_WIDGET(help), "Ctrl+D"));
        found_help = TRUE;
        gtk_window_close(help);
        break;
    }
    g_assert_true(found_help);
    gtk_window_destroy(window);
    g_remove(path);
    g_remove(state_path);
    g_rmdir(dir);
}
