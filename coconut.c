#include <gtksourceview/gtksource.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

typedef struct {
    GFile *file;
    char *etag;
    int width, drag_width;
    GtkTextBuffer *buffer;
    GtkWidget *column, *view, *title;
} Document;

static GtkWindow *window;
static GtkStack *stack;
static GtkWidget *dashboard, *columns, *scroll;
static GPtrArray *docs;
static Document *active;
static GtkWidget *search_bar, *query, *all_columns, *status;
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

// Each window has its own process. Serialize read-modify-write operations
// on the shared settings directory, since saving replaces the file itself.
static int lock_state(void) {
    g_autofree char *dir = g_path_get_dirname(state_path);
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0 || flock(fd, LOCK_EX) < 0) {
        error_message(g_strerror(errno));
        if (fd >= 0) close(fd);
        return -1;
    }
    g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL);
    return fd;
}

static void persist(int fd) {
    g_autoptr(GError) error = NULL;
    gboolean saved = g_key_file_save_to_file(state, state_path, &error);
    close(fd);
    if (!saved) error_message(error->message);
}

static gboolean favourite(Document *doc) {
    if (!doc->file) return FALSE;
    g_autofree char *uri = g_file_get_uri(doc->file);
    g_auto(GStrv) items = g_key_file_get_string_list(state, "Files", "Favourites", NULL, NULL);
    return items && g_strv_contains((const char *const *)items, uri);
}

static void remember(Document *doc, const char *key) {
    int fd = lock_state();
    if (fd < 0) return;
    gboolean add = g_str_equal(key, "Recent") || !favourite(doc);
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
    persist(fd);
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
    title(doc);
    if (doc->file) remember(doc, "Recent");
}

static void toggle_star(Document *doc) {
    if (doc->file) remember(doc, "Favourites");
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

static void open_window(GFile *file) {
    g_autofree char *uri = g_file_get_uri(file);
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) child = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &error,
        "/proc/self/exe", "--new-window", uri, NULL);
    if (!child) error_message(error->message);
}

static void chosen(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GError) error = NULL;
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    g_autoptr(GFile) file = data ? gtk_file_dialog_save_finish(dialog, result, &error)
                                : gtk_file_dialog_open_finish(dialog, result, &error);
    if (file) {
        if (data) write_file(data, file);
        else open_window(file);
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

static void folder_opened(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GError) error = NULL;
    if (!gtk_file_launcher_open_containing_folder_finish(GTK_FILE_LAUNCHER(source), result, &error))
        error_message(error->message);
}

static void show_folder(Document *doc) {
    g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(doc->file);
    gtk_file_launcher_open_containing_folder(launcher, window, NULL, folder_opened, NULL);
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

// The new column allocation is available on the frame after the resize.
static gboolean follow_edge(GtkWidget *column, GdkFrameClock *clock, gpointer data) {
    if (!active || active->column != column) return G_SOURCE_REMOVE;
    if (gtk_widget_get_width(column) < active->width && !data) {
        gtk_widget_add_tick_callback(column, follow_edge, GINT_TO_POINTER(1), NULL);
        return G_SOURCE_REMOVE;
    }
    graphene_rect_t bounds;
    if (gtk_widget_compute_bounds(column, columns, &bounds)) {
        GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll));
        double right = bounds.origin.x + bounds.size.width;
        gtk_adjustment_clamp_page(adj, right - 1, right);
    }
    return G_SOURCE_REMOVE;
}

static void resize_column(Document *doc, int delta) {
    int width = doc->width;
    if (!width && docs->len == 1) width = gtk_widget_get_width(doc->column);
    doc->width = CLAMP((width ? width : 600) + delta, 360, 3000);
    configure(doc);
    focus_doc(doc);
    if (delta > 0) gtk_widget_add_tick_callback(doc->column, follow_edge, NULL, NULL);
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

typedef struct {
    const char *label, *shortcut;
    void (*run)(Document *);
} FileAction;

static const FileAction actions[] = {
    {"Save", "Ctrl+S", save},
    {"Save As…", "Ctrl+Shift+S", save_as},
    {"Show Folder", "Ctrl+Shift+L", show_folder},
    {"Open With…", "Ctrl+Shift+O", open_with},
    {"☆ Add to favourites", "Ctrl+D", toggle_star},
    {"− Narrow column", "Ctrl+−", narrow},
    {"+ Widen column", "Ctrl++", widen},
    {"Close column", "Ctrl+W", close_doc},
};

static GtkWidget *action_row(const char *label, const char *shortcut) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 32);
    GtkWidget *name = gtk_label_new(label);
    gtk_widget_set_hexpand(name, TRUE);
    gtk_label_set_xalign(GTK_LABEL(name), 0);
    gtk_box_append(GTK_BOX(row), name);
    GtkWidget *hint = gtk_label_new(shortcut);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(row), hint);
    return row;
}

