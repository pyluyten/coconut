#include "history.h"
#include "markup.h"
#include "multiple.h"


#ifdef COCONUT_FLATPAK
#define COCONUT_APP_ID "io.github.pyluyten.Coconut"
#else
#define COCONUT_APP_ID "io.github.luyten.Coconut"
#endif

typedef struct Editor Editor;
typedef struct {
    Editor *owner;
    GFile *file;
    char *etag;
    int width, drag_width;
    GtkTextBuffer *buffer;
    GFileMonitor *permissions;
    GtkWidget *read_only;
    GtkWidget *column, *view, *title, *content, *minimap, *grip;
} Document;

struct Editor {
    GtkWindow *window;
    GtkStack *stack, *header;
    GtkWidget *titles, *title_scroll;
    GtkWidget *dashboard, *columns, *scroll, *back;
    GPtrArray *docs;
    GPtrArray *cards; // Non-owning, in dashboard reading order.
    Document *active;
    GtkWidget *search_bar, *query, *all_columns, *status;
    GtkWidget *notice;
    guint notice_timeout;
    gboolean numbers, wrap, minimap;
    GtkToggleButton *modes[3];
};

static Editor *new_editor(GtkApplication *app);
static GKeyFile *state;
static char *state_path;


static void home(Editor *e);
static void open_file(Editor *e, GFile *file);
static void save_as(Document *doc);

static GtkWidget *button(const char *label, GCallback callback, gpointer data) {
    GtkWidget *b = gtk_button_new_with_label(label);
    g_signal_connect_swapped(b, "clicked", callback, data);
    return b;
}

static void error_message(Editor *e, const char *message) {
    g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("%s", message);
    gtk_alert_dialog_show(alert, e->window);
}

static gboolean persist(Editor *e) {
    g_autoptr(GError) error = NULL;
    if (g_key_file_save_to_file(state, state_path, &error)) return TRUE;
    error_message(e, error->message);
    return FALSE;
}

static gboolean favourite(Document *doc) {
    if (!doc->file) return FALSE;
    g_autofree char *uri = g_file_get_uri(doc->file);
    g_auto(GStrv) items = g_key_file_get_string_list(state, "Files", "Favourites", NULL, NULL);
    return items && g_strv_contains((const char *const *)items, uri);
}

static gboolean remember(Document *doc, const char *key) {
    Editor *e = doc->owner;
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
    if (persist(e)) return TRUE;
    if (old)
        g_key_file_set_string_list(state, "Files", key, (const char *const *)old, g_strv_length(old));
    else
        g_key_file_remove_key(state, "Files", key, NULL);
    return FALSE;
}

static char *name_of(Document *doc) {
    return doc->file ? g_file_get_basename(doc->file) : g_strdup("Untitled");
}

static void title(Document *doc) {
    g_autofree char *name = name_of(doc);
    g_autofree char *label = g_strconcat(gtk_text_buffer_get_modified(doc->buffer) ? "• " : "", name, NULL);
    gtk_label_set_text(GTK_LABEL(gtk_menu_button_get_child(GTK_MENU_BUTTON(doc->title))), label);
}

static void init_languages(void) {
    gtk_source_init();
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!exe) return;
    g_autofree char *dir = g_path_get_dirname(exe);
    g_autofree char *local = g_build_filename(dir, "assets", "language-specs", NULL);
    g_autofree char *installed = g_build_filename(dir, "..", "share", "coconut", "language-specs", NULL);
    const char *path = g_file_test(local, G_FILE_TEST_IS_DIR) ? local : installed;
    if (g_file_test(path, G_FILE_TEST_IS_DIR))
        gtk_source_language_manager_prepend_search_path(gtk_source_language_manager_get_default(), path);
}

static gboolean update_read_only(Document *doc) {
    gboolean read_only = FALSE;
    if (doc->file) {
        g_autoptr(GFileInfo) info = g_file_query_info(doc->file, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE,
                                                      G_FILE_QUERY_INFO_NONE, NULL, NULL);
        read_only = info && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE) &&
                    !g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE);
    }
    gtk_widget_set_visible(doc->read_only, read_only);
    return read_only;
}

static void permissions_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                                GFileMonitorEvent event, Document *doc) {
    if (event == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED ||
        event == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT || event == G_FILE_MONITOR_EVENT_CREATED)
        update_read_only(doc);
}

static void identify(Document *doc) {
    g_clear_object(&doc->permissions);
    if (doc->file && g_file_is_native(doc->file)) {
        doc->permissions = g_file_monitor_file(doc->file, G_FILE_MONITOR_NONE, NULL, NULL);
        if (doc->permissions)
            g_signal_connect(doc->permissions, "changed", G_CALLBACK(permissions_changed), doc);
    }
    update_read_only(doc);
    g_autofree char *path = doc->file ? g_file_get_parse_name(doc->file) : NULL;
    GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default();
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(doc->buffer),
        path ? gtk_source_language_manager_guess_language(manager, path, NULL) : NULL);
    g_autofree char *tip = g_strconcat(path ? path : "Untitled",
        "\nDrag to another Coconut window to move this column", NULL);
    gtk_widget_set_tooltip_text(doc->title, tip);
    title(doc);
    if (doc->file) remember(doc, "Recent");
}

static gboolean hide_notice(gpointer data) {
    Editor *e = data;
    e->notice_timeout = 0;
    gtk_widget_set_visible(e->notice, FALSE);
    return G_SOURCE_REMOVE;
}

static void toggle_star(Document *doc) {
    if (!doc->file || !remember(doc, "Favourites")) return;
    Editor *e = doc->owner;
    g_autofree char *name = name_of(doc);
    g_autofree char *message = g_strdup_printf("%s — %s",
        favourite(doc) ? "Added to favourites" : "Removed from favourites", name);
    gtk_label_set_text(GTK_LABEL(e->notice), message);
    gtk_widget_set_visible(e->notice, TRUE);
    g_clear_handle_id(&e->notice_timeout, g_source_remove);
    e->notice_timeout = g_timeout_add(2500, hide_notice, e);
}

static Document *lookup(Editor *e, GFile *file) {
    for (guint i = 0; i < e->docs->len; i++) {
        Document *doc = e->docs->pdata[i];
        if (doc->file && g_file_equal(doc->file, file)) return doc;
    }
    return NULL;
}

static gboolean debug_files;

static void trace_file(const char *stage, GFile *file, const GError *error) {
    if (!debug_files) return;
    g_printerr("[Coconut] %s", stage);
    if (file) {
        g_autofree char *uri = g_file_get_uri(file);
        g_autoptr(GUri) parsed = g_uri_parse(uri, G_URI_FLAGS_ENCODED, NULL);
        g_autofree char *safe = parsed ? g_uri_to_string_partial(parsed,
            G_URI_HIDE_USERINFO | G_URI_HIDE_QUERY | G_URI_HIDE_FRAGMENT) : NULL;
        g_printerr(" uri=%s native=%s backend=%s", safe ? safe : "(invalid)",
                   g_file_is_native(file) ? "yes" : "no", G_OBJECT_TYPE_NAME(file));
    }
    if (error)
        g_printerr(" error=%s/%d %s", g_quark_to_string(error->domain), error->code, error->message);
    g_printerr("\n");
}

static void write_file(Document *doc, GFile *file) {
    Editor *e = doc->owner;
    Document *existing = lookup(e, file);
    if (existing && existing != doc) {
        error_message(e, "This file is open in another column.");
        return;
    }
    if (existing && update_read_only(doc)) {
        error_message(e, "This file is read-only. Choose a different name with Save As…");
        return;
    }
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(doc->buffer, &start, &end);
    g_autofree char *text = gtk_text_buffer_get_text(doc->buffer, &start, &end, TRUE);
    g_autoptr(GError) error = NULL;
    char *etag = NULL;
    trace_file("write.begin", file, NULL);
    if (!g_file_replace_contents(file, text, strlen(text), existing ? doc->etag : NULL,
                                 FALSE, G_FILE_CREATE_NONE, &etag, NULL, &error)) {
        trace_file("write.failed", file, error);
        error_message(e, error->message);
        return;
    }
    trace_file("write.ok", file, NULL);
    g_set_object(&doc->file, file);
    g_free(doc->etag);
    doc->etag = etag;
    gtk_text_buffer_set_modified(doc->buffer, FALSE);
    identify(doc);
}

static void save(Document *doc) {
    if (!doc->file || gtk_widget_get_visible(doc->read_only)) return save_as(doc);
    write_file(doc, doc->file);
}

static void focus_doc(Document *doc);

static Document *find_open_document(GtkApplication *app, GFile *file) {
    // GTK lists windows in most-recently-focused order.
    for (GList *item = gtk_application_get_windows(app); item; item = item->next) {
        Editor *editor = g_object_get_data(G_OBJECT(item->data), "editor");
        Document *doc = editor ? lookup(editor, file) : NULL;
        if (doc) return doc;
    }
    return NULL;
}

static void open_default(GtkApplication *app, Editor *origin, GFile **files, int count) {
    Editor *target = origin;
    for (int i = 0; i < count; i++) {
        Document *doc = find_open_document(app, files[i]);
        if (doc) {
            trace_file("open.existing", files[i], NULL);
            focus_doc(doc);
            gtk_window_present(doc->owner->window);
        } else {
            // Group previously unopened files without creating an empty window.
            if (!target) target = new_editor(app);
            open_file(target, files[i]);
            if (i == count - 1) gtk_window_present(target->window);
        }
    }
}

static void opened(GtkApplication *app, GFile **files, int count, const char *hint) {
    GtkWindow *window = gtk_application_get_active_window(app);
    Editor *origin = window ? g_object_get_data(G_OBJECT(window), "editor") : NULL;
    open_default(app, g_strcmp0(hint, "new-window") == 0 ? NULL : origin, files, count);
}

static void open_from_editor(Editor *e, GFile *file) {
    open_default(gtk_window_get_application(e->window), e, &file, 1);
}

static void chosen(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GError) error = NULL;
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    GtkWindow *parent = g_object_get_data(source, "parent");
    Editor *e = g_object_get_data(G_OBJECT(parent), "editor");
    g_autoptr(GFile) file = data ? gtk_file_dialog_save_finish(dialog, result, &error)
                                : gtk_file_dialog_open_finish(dialog, result, &error);
    trace_file(data ? "chooser.save.result" : "chooser.open.result", file, error);
    if (file) {
        if (data) write_file(data, file);
        else open_from_editor(e, file);
    } else if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        error_message(e, error->message);
}

