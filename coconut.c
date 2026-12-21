#include <gtksourceview/gtksource.h>

typedef struct {
    GFile *file;
    char *etag;
    int width;
    GtkTextBuffer *buffer;
    GtkWidget *column, *view, *title, *star;
} Document;

static GtkWindow *window;
static GtkStack *stack;
static GtkWidget *dashboard, *columns, *scroll;
static GPtrArray *docs;
static Document *active;
static GKeyFile *state;
static char *state_path;
static gboolean numbers = TRUE, wrap = FALSE;

static void home(void);
static void open_file(GFile *file);
static void save_as(Document *doc);

static GtkWidget *button(const char *label, GCallback callback, gpointer data) {
    GtkWidget *b = gtk_button_new_with_label(label);
    g_signal_connect_swapped(b, "clicked", callback, data);
    return b;
}

static void error_message(const char *message) {
    g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("%s", message);
    gtk_alert_dialog_show(alert, window);
}

static void persist(void) {
    g_autoptr(GError) error = NULL;
    if (!g_key_file_save_to_file(state, state_path, &error))
        error_message(error->message);
}

static gboolean favourite(Document *doc) {
    if (!doc->file) return FALSE;
    g_autofree char *uri = g_file_get_uri(doc->file);
    g_auto(GStrv) items = g_key_file_get_string_list(state, "Files", "Favourites", NULL, NULL);
    return items && g_strv_contains((const char *const *)items, uri);
}

static void remember(Document *doc, const char *key, gboolean add) {
    g_autofree char *uri = g_file_get_uri(doc->file);
    g_auto(GStrv) old = g_key_file_get_string_list(state, "Files", key, NULL, NULL);
    g_autoptr(GPtrArray) items = g_ptr_array_new();
    if (add) g_ptr_array_add(items, uri);
    for (int i = 0; old && old[i]; i++) {
        if (g_str_equal(key, "Recent") && items->len >= 20) break;
        if (!g_str_equal(old[i], uri)) g_ptr_array_add(items, old[i]);
    }
    g_ptr_array_add(items, NULL);
    g_key_file_set_string_list(state, "Files", key,
                               (const char *const *)items->pdata, items->len - 1);
    persist();
}

static char *name_of(Document *doc) {
    return doc->file ? g_file_get_basename(doc->file) : g_strdup("Untitled");
}

static void title(Document *doc) {
    g_autofree char *name = name_of(doc);
    g_autofree char *label = g_strconcat(gtk_text_buffer_get_modified(doc->buffer) ? "• " : "", name, NULL);
    gtk_label_set_text(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(doc->title))), label);
}

static void identify(Document *doc) {
    g_autofree char *path = doc->file ? g_file_get_parse_name(doc->file) : NULL;
    GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default();
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(doc->buffer),
        path ? gtk_source_language_manager_guess_language(manager, path, NULL) : NULL);
    gtk_widget_set_tooltip_text(doc->title, path);
    gtk_widget_set_sensitive(doc->star, doc->file != NULL);
    gtk_button_set_label(GTK_BUTTON(doc->star), favourite(doc) ? "★" : "☆");
    title(doc);
    if (doc->file) remember(doc, "Recent", TRUE);
}

static void toggle_star(Document *doc) {
    remember(doc, "Favourites", !favourite(doc));
    gtk_button_set_label(GTK_BUTTON(doc->star), favourite(doc) ? "★" : "☆");
}

static Document *lookup(GFile *file) {
    for (guint i = 0; i < docs->len; i++) {
        Document *doc = docs->pdata[i];
        if (doc->file && g_file_equal(doc->file, file)) return doc;
    }
    return NULL;
}

static void write_file(Document *doc, GFile *file) {
    Document *existing = lookup(file);
    if (existing && existing != doc) {
        error_message("This file is open in another column.");
        return;
    }
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(doc->buffer, &start, &end);
    g_autofree char *text = gtk_text_buffer_get_text(doc->buffer, &start, &end, TRUE);
    g_autoptr(GError) error = NULL;
    char *etag = NULL;
    if (!g_file_replace_contents(file, text, strlen(text), existing ? doc->etag : NULL,
                                 FALSE, G_FILE_CREATE_NONE, &etag, NULL, &error)) {
        error_message(error->message);
        return;
    }
    g_set_object(&doc->file, file);
    g_free(doc->etag);
    doc->etag = etag;
    gtk_text_buffer_set_modified(doc->buffer, FALSE);
    identify(doc);
}