static GtkWidget *panel(const char *name) {
    GtkWindow *dialog = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(dialog, name);
    gtk_window_set_transient_for(dialog, window);
    gtk_window_set_modal(dialog, TRUE);
    gtk_window_set_destroy_with_parent(dialog, TRUE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_window_set_child(dialog, box);
    GtkShortcutController *esc = GTK_SHORTCUT_CONTROLLER(gtk_shortcut_controller_new());
    gtk_shortcut_controller_add_shortcut(esc, gtk_shortcut_new(
        gtk_keyval_trigger_new(GDK_KEY_Escape, 0), gtk_named_action_new("window.close")));
    gtk_widget_add_controller(GTK_WIDGET(dialog), GTK_EVENT_CONTROLLER(esc));
    return box;
}

static void shortcuts(void) {
    GtkWidget *box = panel("Keyboard Shortcuts");
    gtk_box_append(GTK_BOX(box), action_row("New column", "Ctrl+T / Ctrl+N"));
    gtk_box_append(GTK_BOX(box), action_row("Open…", "Ctrl+O"));
    gtk_box_append(GTK_BOX(box), action_row("Find / Next match", "Ctrl+F"));
    gtk_box_append(GTK_BOX(box), action_row("Previous match", "Ctrl+Shift+F"));
    gtk_box_append(GTK_BOX(box), action_row("Switch columns", "Ctrl+PageUp / PageDown"));
    gtk_box_append(GTK_BOX(box), action_row("Move column", "Ctrl+Shift+PageUp / PageDown"));
    for (guint i = 0; i < G_N_ELEMENTS(actions); i++)
        gtk_box_append(GTK_BOX(box), action_row(actions[i].run == toggle_star ?
            "Toggle favourite" : actions[i].label, actions[i].shortcut));
    gtk_box_append(GTK_BOX(box), action_row("Keyboard Shortcuts", "F1"));
    gtk_window_present(GTK_WINDOW(gtk_widget_get_root(box)));
}

static void run_action(GtkButton *b, gpointer data) {
    const FileAction *action = data;
    GtkWindow *dialog = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(b)));
    Document *doc = g_object_get_data(G_OBJECT(dialog), "document");
    gtk_window_destroy(dialog);
    if (g_ptr_array_find(docs, doc, NULL)) action->run(doc);
}

static void file_actions(Document *doc) {
    g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL);
    focus_doc(doc);
    g_autofree char *name = name_of(doc);
    GtkWidget *box = panel(name);
    GtkWindow *dialog = GTK_WINDOW(gtk_widget_get_root(box));
    g_object_set_data(G_OBJECT(dialog), "document", doc);
    for (guint i = 0; i < G_N_ELEMENTS(actions); i++) {
        const FileAction *a = &actions[i];
        const char *label = a->run == toggle_star && favourite(doc)
            ? "★ Remove from favourites" : a->label;
        GtkWidget *b = gtk_button_new();
        gtk_button_set_child(GTK_BUTTON(b), action_row(label, a->shortcut));
        if (!doc->file && (a->run == toggle_star || a->run == open_with || a->run == show_folder))
            gtk_widget_set_sensitive(b, FALSE);
        g_signal_connect(b, "clicked", G_CALLBACK(run_action), (gpointer)a);
        gtk_box_append(GTK_BOX(box), b);
    }
    gtk_window_present(dialog);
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

static void drag_begin(GtkGestureDrag *gesture, double x, double y, Document *doc) {
    focus_doc(doc);
    doc->drag_width = gtk_widget_get_width(doc->column);
}