static void save_as(Document *doc) {
    Editor *e = doc->owner;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    g_object_set_data_full(G_OBJECT(dialog), "parent", g_object_ref(e->window), g_object_unref);
    if (doc->file) gtk_file_dialog_set_initial_file(dialog, doc->file);
    trace_file("chooser.save.begin", NULL, NULL);
    gtk_file_dialog_save(dialog, e->window, NULL, chosen, doc);
}

static void choose_file(Editor *e) {
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    g_object_set_data_full(G_OBJECT(dialog), "parent", g_object_ref(e->window), g_object_unref);
    trace_file("chooser.open.begin", NULL, NULL);
    gtk_file_dialog_open(dialog, e->window, NULL, chosen, NULL);
}

static void open_with(Document *doc) {
    Editor *e = doc->owner;
    if (!doc->file) return save_as(doc);
    g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(doc->file);
    gtk_file_launcher_set_always_ask(launcher, TRUE);
    gtk_file_launcher_launch(launcher, e->window, NULL, NULL, NULL);
}

static void folder_opened(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GtkWindow) parent = data;
    Editor *e = g_object_get_data(G_OBJECT(parent), "editor");
    g_autoptr(GError) error = NULL;
    if (!gtk_file_launcher_open_containing_folder_finish(GTK_FILE_LAUNCHER(source), result, &error))
        error_message(e, error->message);
}

static void show_folder(Document *doc) {
    Editor *e = doc->owner;
    g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(doc->file);
    gtk_file_launcher_open_containing_folder(launcher, e->window, NULL, folder_opened, g_object_ref(e->window));
}

static char *terminal_directory(GFile *file, gboolean sandboxed) {
    if (!file) return NULL;
    g_autoptr(GFile) parent = g_file_get_parent(file);
    if (!parent) return NULL;
    if (g_file_has_uri_scheme(parent, "admin")) {
        g_autofree char *uri = g_file_get_uri(parent);
        if (!g_str_has_prefix(uri, "admin:///")) return NULL;
        return g_uri_unescape_string(uri + strlen("admin://"), NULL);
    }
    g_autofree char *path = g_file_get_path(parent);
    if (!path) return NULL;
    if (sandboxed && (g_str_has_prefix(path, "/run/host/etc/") ||
                      g_str_has_prefix(path, "/run/host/usr/") ||
                      g_str_equal(path, "/run/host/etc") || g_str_equal(path, "/run/host/usr")))
        return g_strdup(path + strlen("/run/host"));
    return g_steal_pointer(&path);
}

static void terminal_finished(GObject *source, GAsyncResult *result, gpointer data) {
    GWeakRef *ref = data;
    g_autoptr(GtkWindow) parent = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    GSubprocess *process = G_SUBPROCESS(source);
    if (!g_subprocess_wait_finish(process, result, NULL) || !parent ||
        !gtk_window_get_application(parent) || !g_subprocess_get_if_exited(process)) return;
    int status = g_subprocess_get_exit_status(process);
    if (!status) return;
    Editor *e = g_object_get_data(G_OBJECT(parent), "editor");
    if (status == 127)
        error_message(e, "No terminal found. Install xdg-terminal-exec or set TERMINAL.");
    else if (status == 126)
        error_message(e, "The terminal cannot access this folder.");
    else if (g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS))
        error_message(e, "Could not open the host terminal. Check the Flatpak permissions.");
    else
        error_message(e, "Could not start the terminal.");
}

static void open_terminal(Document *doc) {
    gboolean sandboxed = g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS);
    g_autofree char *dir = terminal_directory(doc->file, sandboxed);
    if (!dir) return;
    if (sandboxed) {
        g_autoptr(GKeyFile) info = g_key_file_new();
        g_key_file_load_from_file(info, "/.flatpak-info", G_KEY_FILE_NONE, NULL);
        g_autofree char *access = g_key_file_get_string(info, "Session Bus Policy",
                                                       "org.freedesktop.Flatpak", NULL);
        if (g_strcmp0(access, "talk") && g_strcmp0(access, "own")) {
            error_message(doc->owner, "Opening a terminal requires permission to run host commands. "
                          "To allow this, run the following command and restart Coconut:\n\n"
                          "flatpak override --user --talk-name=org.freedesktop.Flatpak " COCONUT_APP_ID);
            return;
        }
    }
    // Keep the path out of shell syntax. Resolve programs in the host's PATH.
    const char *script =
        "cd \"$1\" || exit 126\n"
        "for term in xdg-terminal \"$TERMINAL\" xdg-terminal-exec x-terminal-emulator foot kitty "
        "alacritty ghostty ptyxis kgx gnome-terminal konsole xfce4-terminal xterm; do\n"
        "  [ -n \"$term\" ] && command -v \"$term\" >/dev/null 2>&1 || continue\n"
        "  exec \"$term\"\n"
        "done\n"
        "exit 127";
    const char *argv[] = {"flatpak-spawn", "--host", "/bin/sh", "-c", script, "coconut", dir, NULL};
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) process = g_subprocess_newv(argv + (sandboxed ? 0 : 2),
                                                       G_SUBPROCESS_FLAGS_NONE, &error);
    if (!process) return error_message(doc->owner, error->message);
    GWeakRef *ref = g_new(GWeakRef, 1);
    g_weak_ref_init(ref, doc->owner->window);
    g_subprocess_wait_async(process, NULL, terminal_finished, ref);
}

static void reveal_column(Document *doc) {
    Editor *e = doc->owner;
    graphene_rect_t bounds;
    if (gtk_widget_compute_bounds(doc->column, e->columns, &bounds)) {
        GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(e->scroll));
        double x = bounds.origin.x;
        gtk_adjustment_clamp_page(adj, x, x + MIN(bounds.size.width, gtk_adjustment_get_page_size(adj)));
    }
}

// A newly attached column has no allocation until GTK lays out the viewport.
static gboolean reveal_after_layout(GtkWidget *column, GdkFrameClock *clock, gpointer data) {
    Document *doc = g_object_get_data(G_OBJECT(column), "doc");
    Editor *e = doc->owner;
    if (e->active != doc || gtk_stack_get_visible_child(e->stack) != e->scroll)
        return G_SOURCE_REMOVE;
    if (!gtk_widget_get_width(column)) return G_SOURCE_CONTINUE;
    reveal_column(doc);
    return G_SOURCE_REMOVE;
}

static gboolean reveal_title(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    Editor *e = data;
    if (!e->active || gtk_stack_get_visible_child(e->header) != widget)
        return G_SOURCE_REMOVE;
    GtkWidget *title = e->active->title;
    if (!gtk_widget_get_width(title)) return G_SOURCE_CONTINUE;
    graphene_rect_t bounds;
    if (gtk_widget_compute_bounds(title, e->titles, &bounds)) {
        GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(widget));
        gtk_adjustment_clamp_page(adj, bounds.origin.x, bounds.origin.x + bounds.size.width);
    }
    return G_SOURCE_REMOVE;
}

static void activate_title(Document *doc) {
    Editor *e = doc->owner;
    if (e->active && e->active != doc)
        gtk_widget_remove_css_class(e->active->title, "current-file");
    e->active = doc;
    gtk_widget_add_css_class(doc->title, "current-file");
    gtk_stack_set_visible_child(e->header, e->title_scroll);
    gtk_widget_add_tick_callback(e->title_scroll, reveal_title, e, NULL);
}

static void focus_doc(Document *doc) {
    Editor *e = doc->owner;
    gboolean opening = gtk_stack_get_visible_child(e->stack) != e->scroll ||
                       !gtk_widget_get_mapped(doc->column) || !gtk_widget_get_width(doc->column);
    activate_title(doc);
    gtk_stack_set_visible_child(e->stack, e->scroll);
    gtk_widget_set_visible(e->back, TRUE);
    gtk_widget_grab_focus(doc->view);
    if (opening)
        gtk_widget_add_tick_callback(doc->column, reveal_after_layout, NULL, NULL);
    else
        reveal_column(doc);
}

static void minimap_pressed(GtkGestureClick *gesture, int count, double x, double y, Document *doc) {
    GtkTextView *map = GTK_TEXT_VIEW(doc->minimap);
    GtkTextView *view = GTK_TEXT_VIEW(doc->view);
    // The map shares the buffer but has its own font, layout and scroll offset.
    int bx, by;
    GtkTextIter at;
    gtk_text_view_window_to_buffer_coords(map, GTK_TEXT_WINDOW_WIDGET, x, y, &bx, &by);
    gtk_text_view_get_iter_at_location(map, &at, bx, by);
    multiple_exit(view);
    focus_doc(doc);
    gtk_text_buffer_place_cursor(doc->buffer, &at);
    // GtkSourceMap handles scrolling and dragging after the capture phase.
}

static const char *const modes[] = {"Auto", "Light", "Dark"};
enum { STYLE_MODE, LIGHT_THEME, DARK_THEME };
static const char *style_keys[] = {"Style", "Light theme", "Dark theme"};
static const char *style_defaults[] = {"Auto", "classic", "classic-dark"};

static gboolean desktop_dark(void) {
    GtkSettings *settings = gtk_settings_get_default();
#if GTK_CHECK_VERSION(4, 20, 0)
    GtkInterfaceColorScheme scheme;
    g_object_get(settings, "gtk-interface-color-scheme", &scheme, NULL);
    if (scheme == GTK_INTERFACE_COLOR_SCHEME_DARK) return TRUE;
    if (scheme == GTK_INTERFACE_COLOR_SCHEME_LIGHT) return FALSE;
#endif
    gboolean dark;
    g_autofree char *theme = NULL;
    g_object_get(settings, "gtk-application-prefer-dark-theme", &dark, "gtk-theme-name", &theme, NULL);
    g_autofree char *lower = g_ascii_strdown(theme ? theme : "", -1);
    return dark || strstr(lower, "dark") != NULL;
}

