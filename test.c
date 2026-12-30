#define main coconut_main
#include "coconut.c"
#undef main
static Editor *e;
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

static void respond_for(GtkWindow *parent, const char *label) {
    GListModel *windows = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        g_autoptr(GtkWindow) dialog = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(dialog) != parent) continue;
        GtkWidget *b = find_button(GTK_WIDGET(dialog), label);
        if (!b) continue;
        g_signal_emit_by_name(b, "clicked");
        // Release the transient dialog before the response can destroy its parent.
        g_clear_object(&dialog);
        while (g_main_context_iteration(NULL, FALSE)) {}
        return;
    }
    g_error("Missing dialog action: %s", label);
}

static void respond(const char *label) {
    respond_for(e->window, label);
}

static void shortcut(guint key, gboolean shift) {
    g_assert_true(keys(NULL, key, 0, GDK_CONTROL_MASK | (shift ? GDK_SHIFT_MASK : 0), e));
}

static void pump_events(int milliseconds) {
    gint64 end = g_get_monotonic_time() + milliseconds * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}

static void check_language(const char *filename, const char *id, const char *sample) {
    GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default();
    GtkSourceLanguage *language = gtk_source_language_manager_guess_language(manager, filename, NULL);
    g_assert_nonnull(language);
    g_assert_cmpstr(gtk_source_language_get_id(language), ==, id);
    g_autoptr(GtkSourceBuffer) buffer = gtk_source_buffer_new_with_language(language);
    gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer), sample, -1);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(buffer), &start, &end);
    gtk_source_buffer_ensure_highlight(buffer, &start, &end);
    g_autoptr(GSList) tags = gtk_text_iter_get_tags(&start);
    g_assert_nonnull(tags);
}

static void place(GtkTextBuffer *buffer, int line, int offset) {
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_line_offset(buffer, &iter, line, offset);
    gtk_text_buffer_place_cursor(buffer, &iter);
}

static void assert_text(GtkTextBuffer *buffer, gboolean hidden, const char *expected) {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    g_autofree char *text = gtk_text_buffer_get_text(buffer, &start, &end, hidden);
    g_assert_cmpstr(text, ==, expected);
}

static void assert_cursor(GtkTextBuffer *buffer, int line, int offset) {
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(buffer, &iter, gtk_text_buffer_get_insert(buffer));
    g_assert_cmpint(gtk_text_iter_get_line(&iter), ==, line);
    g_assert_cmpint(gtk_text_iter_get_line_offset(&iter), ==, offset);
}

static void check_markup(void) {
    g_autoptr(GtkTextView) view = GTK_TEXT_VIEW(g_object_ref_sink(gtk_source_view_new()));
    markup_attach(view);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default();
    GtkSourceLanguage *md = gtk_source_language_manager_guess_language(manager, "a.md", NULL);
    g_assert_nonnull(md);
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(buffer), md);
    const char *headings = "# One\nbody\n## Two\ninside\n# Three\nend";
    gtk_text_buffer_set_text(buffer, headings, -1);
    gtk_text_buffer_set_modified(buffer, FALSE);
    place(buffer, 2, 2);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_text(buffer, FALSE, "# One\nbody\n## Two\n# Three\nend");
    place(buffer, 0, 0);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_text(buffer, FALSE, "# One\n# Three\nend");
    assert_text(buffer, TRUE, headings);
    g_assert_false(gtk_text_buffer_get_modified(buffer));
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_text(buffer, FALSE, "# One\nbody\n## Two\n# Three\nend");
    GtkTextIter hidden;
    gtk_text_buffer_get_iter_at_line(buffer, &hidden, 3);
    markup_reveal(buffer, &hidden);
    assert_text(buffer, FALSE, headings);

    place(buffer, 0, 0);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    gtk_text_buffer_insert_at_cursor(buffer, "!", -1);
    assert_text(buffer, FALSE, "!# One\nbody\n## Two\ninside\n# Three\nend");

    gtk_text_buffer_set_text(buffer, "  2. café", -1);
    g_assert_true(markup_key(view, GDK_KEY_Right, GDK_ALT_MASK));
    assert_text(buffer, TRUE, "  2. [ ] café");
    g_assert_true(markup_key(view, GDK_KEY_Right, GDK_ALT_MASK));
    assert_text(buffer, TRUE, "  2. [x] café");
    g_assert_true(markup_key(view, GDK_KEY_Right, GDK_ALT_MASK));
    assert_text(buffer, TRUE, "  2. café");
    g_assert_true(markup_key(view, GDK_KEY_Left, GDK_ALT_MASK));
    assert_text(buffer, TRUE, "  2. [x] café");
    gtk_text_buffer_undo(buffer);
    assert_text(buffer, TRUE, "  2. café");

    const char *table = "| été | b\n| :--- | ---: |\n| a | x |\nend";
    gtk_text_buffer_set_text(buffer, table, -1);
    place(buffer, 0, 2);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_cursor(buffer, 0, 9);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_cursor(buffer, 2, 2);
    g_assert_true(markup_key(view, GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK));
    assert_cursor(buffer, 0, 9);
    g_assert_true(markup_key(view, GDK_KEY_Left, GDK_ALT_MASK));
    assert_text(buffer, TRUE, "| b    | été  |\n| ---: | :--- |\n| x    | a    |\nend");
    assert_cursor(buffer, 0, 2);
    gtk_text_buffer_undo(buffer);
    assert_text(buffer, TRUE, "| été  | b    |\n| :--- | ---: |\n| a    | x    |\nend");

    gtk_text_buffer_set_text(buffer, "```\n| raw | content |\n```", -1);
    place(buffer, 1, 2);
    g_assert_false(markup_key(view, GDK_KEY_Tab, 0));
    gtk_text_buffer_set_text(buffer, "| a\\|b | `x|y` |", -1);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_text(buffer, TRUE, "| a\\|b | `x|y` |\n|      |       |");
    assert_cursor(buffer, 1, 2);

    gtk_text_buffer_set_text(buffer, "A | B\r\n---|---\r\n1 | 2\r\n", -1);
    place(buffer, 0, 0);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_text(buffer, TRUE, "| A   | B   |\r\n| --- | --- |\r\n| 1   | 2   |\r\n");
    gtk_text_buffer_set_text(buffer, "a | b", -1);
    g_assert_false(markup_key(view, GDK_KEY_Tab, 0));
    gtk_text_buffer_set_text(buffer, "| foo", -1);
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_text(buffer, TRUE, "| foo |     |");
    assert_cursor(buffer, 0, 8);

    GtkSourceLanguage *org = gtk_source_language_manager_guess_language(manager, "a.org", NULL);
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(buffer), org);
    gtk_text_buffer_set_text(buffer, "* One\n- task\n* Two", -1);
    place(buffer, 0, 1);
    g_assert_false(markup_key(view, GDK_KEY_Left, GDK_ALT_MASK));
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    assert_text(buffer, FALSE, "* One\n* Two");
    g_assert_true(markup_key(view, GDK_KEY_Tab, 0));
    place(buffer, 1, 3);
    g_assert_true(markup_key(view, GDK_KEY_Left, GDK_ALT_MASK));
    assert_text(buffer, TRUE, "* One\n- [X] task\n* Two");
    gtk_text_buffer_set_text(buffer, "| A | B |\n|---+---|\n| x |", -1);
    place(buffer, 0, 2);
    g_assert_true(markup_key(view, GDK_KEY_Right, GDK_ALT_MASK));
    assert_text(buffer, TRUE, "| B   | A   |\n|-----+-----|\n|     | x   |");
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(buffer), NULL);
    g_assert_false(markup_key(view, GDK_KEY_Tab, 0));
}

