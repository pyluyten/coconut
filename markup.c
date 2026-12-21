#include "markup.h"

static char *line_text(GtkTextBuffer *buffer, int line) {
    GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_line(buffer, &start, line);
    end = start;
    if (!gtk_text_iter_ends_line(&end)) gtk_text_iter_forward_to_line_end(&end);
    return gtk_text_buffer_get_text(buffer, &start, &end, TRUE);
}

static const char *skip_indent(const char *text) {
    return text + strspn(text, " \t");
}

static int heading_level(const char *line, gboolean org) {
    const char *p = org ? line : skip_indent(line);
    if (!org && p - line > 3) return 0;
    int level = strspn(p, org ? "*" : "#");
    if (!org && level > 6) return 0;
    return !p[level] || g_ascii_isspace(p[level]) ? level : 0;
}

// Track fenced blocks while looking for the next heading at the same level.
typedef struct {
    char marker;
    int length;
} Fence;

static gboolean code_line(Fence *fence, const char *line, gboolean org) {
    const char *p = skip_indent(line);
    if (org) {
        if (fence->marker) {
            if (!g_ascii_strncasecmp(p, "#+end_", 6)) fence->marker = 0;
            return TRUE;
        }
        if (!g_ascii_strncasecmp(p, "#+begin_", 8)) fence->marker = '#';
        return fence->marker != 0;
    }
    int length = *p == '`' || *p == '~' ? strspn(p, *p == '~' ? "~" : "`") : 0;
    if (fence->marker) {
        if (*p == fence->marker && length >= fence->length && !*skip_indent(p + length))
            fence->marker = 0;
        return TRUE;
    }
    if (length < 3 || p - line > 3) return FALSE;
    fence->marker = *p;
    fence->length = length;
    return TRUE;
}

static gboolean is_fold(GtkTextTag *tag) {
    return g_object_get_data(G_OBJECT(tag), "coconut-fold") != NULL;
}

void markup_reveal(GtkTextBuffer *buffer, const GtkTextIter *at) {
    g_autoptr(GSList) tags = gtk_text_iter_get_tags(at);
    for (GSList *item = tags; item; item = item->next)
        if (is_fold(item->data))
            gtk_text_tag_table_remove(gtk_text_buffer_get_tag_table(buffer), item->data);
}

// Removing a heading must not leave the following text permanently hidden.
static void reveal_heading(GtkTextBuffer *buffer, const GtkTextIter *at) {
    GtkTextIter body = *at;
    if (!gtk_text_iter_forward_line(&body)) return;
    g_autoptr(GSList) tags = gtk_text_iter_get_toggled_tags(&body, TRUE);
    for (GSList *item = tags; item; item = item->next)
        if (is_fold(item->data))
            gtk_text_tag_table_remove(gtk_text_buffer_get_tag_table(buffer), item->data);
}

static void before_delete(GtkTextBuffer *buffer, GtkTextIter *start, GtkTextIter *end, gpointer data) {
    reveal_heading(buffer, start);
    if (gtk_text_iter_get_line(start) != gtk_text_iter_get_line(end)) {
        markup_reveal(buffer, end);
        reveal_heading(buffer, end);
    }
}

static void before_insert(GtkTextBuffer *buffer, GtkTextIter *at, char *text, int len, gpointer data) {
    reveal_heading(buffer, at);
}

static gboolean toggle_heading(GtkTextBuffer *buffer, int line, int level, gboolean org) {
    int count = gtk_text_buffer_get_line_count(buffer);
    if (line + 1 >= count) return TRUE;
    GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_line(buffer, &start, line + 1);
    g_autoptr(GSList) tags = gtk_text_iter_get_toggled_tags(&start, TRUE);
    for (GSList *item = tags; item; item = item->next) {
        if (is_fold(item->data)) {
            gtk_text_tag_table_remove(gtk_text_buffer_get_tag_table(buffer), item->data);
            return TRUE;
        }
    }

    Fence fence = {0};
    int stop = line + 1;
    for (; stop < count; stop++) {
        g_autofree char *text = line_text(buffer, stop);
        if (code_line(&fence, text, org)) continue;
        int next = heading_level(text, org);
        if (next && next <= level) break;
    }
    if (stop == count) gtk_text_buffer_get_end_iter(buffer, &end);
    else gtk_text_buffer_get_iter_at_line(buffer, &end, stop);
    if (gtk_text_iter_equal(&start, &end)) return TRUE;
    if (!g_object_get_data(G_OBJECT(buffer), "fold-handlers")) {
        g_signal_connect(buffer, "delete-range", G_CALLBACK(before_delete), NULL);
        g_signal_connect(buffer, "insert-text", G_CALLBACK(before_insert), NULL);
        g_object_set_data(G_OBJECT(buffer), "fold-handlers", GINT_TO_POINTER(1));
    }
    GtkTextTag *tag = gtk_text_buffer_create_tag(buffer, NULL, "invisible", TRUE, NULL);
    g_object_set_data(G_OBJECT(tag), "coconut-fold", GINT_TO_POINTER(1));
    gtk_text_buffer_apply_tag(buffer, tag, &start, &end);
    return TRUE;
}