static void init_dashboard_style(void) {
    static gboolean initialized;
    if (initialized) return;
    initialized = TRUE;
    static const char css[] =
        "button.theme-card { background: transparent; padding: 5px; border-radius: 10px;"
        " border: 2px solid transparent; box-shadow: none; }"
        "button.theme-card:hover { background: alpha(currentColor, 0.08); }"
        "button.theme-card:checked { border-color: #429aff; background: alpha(#429aff, 0.12); }"
        "headerbar.coconut-bar button.mode { min-width: 44px; min-height: 44px; padding: 0;"
        " border-radius: 50%; border: 2px solid alpha(currentColor, 0.18); }"
        "headerbar.coconut-bar button.mode.Auto { background: transparent; }"
        "headerbar.coconut-bar button.mode.Light { background: white; }"
        "headerbar.coconut-bar button.mode.Dark { background: #202020; }"
        "headerbar.coconut-bar button.mode:hover { border-color: #88bfff; }"
        "headerbar.coconut-bar button.mode:checked { border-color: #429aff; }"
        "button.mode image { opacity: 0; background: #3584e4; color: white; border-radius: 50%; padding: 2px; }"
        "button.mode:checked image { opacity: 1; }"
        ".coconut-light headerbar, .coconut-light .dashboard { background: #edf2f6; color: #172d40; }"
        ".coconut-dark headerbar { background: #202b39; color: #f0f5fa; border-color: #435669; }"
        ".coconut-dark .column-grip { background: #202b39; }"
        ".coconut-dark .column-grip separator { background: #435669; }"
        ".coconut-dark .column-grip:hover { background: #304155; }"
        ".coconut-dark .column-grip:hover separator { background: #819ab4; }"
        "headerbar.coconut-bar button { background: transparent; color: inherit; border-color: transparent;"
        "  box-shadow: none; text-shadow: none; -gtk-icon-shadow: none; }"
        ".coconut-dark headerbar popover > contents, .coconut-dark headerbar popover > arrow {"
        "  background: #253242; color: #eef5fc; border-color: #485d70; }"
        ".coconut-light headerbar popover > contents, .coconut-light headerbar popover > arrow {"
        "  background: #ffffff; color: #203448; border-color: #becdd9; }"
        "headerbar.coconut-bar popover checkbutton { color: inherit; }"
        "headerbar.coconut-bar popover checkbutton:hover { background: alpha(currentColor, 0.08); }"
        "headerbar.coconut-bar popover separator { background: alpha(currentColor, 0.22); }"
        "headerbar.coconut-bar popover button:disabled { opacity: 0.45; }"
        "headerbar.coconut-bar button:hover, headerbar.coconut-bar button:checked {"
        "  background: alpha(currentColor, 0.12); }"
        ".read-only-banner { padding: 5px 8px; font-weight: bold; }"
        ".coconut-light .read-only-banner { background: #fff0c2; color: #704600; }"
        ".coconut-dark .read-only-banner { background: #493918; color: #ffe198; }"
        ".coconut-dark .dashboard { background: #161d26; color: #f0f5fa; }"
        "headerbar.coconut-bar menubutton.file-title > button { background: alpha(currentColor, 0.055);"
        "  border: 1px solid alpha(currentColor, 0.13); border-radius: 7px;"
        "  box-shadow: 0 1px 2px alpha(black, 0.09); }"
        "headerbar.coconut-bar menubutton.current-file > button { font-weight: bold; }"
        "headerbar.coconut-bar menubutton.current-file:not(:only-child) > button { background: alpha(currentColor, 0.1); }"
        "headerbar.coconut-bar menubutton.file-title > button:hover { background: alpha(currentColor, 0.15);"
        "  border-color: alpha(currentColor, 0.26); }"
        "headerbar.coconut-bar menubutton.file-title > button:checked { background: alpha(currentColor, 0.2);"
        "  box-shadow: none; }"
        ".favourite-notice { background: #203448; color: white; padding: 10px 18px; border-radius: 20px; }"
        ".coconut-dark .favourite-notice { background: #eef5fc; color: #203448; }"
        ".dashboard .close-card { min-width: 24px; min-height: 24px; padding: 0; margin: 5px;"
        " border-radius: 50%; border: none; box-shadow: none; -gtk-icon-shadow: none; }"
        ".coconut-light .close-card { background: #e6edf4; color: #203448; }"
        ".coconut-dark .close-card { background: #3a4b60; color: #eef5fc; }"
        ".dashboard button.close-card:hover { background: #bf3543; color: white; }"
        ".dashboard button.preview { padding: 10px 12px 8px; border-radius: 9px;"
        "  box-shadow: none; text-shadow: none; }"
        ".coconut-light .preview { background: #ffffff; color: #203448; border: 1px solid #becdd9; }"
        ".coconut-dark .preview { background: #253242; color: #eef5fc; border: 1px solid #485d70; }"
        ".dashboard .filename { font-weight: bold; padding-top: 6px; }"
        ".dashboard .filepath { font-size: 0.88em; opacity: 0.8; }"
        ".coconut-light .filename { color: mix(@theme_selected_bg_color, black, 0.22); border-top: 1px solid #dfe8ef; }"
        ".coconut-dark .filename { color: mix(@theme_selected_bg_color, white, 0.35); border-top: 1px solid #435669; }"
        ".coconut-light.has-accent .filename { color: mix(@accent_color, black, 0.22); }"
        ".coconut-dark.has-accent .filename { color: mix(@accent_color, white, 0.35); }"
        ".coconut-light .preview:hover { background: #f0fbfa; border-color: #168378; }"
        ".coconut-dark .preview:hover { background: #2e4252; border-color: #74e6ce; }"
        ".dashboard .preview:focus-visible { outline: 2px solid; outline-offset: -2px; }"
        ".coconut-light .preview:focus-visible { outline-color: #00786c; }"
        ".coconut-dark .preview:focus-visible { outline-color: #74e6ce; }";
    g_autoptr(GtkCssProvider) provider = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(provider, css);
#else
    gtk_css_provider_load_from_data(provider, css, -1);
#endif
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

static gboolean use_dark_style(Editor *e) {
    return gtk_toggle_button_get_active(e->modes[2]) ||
           (gtk_toggle_button_get_active(e->modes[0]) && desktop_dark());
}

static GtkSourceStyleScheme *saved_scheme(guint field) {
    GtkSourceStyleSchemeManager *manager = gtk_source_style_scheme_manager_get_default();
    g_autofree char *id = g_key_file_get_string(state, "Editor", style_keys[field], NULL);
    GtkSourceStyleScheme *scheme = id ? gtk_source_style_scheme_manager_get_scheme(manager, id) : NULL;
    return scheme ? scheme : gtk_source_style_scheme_manager_get_scheme(manager, style_defaults[field]);
}

static GtkSourceStyleScheme *editor_scheme(Editor *e) {
    return saved_scheme(use_dark_style(e) ? DARK_THEME : LIGHT_THEME);
}

static void refresh_colors(Editor *e) {
    gboolean dark = use_dark_style(e);
    GtkWidget *window = GTK_WIDGET(e->window);
    GtkSettings *settings = gtk_widget_get_settings(window);
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(settings), "gtk-accent-color")) {
        g_autoptr(GdkRGBA) accent = NULL;
        g_object_get(settings, "gtk-accent-color", &accent, NULL);
        if (accent && accent->alpha > 0) gtk_widget_add_css_class(window, "has-accent");
        else gtk_widget_remove_css_class(window, "has-accent");
    }
    gtk_widget_remove_css_class(window, dark ? "coconut-light" : "coconut-dark");
    gtk_widget_add_css_class(window, dark ? "coconut-dark" : "coconut-light");
    GtkSourceStyleScheme *scheme = editor_scheme(e);
    for (guint i = 0; i < e->docs->len; i++) {
        Document *doc = e->docs->pdata[i];
        gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(doc->buffer), scheme);
    }
}

static void desktop_changed(GtkSettings *settings, GParamSpec *pspec, GtkWindow *window) {
    refresh_colors(g_object_get_data(G_OBJECT(window), "editor"));
}

static void save_appearance(Editor *e, guint field, guint index, const char *id) {
    g_autofree char *old = g_key_file_get_string(state, "Editor", style_keys[field], NULL);
    if (g_strcmp0(old, id) == 0) return;
    g_key_file_set_string(state, "Editor", style_keys[field], id);
    persist(e);

    GtkApplication *app = gtk_window_get_application(e->window);
    for (GList *item = gtk_application_get_windows(app); item; item = item->next) {
        Editor *other = g_object_get_data(G_OBJECT(item->data), "editor");
        if (!other) continue;
        if (field == STYLE_MODE)
            gtk_toggle_button_set_active(other->modes[index], TRUE);
        refresh_colors(other);
    }
}

static void mode_changed(GtkToggleButton *button, Editor *e) {
    if (!gtk_toggle_button_get_active(button)) return;
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++)
        if (button == e->modes[i]) save_appearance(e, STYLE_MODE, i, modes[i]);
}

static void draw_auto_style(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data) {
    double radius = MIN(width, height) / 2.0;
    cairo_translate(cr, width / 2.0, height / 2.0);
    cairo_arc(cr, 0, 0, radius, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, 0.125, 0.125, 0.125);
    cairo_fill(cr);
    cairo_arc(cr, 0, 0, radius, 0.75 * G_PI, 1.75 * G_PI);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
}

static void style_buttons(Editor *e, GtkWidget *box) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    g_autofree char *saved = g_key_file_get_string(state, "Editor", style_keys[STYLE_MODE], NULL);
    guint selected = 0;
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
        GtkWidget *button = gtk_toggle_button_new();
        e->modes[i] = GTK_TOGGLE_BUTTON(button);
        if (i) gtk_toggle_button_set_group(e->modes[i], e->modes[0]);
        if (g_strcmp0(saved, modes[i]) == 0) selected = i;
        gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
        gtk_widget_add_css_class(button, "mode");
        gtk_widget_add_css_class(button, modes[i]);
        gtk_widget_set_tooltip_text(button, modes[i]);
        gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, modes[i], -1);
        GtkWidget *check = gtk_image_new_from_icon_name("object-select-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(check), 12);
        gtk_widget_set_halign(check, GTK_ALIGN_END);
        gtk_widget_set_valign(check, GTK_ALIGN_END);
        if (g_str_equal(modes[i], "Auto")) {
            GtkWidget *overlay = gtk_overlay_new();
            GtkWidget *disc = gtk_drawing_area_new();
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(disc), draw_auto_style, NULL, NULL);
            gtk_overlay_set_child(GTK_OVERLAY(overlay), disc);
            gtk_overlay_add_overlay(GTK_OVERLAY(overlay), check);
            gtk_button_set_child(GTK_BUTTON(button), overlay);
        } else {
            gtk_button_set_child(GTK_BUTTON(button), check);
        }
        gtk_box_append(GTK_BOX(row), button);
    }
    gtk_toggle_button_set_active(e->modes[selected], TRUE);
    for (guint i = 0; i < G_N_ELEMENTS(modes); i++)
        g_signal_connect(e->modes[i], "toggled", G_CALLBACK(mode_changed), e);
    gtk_box_append(GTK_BOX(box), row);
}

enum { APP_NEW, APP_OPEN, APP_ADMIN, APP_SHORTCUTS, APP_ABOUT, APP_THEMES };
static void app_action(GtkButton *b, gpointer data);

