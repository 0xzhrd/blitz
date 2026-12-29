#ifndef IMAGE_PANE_H
#define IMAGE_PANE_H

#include <gtk/gtk.h>
#include "document.h"

typedef struct ImagePane ImagePane;

ImagePane* image_pane_new(Document *doc, GtkWidget **widget);
void image_pane_close(ImagePane *pane);
gboolean image_pane_follow(ImagePane *pane, int word_index);
void image_pane_jump(ImagePane *pane, int word_index);
void image_pane_restart(ImagePane *pane);
void image_pane_set_waiting(ImagePane *pane, gboolean waiting);

#endif