static void check_multiple(Editor *editor) {
    open_file(editor, NULL);
    Document *doc = editor->active;
    GtkTextBuffer *buffer = doc->buffer;
    GtkWidget *body = gtk_widget_get_first_child(doc->column);
    GtkWidget *banner = gtk_widget_get_first_child(body);
    g_assert_true(contains_label(banner, "MULTIPLE MODE"));
    g_assert_false(gtk_widget_get_visible(banner));
    gtk_text_buffer_set_text(buffer, "abc\nx\nété\n", -1);
    place(buffer, 2, 2);
    shortcut(GDK_KEY_m, FALSE);
    g_assert_true(gtk_widget_get_visible(banner));
    g_assert_true(keys(NULL, GDK_KEY_Up, 0, 0, editor));
    assert_cursor(buffer, 1, 1);
    g_assert_true(keys(NULL, GDK_KEY_Up, 0, 0, editor));
    assert_cursor(buffer, 0, 2);
    g_assert_false(gtk_text_buffer_get_has_selection(buffer));
    gtk_text_buffer_insert_interactive_at_cursor(buffer, "ç!", -1, TRUE);
    assert_text(buffer, TRUE, "abç!c\nxç!\nétç!é\n");
    g_assert_true(keys(NULL, GDK_KEY_BackSpace, 0, 0, editor));
    assert_text(buffer, TRUE, "abçc\nxç\nétçé\n");
    g_assert_true(keys(NULL, GDK_KEY_Delete, 0, 0, editor));
    assert_text(buffer, TRUE, "abç\nxç\nétç\n");
    gtk_text_buffer_undo(buffer);
    assert_text(buffer, TRUE, "abçc\nxç\nétçé\n");
    g_assert_false(gtk_widget_get_visible(banner));
    gtk_text_buffer_undo(buffer);
    gtk_text_buffer_undo(buffer);
    assert_text(buffer, TRUE, "abc\nx\nété\n");
    place(buffer, 0, 0);
    shortcut(GDK_KEY_m, FALSE);
    g_assert_true(keys(NULL, GDK_KEY_Down, 0, 0, editor));
    g_assert_true(keys(NULL, GDK_KEY_Down, 0, 0, editor));
    g_assert_true(keys(NULL, GDK_KEY_Up, 0, 0, editor));
    g_assert_true(keys(NULL, GDK_KEY_BackSpace, 0, 0, editor));
    gtk_text_buffer_insert_interactive_at_cursor(buffer, "> ", -1, TRUE);
    assert_text(buffer, TRUE, "> abc\n> x\nété\n");
    g_assert_true(keys(NULL, GDK_KEY_Escape, 0, 0, editor));
    gtk_text_buffer_insert_interactive_at_cursor(buffer, "A", -1, TRUE);
    assert_text(buffer, TRUE, "> abc\n> Ax\nété\n");
    shortcut(GDK_KEY_m, FALSE);
    shortcut(GDK_KEY_m, FALSE);
    g_assert_false(gtk_widget_get_visible(banner));
    gtk_text_buffer_set_text(buffer, "# One\nhidden\n# Two", -1);
    GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default();
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(buffer),
        gtk_source_language_manager_guess_language(manager, "a.md", NULL));
    place(buffer, 0, 0);
    g_assert_true(markup_key(GTK_TEXT_VIEW(doc->view), GDK_KEY_Tab, 0));
    shortcut(GDK_KEY_m, FALSE);
    g_assert_true(keys(NULL, GDK_KEY_Down, 0, 0, editor));
    assert_cursor(buffer, 2, 0);
    g_assert_true(keys(NULL, GDK_KEY_End, 0, 0, editor));
    gtk_text_buffer_insert_interactive_at_cursor(buffer, "!", -1, TRUE);
    assert_text(buffer, TRUE, "# One!\nhidden\n# Two!");
    shortcut(GDK_KEY_m, FALSE);
    gtk_text_buffer_set_modified(buffer, FALSE);
    close_doc(doc);
}