static void appearance_options(Editor *e, GtkWidget *box) {
    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    style_buttons(e, box);
    GtkWidget *themes = gtk_button_new_with_label("Theme Preferences…");
    g_object_set_data(G_OBJECT(themes), "editor", e);
    g_signal_connect(themes, "clicked", G_CALLBACK(app_action), GUINT_TO_POINTER(APP_THEMES));
    gtk_box_append(GTK_BOX(box), themes);
    GtkSettings *settings = gtk_settings_get_default();
    const char *signals[] = {"notify::gtk-accent-color", "notify::gtk-interface-color-scheme", "notify::gtk-theme-name",
                             "notify::gtk-application-prefer-dark-theme"};
    for (guint i = 0; i < G_N_ELEMENTS(signals); i++)
        g_signal_connect_object(settings, signals[i], G_CALLBACK(desktop_changed), e->window, 0);
}

static void configure(Document *doc) {
    Editor *e = doc->owner;
    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(doc->view), e->numbers);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(doc->view), e->wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
    if (e->minimap && !doc->minimap) {
        doc->minimap = gtk_source_map_new();
        gtk_source_map_set_view(GTK_SOURCE_MAP(doc->minimap), GTK_SOURCE_VIEW(doc->view));
        gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(doc->minimap), 1);
        gtk_widget_set_opacity(doc->minimap, 0.63);
        GtkGesture *click = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
        g_signal_connect(click, "pressed", G_CALLBACK(minimap_pressed), doc);
        gtk_widget_add_controller(doc->minimap, GTK_EVENT_CONTROLLER(click));
        gtk_box_append(GTK_BOX(doc->content), doc->minimap);
    } else if (!e->minimap && doc->minimap) {
        gtk_box_remove(GTK_BOX(doc->content), doc->minimap);
        doc->minimap = NULL;
    }
}

static void layout_columns(Editor *e) {
    gboolean single = e->docs->len == 1;
    for (guint i = 0; i < e->docs->len; i++) {
        Document *doc = e->docs->pdata[i];
        gtk_widget_set_visible(doc->grip, !single);
        gtk_widget_set_hexpand(doc->column, i + 1 == e->docs->len);
        gtk_widget_set_size_request(doc->column, single ? -1 : (doc->width ? doc->width : 600), -1);
    }
}

// The new column allocation is available on the frame after the resize.
static gboolean follow_edge(GtkWidget *column, GdkFrameClock *clock, gpointer data) {
    Editor *e = ((Document *)g_object_get_data(G_OBJECT(column), "doc"))->owner;
    if (!e->active || e->active->column != column) return G_SOURCE_REMOVE;
    if (gtk_widget_get_width(column) < e->active->width && !data) {
        gtk_widget_add_tick_callback(column, follow_edge, GINT_TO_POINTER(1), NULL);
        return G_SOURCE_REMOVE;
    }
    graphene_rect_t bounds;
    if (gtk_widget_compute_bounds(column, e->columns, &bounds)) {
        GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(e->scroll));
        double right = bounds.origin.x + bounds.size.width;
        gtk_adjustment_clamp_page(adj, right - 1, right);
    }
    return G_SOURCE_REMOVE;
}

static void resize_column(Document *doc, int delta) {
    Editor *e = doc->owner;
    if (e->docs->len < 2) return;
    int width = doc->width ? doc->width : 600;
    // Include spare space when widening the last column.
    if (delta > 0) width = MAX(width, gtk_widget_get_width(doc->column));
    doc->width = CLAMP(width + delta, 360, 3000);
    layout_columns(e);
    focus_doc(doc);
    if (delta > 0) gtk_widget_add_tick_callback(doc->column, follow_edge, NULL, NULL);
}

static void narrow(Document *doc) { resize_column(doc, -80); }
static void widen(Document *doc) { resize_column(doc, 80); }

static void free_doc(Document *doc) {
    g_clear_object(&doc->permissions);
    g_clear_object(&doc->file);
    g_free(doc->etag);
    g_free(doc);
}

static void free_editor(gpointer data) {
    Editor *e = data;
    g_clear_handle_id(&e->notice_timeout, g_source_remove);
    for (guint i = 0; i < e->docs->len; i++) free_doc(e->docs->pdata[i]);
    g_ptr_array_unref(e->cards);
    g_ptr_array_unref(e->docs);
    g_free(e);
}

static void unlink_doc(Document *doc) {
    Editor *e = doc->owner;
    guint index;
    if (!g_ptr_array_find(e->docs, doc, &index)) return;
    Document *next = e->active == doc ? NULL : e->active;
    g_ptr_array_remove_index(e->docs, index);
    gtk_box_remove(GTK_BOX(e->titles), doc->title);
    gtk_box_remove(GTK_BOX(e->columns), doc->column);
    e->active = NULL;
    if (!e->docs->len) return home(e);
    layout_columns(e);
    if (!next) next = e->docs->pdata[MIN(index, e->docs->len - 1)];
    if (gtk_stack_get_visible_child(e->stack) == e->scroll) {
        focus_doc(next);
    } else {
        e->active = next;
        gtk_widget_add_css_class(next->title, "current-file");
        home(e);
        gtk_widget_grab_focus(e->cards->pdata[MIN(index, e->docs->len - 1)]);
    }
}

static void remove_doc(Document *doc) {
    // Destroying the window also releases its last document via free_editor.
    if (doc->owner->docs->len == 1) {
        gtk_window_destroy(doc->owner->window);
        return;
    }
    unlink_doc(doc);
    free_doc(doc);
}

static gboolean move_column(Document *doc, Editor *target) {
    if (doc->owner == target) return FALSE;
    if (doc->file && lookup(target, doc->file)) {
        error_message(target, "This file is already open in this window.");
        return FALSE;
    }

    // Reparent the existing view to preserve unsaved text, selection and undo.
    g_object_ref(doc->title);
    g_object_ref(doc->column);
    unlink_doc(doc);
    doc->owner = target;
    g_ptr_array_add(target->docs, doc);
    gtk_box_append(GTK_BOX(target->titles), doc->title);
    g_object_unref(doc->title);
    gtk_box_append(GTK_BOX(target->columns), doc->column);
    g_object_unref(doc->column);
    layout_columns(target);
    configure(doc);
    focus_doc(doc);
    return TRUE;
}

static void detach_column(Document *doc) {
    GtkApplication *app = gtk_window_get_application(doc->owner->window);
    move_column(doc, new_editor(app));
}

static GdkContentProvider *column_data(GtkDragSource *source, double x, double y, Document *doc) {
    return gdk_content_provider_new_typed(GTK_TYPE_WIDGET, doc->column);
}

static void enable_drag(GtkWidget *widget, GFile *file, Document *doc) {
    GtkDragSource *source = gtk_drag_source_new();
    gtk_drag_source_set_actions(source, GDK_ACTION_COPY);
    if (file) {
        GFile *files[] = {file};
        GdkFileList *list = gdk_file_list_new_from_array(files, 1);
        g_autoptr(GdkContentProvider) provider = gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, list);
        g_boxed_free(GDK_TYPE_FILE_LIST, list);
        gtk_drag_source_set_content(source, provider);
    } else {
        g_signal_connect(source, "prepare", G_CALLBACK(column_data), doc);
    }
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(source));
}

static gboolean accept_drop(GtkDropTarget *drop, const GValue *value, double x, double y, Editor *e) {
    if (G_VALUE_HOLDS(value, GTK_TYPE_WIDGET)) {
        GtkWidget *column = g_value_get_object(value);
        if (!column || !gtk_widget_get_root(column)) return FALSE;
        Document *doc = g_object_get_data(G_OBJECT(column), "doc");
        return doc && move_column(doc, e);
    }
    if (!G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST)) return FALSE;
    GSList *files = gdk_file_list_get_files(g_value_get_boxed(value));
    gboolean opened = FALSE;
    for (GSList *item = files; item; item = item->next) {
        open_file(e, item->data);
        if (lookup(e, item->data)) opened = TRUE;
    }
    return opened;
}

static void discard_response(GObject *source, GAsyncResult *result, gpointer data) {
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1)
        remove_doc(data);
}

static void close_doc(Document *doc) {
    Editor *e = doc->owner;
    if (!gtk_text_buffer_get_modified(doc->buffer)) return remove_doc(doc);
    g_autofree char *name = name_of(doc);
    g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("Discard changes to “%s”?", name);
    const char *choices[] = {"Cancel", "Discard", NULL};
    gtk_alert_dialog_set_buttons(alert, choices);
    gtk_alert_dialog_set_cancel_button(alert, 0);
    gtk_alert_dialog_set_default_button(alert, 0);
    gtk_alert_dialog_choose(alert, e->window, NULL, discard_response, doc);
}

typedef struct {
    const char *label, *shortcut;
    void (*run)(Document *);
} FileAction;

static void open_history(Document *doc);

static const FileAction actions[] = {
    {"Save", "Ctrl+S", save},
    {"Save As…", "Ctrl+Shift+S", save_as},
    {"Show Folder", "Ctrl+Shift+L", show_folder},
    {"History", "", open_history},
    {"Open terminal", "", open_terminal},
    {"Open With…", "Ctrl+Shift+O", open_with},
    {"☆ Add to favourites", "Ctrl+D", toggle_star},
    {"− Narrow column", "Ctrl+−", narrow},
    {"+ Widen column", "Ctrl++", widen},
    {"Move to New Window", "Ctrl+Shift+N", detach_column},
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

static GtkWidget *panel(Editor *e, const char *name) {
    GtkWindow *dialog = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(dialog, name);
    gtk_window_set_transient_for(dialog, e->window);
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

static void open_history(Document *doc) {
    g_autofree char *name = name_of(doc);
    g_autofree char *title = g_strdup_printf("History — %s", name);
    history_show(panel(doc->owner, title), GTK_TEXT_VIEW(doc->view), doc->file);
}

static void theme_changed(GtkToggleButton *button, Editor *e) {
    if (!gtk_toggle_button_get_active(button)) return;
    GtkSourceStyleScheme *scheme = g_object_get_data(G_OBJECT(button), "scheme");
    guint field = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "field"));
    save_appearance(e, field, 0, gtk_source_style_scheme_get_id(scheme));
}

