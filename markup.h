#pragma once

#include <gtksourceview/gtksource.h>

void markup_attach(GtkTextView *view);
void markup_reveal(GtkTextBuffer *buffer, const GtkTextIter *at);
gboolean markup_key(GtkTextView *view, guint key, GdkModifierType mods);