// Replace a range as one undoable edit, keeping the cursor at a character offset.
static void replace(GtkTextBuffer *buffer, GtkTextIter start, GtkTextIter end,
                    const char *text, int cursor) {
    g_autofree char *old = gtk_text_buffer_get_text(buffer, &start, &end, TRUE);
    gboolean changed = !g_str_equal(old, text);
    if (changed) {
        gtk_text_buffer_begin_user_action(buffer);
        gtk_text_buffer_delete(buffer, &start, &end);
        gtk_text_buffer_insert(buffer, &start, text, -1);
    }
    gtk_text_buffer_get_iter_at_offset(buffer, &start, cursor);
    gtk_text_buffer_place_cursor(buffer, &start);
    if (changed) gtk_text_buffer_end_user_action(buffer);
}

static gboolean cycle_checkbox(GtkTextBuffer *buffer, GtkTextIter cursor,
                               const char *text, gboolean org, int direction) {
    const char *p = skip_indent(text);
    if (g_ascii_isdigit(*p)) {
        p += strspn(p, "0123456789");
        if (*p != '.' && *p != ')') return FALSE;
    } else if (!*p || !strchr("-+*", *p) || (org && p == text && *p == '*')) {
        return FALSE;
    }
    if (!g_ascii_isspace(p[1])) return FALSE;
    p = skip_indent(p + 1);
    int state = 0, length = 0;
    if (*p == '[' && p[1] && strchr(" xX-", p[1]) && p[2] == ']' &&
        (!p[3] || g_ascii_isspace(p[3]))) {
        state = p[1] == 'x' || p[1] == 'X' ? 2 : 1;
        length = 3 + (p[3] == ' ');
    }
    const char *next[] = {"", "[ ] ", org ? "[X] " : "[x] "};
    const char *box = next[(state + direction + 3) % 3];
    GtkTextIter start = cursor, end;
    gtk_text_iter_set_line_offset(&start, p - text);
    end = start;
    gtk_text_iter_forward_chars(&end, length);
    int pos = gtk_text_iter_get_offset(&cursor);
    int base = gtk_text_iter_get_offset(&start);
    if (pos >= base) pos = MAX(pos - length, base) + strlen(box);
    replace(buffer, start, end, box, pos);
    return TRUE;
}

typedef struct {
    char *indent;
    GPtrArray *cells;
    gboolean divider;
} Row;

static void free_row(gpointer data) {
    Row *row = data;
    g_free(row->indent);
    g_ptr_array_unref(row->cells);
    g_free(row);
}

static Row *new_row(const char *indent) {
    Row *row = g_new0(Row, 1);
    row->indent = g_strdup(indent);
    row->cells = g_ptr_array_new_with_free_func(g_free);
    return row;
}

static gboolean divider_cell(const char *cell) {
    if (*cell == ':') cell++;
    if (*cell != '-') return FALSE;
    cell += strspn(cell, "-");
    return !*cell || (*cell == ':' && !cell[1]);
}