static void drag_update(GtkGestureDrag *gesture, double dx, double dy, Document *doc) {
    doc->width = CLAMP(doc->drag_width + (int)dx, 360, 3000);
    configure(doc);
}

static GtkWidget *column_content(Document *doc) {
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_hexpand(body, TRUE);
    gtk_box_append(GTK_BOX(doc->column), body);
    GtkWidget *grip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(grip, FALSE);
    gtk_widget_set_size_request(grip, 10, -1);
    gtk_widget_set_cursor_from_name(grip, "col-resize");
    gtk_widget_set_tooltip_text(grip, "Drag to resize column");
    GtkWidget *line = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_hexpand(line, TRUE);
    gtk_widget_set_halign(line, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(grip), line);
    GtkGesture *drag = gtk_gesture_drag_new();
    g_signal_connect(drag, "drag-begin", G_CALLBACK(drag_begin), doc);
    g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update), doc);
    gtk_widget_add_controller(grip, GTK_EVENT_CONTROLLER(drag));
    gtk_box_append(GTK_BOX(doc->column), grip);
    return body;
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
    doc->column = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(doc->column, TRUE);
    gtk_box_append(GTK_BOX(columns), doc->column);
    GtkWidget *body = column_content(doc);
    GtkWidget *bar = gtk_center_box_new();
    gtk_box_append(GTK_BOX(body), bar);
    doc->title = button("", G_CALLBACK(file_actions), doc);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_button_set_child(GTK_BUTTON(doc->title), label);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar), doc->title);
    gtk_widget_add_css_class(doc->title, "flat");

    GtkWidget *pane = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(pane, TRUE);
    gtk_box_append(GTK_BOX(body), pane);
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

static void read_preview(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    GFile *file = G_FILE(source);
    if (g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, cancel) == G_FILE_TYPE_REGULAR) {
        g_autoptr(GFileInputStream) stream = g_file_read(file, cancel, NULL);
        char bytes[768];
        gssize n = stream ? g_input_stream_read(G_INPUT_STREAM(stream), bytes, sizeof bytes, cancel, NULL) : -1;
        if (n >= 0 && !memchr(bytes, 0, n)) {
            g_task_return_pointer(task, n ? g_utf8_make_valid(bytes, n) : g_strdup("Empty document"), g_free);
            return;
        }
    }
    g_task_return_pointer(task, g_strdup("Preview unavailable"), g_free);
}

enum { PREVIEW_LINES = 6, PREVIEW_CHARS = 28 };

// Keep card heights consistent even when a file contains many paragraphs.
static void set_sample(GtkWidget *box, const char *text) {
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    guint i = 0;
    for (GtkWidget *label = gtk_widget_get_first_child(box); label;
         label = gtk_widget_get_next_sibling(label)) {
        while (lines[i] && !*g_strchomp(lines[i])) i++;
        gtk_label_set_text(GTK_LABEL(label), lines[i] ? lines[i++] : "");
    }
}

static void preview_ready(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GtkWidget) snippet = data;
    g_autofree char *text = g_task_propagate_pointer(G_TASK(result), NULL);
    set_sample(snippet, text);
}

static gboolean open_here(guint mouse_button, GdkModifierType modifiers) {
    return mouse_button == GDK_BUTTON_SECONDARY ||
           (mouse_button == GDK_BUTTON_PRIMARY && (modifiers & GDK_CONTROL_MASK));
}

static void card_pressed(GtkGestureClick *click, int count, double x, double y, gpointer data) {
    guint mouse_button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(click));
    GdkModifierType mods = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(click));
    if (open_here(mouse_button, mods))
        gtk_gesture_set_state(GTK_GESTURE(click), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void card_released(GtkGestureClick *click, int count, double x, double y, GFile *file) {
    GdkEventSequence *seq = gtk_gesture_single_get_current_sequence(GTK_GESTURE_SINGLE(click));
    GtkWidget *card = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(click));
    if (gtk_gesture_get_sequence_state(GTK_GESTURE(click), seq) == GTK_EVENT_SEQUENCE_CLAIMED &&
        gtk_widget_contains(card, x, y))
        open_file(file);
}

