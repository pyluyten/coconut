#include "multiple.h"

// The native insertion mark is the moving end of the block. The other
// cursors are right-gravity marks ordered from the anchor towards it.
typedef struct {
    GtkTextView *view;
    GtkTextBuffer *buffer;
    GtkWidget *banner;
    GPtrArray *marks;
    int direction;
    guint goal;
    gboolean editing;
} Multiple;

static Multiple *multiple_for(GtkTextView *view) {
    return g_object_get_data(G_OBJECT(view), "multiple");
}

static void release_multiple(gpointer data) {
    Multiple *m = data;
    g_ptr_array_unref(m->marks);
    g_free(m);
}

static GtkTextIter cursor_at(Multiple *m, guint index) {
    GtkTextIter at;
    GtkTextMark *mark = index < m->marks->len ? m->marks->pdata[index]
                                             : gtk_text_buffer_get_insert(m->buffer);
    gtk_text_buffer_get_iter_at_mark(m->buffer, &at, mark);
    return at;
}

static void update_goal(Multiple *m) {
    GtkTextIter at = cursor_at(m, m->marks->len);
    m->goal = gtk_source_view_get_visual_column(GTK_SOURCE_VIEW(m->view), &at);
}

static void pop_cursor(Multiple *m) {
    GtkTextMark *mark = g_ptr_array_remove_index(m->marks, m->marks->len - 1);
    gtk_text_buffer_delete_mark(m->buffer, mark);
}

void multiple_exit(GtkTextView *view) {
    Multiple *m = multiple_for(view);
    if (!m || !gtk_widget_get_visible(m->banner)) return;
    while (m->marks->len) pop_cursor(m);
    gtk_widget_set_visible(m->banner, FALSE);
}

static void extend(Multiple *m, int direction) {
    GtkTextIter at = cursor_at(m, m->marks->len);
    GtkTextIter next;
    if (m->marks->len && m->direction != direction) {
        next = cursor_at(m, m->marks->len - 1);
        pop_cursor(m);
    } else {
        next = at;
        gtk_text_iter_set_line_offset(&next, 0);
        if (direction > 0) gtk_text_iter_forward_visible_line(&next);
        else gtk_text_iter_backward_visible_line(&next);
        if (gtk_text_iter_get_line(&next) == gtk_text_iter_get_line(&at)) return;
        gtk_text_iter_set_line_offset(&next, 0);
        guint tab = gtk_source_view_get_tab_width(GTK_SOURCE_VIEW(m->view));
        guint col = 0;
        while (!gtk_text_iter_ends_line(&next) && col < m->goal) {
            col += gtk_text_iter_get_char(&next) == '\t' ? tab - col % tab : 1;
            gtk_text_iter_forward_cursor_position(&next);
        }
        GtkTextMark *mark = gtk_text_buffer_create_mark(m->buffer, NULL, &at, FALSE);
        gtk_text_mark_set_visible(mark, TRUE);
        g_ptr_array_add(m->marks, mark);
        m->direction = direction;
    }
    gtk_text_buffer_place_cursor(m->buffer, &next);
}

static void edit_cursors(Multiple *m, guint key) {
    gboolean erase = key == GDK_KEY_Delete || key == GDK_KEY_BackSpace;
    gboolean left = key == GDK_KEY_Left || key == GDK_KEY_BackSpace;
    m->editing = TRUE;
    if (erase) gtk_text_buffer_begin_user_action(m->buffer);
    for (guint i = 0; i <= m->marks->len; i++) {
        GtkTextIter at = cursor_at(m, i);
        GtkTextIter next = at;
        if (key == GDK_KEY_Home) gtk_text_iter_set_line_offset(&next, 0);
        else if (key == GDK_KEY_End) {
            if (!gtk_text_iter_ends_line(&next)) gtk_text_iter_forward_to_line_end(&next);
        } else if (left) {
            if (gtk_text_iter_starts_line(&at)) continue;
            gtk_text_iter_backward_cursor_position(&next);
        } else {
            if (gtk_text_iter_ends_line(&at)) continue;
            gtk_text_iter_forward_cursor_position(&next);
        }
        if (erase) gtk_text_buffer_delete(m->buffer, &at, &next);
        else if (i == m->marks->len) gtk_text_buffer_place_cursor(m->buffer, &next);
        else gtk_text_buffer_move_mark(m->buffer, m->marks->pdata[i], &next);
    }
    if (erase) gtk_text_buffer_end_user_action(m->buffer);
    m->editing = FALSE;
    update_goal(m);
}

// Mirror committed text (including composed input) before GTK inserts it at
// the primary cursor. Any buffer edit invalidates the caller's iterator.
static void mirror_insert(GtkTextBuffer *buffer, GtkTextIter *at, char *text, int len, GtkTextView *view) {
    Multiple *m = multiple_for(view);
    if (m->editing || !gtk_widget_get_visible(m->banner)) return;
    GtkTextIter primary = cursor_at(m, m->marks->len);
    if (!gtk_text_iter_equal(at, &primary) || gtk_text_buffer_get_has_selection(buffer)) {
        multiple_exit(m->view);
        return;
    }
    m->editing = TRUE;
    for (guint i = 0; i < m->marks->len; i++) {
        GtkTextIter other = cursor_at(m, i);
        gtk_text_buffer_insert(buffer, &other, text, len);
    }
    *at = cursor_at(m, m->marks->len);
    m->editing = FALSE;
}