static GtkWidget *theme_grid(Editor *e, guint field) {
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *grid = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(grid), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(grid), TRUE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(grid), 3);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(grid), 1);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(grid), 8);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(grid), 8);
    gtk_widget_set_valign(grid, GTK_ALIGN_START);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), grid);

    GtkSourceStyleSchemeManager *manager = gtk_source_style_scheme_manager_get_default();
    const char *const *ids = gtk_source_style_scheme_manager_get_scheme_ids(manager);
    const char *variant = field == DARK_THEME ? "dark" : "light";
    GtkSourceStyleScheme *selected = saved_scheme(field);
    GtkToggleButton *group = NULL;
    for (guint i = 0; ids[i]; i++) {
        GtkSourceStyleScheme *scheme = gtk_source_style_scheme_manager_get_scheme(manager, ids[i]);
        if (!scheme) continue;
        const char *kind = gtk_source_style_scheme_get_metadata(scheme, "variant");
        if (kind && !g_str_equal(kind, variant)) continue;
        GtkWidget *preview = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_set_can_target(preview, FALSE);
        GtkWidget *view = gtk_source_view_new();
        gtk_widget_set_focusable(view, FALSE);
        gtk_widget_set_can_target(view, FALSE);
        gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 10);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), 10);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(view), 10);
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        GtkSourceLanguageManager *languages = gtk_source_language_manager_get_default();
        gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(buffer),
            gtk_source_language_manager_get_language(languages, "python"));
        gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(buffer), scheme);
        gtk_text_buffer_set_text(buffer, "# Greeting\ndef greet(name):\n    if name:\n        return \"Hi \" + name\n    return \"Hello!\"", -1);
        gtk_box_append(GTK_BOX(preview), view);
        gtk_box_append(GTK_BOX(preview), gtk_label_new(gtk_source_style_scheme_get_name(scheme)));
        GtkWidget *card = gtk_toggle_button_new();
        gtk_widget_add_css_class(card, "theme-card");
        gtk_button_set_child(GTK_BUTTON(card), preview);
        gtk_accessible_update_property(GTK_ACCESSIBLE(card), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       gtk_source_style_scheme_get_name(scheme), -1);
        GtkToggleButton *button = GTK_TOGGLE_BUTTON(card);
        if (group) gtk_toggle_button_set_group(button, group);
        else group = button;
        gtk_toggle_button_set_active(button, scheme == selected);
        g_object_set_data(G_OBJECT(card), "scheme", scheme);
        g_object_set_data(G_OBJECT(card), "field", GUINT_TO_POINTER(field));
        g_signal_connect(card, "toggled", G_CALLBACK(theme_changed), e);
        gtk_flow_box_insert(GTK_FLOW_BOX(grid), card, -1);
    }
    return scroll;
}

static GtkWindow *theme_preferences(Editor *e) {
    GtkWidget *box = panel(e, "Theme Preferences");
    GtkWindow *dialog = GTK_WINDOW(gtk_widget_get_root(box));
    gtk_window_set_default_size(dialog, 800, 560);
    GtkWidget *tabs = gtk_stack_switcher_new();
    GtkStack *stack = GTK_STACK(gtk_stack_new());
    gtk_widget_set_vexpand(GTK_WIDGET(stack), TRUE);
    gtk_widget_set_halign(tabs, GTK_ALIGN_CENTER);
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(tabs), stack);
    gtk_box_append(GTK_BOX(box), tabs);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(stack));
    for (guint field = LIGHT_THEME; field <= DARK_THEME; field++)
        gtk_stack_add_titled(stack, theme_grid(e, field), style_keys[field], style_keys[field]);
    gtk_stack_set_visible_child_name(stack, style_keys[use_dark_style(e) ? DARK_THEME : LIGHT_THEME]);
    gtk_window_present(dialog);
    return dialog;
}

static void shortcuts(Editor *e) {
    GtkWidget *box = panel(e, "Keyboard Shortcuts");
    gtk_box_append(GTK_BOX(box), action_row("Dashboard", "Alt+Home"));
    gtk_box_append(GTK_BOX(box), action_row("Select a file", "← ↑ ↓ →"));
    gtk_box_append(GTK_BOX(box), action_row("Open here / New window", "Enter / Ctrl+Enter or Ctrl+Tab"));
    gtk_box_append(GTK_BOX(box), action_row("Multiple cursors", "Ctrl+M · ↑ ↓ · Esc"));
    gtk_box_append(GTK_BOX(box), action_row("New column", "Ctrl+T / Ctrl+N / Ctrl+Tab"));
    gtk_box_append(GTK_BOX(box), action_row("Open…", "Ctrl+O"));
    gtk_box_append(GTK_BOX(box), action_row("Find / Next match", "Ctrl+F"));
    gtk_box_append(GTK_BOX(box), action_row("Previous match", "Ctrl+Shift+F"));
    gtk_box_append(GTK_BOX(box), action_row("Scroll columns left / right", "Alt+PageUp / Alt+PageDown"));
    gtk_box_append(GTK_BOX(box), action_row("Switch columns", "Ctrl+PageUp / PageDown"));
    gtk_box_append(GTK_BOX(box), action_row("Move column", "Ctrl+Shift+PageUp / PageDown"));
    for (guint i = 0; i < G_N_ELEMENTS(actions); i++) {
        if (!*actions[i].shortcut) continue;
        gtk_box_append(GTK_BOX(box), action_row(actions[i].run == toggle_star ?
            "Toggle favourite" : actions[i].label, actions[i].shortcut));
    }
    gtk_box_append(GTK_BOX(box), action_row("Keyboard Shortcuts", "F1"));
    gtk_box_append(GTK_BOX(box), gtk_label_new("Markdown / Org"));
    gtk_box_append(GTK_BOX(box), action_row("Fold or unfold heading", "Tab"));
    gtk_box_append(GTK_BOX(box), action_row("Next / previous cell", "Tab / Shift+Tab"));
    gtk_box_append(GTK_BOX(box), action_row("Move column or cycle checkbox", "Alt+← / →"));
    gtk_window_present(GTK_WINDOW(gtk_widget_get_root(box)));
}

static void run_action(GtkButton *b, gpointer data) {
    const FileAction *action = data;
    GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_POPOVER);
    Document *doc = g_object_get_data(G_OBJECT(popup), "document");
    gtk_popover_popdown(GTK_POPOVER(popup));
    focus_doc(doc);
    action->run(doc);
}

static void file_actions(GtkPopover *popup, Document *doc) {
    Editor *e = doc->owner;
    activate_title(doc);
    reveal_column(doc);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    g_autofree char *dir = terminal_directory(doc->file, g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS));
    for (guint i = 0; i < G_N_ELEMENTS(actions); i++) {
        const FileAction *a = &actions[i];
        const char *label = a->run == toggle_star && favourite(doc)
            ? "★ Remove from favourites" : a->label;
        GtkWidget *b = gtk_button_new();
        gtk_button_set_child(GTK_BUTTON(b), action_row(label, a->run == open_history ? "Git" : a->shortcut));
        if ((a->run == open_history && !history_available(doc->file)) ||
            (a->run == open_terminal && !dir) ||
            (e->docs->len == 1 && (a->run == narrow || a->run == widen)) ||
            (!doc->file && (a->run == toggle_star || a->run == open_with || a->run == show_folder)))
            gtk_widget_set_sensitive(b, FALSE);
        g_signal_connect(b, "clicked", G_CALLBACK(run_action), (gpointer)a);
        gtk_box_append(GTK_BOX(box), b);
    }
    gtk_popover_set_child(popup, box);
}

static GtkWidget *menu(GtkWidget *contents) {
    GtkWidget *b = gtk_menu_button_new();
    GtkWidget *popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(popover), contents);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(b), popover);
    return b;
}

static void drag_begin(GtkGestureDrag *gesture, double x, double y, Document *doc) {
    if (doc->owner->docs->len < 2) return;
    focus_doc(doc);
    doc->drag_width = gtk_widget_get_width(doc->column);
}

static void drag_update(GtkGestureDrag *gesture, double dx, double dy, Document *doc) {
    if (doc->owner->docs->len < 2) return;
    doc->width = CLAMP(doc->drag_width + (int)dx, 360, 3000);
    layout_columns(doc->owner);
}

static GtkWidget *column_content(Document *doc) {
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_hexpand(body, TRUE);
    gtk_box_append(GTK_BOX(doc->column), body);
    GtkWidget *grip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    doc->grip = grip;
    gtk_widget_add_css_class(grip, "column-grip");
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

static void load_document(Editor *e, GFile *file, gboolean allow_mount);

static void admin_mounted(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GtkWindow) window = data;
    GFile *file = G_FILE(source);
    g_autoptr(GError) error = NULL;
    gboolean mounted = g_file_mount_enclosing_volume_finish(file, result, &error);
    trace_file("mount.result", file, error);
    if (!gtk_window_get_application(window)) return;
    Editor *e = g_object_get_data(G_OBJECT(window), "editor");
    if (mounted || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED))
        load_document(e, file, FALSE);
    else if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
             !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
        error_message(e, error->message);
}

static void open_file(Editor *e, GFile *file) {
    load_document(e, file, TRUE);
}

static void load_document(Editor *e, GFile *file, gboolean allow_mount) {
    Document *existing = file ? lookup(e, file) : NULL;
    if (existing) return focus_doc(existing);
    g_autofree char *text = NULL;
    char *etag = NULL;
    gsize length = 0;
    g_autoptr(GError) error = NULL;
    if (file) {
        trace_file("read.begin", file, NULL);
        if (!g_file_load_contents(file, NULL, &text, &length, &etag, &error)) {
            trace_file("read.failed", file, error);
            // GVfs admin mounts belong to the requesting client.
            if (allow_mount && g_file_has_uri_scheme(file, "admin") &&
                g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_MOUNTED)) {
                g_autoptr(GMountOperation) op = gtk_mount_operation_new(e->window);
                trace_file("mount.begin", file, NULL);
                g_file_mount_enclosing_volume(file, G_MOUNT_MOUNT_NONE, op, NULL,
                                              admin_mounted, g_object_ref(e->window));
                return;
            }
            return error_message(e, error->message);
        }
        trace_file("read.ok", file, NULL);
    }
    if (file && (length > G_MAXINT || !g_utf8_validate(text, length, NULL))) {
        g_free(etag);
        return error_message(e, "Only UTF-8 text files are supported.");
    }

    Document *doc = g_new0(Document, 1);
    doc->owner = e;
    g_ptr_array_add(e->docs, doc);
    doc->file = file ? g_object_ref(file) : NULL;
    doc->etag = etag;
    doc->column = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    g_object_set_data(G_OBJECT(doc->column), "doc", doc);
    gtk_widget_set_hexpand(doc->column, TRUE);
    gtk_box_append(GTK_BOX(e->columns), doc->column);
    GtkWidget *body = column_content(doc);
    doc->title = menu(NULL);
    GtkPopover *popup = gtk_menu_button_get_popover(GTK_MENU_BUTTON(doc->title));
    g_object_set_data(G_OBJECT(popup), "document", doc);
    g_signal_connect(popup, "show", G_CALLBACK(file_actions), doc);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(doc->title), label);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 32);
    gtk_box_append(GTK_BOX(e->titles), doc->title);
    gtk_widget_add_css_class(doc->title, "file-title");
    enable_drag(doc->title, NULL, doc);

    GtkWidget *pane = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(pane, TRUE);
    doc->view = gtk_source_view_new();
    multiple_attach(GTK_TEXT_VIEW(doc->view), GTK_BOX(body));
    doc->read_only = gtk_label_new("Read-only file · Save As… to keep changes");
    gtk_widget_add_css_class(doc->read_only, "read-only-banner");
    gtk_label_set_wrap(GTK_LABEL(doc->read_only), TRUE);
    gtk_box_append(GTK_BOX(body), doc->read_only);
    doc->content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(body), doc->content);
    gtk_widget_set_hexpand(pane, TRUE);
    gtk_box_append(GTK_BOX(doc->content), pane);
    markup_attach(GTK_TEXT_VIEW(doc->view));
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pane), doc->view);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(doc->view), TRUE);
    gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(doc->view), TRUE);
    doc->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(doc->view));
    gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(doc->buffer), editor_scheme(e));
    gtk_source_buffer_set_implicit_trailing_newline(GTK_SOURCE_BUFFER(doc->buffer), FALSE);
    gtk_text_buffer_set_text(doc->buffer, text ? text : "", length);
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(doc->buffer, &start);
    gtk_text_buffer_place_cursor(doc->buffer, &start);
    gtk_text_buffer_set_modified(doc->buffer, FALSE);
    g_signal_connect_swapped(doc->buffer, "modified-changed", G_CALLBACK(title), doc);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect_swapped(focus, "enter", G_CALLBACK(activate_title), doc);
    gtk_widget_add_controller(doc->view, focus);
    identify(doc);
    layout_columns(e);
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