static GtkWidget *file_card(GFile *file) {
    GtkWidget *b = button("", G_CALLBACK(open_window), file);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(card_pressed), NULL);
    g_signal_connect(click, "released", G_CALLBACK(card_released), file);
    gtk_widget_add_controller(b, GTK_EVENT_CONTROLLER(click));
    return b;
}

static GtkWidget *preview(Document *doc, GFile *file, gboolean opened) {
    g_autofree char *sample = NULL;
    if (doc) {
        GtkTextIter start, end;
        gtk_text_buffer_get_start_iter(doc->buffer, &start);
        end = start;
        gtk_text_iter_forward_chars(&end, 768);
        sample = gtk_text_buffer_get_text(doc->buffer, &start, &end, FALSE);
    }
    g_autofree char *name = doc ? name_of(doc) : g_file_get_basename(file);
    gboolean dirty = doc && gtk_text_buffer_get_modified(doc->buffer);
    g_autofree char *caption = g_strconcat(dirty ? "• " : "", name, NULL);
    GtkWidget *b = opened ? button("", G_CALLBACK(focus_doc), doc) : file_card(file);
    if (file) g_object_set_data_full(G_OBJECT(b), "file", g_object_ref(file), g_object_unref);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_button_set_child(GTK_BUTTON(b), box);
    GtkWidget *snippet = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(snippet, "monospace");
    gtk_widget_add_css_class(snippet, "dim-label");
    for (int i = 0; i < PREVIEW_LINES; i++) {
        GtkWidget *line = gtk_label_new("");
        gtk_label_set_single_line_mode(GTK_LABEL(line), TRUE);
        gtk_label_set_xalign(GTK_LABEL(line), 0);
        gtk_label_set_width_chars(GTK_LABEL(line), PREVIEW_CHARS);
        gtk_label_set_max_width_chars(GTK_LABEL(line), PREVIEW_CHARS);
        gtk_label_set_ellipsize(GTK_LABEL(line), PANGO_ELLIPSIZE_END);
        gtk_box_append(GTK_BOX(snippet), line);
    }
    if (doc) set_sample(snippet, *sample ? sample : "Empty document");
    else {
        set_sample(snippet, "…");
        g_autoptr(GTask) task = g_task_new(file, NULL, preview_ready, g_object_ref(snippet));
        g_task_run_in_thread(task, read_preview);
    }
    gtk_box_append(GTK_BOX(box), snippet);
    GtkWidget *heading = gtk_label_new(caption);
    gtk_label_set_single_line_mode(GTK_LABEL(heading), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(heading), PREVIEW_CHARS);
    gtk_label_set_ellipsize(GTK_LABEL(heading), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(box), heading);
    if (file) {
        g_autofree char *path = g_file_get_parse_name(file);
        g_autofree char *tip = opened ? g_strdup(path) :
            g_strconcat(path, "\nCtrl+click or right-click to open in this window", NULL);
        gtk_widget_set_tooltip_text(b, tip);
    }
    return b;
}

static void home(void) {
    g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL);
    gtk_widget_set_visible(search_bar, FALSE);
    while (gtk_widget_get_first_child(dashboard))
        gtk_box_remove(GTK_BOX(dashboard), gtk_widget_get_first_child(dashboard));
    if (docs->len) {
        GtkWidget *opened = section(dashboard, "Opened");
        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_box_append(GTK_BOX(opened), flow);
        for (guint i = 0; i < docs->len; i++) {
            Document *doc = docs->pdata[i];
            gtk_flow_box_append(GTK_FLOW_BOX(flow), preview(doc, doc->file, TRUE));
        }
    }
    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    const char *keys[] = {"Favourites", "Recent"};
    for (int k = 0; k < 2; k++) {
        GtkWidget *box = section(dashboard, keys[k]);
        g_auto(GStrv) items = g_key_file_get_string_list(state, "Files", keys[k], NULL, NULL);
        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_box_append(GTK_BOX(box), flow);
        guint count = 0;
        for (int i = 0; items && items[i]; i++) {
            if (!g_hash_table_add(seen, g_strdup(items[i]))) continue;
            count++;
            g_autoptr(GFile) file = g_file_new_for_uri(items[i]);
            gtk_flow_box_append(GTK_FLOW_BOX(flow), preview(lookup(file), file, FALSE));
        }
        if (!count) gtk_box_append(GTK_BOX(box), gtk_label_new("—"));
    }
    gtk_stack_set_visible_child_name(stack, "home");
}