static void select_style(Editor *editor, guint field, const char *id) {
    if (field == STYLE_MODE) {
        for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
            if (!g_str_equal(modes[i], id)) continue;
            gtk_toggle_button_set_active(editor->modes[i], TRUE);
            for (guint j = 0; j < G_N_ELEMENTS(modes); j++)
                g_assert_cmpint(gtk_toggle_button_get_active(editor->modes[j]), ==, i == j);
            return;
        }
        g_error("Missing mode %s", id);
    }
    GtkWindow *dialog = theme_preferences(editor);
    GtkStack *stack = GTK_STACK(gtk_widget_get_last_child(gtk_window_get_child(dialog)));
    gtk_stack_set_visible_child_name(stack, style_keys[field]);
    GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(gtk_stack_get_visible_child(stack)));
    GtkWidget *grid = gtk_viewport_get_child(GTK_VIEWPORT(viewport));
    for (GtkWidget *child = gtk_widget_get_first_child(grid); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *card = gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(child));
        GtkWidget *preview = gtk_button_get_child(GTK_BUTTON(card));
        GtkTextView *view = GTK_TEXT_VIEW(gtk_widget_get_first_child(preview));
        GtkSourceBuffer *buffer = GTK_SOURCE_BUFFER(gtk_text_view_get_buffer(view));
        GtkSourceStyleScheme *scheme = gtk_source_buffer_get_style_scheme(buffer);
        if (g_str_equal(gtk_source_style_scheme_get_id(scheme), id)) {
            g_signal_emit_by_name(card, "clicked");
            g_assert_true(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(card)));
            gtk_window_destroy(dialog);
            return;
        }
    }
    g_error("Missing style %s", id);
}

static void assert_style(Document *doc, const char *id) {
    GtkSourceStyleScheme *scheme = gtk_source_buffer_get_style_scheme(GTK_SOURCE_BUFFER(doc->buffer));
    g_assert_cmpstr(gtk_source_style_scheme_get_id(scheme), ==, id);
}

static void check_appearance(GtkApplication *app, Document *first, Document *second) {
    select_style(e, STYLE_MODE, "Light");
    select_style(e, LIGHT_THEME, "solarized-light");
    select_style(e, DARK_THEME, "oblivion");
    assert_style(first, "solarized-light");
    assert_style(second, "solarized-light");
    g_assert_true(g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL));
    Editor *other = new_editor(app);
    g_assert_true(gtk_widget_has_css_class(GTK_WIDGET(other->window), "coconut-light"));
    select_style(e, STYLE_MODE, "Dark");
    g_assert_true(gtk_widget_has_css_class(GTK_WIDGET(other->window), "coconut-dark"));
    g_assert_false(gtk_widget_has_css_class(GTK_WIDGET(other->window), "coconut-light"));
    select_style(e, STYLE_MODE, "Light");
    open_file(other, NULL);
    assert_style(other->active, "solarized-light");
    select_style(other, STYLE_MODE, "Dark");
    assert_style(first, "oblivion");
    assert_style(second, "oblivion");
    assert_style(other->active, "oblivion");
    select_style(e, STYLE_MODE, "Auto");
#if GTK_CHECK_VERSION(4, 20, 0)
    GtkSettings *settings = gtk_settings_get_default();
    g_object_set(settings, "gtk-interface-color-scheme", GTK_INTERFACE_COLOR_SCHEME_LIGHT, NULL);
    assert_style(other->active, "solarized-light");
    g_object_set(settings, "gtk-interface-color-scheme", GTK_INTERFACE_COLOR_SCHEME_DARK, NULL);
    assert_style(second, "oblivion");
    g_assert_true(gtk_widget_has_css_class(GTK_WIDGET(e->window), "coconut-dark"));
    gtk_settings_reset_property(settings, "gtk-interface-color-scheme");
#endif
    gtk_window_destroy(other->window);
}

static GtkWidget *history_widget(GtkWidget *widget, GType type) {
    if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type)) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *result = history_widget(child, type);
        if (result) return result;
    }
    return NULL;
}