static void save(Document *doc) {
    if (doc->file) write_file(doc, doc->file);
    else save_as(doc);
}

static void chosen(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GError) error = NULL;
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    g_autoptr(GFile) file = data ? gtk_file_dialog_save_finish(dialog, result, &error)
                                : gtk_file_dialog_open_finish(dialog, result, &error);
    if (file) {
        if (data) write_file(data, file);
        else open_file(file);
    } else if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        error_message(error->message);
}

static void save_as(Document *doc) {
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    if (doc->file) gtk_file_dialog_set_initial_file(dialog, doc->file);
    gtk_file_dialog_save(dialog, window, NULL, chosen, doc);
}

static void choose_file(void) {
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_open(dialog, window, NULL, chosen, NULL);
}

static void open_with(Document *doc) {
    if (!doc->file) return save_as(doc);
    g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(doc->file);
    gtk_file_launcher_set_always_ask(launcher, TRUE);
    gtk_file_launcher_launch(launcher, window, NULL, NULL, NULL);
}

static void focus_doc(Document *doc) {
    active = doc;
    gtk_stack_set_visible_child(stack, scroll);
    gtk_widget_grab_focus(doc->view);
}

static void configure(Document *doc) {
    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(doc->view), numbers);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(doc->view), wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
    gboolean fill = docs->len == 1 && !doc->width;
    gtk_widget_set_hexpand(doc->column, fill);
    gtk_widget_set_size_request(doc->column, fill ? -1 : (doc->width ? doc->width : 600), -1);
}

static void resize_column(Document *doc, int delta) {
    int width = doc->width;
    if (!width && docs->len == 1) width = gtk_widget_get_width(doc->column);
    doc->width = CLAMP((width ? width : 600) + delta, 360, 3000);
    configure(doc);
    focus_doc(doc);
}

static void narrow(Document *doc) { resize_column(doc, -80); }
static void widen(Document *doc) { resize_column(doc, 80); }

static void remove_doc(Document *doc) {
    guint index;
    if (!g_ptr_array_find(docs, doc, &index)) return;
    Document *next = active == doc ? NULL : active;
    g_ptr_array_remove_index(docs, index);
    gtk_box_remove(GTK_BOX(columns), doc->column);
    g_clear_object(&doc->file);
    g_free(doc->etag);
    g_free(doc);
    active = NULL;
    if (!docs->len) return home();
    configure(docs->pdata[0]);
    focus_doc(next ? next : docs->pdata[MIN(index, docs->len - 1)]);
}

static void discard_response(GObject *source, GAsyncResult *result, gpointer data) {
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1)
        remove_doc(data);
}

static void close_doc(Document *doc) {
    if (!gtk_text_buffer_get_modified(doc->buffer)) return remove_doc(doc);
    g_autofree char *name = name_of(doc);
    g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("Discard changes to “%s”?", name);
    const char *choices[] = {"Cancel", "Discard", NULL};
    gtk_alert_dialog_set_buttons(alert, choices);
    gtk_alert_dialog_set_cancel_button(alert, 0);
    gtk_alert_dialog_set_default_button(alert, 0);
    gtk_alert_dialog_choose(alert, window, NULL, discard_response, doc);
}

static void file_response(GObject *source, GAsyncResult *result, gpointer data) {
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL);
    if (!g_ptr_array_find(docs, data, NULL)) return;
    if (choice == 1) save(data);
    if (choice == 2) save_as(data);
    if (choice == 3) open_with(data);
}

static void file_actions(Document *doc) {
    focus_doc(doc);
    g_autofree char *name = name_of(doc);
    g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("%s", name);
    const char *choices[] = {"Cancel", "Save", "Save As…", doc->file ? "Open With…" : NULL, NULL};
    gtk_alert_dialog_set_buttons(alert, choices);
    gtk_alert_dialog_set_cancel_button(alert, 0);
    gtk_alert_dialog_choose(alert, window, NULL, file_response, doc);
}