static void settings_changed(GtkCheckButton *b, gboolean *setting) {
    *setting = gtk_check_button_get_active(b);
    for (guint i = 0; i < docs->len; i++) configure(docs->pdata[i]);
    int fd = lock_state();
    if (fd < 0) return;
    g_key_file_set_boolean(state, "Editor", gtk_check_button_get_label(b), *setting);
    persist(fd);
}

static void setting(GtkWidget *box, const char *label, gboolean *value) {
    GtkWidget *b = gtk_check_button_new_with_label(label);
    if (g_key_file_has_key(state, "Editor", label, NULL))
        *value = g_key_file_get_boolean(state, "Editor", label, NULL);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(b), *value);
    g_signal_connect(b, "toggled", G_CALLBACK(settings_changed), value);
    gtk_box_append(GTK_BOX(box), b);
}

static void find_match(gboolean backward, gboolean incremental) {
    const char *needle = gtk_editable_get_text(GTK_EDITABLE(query));
    gtk_label_set_text(GTK_LABEL(status), "");
    guint start;
    if (!*needle || !active || !g_ptr_array_find(docs, active, &start)) return;
    gboolean all = gtk_check_button_get_active(GTK_CHECK_BUTTON(all_columns));
    guint count = all ? docs->len : 1;
    // Search from the selection, visit other columns, then wrap to the starting one.
    for (guint step = 0; step <= count; step++) {
        guint index = step == count ? start :
            (start + (backward ? docs->len - step : step)) % docs->len;
        Document *doc = docs->pdata[index];
        GtkTextIter from, to, left, right;
        if (!step) {
            gtk_text_buffer_get_selection_bounds(doc->buffer, &left, &right);
            from = backward || incremental ? left : right;
        } else if (backward) gtk_text_buffer_get_end_iter(doc->buffer, &from);
        else gtk_text_buffer_get_start_iter(doc->buffer, &from);
        GtkTextSearchFlags flags = GTK_TEXT_SEARCH_CASE_INSENSITIVE | GTK_TEXT_SEARCH_TEXT_ONLY;
        gboolean found = backward
            ? gtk_text_iter_backward_search(&from, needle, flags, &left, &to, NULL)
            : gtk_text_iter_forward_search(&from, needle, flags, &left, &to, NULL);
        if (!found) continue;
        active = doc;
        gtk_text_buffer_select_range(doc->buffer, &to, &left);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(doc->view), &left, 0.1, FALSE, 0, 0);
        graphene_rect_t bounds;
        if (gtk_widget_compute_bounds(doc->column, columns, &bounds)) {
            GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll));
            double x = bounds.origin.x;
            gtk_adjustment_clamp_page(adj, x, x + MIN(bounds.size.width, gtk_adjustment_get_page_size(adj)));
        }
        g_autofree char *name = name_of(doc);
        g_autofree char *summary = g_strdup_printf("%u · %s", index + 1, name);
        gtk_label_set_text(GTK_LABEL(status), summary);
        return;
    }
    gtk_label_set_text(GTK_LABEL(status), "No matches");
}

static void search_changed(void) { find_match(FALSE, TRUE); }
static void next_match(void) { find_match(FALSE, FALSE); }
static void previous_match(void) { find_match(TRUE, FALSE); }

static void hide_search(void) {
    gtk_widget_set_visible(search_bar, FALSE);
    if (active) focus_doc(active);
}

static void search_ui(GtkWidget *root) {
    search_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_visible(search_bar, FALSE);
    gtk_box_append(GTK_BOX(root), search_bar);
    query = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(query), "Find");
    gtk_widget_set_hexpand(query, TRUE);
    g_signal_connect(query, "changed", G_CALLBACK(search_changed), NULL);
    g_signal_connect(query, "activate", G_CALLBACK(next_match), NULL);
    gtk_box_append(GTK_BOX(search_bar), query);
    all_columns = gtk_check_button_new_with_label("All columns");
    g_signal_connect(all_columns, "toggled", G_CALLBACK(search_changed), NULL);
    gtk_box_append(GTK_BOX(search_bar), all_columns);
    status = gtk_label_new("");
    gtk_label_set_max_width_chars(GTK_LABEL(status), 22);
    gtk_label_set_ellipsize(GTK_LABEL(status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(search_bar), status);
    gtk_box_append(GTK_BOX(search_bar), button("↑", G_CALLBACK(previous_match), NULL));
    gtk_box_append(GTK_BOX(search_bar), button("↓", G_CALLBACK(next_match), NULL));
    gtk_box_append(GTK_BOX(search_bar), button("×", G_CALLBACK(hide_search), NULL));
}

