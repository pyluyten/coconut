#include "history.h"
#include "multiple.h"

typedef struct {
    char *summary, *author, *before, *after;
} Revision;

typedef struct {
    GtkWidget *box, *previous, *next, *position, *info, *author, *restore, *changes;
    GtkRange *slider;
    GtkTextView *editor, *view;
    GtkSourceBuffer *preview;
    GPtrArray *revisions; // Newest first, as returned by git log.
    char *directory, *content;
    GCancellable *pending;
    guint debounce;
} History;

static void revision_free(gpointer data) {
    Revision *r = data;
    g_free(r->summary);
    g_free(r->author);
    g_free(r->before);
    g_free(r->after);
    g_free(r);
}

static void cancel_request(History *h) {
    g_clear_handle_id(&h->debounce, g_source_remove);
    if (h->pending) g_cancellable_cancel(h->pending);
    g_clear_object(&h->pending);
}

static void history_free(gpointer data) {
    History *h = data;
    cancel_request(h);
    g_object_unref(h->editor);
    g_ptr_array_unref(h->revisions);
    g_free(h->directory);
    g_free(h->content);
    g_free(h);
}

gboolean history_available(GFile *file) {
    if (!file || !g_file_is_native(file)) return FALSE;
    g_autoptr(GFile) dir = g_file_get_parent(file);
    while (dir) {
        g_autoptr(GFile) git = g_file_get_child(dir, ".git");
        if (g_file_query_exists(git, NULL)) return TRUE; // Also works with linked worktrees.
        GFile *parent = g_file_get_parent(dir);
        g_object_unref(dir);
        dir = parent;
    }
    return FALSE;
}

static const char *field(const char **cursor, const char *end) {
    const char *start = *cursor;
    const char *stop = memchr(start, 0, end - start);
    if (!stop) return NULL;
    *cursor = stop + 1;
    return start;
}

// NUL-separated --raw records keep paths (even those containing newlines)
// separate from commit metadata. Blob IDs survive file renames.
static gboolean parse_log(History *h, const char *p, gsize length) {
    const char *end = p + length;
    while (p < end) {
        const char *id = field(&p, end);
        const char *time = field(&p, end);
        const char *author = field(&p, end);
        const char *subject = field(&p, end);
        const char *raw = field(&p, end);
        if (!id || !time || !author || !subject || !raw || !g_str_has_prefix(raw, "\n:"))
            return FALSE;
        g_auto(GStrv) parts = g_strsplit(raw, " ", 5);
        if (g_strv_length(parts) != 5 || !field(&p, end)) return FALSE;
        if ((parts[4][0] == 'R' || parts[4][0] == 'C') && !field(&p, end)) return FALSE;
        if (!g_str_has_prefix(parts[1], "100")) continue;
        Revision *r = g_new0(Revision, 1);
        g_autoptr(GDateTime) date = g_date_time_new_from_unix_local(g_ascii_strtoll(time, NULL, 10));
        g_autofree char *stamp = date ? g_date_time_format(date, "%Y-%m-%d %H:%M") : NULL;
        r->summary = g_strdup_printf("%s · %.8s", stamp ? stamp : time, id);
        g_autofree char *line = g_strdup_printf("%s · %s", author, subject);
        r->author = g_utf8_make_valid(line, -1);
        if (g_str_has_prefix(parts[0] + 2, "100")) r->before = g_strdup(parts[2]);
        r->after = g_strdup(parts[3]);
        g_ptr_array_add(h->revisions, r);
    }
    return TRUE;
}

typedef enum { LOG, CONTENT, DIFF } Operation;
typedef struct {
    GWeakRef box;
    GCancellable *cancel;
    Operation op;
} Request;

static void selected(GtkRange *slider, History *h);
static void show_changes(History *h);
static void display(History *h, const char *text, const char *language) {
    GtkTextBuffer *buffer = GTK_TEXT_BUFFER(h->preview);
    GtkSourceLanguage *lang = language ? gtk_source_language_manager_get_language(
        gtk_source_language_manager_get_default(), language) : NULL;
    gtk_source_buffer_set_language(h->preview, lang);
    gtk_text_buffer_set_text(buffer, text, -1);
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(buffer, &start);
    gtk_text_buffer_place_cursor(buffer, &start);
    gtk_text_view_scroll_to_iter(h->view, &start, 0, TRUE, 0, 0);
}

static void display_diff(History *h, const char *text) {
    display(h, text, NULL);
    GtkTextBuffer *buffer = GTK_TEXT_BUFFER(h->preview);
    GtkTextIter line;
    gtk_text_buffer_get_start_iter(buffer, &line);
    while (!gtk_text_iter_is_end(&line)) {
        GtkTextIter end = line;
        gtk_text_iter_forward_line(&end);
        gunichar prefix = gtk_text_iter_get_char(&line);
        const char *tag = prefix == '+' ? "addition" : prefix == '-' ? "removal" :
                          prefix == '@' ? "hunk" : NULL;
        if (tag) gtk_text_buffer_apply_tag_by_name(buffer, tag, &line, &end);
        line = end;
    }
    gtk_widget_set_sensitive(h->restore, TRUE);
}