static void open_in_new_window(Editor *e, GFile *file) {
    open_default(gtk_window_get_application(e->window), NULL, &file, 1);
}

static gboolean wants_new_window(guint mouse_button, GdkModifierType modifiers) {
    return mouse_button == GDK_BUTTON_SECONDARY ||
           (mouse_button == GDK_BUTTON_PRIMARY && (modifiers & GDK_CONTROL_MASK));
}

static void card_pressed(GtkGestureClick *click, int count, double x, double y, gpointer data) {
    guint mouse_button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(click));
    GdkModifierType mods = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(click));
    if (wants_new_window(mouse_button, mods))
        gtk_gesture_set_state(GTK_GESTURE(click), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void card_released(GtkGestureClick *click, int count, double x, double y, GFile *file) {
    GdkEventSequence *seq = gtk_gesture_single_get_current_sequence(GTK_GESTURE_SINGLE(click));
    GtkWidget *card = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(click));
    Editor *e = g_object_get_data(G_OBJECT(card), "editor");
    if (gtk_gesture_get_sequence_state(GTK_GESTURE(click), seq) == GTK_EVENT_SEQUENCE_CLAIMED &&
        gtk_widget_contains(card, x, y))
        open_in_new_window(e, file);
}

static void card_clicked(GtkButton *card, GFile *file) {
    open_from_editor(g_object_get_data(G_OBJECT(card), "editor"), file);
}

static GtkWidget *file_card(Editor *e, GFile *file) {
    GtkWidget *b = gtk_button_new();
    g_signal_connect(b, "clicked", G_CALLBACK(card_clicked), file);
    g_object_set_data(G_OBJECT(b), "editor", e);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(card_pressed), NULL);
    g_signal_connect(click, "released", G_CALLBACK(card_released), file);
    gtk_widget_add_controller(b, GTK_EVENT_CONTROLLER(click));
    return b;
}