static GtkWidget *menu(GtkWidget *contents) {
    GtkWidget *b = gtk_menu_button_new();
    GtkWidget *popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(popover), contents);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(b), popover);
    return b;
}

static void entered(Document *doc) {
    active = doc;
}

static void open_file(GFile *file) {
    Document *existing = file ? lookup(file) : NULL;
    if (existing) return focus_doc(existing);
    g_autofree char *text = NULL;
    char *etag = NULL;
    gsize length = 0;
    g_autoptr(GError) error = NULL;
    if (file && !g_file_load_contents(file, NULL, &text, &length, &etag, &error))
        return error_message(error->message);
    if (file && (length > G_MAXINT || !g_utf8_validate(text, length, NULL))) {
        g_free(etag);
        return error_message("Only UTF-8 text files are supported.");
    }

    Document *doc = g_new0(Document, 1);
    g_ptr_array_add(docs, doc);
    doc->file = file ? g_object_ref(file) : NULL;
    doc->etag = etag;
    doc->column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_hexpand(doc->column, TRUE);
    gtk_box_append(GTK_BOX(columns), doc->column);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(doc->column), bar);
    doc->title = button("", G_CALLBACK(file_actions), doc);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_button_set_child(GTK_BUTTON(doc->title), label);
    gtk_box_append(GTK_BOX(bar), doc->title);
    GtkWidget *space = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(space, TRUE);
    gtk_box_append(GTK_BOX(bar), space);
    GtkWidget *minus = button("−", G_CALLBACK(narrow), doc);
    GtkWidget *plus = button("+", G_CALLBACK(widen), doc);
    gtk_widget_set_tooltip_text(minus, "Narrow column (Ctrl+−)");
    gtk_widget_set_tooltip_text(plus, "Widen column (Ctrl++)");
    gtk_box_append(GTK_BOX(bar), minus);
    gtk_box_append(GTK_BOX(bar), plus);
    doc->star = button("☆", G_CALLBACK(toggle_star), doc);
    gtk_box_append(GTK_BOX(bar), doc->star);
    gtk_box_append(GTK_BOX(bar), button("×", G_CALLBACK(close_doc), doc));

    GtkWidget *pane = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(pane, TRUE);
    gtk_box_append(GTK_BOX(doc->column), pane);
    doc->view = gtk_source_view_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pane), doc->view);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(doc->view), TRUE);
    gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(doc->view), TRUE);
    doc->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(doc->view));
    gtk_source_buffer_set_implicit_trailing_newline(GTK_SOURCE_BUFFER(doc->buffer), FALSE);
    gtk_text_buffer_set_text(doc->buffer, text ? text : "", length);
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(doc->buffer, &start);
    gtk_text_buffer_place_cursor(doc->buffer, &start);
    gtk_text_buffer_set_modified(doc->buffer, FALSE);
    g_signal_connect_swapped(doc->buffer, "modified-changed", G_CALLBACK(title), doc);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect_swapped(focus, "enter", G_CALLBACK(entered), doc);
    gtk_widget_add_controller(doc->view, focus);
    identify(doc);
    configure(docs->pdata[0]);
    configure(doc);
    focus_doc(doc);
}

static GtkWidget *section(GtkWidget *row, const char *label) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *heading = gtk_label_new(label);
    gtk_widget_add_css_class(heading, "title-2");
    gtk_box_append(GTK_BOX(box), heading);
    gtk_box_append(GTK_BOX(row), box);
    return box;
}

