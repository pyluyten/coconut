#pragma once

#include <gtksourceview/gtksource.h>

gboolean history_available(GFile *file);
void history_show(GtkWidget *box, GtkTextView *editor, GFile *file);