static void failed(History *h, const char *message) {
    gtk_widget_set_sensitive(h->restore, FALSE);
    if (!h->revisions->len) gtk_label_set_text(GTK_LABEL(h->position), "File history");
    display(h, message, NULL);
}

static void git_finished(GObject *source, GAsyncResult *result, gpointer data) {
    Request *request = data;
    g_autoptr(GtkWidget) box = g_weak_ref_get(&request->box);
    g_weak_ref_clear(&request->box);
    Operation op = request->op;
    g_autoptr(GCancellable) cancel = request->cancel;
    g_free(request);
    GSubprocess *git = G_SUBPROCESS(source);
    g_autoptr(GBytes) out = NULL, err = NULL;
    g_autoptr(GError) error = NULL;
    g_subprocess_communicate_finish(git, result, &out, &err, &error);
    if (g_cancellable_is_cancelled(cancel) || !box) {
        g_subprocess_force_exit(git);
        return;
    }
    History *h = g_object_get_data(G_OBJECT(box), "history");
    g_clear_object(&h->pending);
    if (error) return failed(h, error->message);
    if (!g_subprocess_get_successful(git)) {
        gsize n;
        const char *bytes = g_bytes_get_data(err, &n);
        g_autofree char *msg = n ? g_utf8_make_valid(bytes, n) : g_strdup("Git could not read this version.");
        return failed(h, msg);
    }
    gsize length;
    const char *bytes = g_bytes_get_data(out, &length);
    if (!bytes) bytes = "";
    if (op == LOG) {
        if (!parse_log(h, bytes, length)) return failed(h, "Could not read the Git history.");
        guint count = h->revisions->len;
        if (!count) return failed(h, "No committed versions of this file on the current branch.");
        gtk_range_set_range(h->slider, 1, MAX(2, count));
        gtk_widget_set_sensitive(GTK_WIDGET(h->slider), count > 1);
        gtk_range_set_value(h->slider, count);
        g_signal_connect(h->slider, "value-changed", G_CALLBACK(selected), h);
        selected(h->slider, h);
        return;
    }
    if (length > 8 * 1024 * 1024 || !g_utf8_validate(bytes, length, NULL))
        return failed(h, "Only UTF-8 previews up to 8 MiB are supported.");
    g_autofree char *text = g_strndup(bytes, length);
    if (op == CONTENT) {
        h->content = g_steal_pointer(&text);
        show_changes(h);
    } else {
        const char *hunk = strstr(text, "\n@@");
        display_diff(h, hunk ? hunk + 1 : (*text ? text : "No text changes."));
    }
}

static void run_git(History *h, Operation op, const char *const *args) {
    cancel_request(h);
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_set_cwd(launcher, h->directory);
    g_subprocess_launcher_unsetenv(launcher, "GIT_DIR");
    g_subprocess_launcher_unsetenv(launcher, "GIT_WORK_TREE");
    g_subprocess_launcher_setenv(launcher, "GIT_NO_LAZY_FETCH", "1", TRUE);
    g_subprocess_launcher_setenv(launcher, "GIT_TERMINAL_PROMPT", "0", TRUE);
    g_autoptr(GPtrArray) argv = g_ptr_array_new();
#ifdef COCONUT_FLATPAK
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!exe) return failed(h, "Could not locate bundled Git.");
    g_autofree char *bin = g_path_get_dirname(exe);
    g_autofree char *program = g_build_filename(bin, "..", "libexec", "coconut", "git", NULL);
#else
    const char *program = "git";
#endif
    const char *prefix[] = {program, "--no-pager", "--literal-pathspecs", "-c", "core.fsmonitor=false",
                            "-c", "log.showSignature=false", "-c", "color.ui=false", NULL};
    for (int i = 0; prefix[i]; i++) g_ptr_array_add(argv, (gpointer)prefix[i]);
    for (int i = 0; args[i]; i++) g_ptr_array_add(argv, (gpointer)args[i]);
    g_ptr_array_add(argv, NULL);
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) git = g_subprocess_launcher_spawnv(launcher, (const char *const *)argv->pdata, &error);
    if (!git) return failed(h, error->message);
    h->pending = g_cancellable_new();
    Request *request = g_new0(Request, 1);
    request->op = op;
    request->cancel = g_object_ref(h->pending);
    g_weak_ref_init(&request->box, h->box);
    g_subprocess_communicate_async(git, NULL, h->pending, git_finished, request);
}