static GtkWidget *preview(Document *doc) {
    GtkTextIter start, end;
    gtk_text_buffer_get_start_iter(doc->buffer, &start);
    end = start;
    gtk_text_iter_forward_chars(&end, 320);
    g_autofree char *sample = gtk_text_buffer_get_text(doc->buffer, &start, &end, FALSE);
    g_autofree char *name = name_of(doc);
    g_autofree char *caption = g_strconcat(gtk_text_buffer_get_modified(doc->buffer) ? "• " : "", name, NULL);
    GtkWidget *b = button("", G_CALLBACK(focus_doc), doc);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_button_set_child(GTK_BUTTON(b), box);
    GtkWidget *snippet = gtk_label_new(*sample ? sample : "Empty document");
    gtk_widget_add_css_class(snippet, "monospace");
    gtk_widget_add_css_class(snippet, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(snippet), 0);
    gtk_label_set_yalign(GTK_LABEL(snippet), 0);
    gtk_label_set_wrap(GTK_LABEL(snippet), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(snippet), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_lines(GTK_LABEL(snippet), 4);
    gtk_label_set_max_width_chars(GTK_LABEL(snippet), 24);
    gtk_label_set_ellipsize(GTK_LABEL(snippet), PANGO_ELLIPSIZE_END);
    gtk_widget_set_size_request(snippet, 180, 80);
    gtk_box_append(GTK_BOX(box), snippet);
    GtkWidget *heading = gtk_label_new(caption);
    gtk_label_set_ellipsize(GTK_LABEL(heading), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(box), heading);
    if (doc->file) {
        g_autofree char *path = g_file_get_parse_name(doc->file);
        gtk_widget_set_tooltip_text(b, path);
    }
    return b;
}

static void home(void) {
    while (gtk_widget_get_first_child(dashboard))
        gtk_box_remove(GTK_BOX(dashboard), gtk_widget_get_first_child(dashboard));
    if (docs->len) {
        GtkWidget *opened = section(dashboard, "Opened");
        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_box_append(GTK_BOX(opened), flow);
        for (guint i = 0; i < docs->len; i++) {
            Document *doc = docs->pdata[i];
            gtk_flow_box_append(GTK_FLOW_BOX(flow), preview(doc));
        }
    }
    GtkWidget *files = section(dashboard, "File");
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(files), row);
    gtk_box_append(GTK_BOX(row), button("New", G_CALLBACK(open_file), NULL));
    gtk_box_append(GTK_BOX(row), button("Open…", G_CALLBACK(choose_file), NULL));

    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    const char *keys[] = {"Favourites", "Recent"};
    for (int k = 0; k < 2; k++) {
        GtkWidget *box = section(dashboard, keys[k]);
        g_auto(GStrv) items = g_key_file_get_string_list(state, "Files", keys[k], NULL, NULL);
        guint count = 0;
        for (int i = 0; items && items[i]; i++) {
            if (!g_hash_table_add(seen, g_strdup(items[i]))) continue;
            count++;
            GFile *file = g_file_new_for_uri(items[i]);
            g_autofree char *name = g_file_get_basename(file);
            g_autofree char *path = g_file_get_parse_name(file);
            GtkWidget *b = button(name, G_CALLBACK(open_file), file);
            g_object_set_data_full(G_OBJECT(b), "file", file, g_object_unref);
            gtk_widget_set_tooltip_text(b, path);
            gtk_box_append(GTK_BOX(box), b);
        }
        if (!count) gtk_box_append(GTK_BOX(box), gtk_label_new("—"));
    }
    gtk_stack_set_visible_child_name(stack, "home");
}

static void settings_changed(GtkCheckButton *b, gboolean *setting) {
    *setting = gtk_check_button_get_active(b);
    for (guint i = 0; i < docs->len; i++) configure(docs->pdata[i]);
    g_key_file_set_boolean(state, "Editor", gtk_check_button_get_label(b), *setting);
    persist();
}

static void setting(GtkWidget *box, const char *label, gboolean *value) {
    GtkWidget *b = gtk_check_button_new_with_label(label);
    if (g_key_file_has_key(state, "Editor", label, NULL))
        *value = g_key_file_get_boolean(state, "Editor", label, NULL);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(b), *value);
    g_signal_connect(b, "toggled", G_CALLBACK(settings_changed), value);
    gtk_box_append(GTK_BOX(box), b);
}

