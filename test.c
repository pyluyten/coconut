#define main coconut_main
#include "coconut.c"
#undef main
#include <glib/gstdio.h>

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
    g_autofree char *path = g_build_filename(dir, "sample.md", NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_assert_true(g_file_set_contents(path, "été", -1, NULL));
    open_file(file);
    Document *first = active;
    open_file(file);
    g_assert_cmpuint(docs->len, ==, 1);
    toggle_star(first);
    g_assert_true(g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL));
    g_assert_true(favourite(first));
    toggle_star(first);
    g_assert_false(favourite(first));
    gtk_text_buffer_insert_at_cursor(first->buffer, "# ", -1);
    save(first);
    g_autofree char *saved = NULL;
    g_assert_true(g_file_get_contents(path, &saved, NULL, NULL));
    g_assert_cmpstr(saved, ==, "# été");
    home();
    keys(NULL, GDK_KEY_Tab, 0, GDK_CONTROL_MASK, NULL);
    g_assert_cmpuint(docs->len, ==, 2);
    keys(NULL, GDK_KEY_Page_Up, 0, GDK_CONTROL_MASK, NULL);
    g_assert_true(active == first);
    close_doc(first);
    close_doc(active);
    g_assert_null(active);
    gtk_window_destroy(window);
    g_remove(path);
    g_remove(state_path);
    g_rmdir(dir);
}