static Revision *current(History *h) {
    return h->revisions->pdata[h->revisions->len - (guint)gtk_range_get_value(h->slider)];
}

static void show_changes(History *h) {
    if (!h->content) return;
    cancel_request(h);
    gtk_widget_set_sensitive(h->restore, FALSE);
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(h->changes))) {
        GtkSourceBuffer *source = GTK_SOURCE_BUFFER(gtk_text_view_get_buffer(h->editor));
        GtkSourceLanguage *language = gtk_source_buffer_get_language(source);
        display(h, h->content, language ? gtk_source_language_get_id(language) : NULL);
        gtk_widget_set_sensitive(h->restore, TRUE);
        return;
    }
    Revision *r = current(h);
    if (!r->before) {
        g_autoptr(GString) added = g_string_new(NULL);
        for (const char *p = h->content; *p; p++) {
            if (p == h->content || p[-1] == '\n') g_string_append_c(added, '+');
            g_string_append_c(added, *p);
        }
        display_diff(h, added->len ? added->str : "Empty file.");
    } else {
        display(h, "Loading changes…", NULL);
        const char *args[] = {"diff", "--no-ext-diff", "--no-textconv", "--no-color", r->before, r->after, NULL};
        run_git(h, DIFF, args);
    }
}

static gboolean load_version(gpointer data) {
    History *h = data;
    h->debounce = 0;
    const char *args[] = {"cat-file", "blob", current(h)->after, NULL};
    run_git(h, CONTENT, args);
    return G_SOURCE_REMOVE;
}

static void selected(GtkRange *slider, History *h) {
    cancel_request(h);
    g_clear_pointer(&h->content, g_free);
    guint n = gtk_range_get_value(slider);
    g_autofree char *label = g_strdup_printf("Version %u of %u", n, h->revisions->len);
    gtk_label_set_text(GTK_LABEL(h->position), label);
    gtk_label_set_text(GTK_LABEL(h->info), current(h)->summary);
    gtk_label_set_text(GTK_LABEL(h->author), current(h)->author);
    gtk_widget_set_sensitive(h->previous, n > 1);
    gtk_widget_set_sensitive(h->next, n < h->revisions->len);
    gtk_widget_set_sensitive(h->restore, FALSE);
    display(h, "Loading version…", NULL);
    h->debounce = g_timeout_add(75, load_version, h);
}

static void step(GtkButton *button, History *h) {
    double delta = GTK_WIDGET(button) == h->previous ? -1 : 1;
    gtk_range_set_value(h->slider, gtk_range_get_value(h->slider) + delta);
}

static void restore(History *h) {
    if (!h->content) return;
    multiple_exit(h->editor);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(h->editor);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    gtk_text_buffer_begin_user_action(buffer);
    gtk_text_buffer_delete(buffer, &start, &end);
    gtk_text_buffer_insert(buffer, &start, h->content, -1);
    gtk_text_buffer_get_start_iter(buffer, &start);
    gtk_text_buffer_place_cursor(buffer, &start);
    gtk_text_buffer_end_user_action(buffer);
    gtk_window_destroy(GTK_WINDOW(gtk_widget_get_root(h->box)));
}

static void confirmed(GObject *source, GAsyncResult *result, gpointer data) {
    g_autoptr(GtkWidget) box = data;
    int response = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL);
    if (response == 1 && gtk_widget_get_root(box))
        restore(g_object_get_data(G_OBJECT(box), "history"));
}

static void request_restore(History *h) {
    if (!gtk_text_buffer_get_modified(gtk_text_view_get_buffer(h->editor)))
        return restore(h);
    g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("Replace unsaved changes?");
    gtk_alert_dialog_set_detail(alert, "You can undo the replacement with Ctrl+Z. Save to update the file on disk.");
    const char *buttons[] = {"Cancel", "Restore", NULL};
    gtk_alert_dialog_set_buttons(alert, buttons);
    gtk_alert_dialog_set_cancel_button(alert, 0);
    gtk_alert_dialog_set_default_button(alert, 0);
    gtk_alert_dialog_choose(alert, GTK_WINDOW(gtk_widget_get_root(h->box)), NULL, confirmed, g_object_ref(h->box));
}