static gboolean keys(GtkEventControllerKey *controller, guint key, guint code,
                     GdkModifierType mods, gpointer data) {
    if (key == GDK_KEY_Escape && gtk_widget_get_visible(search_bar)) {
        hide_search();
        return TRUE;
    }
    if (key == GDK_KEY_F1) {
        shortcuts();
        return TRUE;
    }
    if (!(mods & GDK_CONTROL_MASK) || (mods & GDK_ALT_MASK)) return FALSE;
    gboolean editing = gtk_stack_get_visible_child(stack) == scroll && active;
    switch (gdk_keyval_to_lower(key)) {
    case GDK_KEY_f:
        if (!editing) return FALSE;
        if (gtk_widget_get_visible(search_bar))
            find_match((mods & GDK_SHIFT_MASK) != 0, FALSE);
        else {
            gtk_widget_set_visible(search_bar, TRUE);
            gtk_widget_grab_focus(query);
            gtk_editable_select_region(GTK_EDITABLE(query), 0, -1);
            find_match((mods & GDK_SHIFT_MASK) != 0, FALSE);
        }
        break;
    case GDK_KEY_l:
        if (!editing || !active->file || !(mods & GDK_SHIFT_MASK)) return FALSE;
        show_folder(active);
        break;
    case GDK_KEY_o:
        if (mods & GDK_SHIFT_MASK) {
            if (!editing || !active->file) return FALSE;
            open_with(active);
        } else choose_file();
        break;
    case GDK_KEY_d:
        if (!editing || !active->file) return FALSE;
        toggle_star(active);
        break;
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

static void app_action(GtkButton *b, gpointer data) {
    GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_POPOVER);
    gtk_popover_popdown(GTK_POPOVER(popup));
    switch (GPOINTER_TO_INT(data)) {
    case 0: open_file(NULL); break;
    case 1: choose_file(); break;
    case 2: shortcuts(); break;
    }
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
    const char *labels[] = {"New", "Open…", "Keyboard Shortcuts"};
    const char *hints[] = {"Ctrl+T", "Ctrl+O", "F1"};
    for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
        GtkWidget *b = gtk_button_new();
        gtk_button_set_child(GTK_BUTTON(b), action_row(labels[i], hints[i]));
        g_signal_connect(b, "clicked", G_CALLBACK(app_action), GUINT_TO_POINTER(i));
        gtk_box_append(GTK_BOX(options), b);
    }
    setting(options, "Line numbers", &numbers);
    setting(options, "Wrap lines", &wrap);
    GtkWidget *settings = menu(options);
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(settings), "open-menu-symbolic");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(bar), settings);

    stack = GTK_STACK(gtk_stack_new());
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(window, root);
    search_ui(root);
    gtk_widget_set_vexpand(GTK_WIDGET(stack), TRUE);
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(stack));
    GtkWidget *page = gtk_scrolled_window_new();
    dashboard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 32);
    gtk_widget_set_margin_top(dashboard, 24);
    gtk_widget_set_margin_start(dashboard, 24);
    gtk_widget_set_margin_end(dashboard, 24);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page), dashboard);
    gtk_stack_add_named(stack, page, "home");
    scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    columns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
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
    GApplicationFlags flags = G_APPLICATION_HANDLES_OPEN;
    if (argc > 1 && g_str_equal(argv[1], "--new-window")) {
        flags |= G_APPLICATION_NON_UNIQUE;
        memmove(argv + 1, argv + 2, (argc - 1) * sizeof(*argv));
        argc--;
    }
    g_autoptr(GtkApplication) app = gtk_application_new("io.github.luyten.Coconut", flags);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(opened), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