// Treat escaped pipes and pipes in Markdown code spans as cell contents.
static Row *parse_row(const char *line, gboolean org, int offset, int *column) {
    const char *first = skip_indent(line);
    g_autofree char *indent = g_strndup(line, first - line);
    Row *row = new_row(indent);
    const char *cell = first + (*first == '|');
    const char *p = cell;
    gboolean org_rule = org && *cell && strspn(cell, " -+|:\t") == strlen(cell) && strchr(cell, '-');
    row->divider = TRUE;
    while (TRUE) {
        if (*p == '\\' && p[1]) { p += 2; continue; }
        if (!org && *p == '`') {
            const char *close = strchr(p + 1, '`');
            if (close) { p = close + 1; continue; }
        }
        if (*p && *p != '|' && !(org_rule && *p == '+')) { p++; continue; }
        if (!*p && row->cells->len && !*skip_indent(cell)) break;
        char *value = g_strstrip(g_strndup(cell, p - cell));
        row->divider &= divider_cell(value);
        if (column && cell - line <= offset) *column = row->cells->len;
        g_ptr_array_add(row->cells, value);
        if (!*p) break;
        cell = ++p;
    }
    return row;
}

static int display_width(const char *text) {
    int width = 0;
    for (; *text; text = g_utf8_next_char(text)) {
        gunichar c = g_utf8_get_char(text);
        if (!g_unichar_iszerowidth(c)) width += g_unichar_iswide(c) ? 2 : 1;
    }
    return width;
}

static void format_table(GtkTextBuffer *buffer, GPtrArray *rows, int first, int last,
                         int count, int target, int column, gboolean org) {
    g_autofree int *widths = g_new0(int, count);
    for (int i = 0; i < (int)rows->len; i++) {
        Row *row = rows->pdata[i];
        for (int j = 0; j < count; j++) {
            const char *value = row->cells->pdata[j];
            int width = row->divider ? 3 + (*value == ':') + g_str_has_suffix(value, ":")
                                     : display_width(value);
            widths[j] = MAX(widths[j], MAX(3, width));
        }
    }
    GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_line(buffer, &start, first);
    gtk_text_buffer_get_iter_at_line(buffer, &end, last);
    gtk_text_iter_forward_to_line_end(&end);
    GtkTextIter newline = start;
    gtk_text_iter_forward_to_line_end(&newline);
    const char *sep = gtk_text_iter_get_char(&newline) == '\r' ? "\r\n" : "\n";
    g_autoptr(GString) out = g_string_new(NULL);
    int cursor = gtk_text_iter_get_offset(&start);
    for (int i = 0; i < (int)rows->len; i++) {
        Row *row = rows->pdata[i];
        if (i) g_string_append(out, sep);
        g_string_append(out, row->indent);
        g_string_append_c(out, '|');
        for (int j = 0; j < count; j++) {
            const char *value = row->cells->pdata[j];
            if (!org || !row->divider) g_string_append_c(out, ' ');
            if (i == target && j == column) cursor += g_utf8_strlen(out->str, out->len);
            if (row->divider) {
                gboolean left = *value == ':', right = g_str_has_suffix(value, ":");
                if (left) g_string_append_c(out, ':');
                int length = widths[j] + (org ? 2 : 0) - left - right;
                for (int k = 0; k < length; k++) g_string_append_c(out, '-');
                if (right) g_string_append_c(out, ':');
                if (!org) g_string_append_c(out, ' ');
            } else {
                g_string_append(out, value);
                for (int k = display_width(value); k <= widths[j]; k++) g_string_append_c(out, ' ');
            }
            g_string_append_c(out, org && row->divider && j + 1 < count ? '+' : '|');
        }
    }
    replace(buffer, start, end, out->str, cursor);
}

static gboolean table_line(GtkTextBuffer *buffer, int line, gboolean bordered) {
    g_autofree char *text = line_text(buffer, line);
    const char *p = skip_indent(text);
    return bordered ? *p == '|' : *p != '|' && strchr(p, '|') != NULL;
}