static void check_history(GtkApplication *app) {
    g_autofree char *dir = g_dir_make_tmp("coconut-git-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(dir, "nested", "new [1].md", NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_assert_false(history_available(file));
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_set_cwd(launcher, dir);
    g_subprocess_launcher_setenv(launcher, "GIT_CONFIG_GLOBAL", "/dev/null", TRUE);
    g_subprocess_launcher_unsetenv(launcher, "GIT_DIR");
    g_subprocess_launcher_unsetenv(launcher, "GIT_WORK_TREE");
    g_autoptr(GSubprocess) setup = g_subprocess_launcher_spawn(launcher, NULL, "sh", "-ec",
        "git init -q; git config user.name Example; git config user.email test@example.org; "
        "mkdir nested; printf 'été\\n' > original.md; git add original.md; git commit -qm First; "
        "git mv original.md 'nested/new [1].md'; git commit -qm Rename; "
        "echo second > 'nested/new [1].md'; git commit -qam Second; "
        "echo staged > 'nested/new [1].md'; git add nested; echo working > 'nested/new [1].md'", NULL);
    g_assert_true(g_subprocess_wait_check(setup, NULL, NULL));
    g_assert_true(history_available(file));
    e = new_editor(app);
    open_file(e, file);
    GtkTextBuffer *buffer = e->active->buffer;
    gtk_text_buffer_insert_at_cursor(buffer, "draft ", -1);
    GtkWidget *box = panel(e, "History");
    GtkWindow *dialog = GTK_WINDOW(gtk_widget_get_root(box));
    history_show(box, GTK_TEXT_VIEW(e->active->view), file);
    GtkWidget *restore = find_button(box, "Restore this version");
    GtkRange *slider = GTK_RANGE(history_widget(box, GTK_TYPE_SCALE));
    GtkTextView *view = GTK_TEXT_VIEW(history_widget(box, GTK_SOURCE_TYPE_VIEW));
    for (int i = 0; i < 300 && !gtk_widget_get_sensitive(restore); i++) pump_events(10);
    g_assert_true(contains_label(box, "Version 3 of 3"));
    g_assert_true(contains_label(box, "Example · Second"));
    GtkTextBuffer *preview = gtk_text_view_get_buffer(view);
    assert_text(preview, TRUE, "@@ -1 +1 @@\n-été\n+second\n");
    g_signal_emit_by_name(find_button(box, "Preview"), "clicked");
    assert_text(preview, TRUE, "second\n");
    gtk_range_set_value(slider, 2);
    gtk_range_set_value(slider, 1);
    g_assert_false(gtk_widget_get_sensitive(restore));
    for (int i = 0; i < 300 && !gtk_widget_get_sensitive(restore); i++) pump_events(10);
    assert_text(preview, TRUE, "été\n");
    g_signal_emit_by_name(restore, "clicked");
    respond_for(dialog, "Cancel");
    assert_text(buffer, TRUE, "draft working\n");
    g_signal_emit_by_name(restore, "clicked");
    respond_for(dialog, "Restore");
    assert_text(buffer, TRUE, "été\n");
    g_assert_true(gtk_text_buffer_get_modified(buffer));
    gtk_text_buffer_undo(buffer);
    assert_text(buffer, TRUE, "draft working\n");
    gtk_window_destroy(e->window);
    g_autoptr(GSubprocess) check = g_subprocess_launcher_spawn(launcher, NULL, "sh", "-ec",
        "test \"$(cat 'nested/new [1].md')\" = working; "
        "test \"$(git show ':nested/new [1].md')\" = staged; "
        "test \"$(git rev-list --count HEAD)\" = 3", NULL);
    g_assert_true(g_subprocess_wait_check(check, NULL, NULL));
    g_autoptr(GSubprocess) cleanup = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL, "rm", "-rf", "--", dir, NULL);
    g_assert_true(g_subprocess_wait_check(cleanup, NULL, NULL));
}