static gboolean keys(GtkEventControllerKey *controller, guint key, guint code,
                     GdkModifierType mods, gpointer data) {
    if (!(mods & GDK_CONTROL_MASK) || (mods & GDK_ALT_MASK)) return FALSE;
    gboolean editing = gtk_stack_get_visible_child(stack) == scroll && active;
    switch (gdk_keyval_to_lower(key)) {
    case GDK_KEY_o: choose_file(); break;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
        if (!editing) return FALSE;
        widen(active);
        break;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
        if (!editing) return FALSE;
        narrow(active);
        break;
    case GDK_KEY_t:
    case GDK_KEY_n: open_file(NULL); break;
    case GDK_KEY_s:
        if (!editing) return FALSE;
        if (mods & GDK_SHIFT_MASK) save_as(active);
        else save(active);
        break;
    case GDK_KEY_w:
        if (!editing) return FALSE;
        close_doc(active);
        break;
    case GDK_KEY_Page_Up:
    case GDK_KEY_Page_Down: {
        guint index;
        if (!active || !g_ptr_array_find(docs, active, &index)) return FALSE;
        guint delta = key == GDK_KEY_Page_Up ? docs->len - 1 : 1;
        guint target = (index + delta) % docs->len;
        if (mods & GDK_SHIFT_MASK) {
            if (!editing) return FALSE;
            Document *moving = g_ptr_array_remove_index(docs, index);
            g_ptr_array_insert(docs, target, moving);
            Document *before = target ? docs->pdata[target - 1] : NULL;
            gtk_box_reorder_child_after(GTK_BOX(columns), moving->column,
                                        before ? before->column : NULL);
        }
        focus_doc(docs->pdata[target]);
        break;
    }
    default: return FALSE;
    }
    return TRUE;
}

static void confirm_exit(GObject *source, GAsyncResult *result, gpointer data) {
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1)
        gtk_window_destroy(window);
}

static gboolean close_window(GtkWindow *w, gpointer data) {
    for (guint i = 0; i < docs->len; i++) {
        Document *doc = docs->pdata[i];
        if (!gtk_text_buffer_get_modified(doc->buffer)) continue;
        focus_doc(doc);
        g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("Discard all unsaved changes?");
        const char *choices[] = {"Cancel", "Discard all", NULL};
        gtk_alert_dialog_set_buttons(alert, choices);
        gtk_alert_dialog_set_cancel_button(alert, 0);
        gtk_alert_dialog_set_default_button(alert, 0);
        gtk_alert_dialog_choose(alert, window, NULL, confirm_exit, NULL);
        return TRUE;
    }
    return FALSE;
}

static void activate(GtkApplication *app) {
    if (window) return gtk_window_present(window);
    window = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(window, "Coconut");
    gtk_window_set_default_size(window, 1280, 720);
    GtkWidget *bar = gtk_header_bar_new();
    gtk_window_set_titlebar(window, bar);
    GtkWidget *back = button("Dashboard", G_CALLBACK(home), NULL);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(bar), back);
    GtkWidget *options = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    setting(options, "Line numbers", &numbers);
    setting(options, "Wrap lines", &wrap);
    GtkWidget *settings = menu(options);
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(settings), "open-menu-symbolic");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(bar), settings);

    stack = GTK_STACK(gtk_stack_new());
    gtk_window_set_child(window, GTK_WIDGET(stack));
    GtkWidget *page = gtk_scrolled_window_new();
    dashboard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 32);
    gtk_widget_set_margin_top(dashboard, 24);
    gtk_widget_set_margin_start(dashboard, 24);
    gtk_widget_set_margin_end(dashboard, 24);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page), dashboard);
    gtk_stack_add_named(stack, page, "home");
    scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    columns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), columns);
    gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll))), TRUE);
    gtk_stack_add_named(stack, scroll, "editor");
    GtkEventController *keyboard = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keyboard, GTK_PHASE_CAPTURE);
    g_signal_connect(keyboard, "key-pressed", G_CALLBACK(keys), NULL);
    gtk_widget_add_controller(GTK_WIDGET(window), keyboard);
    g_signal_connect(window, "close-request", G_CALLBACK(close_window), NULL);
    home();
    gtk_window_present(window);
}

static void opened(GtkApplication *app, GFile **files, int count, const char *hint) {
    activate(app);
    for (int i = 0; i < count; i++) open_file(files[i]);
}

int main(int argc, char **argv) {
    gtk_source_init();
    docs = g_ptr_array_new();
    state = g_key_file_new();
    g_autofree char *dir = g_build_filename(g_get_user_config_dir(), "coconut", NULL);
    g_mkdir_with_parents(dir, 0700);
    state_path = g_build_filename(dir, "settings.ini", NULL);
    g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL);
    g_autoptr(GtkApplication) app = gtk_application_new("io.github.luyten.Coconut", G_APPLICATION_HANDLES_OPEN);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(opened), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