static GtkWidget *preview(Editor *e, Document *doc, GFile *file, gboolean opened) {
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
    GtkWidget *b = opened ? button("", G_CALLBACK(focus_doc), doc) : file_card(e, file);
    if (file) {
        g_object_set_data_full(G_OBJECT(b), "file", g_object_ref(file), g_object_unref);
        enable_drag(b, file, NULL);
    }
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_button_set_child(GTK_BUTTON(b), box);
    GtkWidget *snippet = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(snippet, "monospace");
    gtk_widget_add_css_class(b, "preview");
    if (opened) g_object_set_data(G_OBJECT(b), "opened-doc", doc);
    for (int i = 0; i < PREVIEW_LINES; i++) {
        GtkWidget *line = gtk_label_new("");
        gtk_label_set_single_line_mode(GTK_LABEL(line), TRUE);
        gtk_label_set_xalign(GTK_LABEL(line), 0);
        gboolean beside_close = opened && i < 2;
        int chars = beside_close ? PREVIEW_CHARS - 3 : PREVIEW_CHARS;
        if (beside_close) gtk_widget_set_margin_end(line, 24);
        gtk_label_set_width_chars(GTK_LABEL(line), chars);
        gtk_label_set_max_width_chars(GTK_LABEL(line), chars);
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
    gtk_widget_add_css_class(heading, "filename");
    gtk_label_set_single_line_mode(GTK_LABEL(heading), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(heading), PREVIEW_CHARS);
    gtk_label_set_ellipsize(GTK_LABEL(heading), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(box), heading);
    if (file) {
        g_autofree char *path = g_file_get_parse_name(file);
        GtkWidget *location = gtk_label_new(path);
        gtk_widget_add_css_class(location, "filepath");
        gtk_label_set_max_width_chars(GTK_LABEL(location), PREVIEW_CHARS);
        gtk_label_set_wrap(GTK_LABEL(location), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(location), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_lines(GTK_LABEL(location), 2);
        gtk_label_set_ellipsize(GTK_LABEL(location), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_justify(GTK_LABEL(location), GTK_JUSTIFY_CENTER);
        gtk_box_append(GTK_BOX(box), location);
        g_autofree char *tip = opened ? g_strdup(path) :
            g_strconcat(path, "\nCtrl+click or right-click to open in a new window", NULL);
        gtk_widget_set_tooltip_text(b, tip);
    }
    return b;
}

static void append_card(Editor *e, GtkWidget *flow, GtkWidget *card) {
    g_ptr_array_add(e->cards, card);
    GtkWidget *item = card;
    Document *doc = g_object_get_data(G_OBJECT(card), "opened-doc");
    if (doc) {
        item = gtk_overlay_new();
        gtk_overlay_set_child(GTK_OVERLAY(item), card);
        GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
        gtk_widget_add_css_class(close, "close-card");
        gtk_widget_set_halign(close, GTK_ALIGN_END);
        gtk_widget_set_valign(close, GTK_ALIGN_START);
        gtk_widget_set_tooltip_text(close, "Close column (Ctrl+W)");
        g_autofree char *name = name_of(doc);
        g_autofree char *label = g_strdup_printf("Close %s", name);
        gtk_accessible_update_property(GTK_ACCESSIBLE(close), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
        g_signal_connect_swapped(close, "clicked", G_CALLBACK(close_doc), doc);
        gtk_overlay_add_overlay(GTK_OVERLAY(item), close);
    }
    gtk_flow_box_append(GTK_FLOW_BOX(flow), item);
    gtk_widget_set_focusable(gtk_widget_get_parent(item), FALSE);
}

static void select_card(Editor *e, guint index) {
    gtk_window_set_focus_visible(e->window, TRUE);
    gtk_widget_grab_focus(e->cards->pdata[index]);
}

static void home(Editor *e) {
    g_ptr_array_set_size(e->cards, 0);
    gtk_widget_set_visible(e->search_bar, FALSE);
    while (gtk_widget_get_first_child(e->dashboard))
        gtk_box_remove(GTK_BOX(e->dashboard), gtk_widget_get_first_child(e->dashboard));
    GtkWidget *hint = gtk_label_new("Ctrl+click or right-click to open a file in a new window");
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_box_append(GTK_BOX(e->dashboard), hint);
    if (e->docs->len) {
        GtkWidget *opened = section(e->dashboard, "Opened");
        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_box_append(GTK_BOX(opened), flow);
        for (guint i = 0; i < e->docs->len; i++) {
            Document *doc = e->docs->pdata[i];
            append_card(e, flow, preview(e, doc, doc->file, TRUE));
        }
    }
    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    const char *keys[] = {"Favourites", "Recent"};
    for (int k = 0; k < 2; k++) {
        GtkWidget *box = section(e->dashboard, keys[k]);
        g_auto(GStrv) items = g_key_file_get_string_list(state, "Files", keys[k], NULL, NULL);
        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_box_append(GTK_BOX(box), flow);
        guint count = 0;
        for (int i = 0; items && items[i]; i++) {
            if (!g_hash_table_add(seen, g_strdup(items[i]))) continue;
            count++;
            g_autoptr(GFile) file = g_file_new_for_uri(items[i]);
            append_card(e, flow, preview(e, lookup(e, file), file, FALSE));
        }
        if (!count) gtk_box_append(GTK_BOX(box), gtk_label_new("—"));
    }
    gtk_stack_set_visible_child_name(e->stack, "home");
    gtk_stack_set_visible_child_name(e->header, "home");
    gtk_widget_set_visible(e->back, FALSE);
    if (e->cards->len) select_card(e, 0);
}

static void settings_changed(GtkCheckButton *b, gboolean *setting) {
    Editor *e = g_object_get_data(G_OBJECT(b), "editor");
    *setting = gtk_check_button_get_active(b);
    for (guint i = 0; i < e->docs->len; i++) configure(e->docs->pdata[i]);
    g_key_file_set_boolean(state, "Editor", gtk_check_button_get_label(b), *setting);
    persist(e);
}

static void setting(Editor *e, GtkWidget *box, const char *label, gboolean *value) {
    GtkWidget *b = gtk_check_button_new_with_label(label);
    g_object_set_data(G_OBJECT(b), "editor", e);
    if (g_key_file_has_key(state, "Editor", label, NULL))
        *value = g_key_file_get_boolean(state, "Editor", label, NULL);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(b), *value);
    g_signal_connect(b, "toggled", G_CALLBACK(settings_changed), value);
    gtk_box_append(GTK_BOX(box), b);
}

static void find_match(Editor *e, gboolean backward, gboolean incremental) {
    const char *needle = gtk_editable_get_text(GTK_EDITABLE(e->query));
    gtk_label_set_text(GTK_LABEL(e->status), "");
    guint start;
    if (!*needle || !e->active || !g_ptr_array_find(e->docs, e->active, &start)) return;
    gboolean all = gtk_check_button_get_active(GTK_CHECK_BUTTON(e->all_columns));
    guint count = all ? e->docs->len : 1;
    // Search from the selection, visit other e->columns, then e->wrap to the starting one.
    for (guint step = 0; step <= count; step++) {
        guint index = step == count ? start :
            (start + (backward ? e->docs->len - step : step)) % e->docs->len;
        Document *doc = e->docs->pdata[index];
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
        activate_title(doc);
        multiple_exit(GTK_TEXT_VIEW(doc->view));
        markup_reveal(doc->buffer, &left);
        gtk_text_buffer_select_range(doc->buffer, &to, &left);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(doc->view), &left, 0.1, FALSE, 0, 0);
        reveal_column(doc);
        g_autofree char *name = name_of(doc);
        g_autofree char *summary = g_strdup_printf("%u · %s", index + 1, name);
        gtk_label_set_text(GTK_LABEL(e->status), summary);
        return;
    }
    gtk_label_set_text(GTK_LABEL(e->status), "No matches");
}

static void search_changed(Editor *e) { find_match(e, FALSE, TRUE); }
static void next_match(Editor *e) { find_match(e, FALSE, FALSE); }
static void previous_match(Editor *e) { find_match(e, TRUE, FALSE); }

static void hide_search(Editor *e) {
    gtk_widget_set_visible(e->search_bar, FALSE);
    if (e->active) focus_doc(e->active);
}

static void search_ui(Editor *e, GtkWidget *root) {
    e->search_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_visible(e->search_bar, FALSE);
    gtk_box_append(GTK_BOX(root), e->search_bar);
    e->query = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(e->query), "Find");
    gtk_widget_set_hexpand(e->query, TRUE);
    g_signal_connect_swapped(e->query, "changed", G_CALLBACK(search_changed), e);
    g_signal_connect_swapped(e->query, "activate", G_CALLBACK(next_match), e);
    gtk_box_append(GTK_BOX(e->search_bar), e->query);
    e->all_columns = gtk_check_button_new_with_label("All columns");
    g_signal_connect_swapped(e->all_columns, "toggled", G_CALLBACK(search_changed), e);
    gtk_box_append(GTK_BOX(e->search_bar), e->all_columns);
    e->status = gtk_label_new("");
    gtk_label_set_max_width_chars(GTK_LABEL(e->status), 22);
    gtk_label_set_ellipsize(GTK_LABEL(e->status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(e->search_bar), e->status);
    gtk_box_append(GTK_BOX(e->search_bar), button("↑", G_CALLBACK(previous_match), e));
    gtk_box_append(GTK_BOX(e->search_bar), button("↓", G_CALLBACK(next_match), e));
    gtk_box_append(GTK_BOX(e->search_bar), button("×", G_CALLBACK(hide_search), e));
}

// Flow boxes wrap independently. Use actual card positions across sections.
static guint adjacent_row(Editor *e, guint index, gboolean up) {
    graphene_rect_t from;
    if (!gtk_widget_compute_bounds(e->cards->pdata[index], e->dashboard, &from)) return index;
    float best_y = G_MAXFLOAT, best_x = G_MAXFLOAT;
    guint best = index;
    for (guint i = 0; i < e->cards->len; i++) {
        graphene_rect_t to;
        if (!gtk_widget_compute_bounds(e->cards->pdata[i], e->dashboard, &to)) continue;
        float dy = up ? from.origin.y - to.origin.y : to.origin.y - from.origin.y;
        if (dy <= 0 || dy > best_y) continue;
        float dx = ABS(to.origin.x + to.size.width / 2 - from.origin.x - from.size.width / 2);
        if (dy < best_y || dx < best_x) {
            best = i;
            best_y = dy;
            best_x = dx;
        }
    }
    return best;
}

static gboolean dashboard_key(Editor *e, guint key, GdkModifierType mods) {
    if (!e->cards->len) return FALSE;
    GtkWidget *focus = gtk_window_get_focus(e->window);
    guint index;
    gboolean selected = g_ptr_array_find(e->cards, focus, &index);
    if (selected && mods == GDK_CONTROL_MASK && key == GDK_KEY_w) {
        Document *doc = g_object_get_data(G_OBJECT(focus), "opened-doc");
        if (!doc) return FALSE;
        close_doc(doc);
        return TRUE;
    }
    if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter ||
        (key == GDK_KEY_Tab && mods == GDK_CONTROL_MASK)) {
        if (!selected || (mods && mods != GDK_CONTROL_MASK)) return FALSE;
        GFile *file = g_object_get_data(G_OBJECT(focus), "file");
        if (mods == GDK_CONTROL_MASK && file) open_in_new_window(e, file);
        else g_signal_emit_by_name(focus, "clicked");
        return TRUE;
    }
    if (mods || key < GDK_KEY_Left || key > GDK_KEY_Down) return FALSE;
    if (!selected) index = 0;
    else if (key == GDK_KEY_Left) index = index ? index - 1 : 0;
    else if (key == GDK_KEY_Right) index = MIN(index + 1, e->cards->len - 1);
    else index = adjacent_row(e, index, key == GDK_KEY_Up);
    select_card(e, index);
    return TRUE;
}

static gboolean keys(GtkEventControllerKey *controller, guint key, guint code,
                     GdkModifierType mods, Editor *e) {
    GdkModifierType shortcuts_mods = mods & gtk_accelerator_get_default_mod_mask();
    if (shortcuts_mods == GDK_ALT_MASK &&
        (key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down)) {
        if (e->docs->len < 2 || gtk_stack_get_visible_child(e->stack) != e->scroll)
            return FALSE;
        GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(e->scroll));
        double step = gtk_adjustment_get_page_increment(adj);
        gtk_adjustment_set_value(adj, gtk_adjustment_get_value(adj) +
                                     (key == GDK_KEY_Page_Up ? -step : step));
        return TRUE;
    }
    if (e->active && gtk_window_get_focus(e->window) == e->active->view &&
        multiple_key(GTK_TEXT_VIEW(e->active->view), key, shortcuts_mods)) return TRUE;
    if (key == GDK_KEY_Home && shortcuts_mods == GDK_ALT_MASK) {
        home(e);
        return TRUE;
    }
    if (gtk_stack_get_visible_child(e->stack) != e->scroll && dashboard_key(e, key, shortcuts_mods))
        return TRUE;
    if (key == GDK_KEY_Escape && gtk_widget_get_visible(e->search_bar)) {
        hide_search(e);
        return TRUE;
    }
    if (key == GDK_KEY_F1) {
        shortcuts(e);
        return TRUE;
    }
    if (!(mods & GDK_CONTROL_MASK) || (mods & GDK_ALT_MASK)) return FALSE;
    gboolean editing = gtk_stack_get_visible_child(e->stack) == e->scroll && e->active;
    switch (gdk_keyval_to_lower(key)) {
    case GDK_KEY_f:
        if (!editing) return FALSE;
        if (gtk_widget_get_visible(e->search_bar))
            find_match(e, (mods & GDK_SHIFT_MASK) != 0, FALSE);
        else {
            gtk_widget_set_visible(e->search_bar, TRUE);
            gtk_widget_grab_focus(e->query);
            gtk_editable_select_region(GTK_EDITABLE(e->query), 0, -1);
            find_match(e, (mods & GDK_SHIFT_MASK) != 0, FALSE);
        }
        break;
    case GDK_KEY_l:
        if (!editing || !e->active->file || !(mods & GDK_SHIFT_MASK)) return FALSE;
        show_folder(e->active);
        break;
    case GDK_KEY_o:
        if (mods & GDK_SHIFT_MASK) {
            if (!editing || !e->active->file) return FALSE;
            open_with(e->active);
        } else choose_file(e);
        break;
    case GDK_KEY_d:
        if (!editing || !e->active->file) return FALSE;
        toggle_star(e->active);
        break;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
        if (!editing || e->docs->len < 2) return FALSE;
        widen(e->active);
        break;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
        if (!editing || e->docs->len < 2) return FALSE;
        narrow(e->active);
        break;
    case GDK_KEY_n:
        if (mods & GDK_SHIFT_MASK) {
            if (!editing) return FALSE;
            detach_column(e->active);
            break;
        }
        G_GNUC_FALLTHROUGH;
    case GDK_KEY_t:
    case GDK_KEY_Tab: open_file(e, NULL); break;
    case GDK_KEY_s:
        if (!editing) return FALSE;
        if (mods & GDK_SHIFT_MASK) save_as(e->active);
        else save(e->active);
        break;
    case GDK_KEY_w:
        if (!editing) return FALSE;
        close_doc(e->active);
        break;
    case GDK_KEY_Page_Up:
    case GDK_KEY_Page_Down: {
        guint index;
        if (!e->active || !g_ptr_array_find(e->docs, e->active, &index)) return FALSE;
        guint delta = key == GDK_KEY_Page_Up ? e->docs->len - 1 : 1;
        guint target = (index + delta) % e->docs->len;
        if (mods & GDK_SHIFT_MASK) {
            if (!editing) return FALSE;
            Document *moving = g_ptr_array_remove_index(e->docs, index);
            g_ptr_array_insert(e->docs, target, moving);
            Document *before = target ? e->docs->pdata[target - 1] : NULL;
            gtk_box_reorder_child_after(GTK_BOX(e->titles), moving->title,
                                        before ? before->title : NULL);
            gtk_box_reorder_child_after(GTK_BOX(e->columns), moving->column,
                                        before ? before->column : NULL);
            layout_columns(e);
        }
        focus_doc(e->docs->pdata[target]);
        break;
    }
    default: return FALSE;
    }
    return TRUE;
}

static void confirm_exit(GObject *source, GAsyncResult *result, gpointer data) {
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1)
        gtk_window_destroy(GTK_WINDOW(data));
}

static gboolean close_window(GtkWindow *w, Editor *e) {
    for (guint i = 0; i < e->docs->len; i++) {
        Document *doc = e->docs->pdata[i];
        if (!gtk_text_buffer_get_modified(doc->buffer)) continue;
        focus_doc(doc);
        g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("Discard all unsaved changes?");
        const char *choices[] = {"Cancel", "Discard all", NULL};
        gtk_alert_dialog_set_buttons(alert, choices);
        gtk_alert_dialog_set_cancel_button(alert, 0);
        gtk_alert_dialog_set_default_button(alert, 0);
        gtk_alert_dialog_choose(alert, e->window, NULL, confirm_exit, e->window);
        return TRUE;
    }
    return FALSE;
}

static char *admin_uri(const char *path) {
    if (!g_path_is_absolute(path)) return NULL;
    g_autofree char *escaped = g_uri_escape_string(path, "/", FALSE);
    return g_strconcat("admin://", escaped, NULL);
}

