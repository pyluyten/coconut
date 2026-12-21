#pragma once

#include <gtksourceview/gtksource.h>

void multiple_attach(GtkTextView *view, GtkBox *column);
void multiple_exit(GtkTextView *view);
gboolean multiple_key(GtkTextView *view, guint key, GdkModifierType mods);