static gboolean edit_table(GtkTextBuffer *buffer, GtkTextIter cursor, gboolean org,
                           gboolean bordered, gboolean swap, int direction) {
    int line = gtk_text_iter_get_line(&cursor);
    int first = line, last = line, lines = gtk_text_buffer_get_line_count(buffer);
    while (first > 0 && table_line(buffer, first - 1, bordered)) first--;
    while (last + 1 < lines && table_line(buffer, last + 1, bordered)) last++;
    g_autoptr(GPtrArray) rows = g_ptr_array_new_with_free_func(free_row);
    int count = 0, column = 0, target = line - first;
    gboolean divider = FALSE;
    for (int i = first; i <= last; i++) {
        g_autofree char *text = line_text(buffer, i);
        Row *row = parse_row(text, org, gtk_text_iter_get_line_index(&cursor),
                             i == line ? &column : NULL);
        g_ptr_array_add(rows, row);
        count = MAX(count, (int)row->cells->len);
        divider |= row->divider;
    }
    // A pipe in ordinary Markdown prose is not enough to identify a table.
    if (!bordered && !divider) return FALSE;
    Row *current = rows->pdata[target];
    if (count == 1 && !swap && direction > 0) count++;
    int source = column;
    if (swap) {
        column = CLAMP(column + direction, 0, count - 1);
    } else {
        column += direction;
        if (column < 0 || column >= count || current->divider) {
            do {
                target += direction;
            } while (target >= 0 && target < (int)rows->len && ((Row *)rows->pdata[target])->divider);
            column = direction > 0 ? 0 : count - 1;
            if (target < 0) { target = 0; column = 0; }
            if (target == (int)rows->len) g_ptr_array_add(rows, new_row(current->indent));
        }
    }
    for (guint i = 0; i < rows->len; i++) {
        Row *row = rows->pdata[i];
        while ((int)row->cells->len < count) g_ptr_array_add(row->cells, g_strdup(""));
        if (swap) {
            gpointer tmp = row->cells->pdata[source];
            row->cells->pdata[source] = row->cells->pdata[column];
            row->cells->pdata[column] = tmp;
        }
    }
    format_table(buffer, rows, first, last, count, target, column, org);
    return TRUE;
}

gboolean markup_key(GtkTextView *view, guint key, GdkModifierType mods) {
    mods &= gtk_accelerator_get_default_mod_mask();
    gboolean tab = (key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab) &&
                   (mods == 0 || mods == GDK_SHIFT_MASK);
    gboolean alt = (key == GDK_KEY_Left || key == GDK_KEY_Right) && mods == GDK_ALT_MASK;
    if (!tab && !alt) return FALSE;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    if (!gtk_text_view_get_editable(view) || gtk_text_buffer_get_has_selection(buffer)) return FALSE;
    GtkSourceLanguage *language = gtk_source_buffer_get_language(GTK_SOURCE_BUFFER(buffer));
    if (!language) return FALSE;
    const char *id = gtk_source_language_get_id(language);
    gboolean org = g_str_equal(id, "org");
    if (!org && !g_str_equal(id, "markdown")) return FALSE;

    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(buffer, &cursor, gtk_text_buffer_get_insert(buffer));
    int line = gtk_text_iter_get_line(&cursor);
    g_autofree char *text = line_text(buffer, line);
    int direction = key == GDK_KEY_Left || key == GDK_KEY_ISO_Left_Tab || (mods & GDK_SHIFT_MASK) ? -1 : 1;
    int level = heading_level(text, org);
    gboolean bordered = *skip_indent(text) == '|';
    gboolean table = bordered || (!org && strchr(text, '|'));
    if (!table && !(level && tab && direction > 0) && !alt) return FALSE;

    Fence fence = {0};
    GtkTextIter scan;
    gtk_text_buffer_get_start_iter(buffer, &scan);
    for (int i = 0; i < line; i++) {
        GtkTextIter previous = scan;
        gtk_text_iter_forward_line(&scan);
        g_autofree char *content = gtk_text_buffer_get_text(buffer, &previous, &scan, TRUE);
        code_line(&fence, g_strchomp(content), org);
    }
    if (code_line(&fence, text, org)) return FALSE;
    gboolean handled;
    if (level && tab && direction > 0) handled = toggle_heading(buffer, line, level, org);
    else if (table && edit_table(buffer, cursor, org, bordered, alt, direction)) handled = TRUE;
    else handled = alt && cycle_checkbox(buffer, cursor, text, org, direction);
    if (handled) gtk_text_view_scroll_mark_onscreen(view, gtk_text_buffer_get_insert(buffer));
    return handled;
}

static gboolean key_pressed(GtkEventControllerKey *controller, guint key, guint code,
                            GdkModifierType mods, GtkTextView *view) {
    return markup_key(view, key, mods);
}

void markup_attach(GtkTextView *view) {
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(key_pressed), view);
    gtk_widget_add_controller(GTK_WIDGET(view), keys);
}
