#ifndef WINDOW_H
#define WINDOW_H

#include <gtk/gtk.h>

// Opens the window and the document. user_data is the file name.
void activate(GtkApplication *app, gpointer user_data);

#endif