static void submit_admin_path(GtkEntry *entry, Editor *e) {
    GtkWindow *dialog = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(entry)));
    g_autofree char *uri = admin_uri(gtk_editable_get_text(GTK_EDITABLE(entry)));
    if (!uri) {
        gtk_widget_add_css_class(GTK_WIDGET(entry), "error");
        gtk_widget_grab_focus(GTK_WIDGET(entry));
        return;
    }
    g_autoptr(GFile) file = g_file_new_for_uri(uri);
    gtk_window_destroy(dialog);
    open_from_editor(e, file);
}

static void choose_admin_file(Editor *e) {
    GtkWidget *box = panel(e, "Open as Administrator");
    GtkWindow *dialog = GTK_WINDOW(gtk_widget_get_root(box));
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "/etc/hosts");
    gtk_editable_set_width_chars(GTK_EDITABLE(entry), 42);
    GtkWidget *label = gtk_label_new_with_mnemonic("Absolute file _path");
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), entry);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    GtkWidget *open = gtk_button_new_with_label("Open");
    gtk_widget_set_halign(open, GTK_ALIGN_END);
    gtk_widget_add_css_class(open, "suggested-action");
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), entry);
    gtk_box_append(GTK_BOX(box), open);

    g_signal_connect_swapped(open, "clicked", G_CALLBACK(gtk_widget_activate), entry);
    g_signal_connect(entry, "activate", G_CALLBACK(submit_admin_path), e);
    gtk_window_present(dialog);
}

static void about(Editor *e) {
    const char *authors[] = {"Pierre-Yves Luyten", NULL};
#ifdef COCONUT_FLATPAK
    const char *icon = COCONUT_APP_ID;
#else
    const char *icon = "coconut";
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (exe) {
        g_autofree char *dir = g_path_get_dirname(exe);
        g_autofree char *assets = g_build_filename(dir, "assets", NULL);
        g_autofree char *installed = g_build_filename(dir, "..", "share", "coconut", NULL);
        GtkIconTheme *theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(e->back));
        gtk_icon_theme_add_search_path(theme, g_file_test(assets, G_FILE_TEST_IS_DIR) ? assets : installed);
    }
#endif
    gtk_show_about_dialog(e->window,
        "program-name", "Coconut", "version", COCONUT_VERSION,
        "logo-icon-name", icon, "authors", authors,
        "comments", "A lightweight text editor for configuration files and notes.",
        "website", "https://github.com/pyluyten/coconut",
        "license-type", GTK_LICENSE_APACHE_2_0, NULL);
}

static void app_action(GtkButton *b, gpointer data) {
    Editor *e = g_object_get_data(G_OBJECT(b), "editor");
    GtkWidget *popup = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_POPOVER);
    gtk_popover_popdown(GTK_POPOVER(popup));
    switch (GPOINTER_TO_INT(data)) {
    case APP_NEW: open_file(e, NULL); break;
    case APP_OPEN: choose_file(e); break;
    case APP_ADMIN: choose_admin_file(e); break;
    case APP_SHORTCUTS: shortcuts(e); break;
    case APP_ABOUT: about(e); break;
    case APP_THEMES: theme_preferences(e); break;
    }
}

static Editor *new_editor(GtkApplication *app) {
    init_dashboard_style();
    Editor *e = g_new0(Editor, 1);
    e->docs = g_ptr_array_new();
    e->cards = g_ptr_array_new();
    e->numbers = TRUE;
    e->minimap = TRUE;
    e->window = GTK_WINDOW(gtk_application_window_new(app));
    g_object_set_data_full(G_OBJECT(e->window), "editor", e, free_editor);
    gtk_window_set_title(e->window, "Coconut");
    gtk_window_set_default_size(e->window, 1280, 720);
    GtkWidget *bar = gtk_header_bar_new();
    gtk_widget_add_css_class(bar, "coconut-bar");
    gtk_window_set_titlebar(e->window, bar);
    e->header = GTK_STACK(gtk_stack_new());
    GtkWidget *name = gtk_label_new("Coconut");
    gtk_widget_add_css_class(name, "title");
    gtk_stack_add_named(e->header, name, "home");
    e->titles = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    e->title_scroll = gtk_scrolled_window_new();
    GtkScrolledWindow *titles = GTK_SCROLLED_WINDOW(e->title_scroll);
    gtk_scrolled_window_set_policy(titles, GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_propagate_natural_width(titles, TRUE);
    gtk_scrolled_window_set_child(titles, e->titles);
    gtk_scrollable_set_hscroll_policy(GTK_SCROLLABLE(gtk_scrolled_window_get_child(titles)),
                                      GTK_SCROLL_NATURAL);
    gtk_stack_add_named(e->header, e->title_scroll, "documents");
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(bar), GTK_WIDGET(e->header));
    e->back = gtk_button_new_from_icon_name("go-previous-symbolic");
    gtk_widget_add_css_class(e->back, "flat");
    gtk_widget_set_tooltip_text(e->back, "Back to dashboard");
    gtk_accessible_update_property(GTK_ACCESSIBLE(e->back), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   "Back to dashboard", -1);
    g_signal_connect_swapped(e->back, "clicked", G_CALLBACK(home), e);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(bar), e->back);
    GtkWidget *options = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    const char *labels[] = {"New", "Open…", "Open as Administrator…", "Keyboard Shortcuts", "About Coconut"};
    const char *hints[] = {"Ctrl+T", "Ctrl+O", "", "F1", ""};
    for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
        if (i == APP_ADMIN && !g_strv_contains(g_vfs_get_supported_uri_schemes(g_vfs_get_default()), "admin"))
            continue;
        GtkWidget *b = gtk_button_new();
        gtk_button_set_child(GTK_BUTTON(b), action_row(labels[i], hints[i]));
        g_object_set_data(G_OBJECT(b), "editor", e);
        g_signal_connect(b, "clicked", G_CALLBACK(app_action), GUINT_TO_POINTER(i));
        gtk_box_append(GTK_BOX(options), b);
    }
    setting(e, options, "Line numbers", &e->numbers);
    setting(e, options, "Wrap lines", &e->wrap);
    setting(e, options, "Minimap", &e->minimap);
    appearance_options(e, options);
    GtkWidget *settings = menu(options);
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(settings), "open-menu-symbolic");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(bar), settings);

    e->stack = GTK_STACK(gtk_stack_new());
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *overlay = gtk_overlay_new();
    gtk_window_set_child(e->window, overlay);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), root);
    e->notice = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(e->notice), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(e->notice, "favourite-notice");
    gtk_widget_set_halign(e->notice, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(e->notice, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(e->notice, 20);
    gtk_widget_set_can_target(e->notice, FALSE);
    gtk_widget_set_visible(e->notice, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), e->notice);
    GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_INVALID, GDK_ACTION_COPY);
    GType types[] = { GTK_TYPE_WIDGET, GDK_TYPE_FILE_LIST };
    gtk_drop_target_set_gtypes(drop, types, G_N_ELEMENTS(types));
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drop), GTK_PHASE_CAPTURE);
    g_signal_connect(drop, "drop", G_CALLBACK(accept_drop), e);
    gtk_widget_add_controller(GTK_WIDGET(e->window), GTK_EVENT_CONTROLLER(drop));
    search_ui(e, root);
    gtk_widget_set_vexpand(GTK_WIDGET(e->stack), TRUE);
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(e->stack));
    GtkWidget *page = gtk_scrolled_window_new();
    gtk_widget_add_css_class(page, "dashboard");
    e->dashboard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 32);
    gtk_widget_set_margin_top(e->dashboard, 24);
    gtk_widget_set_margin_start(e->dashboard, 24);
    gtk_widget_set_margin_end(e->dashboard, 24);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page), e->dashboard);
    gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(page))), TRUE);
    gtk_stack_add_named(e->stack, page, "home");
    e->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(e->scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    e->columns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(e->scroll), e->columns);
    gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(e->scroll))), FALSE);
    gtk_stack_add_named(e->stack, e->scroll, "editor");
    GtkEventController *keyboard = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keyboard, GTK_PHASE_CAPTURE);
    g_signal_connect(keyboard, "key-pressed", G_CALLBACK(keys), e);
    gtk_widget_add_controller(GTK_WIDGET(e->window), keyboard);
    g_signal_connect(e->window, "close-request", G_CALLBACK(close_window), e);
    refresh_colors(e);
    home(e);
    gtk_window_present(e->window);
    return e;
}

static void activate(GtkApplication *app) {
    new_editor(app);
}

int main(int argc, char **argv) {
    if (argc == 2 && g_str_equal(argv[1], "--version")) {
        g_print("Coconut " COCONUT_VERSION "\n");
        return 0;
    }
    debug_files = g_strcmp0(g_getenv("COCONUT_DEBUG_FILES"), "1") == 0;
    if (debug_files) {
        GVfs *vfs = g_vfs_get_default();
        g_printerr("[Coconut] flatpak=%s vfs=%s admin=%s\n",
                   g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS) ? "yes" : "no",
                   G_OBJECT_TYPE_NAME(vfs),
                   g_strv_contains(g_vfs_get_supported_uri_schemes(vfs), "admin") ? "yes" : "no");
    }
    init_languages();
    state = g_key_file_new();
    g_autofree char *dir = g_build_filename(g_get_user_config_dir(), "coconut", NULL);
    g_mkdir_with_parents(dir, 0700);
    state_path = g_build_filename(dir, "settings.ini", NULL);
    g_key_file_load_from_file(state, state_path, G_KEY_FILE_NONE, NULL);
    GApplicationFlags flags = G_APPLICATION_HANDLES_OPEN;
    gboolean new_window = argc > 1 && g_str_equal(argv[1], "--new-window");
    if (new_window) {
        memmove(argv + 1, argv + 2, (argc - 1) * sizeof(*argv));
        argc--;
    }
    g_autoptr(GtkApplication) app = gtk_application_new(COCONUT_APP_ID, flags);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(opened), NULL);
    if (new_window && argc > 1) {
        g_autoptr(GError) error = NULL;
        if (!g_application_register(G_APPLICATION(app), NULL, &error)) {
            g_printerr("%s\n", error->message);
            return 1;
        }
        // A primary instance already creates a window on its first open.
        if (!g_application_get_is_remote(G_APPLICATION(app)))
            return g_application_run(G_APPLICATION(app), argc, argv);
        g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_object_unref);
        for (int i = 1; i < argc; i++)
            g_ptr_array_add(files, g_file_new_for_commandline_arg(argv[i]));
        g_application_open(G_APPLICATION(app), (GFile **)files->pdata, files->len, "new-window");
        g_dbus_connection_flush_sync(g_application_get_dbus_connection(G_APPLICATION(app)), NULL, NULL);
        return 0;
    }
    return g_application_run(G_APPLICATION(app), argc, argv);
}