void history_show(GtkWidget *box, GtkTextView *editor, GFile *file) {
    History *h = g_new0(History, 1);
    h->box = box;
    h->editor = g_object_ref(editor);
    h->revisions = g_ptr_array_new_with_free_func(revision_free);
    g_autoptr(GFile) parent = g_file_get_parent(file);
    h->directory = g_file_get_path(parent);
    g_object_set_data_full(G_OBJECT(box), "history", h, history_free);
    GtkWindow *dialog = GTK_WINDOW(gtk_widget_get_root(box));
    gtk_window_set_default_size(dialog, 820, 640);

    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    h->previous = gtk_button_new_from_icon_name("go-previous-symbolic");
    h->next = gtk_button_new_from_icon_name("go-next-symbolic");
    gtk_widget_set_tooltip_text(h->previous, "Older version");
    gtk_widget_set_tooltip_text(h->next, "Newer version");
    gtk_widget_set_sensitive(h->previous, FALSE);
    gtk_widget_set_sensitive(h->next, FALSE);
    g_signal_connect(h->previous, "clicked", G_CALLBACK(step), h);
    g_signal_connect(h->next, "clicked", G_CALLBACK(step), h);
    h->position = gtk_label_new("Loading history…");
    gtk_widget_add_css_class(h->position, "heading");
    gtk_widget_set_hexpand(h->position, TRUE);
    gtk_box_append(GTK_BOX(nav), h->previous);
    gtk_box_append(GTK_BOX(nav), h->position);
    gtk_box_append(GTK_BOX(nav), h->next);
    gtk_box_append(GTK_BOX(box), nav);
    h->slider = GTK_RANGE(gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1, 2, 1));
    gtk_range_set_round_digits(h->slider, 0);
    gtk_range_set_increments(h->slider, 1, 1);
    gtk_widget_set_sensitive(GTK_WIDGET(h->slider), FALSE);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(h->slider));
    h->info = gtk_label_new(NULL);
    h->author = gtk_label_new(NULL);
    gtk_label_set_single_line_mode(GTK_LABEL(h->author), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(h->author), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(h->author, "dim-label");
    gtk_box_append(GTK_BOX(box), h->info);
    gtk_box_append(GTK_BOX(box), h->author);

    GtkWidget *modes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_halign(modes, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(modes, "linked");
    h->changes = gtk_toggle_button_new_with_label("Changes");
    GtkWidget *full = gtk_toggle_button_new_with_label("Preview");
    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(full), GTK_TOGGLE_BUTTON(h->changes));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(h->changes), TRUE);
    g_signal_connect_swapped(h->changes, "toggled", G_CALLBACK(show_changes), h);
    gtk_box_append(GTK_BOX(modes), h->changes);
    gtk_box_append(GTK_BOX(modes), full);
    gtk_box_append(GTK_BOX(box), modes);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *view = gtk_source_view_new();
    h->view = GTK_TEXT_VIEW(view);
    gtk_text_view_set_editable(h->view, FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), 10);
    h->preview = GTK_SOURCE_BUFFER(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)));
    gtk_text_buffer_set_enable_undo(GTK_TEXT_BUFFER(h->preview), FALSE);
    GtkSourceBuffer *source = GTK_SOURCE_BUFFER(gtk_text_view_get_buffer(editor));
    GtkSourceStyleScheme *scheme = gtk_source_buffer_get_style_scheme(source);
    gtk_source_buffer_set_style_scheme(h->preview, scheme);
    gboolean dark = scheme && g_strcmp0(gtk_source_style_scheme_get_metadata(scheme, "variant"), "dark") == 0;
    gtk_text_buffer_create_tag(GTK_TEXT_BUFFER(h->preview), "addition",
        "paragraph-background", dark ? "#17392e" : "#e4f6e9",
        "foreground", dark ? "#91e5b3" : "#13643b", NULL);
    gtk_text_buffer_create_tag(GTK_TEXT_BUFFER(h->preview), "removal",
        "paragraph-background", dark ? "#492531" : "#fde8eb",
        "foreground", dark ? "#ffacb7" : "#a3223a", NULL);
    gtk_text_buffer_create_tag(GTK_TEXT_BUFFER(h->preview), "hunk",
        "paragraph-background", dark ? "#223850" : "#e4effb",
        "foreground", dark ? "#94c6ff" : "#205f9b", NULL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
    gtk_box_append(GTK_BOX(box), scroll);

    h->restore = gtk_button_new_with_label("Restore this version");
    gtk_widget_add_css_class(h->restore, "suggested-action");
    gtk_widget_set_halign(h->restore, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(h->restore, "pill");
    gtk_widget_set_sensitive(h->restore, FALSE);
    gtk_widget_set_tooltip_text(h->restore, "Replace the editor text. Save to write it to disk.");
    g_signal_connect_swapped(h->restore, "clicked", G_CALLBACK(request_restore), h);
    gtk_box_append(GTK_BOX(box), h->restore);
    gtk_window_present(dialog);

    g_autofree char *name = g_file_get_basename(file);
    const char *args[] = {"log", "--follow", "--no-notes", "--no-decorate", "--encoding=UTF-8",
                          "--diff-filter=ACMRT", "--raw", "--no-abbrev", "--no-ext-diff",
                          "--no-textconv", "--format=%H%x00%at%x00%an%x00%s", "-z", "--", name, NULL};
    run_git(h, LOG, args);
}