int main(void) {
    gtk_init();
    init_languages();
    g_assert_null(admin_uri("relative/path"));
    g_autofree char *admin_path = admin_uri("/home/test/a #1%.txt");
    g_assert_cmpstr(admin_path, ==, "admin:///home/test/a%20%231%25.txt");
    g_assert_null(terminal_directory(NULL, FALSE));
    g_autoptr(GFile) host_config = g_file_new_for_path("/run/host/etc/example/config");
    g_autofree char *host_dir = terminal_directory(host_config, TRUE);
    g_assert_cmpstr(host_dir, ==, "/etc/example");
    g_autoptr(GFile) local_config = g_file_new_for_path("/home/demo/a folder #1/config");
    g_autofree char *local_dir = terminal_directory(local_config, FALSE);
    g_assert_cmpstr(local_dir, ==, "/home/demo/a folder #1");
    check_markup();
    check_language("config.kdl", "kdl", "// comment");
    check_language("notes.org", "org", "* Heading");
    check_language("sample.c", "c", "// comment");
    g_autofree char *dir = g_dir_make_tmp("coconut-XXXXXX", NULL);
    g_assert_nonnull(dir);
    state_path = g_build_filename(dir, "settings.ini", NULL);
    state = g_key_file_new();

    g_autoptr(GtkApplication) app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    e = new_editor(app);
    g_assert_false(gtk_widget_get_visible(e->back));
    g_assert_false(wants_new_window(GDK_BUTTON_PRIMARY, 0));
    g_assert_true(wants_new_window(GDK_BUTTON_PRIMARY, GDK_CONTROL_MASK));
    g_assert_true(wants_new_window(GDK_BUTTON_SECONDARY, 0));
    g_autofree char *path = g_build_filename(dir, "sample.md", NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_assert_true(g_file_set_contents(path, "été", -1, NULL));
    g_autoptr(GtkWidget) first_card = g_object_ref_sink(file_card(e, file));
    g_signal_emit_by_name(first_card, "clicked");
    g_assert_cmpuint(g_list_length(gtk_application_get_windows(app)), ==, 1);
    g_assert_nonnull(e->active);
    Document *first = e->active;
    check_multiple(e);
    open_file(e, file);
    g_assert_cmpuint(e->docs->len, ==, 1);
    g_assert_false(gtk_widget_get_visible(first->grip));
    g_assert_false(keys(NULL, GDK_KEY_plus, 0, GDK_CONTROL_MASK, e));
    g_assert_false(keys(NULL, GDK_KEY_minus, 0, GDK_CONTROL_MASK, e));
    GtkMenuButton *title_menu = GTK_MENU_BUTTON(first->title);
    GtkWidget *popup = GTK_WIDGET(gtk_menu_button_get_popover(title_menu));
    pump_events(200);
    gtk_menu_button_popup(title_menu);
    pump_events(150);
    g_assert_true(gtk_widget_get_visible(popup));
    g_assert_true(gtk_widget_get_sensitive(find_button(popup, "Open terminal")));
    GtkWidget *minus = find_button(popup, "− Narrow column");
    GtkWidget *plus = find_button(popup, "+ Widen column");
    g_assert_nonnull(minus);
    g_assert_nonnull(plus);
    g_assert_false(gtk_widget_get_sensitive(minus));
    g_assert_false(gtk_widget_get_sensitive(plus));
    GtkWidget *star = find_button(popup, "☆ Add to favourites");
    g_assert_nonnull(star);
    g_signal_emit_by_name(star, "clicked");
    pump_events(200);
    g_assert_false(gtk_widget_get_visible(popup));
    g_assert_true(g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL));
    g_assert_true(favourite(first));
    g_assert_true(gtk_widget_get_visible(e->notice));
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(e->notice)), ==, "Added to favourites — sample.md");
    g_assert_true(gtk_widget_get_visible(e->back));
    g_assert_cmpstr(gtk_button_get_icon_name(GTK_BUTTON(e->back)), ==, "go-previous-symbolic");
    g_signal_emit_by_name(e->back, "clicked");
    g_assert_false(gtk_widget_get_visible(e->back));
    GtkWidget *recent = gtk_widget_get_last_child(e->dashboard);
    g_assert_true(contains_label(gtk_widget_get_prev_sibling(recent), "sample.md"));
    g_assert_false(contains_label(recent, "sample.md"));
    g_assert_true(contains_label(e->cards->pdata[0], path));
    g_assert_true(contains_label(e->cards->pdata[1], path));
    g_assert_true(contains_label(e->dashboard, "Ctrl+click or right-click to open a file in a new window"));
    pump_events(150);
    g_assert_true(gtk_window_get_focus(e->window) == e->cards->pdata[0]);
    g_assert_true(keys(NULL, GDK_KEY_Down, 0, 0, e));
    g_assert_true(gtk_window_get_focus(e->window) == e->cards->pdata[1]);
    g_assert_true(keys(NULL, GDK_KEY_Up, 0, 0, e));
    g_assert_true(gtk_window_get_focus(e->window) == e->cards->pdata[0]);
    g_assert_true(keys(NULL, GDK_KEY_Return, 0, 0, e));
    g_assert_true(gtk_window_get_focus(e->window) == first->view);
    shortcut(GDK_KEY_d, FALSE);
    g_assert_false(favourite(first));
    g_assert_true(gtk_widget_get_visible(e->notice));
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(e->notice)), ==, "Removed from favourites — sample.md");
    gtk_text_buffer_insert_at_cursor(first->buffer, "# ", -1);
    home(e);
    g_assert_true(contains_label(e->cards->pdata[0], "# été"));
    g_assert_true(contains_label(gtk_widget_get_last_child(e->dashboard), "• sample.md"));
    focus_doc(first);
    save(first);
    g_autofree char *saved = NULL;
    g_assert_true(g_file_get_contents(path, &saved, NULL, NULL));
    g_assert_cmpstr(saved, ==, "# été");
    home(e);
    shortcut(GDK_KEY_Tab, FALSE);
    g_assert_true(gtk_window_get_focus(e->window) == first->view);
    shortcut(GDK_KEY_t, FALSE);
    g_assert_cmpuint(e->docs->len, ==, 2);
    Document *second = e->active;
    toggle_star(first);
    pump_events(200);
    gtk_menu_button_popup(title_menu);
    pump_events(150);
    g_assert_true(e->active == first);
    g_assert_nonnull(find_button(popup, "★ Remove from favourites"));
    g_assert_true(gtk_widget_get_sensitive(find_button(popup, "+ Widen column")));
    g_signal_emit_by_name(find_button(popup, "★ Remove from favourites"), "clicked");
    g_assert_false(favourite(first));
    pump_events(200);
    focus_doc(second);
    check_appearance(app, first, second);
    g_assert_true(gtk_source_map_get_view(GTK_SOURCE_MAP(first->minimap)) == GTK_SOURCE_VIEW(first->view));
    g_assert_true(gtk_source_map_get_view(GTK_SOURCE_MAP(second->minimap)) == GTK_SOURCE_VIEW(second->view));
    g_autoptr(GtkWidget) options = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    setting(e, options, "Minimap", &e->minimap);
    GtkCheckButton *toggle = GTK_CHECK_BUTTON(gtk_widget_get_first_child(options));
    gtk_check_button_set_active(toggle, FALSE);
    g_assert_null(first->minimap);
    g_assert_null(second->minimap);
    g_assert_true(g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL));
    Editor *disabled = new_editor(app);
    open_file(disabled, NULL);
    g_assert_null(disabled->active->minimap);
    gtk_window_destroy(disabled->window);
    gtk_check_button_set_active(toggle, TRUE);
    g_assert_true(GTK_SOURCE_IS_MAP(first->minimap));
    g_assert_true(GTK_SOURCE_IS_MAP(second->minimap));
    GtkWidget *card = g_object_ref_sink(preview(e, second, NULL, TRUE));
    int empty_height, multiline_height;
    gtk_widget_measure(card, GTK_ORIENTATION_VERTICAL, -1, NULL, &empty_height, NULL, NULL);
    g_object_unref(card);
    gtk_text_buffer_set_text(second->buffer, "Été\n2\n3\n4\n5\n6\n7\n8\n9\n10\nété", -1);
    card = g_object_ref_sink(preview(e, second, NULL, TRUE));
    gtk_widget_measure(card, GTK_ORIENTATION_VERTICAL, -1, NULL, &multiline_height, NULL, NULL);
    g_assert_cmpint(multiline_height, ==, empty_height);
    g_assert_true(contains_label(card, "6"));
    g_assert_false(contains_label(card, "7"));
    GtkWidget *sample = gtk_widget_get_first_child(gtk_button_get_child(GTK_BUTTON(card)));
    set_sample(sample, "\n  \nTitle\n\nOne\nTwo\nThree\nFour\nFive\nSix");
    g_assert_true(contains_label(card, "Five"));
    g_assert_false(contains_label(card, "Six"));
    g_object_unref(card);
    g_assert_true(gtk_widget_has_css_class(second->title, "file-title"));
    shortcut(GDK_KEY_f, FALSE);
    gtk_editable_set_text(GTK_EDITABLE(e->query), "été");
    GtkTextIter left, right;
    g_assert_true(gtk_text_buffer_get_selection_bounds(second->buffer, &left, &right));
    g_assert_cmpint(gtk_text_iter_get_line(&left), ==, 0);
    shortcut(GDK_KEY_f, FALSE);
    g_assert_true(gtk_text_buffer_get_selection_bounds(second->buffer, &left, &right));
    g_assert_cmpint(gtk_text_iter_get_line(&left), ==, 10);
    shortcut(GDK_KEY_f, FALSE);
    g_assert_true(e->active == second);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(e->all_columns), TRUE);
    shortcut(GDK_KEY_f, TRUE);
    g_assert_true(e->active == first);
    shortcut(GDK_KEY_f, FALSE);
    g_assert_true(e->active == second);
    gtk_editable_set_text(GTK_EDITABLE(e->query), "missing");
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(e->status)), ==, "No matches");
    g_assert_true(keys(NULL, GDK_KEY_Escape, 0, 0, e));
    g_assert_false(gtk_widget_get_visible(e->search_bar));
    focus_doc(first);
    pump_events(150);
    GtkTextView *map = GTK_TEXT_VIEW(second->minimap);
    GtkTextIter target;
    gtk_text_buffer_get_iter_at_line(second->buffer, &target, 7);
    GdkRectangle location;
    gtk_text_view_get_iter_location(map, &target, &location);
    int x, y;
    gtk_text_view_buffer_to_window_coords(map, GTK_TEXT_WINDOW_WIDGET,
                                          location.x, location.y, &x, &y);
    minimap_pressed(NULL, 1, x, y, second);
    g_assert_true(e->active == second);
    g_assert_true(gtk_window_get_focus(e->window) == second->view);
    g_assert_false(gtk_text_buffer_get_has_selection(second->buffer));
    assert_cursor(second->buffer, 7, 0);
    gtk_text_buffer_set_text(second->buffer, "", 0);
    gtk_text_buffer_set_modified(second->buffer, FALSE);
    second->width = 360;
    layout_columns(e);
    pump_events(150);
    int available = gtk_widget_get_width(e->scroll);
    g_assert_cmpint(gtk_widget_get_width(first->column), ==, 600);
    g_assert_cmpint(gtk_widget_get_width(second->column), ==, MAX(360, available - 600));
    second->width = 0;
    layout_columns(e);
    pump_events(150);
    int right_width = gtk_widget_get_width(second->column);
    g_assert_cmpint(right_width, >=, 600);
    g_assert_cmpint(gtk_widget_get_width(first->column), ==, 600);
    g_assert_cmpint(right_width + 600, ==, gtk_widget_get_width(e->columns));
    shortcut(GDK_KEY_plus, FALSE);
    g_assert_cmpint(second->width, ==, right_width + 80);
    shortcut(GDK_KEY_minus, FALSE);
    g_assert_cmpint(second->width, ==, right_width);
    g_assert_cmpint(first->width, ==, 0);
    shortcut(GDK_KEY_Page_Up, TRUE);
    g_assert_true(e->active == second && e->docs->pdata[0] == second);
    g_assert_true(gtk_widget_get_first_child(e->columns) == second->column);
    g_assert_false(gtk_widget_get_hexpand(second->column));
    g_assert_true(gtk_widget_get_hexpand(first->column));
    g_assert_true(gtk_widget_get_first_child(e->titles) == second->title);
    g_assert_true(gtk_widget_has_css_class(second->title, "current-file"));
    g_assert_false(gtk_widget_has_css_class(first->title, "current-file"));
    shortcut(GDK_KEY_Page_Down, TRUE);
    g_assert_true(e->active == second && e->docs->pdata[1] == second);
    g_assert_true(gtk_widget_get_last_child(e->columns) == second->column);
    pump_events(200);
    GtkWidget *grip = gtk_widget_get_last_child(first->column);
    int gap = gtk_widget_get_width(grip) + gtk_box_get_spacing(GTK_BOX(e->columns));
    g_print("Column gap %d px, preview height %d px\n", gap, multiline_height);
    g_assert_cmpint(gap, <=, 10);
    drag_begin(NULL, 0, 0, second);
    drag_update(NULL, 90, 0, second);
    g_assert_cmpint(second->width, ==, second->drag_width + 90);
    GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(e->scroll));
    int page = gtk_adjustment_get_page_size(adj);
    g_assert_cmpint(page, >, 0);
    resize_column(second, page);
    pump_events(300);
    g_assert_cmpfloat(gtk_adjustment_get_value(adj), >, 0);
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adj) + page,
                                   gtk_adjustment_get_upper(adj), 2);
    double right_edge = gtk_adjustment_get_value(adj);
    g_assert_true(keys(NULL, GDK_KEY_Page_Up, 0, GDK_ALT_MASK, e));
    g_assert_cmpfloat(gtk_adjustment_get_value(adj), <, right_edge);
    g_assert_true(e->active == second);
    g_assert_true(keys(NULL, GDK_KEY_Page_Down, 0, GDK_ALT_MASK, e));
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adj), right_edge, 1);
    g_assert_true(gtk_window_get_focus(e->window) == second->view);
    shortcut(GDK_KEY_Page_Up, FALSE);
    g_assert_true(e->active == first);
    gtk_text_buffer_insert_at_cursor(first->buffer, "unsaved", -1);
    close_doc(first);
    respond("Cancel");
    g_assert_cmpuint(e->docs->len, ==, 2);
    close_doc(first);
    respond("Discard");
    g_assert_cmpuint(e->docs->len, ==, 1);
    g_assert_true(e->active == second);
    pump_events(150);
    g_assert_false(gtk_widget_get_visible(second->grip));
    g_assert_false(keys(NULL, GDK_KEY_Page_Down, 0, GDK_ALT_MASK, e));
    g_assert_cmpint(gtk_widget_get_width(second->column), ==, page);
    g_autofree char *unchanged = NULL;
    g_assert_true(g_file_get_contents(path, &unchanged, NULL, NULL));
    g_assert_cmpstr(unchanged, ==, saved);
    gtk_text_buffer_insert_at_cursor(second->buffer, "draft", -1);
    GtkTextBuffer *original = second->buffer;
    shortcut(GDK_KEY_n, TRUE);
    Editor *other = second->owner;
    g_assert_true(other != e && other->active == second);
    g_assert_null(e->active);
    g_assert_true(gtk_widget_get_root(second->view) == GTK_ROOT(other->window));
    g_assert_true(gtk_widget_get_parent(second->title) == other->titles);
    g_assert_cmpstr(gtk_stack_get_visible_child_name(e->header), ==, "home");
    g_autoptr(GdkContentProvider) provider = column_data(NULL, 0, 0, second);
    GValue column = G_VALUE_INIT;
    g_value_init(&column, GTK_TYPE_WIDGET);
    g_assert_true(gdk_content_provider_get_value(provider, &column, NULL));
    g_assert_false(accept_drop(NULL, &column, 0, 0, other));
    g_assert_true(accept_drop(NULL, &column, 0, 0, e));
    g_value_unset(&column);
    g_clear_object(&provider);
    g_assert_true(e->active == second && second->buffer == original);
    g_assert_true(gtk_text_buffer_get_modified(original));
    g_assert_true(gtk_text_buffer_get_can_undo(original));
    gtk_text_buffer_undo(original);
    g_assert_cmpint(gtk_text_buffer_get_char_count(original), ==, 0);
    gtk_text_buffer_set_modified(original, FALSE);
    GValue payload = G_VALUE_INIT;
    g_value_init(&payload, GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&payload, gdk_file_list_new_from_array(&file, 1));
    g_assert_true(accept_drop(NULL, &payload, 0, 0, other));
    g_assert_true(other->active == lookup(other, file));
    g_assert_true(accept_drop(NULL, &payload, 0, 0, other));
    g_assert_cmpuint(other->docs->len, ==, 1);
    g_value_unset(&payload);
    Document *reused = other->active;
    gtk_text_buffer_insert_at_cursor(reused->buffer, "draft ", -1);
    open_file(other, NULL);
    home(other);
    g_autofree char *uri = g_file_get_uri(file);
    g_autoptr(GFile) same_file = g_file_new_for_uri(uri);
    open_from_editor(e, same_file);
    g_assert_cmpuint(g_list_length(gtk_application_get_windows(app)), ==, 2);
    g_assert_true(other->active == reused);
    g_assert_true(gtk_stack_get_visible_child(other->stack) == other->scroll);
    g_assert_true(gtk_window_get_focus(other->window) == reused->view);
    g_assert_true(gtk_text_buffer_get_modified(reused->buffer));
    assert_text(reused->buffer, TRUE, "draft # été");
    GFile *duplicates[] = {file, same_file};
    opened(app, duplicates, G_N_ELEMENTS(duplicates), NULL);
    g_assert_cmpuint(g_list_length(gtk_application_get_windows(app)), ==, 2);
    g_assert_cmpuint(other->docs->len, ==, 2);
    gtk_window_destroy(other->window);
    shortcut(GDK_KEY_w, FALSE);
    g_assert_null(gtk_application_get_windows(app));
    e = new_editor(app);
    for (int i = 0; i < 100 && !contains_label(e->dashboard, "# été"); i++)
        pump_events(10);
    g_assert_true(contains_label(e->dashboard, "# été"));
    g_assert_false(contains_label(e->dashboard, "New"));
    g_assert_true(keys(NULL, GDK_KEY_F1, 0, 0, e));
    GListModel *windows = gtk_window_get_toplevels();
    gboolean found_help = FALSE;
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        g_autoptr(GtkWindow) help = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(help) != e->window) continue;
        if (!contains_label(GTK_WIDGET(help), "Move column")) continue;
        g_assert_true(contains_label(GTK_WIDGET(help), "Ctrl+D"));
        g_assert_true(contains_label(GTK_WIDGET(help), "Alt+PageUp / Alt+PageDown"));
        found_help = TRUE;
        gtk_window_close(help);
        break;
    }
    g_assert_true(found_help);
    about(e);
    gboolean found_about = FALSE;
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        g_autoptr(GtkWindow) dialog = g_list_model_get_item(windows, i);
        if (!GTK_IS_ABOUT_DIALOG(dialog)) continue;
        g_assert_true(gtk_window_get_transient_for(dialog) == e->window);
        g_assert_cmpstr(gtk_about_dialog_get_version(GTK_ABOUT_DIALOG(dialog)), ==, COCONUT_VERSION);
        found_about = TRUE;
        gtk_window_close(dialog);
        break;
    }
    g_assert_true(found_about);
    opened(app, &file, 1, NULL);
    g_assert_true(e->active && e->active == lookup(e, file));
    g_assert_cmpuint(g_list_length(gtk_application_get_windows(app)), ==, 1);
    home(e);
    g_autofree char *path2 = g_build_filename(dir, "second.md", NULL);
    g_assert_true(g_file_set_contents(path2, "second", -1, NULL));
    g_assert_cmpint(g_chmod(path2, 0444), ==, 0);
    g_autoptr(GFile) file2 = g_file_new_for_path(path2);
    open_from_editor(e, file2);
    g_assert_true(e->active == lookup(e, file2));
    if (g_access(path2, W_OK) != 0) {
        g_assert_true(gtk_widget_get_visible(e->active->read_only));
        g_assert_false(gtk_widget_get_visible(lookup(e, file)->read_only));
    }
    g_assert_cmpint(g_chmod(path2, 0644), ==, 0);
    for (int i = 0; i < 100 && gtk_widget_get_visible(e->active->read_only); i++)
        pump_events(10);
    g_assert_false(gtk_widget_get_visible(e->active->read_only));
    g_assert_cmpuint(e->docs->len, ==, 2);
    close_doc(e->active);
    home(e);
    select_card(e, 1);
    shortcut(GDK_KEY_Return, FALSE);
    Document *separate = find_open_document(app, file2);
    g_assert_nonnull(separate);
    g_assert_true(separate->owner != e);
    g_assert_cmpuint(e->docs->len, ==, 1);
    close_doc(separate);
    g_assert_cmpuint(g_list_length(gtk_application_get_windows(app)), ==, 1);
    g_assert_true(gtk_application_get_windows(app)->data == e->window);
    g_assert_true(keys(NULL, GDK_KEY_Home, 0, GDK_ALT_MASK, e));
    g_assert_true(keys(NULL, GDK_KEY_Right, 0, 0, e));
    g_assert_true(gtk_window_get_focus(e->window) == e->cards->pdata[1]);
    g_assert_true(keys(NULL, GDK_KEY_Left, 0, 0, e));
    g_assert_true(gtk_window_get_focus(e->window) == e->cards->pdata[0]);
    g_assert_true(keys(NULL, GDK_KEY_Right, 0, 0, e));
    g_assert_true(keys(NULL, GDK_KEY_Return, 0, 0, e));
    g_assert_true(e->active == lookup(e, file2));
    g_assert_cmpuint(e->docs->len, ==, 2);
    close_doc(e->active);
    shortcut(GDK_KEY_Tab, FALSE);
    shortcut(GDK_KEY_Tab, FALSE);
    g_assert_cmpuint(e->docs->len, ==, 3);
    g_assert_true(gtk_window_get_focus(e->window) == e->active->view);
    home(e);
    select_card(e, 3);
    shortcut(GDK_KEY_Tab, FALSE);
    separate = find_open_document(app, file2);
    g_assert_nonnull(separate);
    g_assert_true(separate->owner != e);
    close_doc(separate);
    opened(app, &file2, 1, NULL);
    pump_events(350);
    g_assert_true(e->active == lookup(e, file2));
    g_assert_true(gtk_window_get_focus(e->window) == e->active->view);
    GtkAdjustment *horizontal = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(e->scroll));
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(horizontal) +
        gtk_adjustment_get_page_size(horizontal), gtk_adjustment_get_upper(horizontal), 2);
    home(e);
    GtkWidget *overlay = gtk_widget_get_parent(e->cards->pdata[1]);
    GtkWidget *close = gtk_widget_get_last_child(overlay);
    g_assert_true(gtk_widget_has_css_class(close, "close-card"));
    Document *keep = e->active;
    g_signal_emit_by_name(close, "clicked");
    g_assert_cmpuint(e->docs->len, ==, 3);
    g_assert_true(e->active == keep);
    g_assert_cmpstr(gtk_stack_get_visible_child_name(e->stack), ==, "home");
    g_assert_true(gtk_window_get_focus(e->window) == e->cards->pdata[1]);
    shortcut(GDK_KEY_w, FALSE);
    g_assert_cmpuint(e->docs->len, ==, 2);
    shortcut(GDK_KEY_w, FALSE);
    g_assert_cmpuint(e->docs->len, ==, 1);
    g_remove(path2);
    gtk_text_buffer_insert_at_cursor(e->active->buffer, "draft", -1);
    home(e);
    shortcut(GDK_KEY_w, FALSE);
    respond("Cancel");
    g_assert_true(gtk_text_buffer_get_modified(e->active->buffer));
    shortcut(GDK_KEY_w, FALSE);
    respond("Discard");
    g_assert_null(gtk_application_get_windows(app));
    g_remove(path);
    check_history(app);
    g_remove(state_path);
    g_rmdir(dir);
}