static void inserted(GtkTextBuffer *buffer, GtkTextIter *at, char *text, int len, GtkTextView *view) {
    Multiple *m = multiple_for(view);
    if (!m->editing && gtk_widget_get_visible(m->banner)) update_goal(m);
}

static void before_delete(GtkTextBuffer *buffer, GtkTextIter *start, GtkTextIter *end, GtkTextView *view) {
    Multiple *m = multiple_for(view);
    if (!m->editing) multiple_exit(m->view);
}

static void clicked(GtkGestureClick *gesture, int count, double x, double y, GtkTextView *view) {
    multiple_exit(view);
}

gboolean multiple_key(GtkTextView *view, guint key, GdkModifierType mods) {
    Multiple *m = multiple_for(view);
    if (!m) return FALSE;
    gboolean active = gtk_widget_get_visible(m->banner);
    if (mods == GDK_CONTROL_MASK && gdk_keyval_to_lower(key) == GDK_KEY_m) {
        if (active) multiple_exit(view);
        else {
            GtkTextIter at = cursor_at(m, 0);
            gtk_text_buffer_place_cursor(m->buffer, &at);
            update_goal(m);
            gtk_widget_set_visible(m->banner, TRUE);
        }
        return TRUE;
    }
    if (!active) return FALSE;
    if (gtk_text_buffer_get_has_selection(m->buffer)) {
        multiple_exit(view);
        return FALSE;
    }
    if (key == GDK_KEY_Escape) {
        multiple_exit(view);
        return TRUE;
    }
    if (mods || key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down) {
        if (key == GDK_KEY_Left || key == GDK_KEY_Right || key == GDK_KEY_Up ||
            key == GDK_KEY_Down || key == GDK_KEY_Home || key == GDK_KEY_End ||
            (!(mods & GDK_CONTROL_MASK) && (key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down)) ||
            (mods & GDK_CONTROL_MASK && (key == GDK_KEY_f || key == GDK_KEY_a)))
            multiple_exit(view);
        return FALSE;
    }
    switch (key) {
    case GDK_KEY_Up: extend(m, -1); break;
    case GDK_KEY_Down: extend(m, 1); break;
    case GDK_KEY_BackSpace:
    case GDK_KEY_Delete:
    case GDK_KEY_Left:
    case GDK_KEY_Right:
    case GDK_KEY_Home:
    case GDK_KEY_End:
        edit_cursors(m, key);
        break;
    case GDK_KEY_Tab:
        gtk_text_buffer_insert_interactive_at_cursor(m->buffer, "\t", 1, TRUE);
        break;
    default: return FALSE;
    }
    gtk_text_view_scroll_mark_onscreen(view, gtk_text_buffer_get_insert(m->buffer));
    return TRUE;
}

void multiple_attach(GtkTextView *view, GtkBox *column) {
    Multiple *m = g_new0(Multiple, 1);
    m->view = view;
    m->buffer = gtk_text_view_get_buffer(view);
    m->marks = g_ptr_array_new();
    m->banner = gtk_label_new("MULTIPLE MODE");
    gtk_widget_add_css_class(m->banner, "heading");
    gtk_widget_add_css_class(m->banner, "multiple-mode");
    static GtkCssProvider *style;
    if (!style) {
        style = gtk_css_provider_new();
        const char *css = ".multiple-mode { background-color: #ffcc66; color: #382604; padding: 4px; font-weight: bold; }";
#if GTK_CHECK_VERSION(4, 12, 0)
        gtk_css_provider_load_from_string(style, css);
#else
        gtk_css_provider_load_from_data(style, css, -1);
#endif
        gtk_style_context_add_provider_for_display(gtk_widget_get_display(GTK_WIDGET(view)),
            GTK_STYLE_PROVIDER(style), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    gtk_widget_set_tooltip_text(m->banner, "↑ ↓ Add or remove cursors · Esc to exit");
    gtk_widget_set_visible(m->banner, FALSE);
    gtk_box_append(column, m->banner);
    g_object_set_data_full(G_OBJECT(view), "multiple", m, release_multiple);
    g_signal_connect_object(m->buffer, "insert-text", G_CALLBACK(mirror_insert), view, 0);
    g_signal_connect_object(m->buffer, "insert-text", G_CALLBACK(inserted), view, G_CONNECT_AFTER);
    g_signal_connect_object(m->buffer, "delete-range", G_CALLBACK(before_delete), view, 0);
    g_signal_connect_object(m->buffer, "undo", G_CALLBACK(multiple_exit), view, G_CONNECT_SWAPPED);
    g_signal_connect_object(m->buffer, "redo", G_CALLBACK(multiple_exit), view, G_CONNECT_SWAPPED);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(clicked), view);
    gtk_widget_add_controller(GTK_WIDGET(view), GTK_EVENT_CONTROLLER(click));
}
