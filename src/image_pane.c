#include <stdio.h>
#include <stdlib.h>
#include "image_pane.h"

// The half of the window that shows the images. An image of a complicated page can take a
// second to draw. That happens in another thread, and the next image is prepared while the
// current one is on screen, so the window never freezes.

struct ImagePane {
    Document *doc;
    gboolean closed;        // the window is gone, only a drawing thread still needs this
    int count;
    int followed;           // image the reading position asks for
    int next;               // image that comes up after that one
    gboolean *seen;         // images that have stopped the text already
    int shown;              // image in the pane (differs from followed after using the arrows)
    gboolean waiting;       // the text has stopped for the image
    GdkTexture **textures;  // NULL unless drawn and still near the current image
    gboolean *busy;
    gboolean *failed;
    GtkWidget *picture;
    GtkWidget *label;
    GtkWidget *prev_button;
    GtkWidget *next_button;
};

static void clear_pane(gpointer item)
{
    ImagePane *pane = item;
    for(int i = 0; i < pane->count; i++) g_clear_object(&pane->textures[i]);
    g_free(pane->textures);
    g_free(pane->seen);
    g_free(pane->busy);
    g_free(pane->failed);
    document_free(pane->doc);
}

static void release_pane(gpointer pane)
{
    g_atomic_rc_box_release_full(pane, clear_pane);
}

/* ---------- Drawing in the background ---------- */

static void update(ImagePane *pane);

// Is the image on screen, or does it come next, by text or by arrow?
static gboolean is_near(ImagePane *pane, int index)
{
    return abs(index - g_atomic_int_get(&pane->shown)) <= 1 || index == g_atomic_int_get(&pane->next);
}

static void draw_in_thread(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    ImagePane *pane = task_data;
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(task), "index"));

    // dragging the progress bar runs past many images: leave out those already passed
    if(!is_near(pane, index))
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_CANCELLED, "not needed any more");
    else
        g_task_return_pointer(task, document_render_image(pane->doc, index), g_object_unref);
}

static void on_drawn(GObject *source, GAsyncResult *result, gpointer user_data)
{
    ImagePane *pane = g_task_get_task_data(G_TASK(result));
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(result), "index"));
    GError *error = NULL;
    GdkTexture *texture = g_task_propagate_pointer(G_TASK(result), &error);

    pane->busy[index] = FALSE;
    pane->failed[index] = (texture == NULL && error == NULL);
    g_clear_error(&error);
    pane->textures[index] = texture;
    if(!pane->closed) update(pane);
    g_application_release(g_application_get_default());
}

static void draw(ImagePane *pane, int index)
{
    if(index < 0 || index >= pane->count) return;
    if(pane->textures[index] != NULL || pane->busy[index] || pane->failed[index]) return;

    pane->busy[index] = TRUE;
    g_application_hold(g_application_get_default());    // do not quit in the middle of it
    GTask *task = g_task_new(NULL, NULL, on_drawn, NULL);
    g_task_set_task_data(task, g_atomic_rc_box_acquire(pane), release_pane);
    g_object_set_data(G_OBJECT(task), "index", GINT_TO_POINTER(index));
    g_task_run_in_thread(task, draw_in_thread);
    g_object_unref(task);
}

/* ---------- What the pane shows ---------- */

static void update(ImagePane *pane)
{
    int index = pane->shown;
    char text[160];
    if(index < 0)
    {
        snprintf(text, sizeof(text), "%d image%s ahead", pane->count, pane->count == 1 ? "" : "s");
        gtk_picture_set_paintable(GTK_PICTURE(pane->picture), NULL);
    }
    else
    {
        // keep the neighbours, drop the rest: a drawn image takes up to 10 MB
        for(int i = 0; i < pane->count; i++)
            if(!is_near(pane, i)) g_clear_object(&pane->textures[i]);
        gtk_picture_set_paintable(GTK_PICTURE(pane->picture), GDK_PAINTABLE(pane->textures[index]));

        int page = g_array_index(pane->doc->images, DocImage, index).page;
        int size = snprintf(text, sizeof(text), "Image %d of %d", index + 1, pane->count);
        if(page >= 0) size += snprintf(text + size, sizeof(text) - size, ", page %d", page + 1);

        if(pane->failed[index])                 snprintf(text + size, sizeof(text) - size, "  ·  cannot be shown");
        else if(pane->textures[index] == NULL)  snprintf(text + size, sizeof(text) - size, "  ·  Loading…");
        else if(pane->waiting)                  snprintf(text + size, sizeof(text) - size, "  ·  Space to read on");
    }
    gtk_label_set_text(GTK_LABEL(pane->label), text);
    gtk_widget_set_sensitive(pane->prev_button, index > 0);
    gtk_widget_set_sensitive(pane->next_button, index < pane->count - 1);

    // the image that is needed now comes first, then the one that comes up next
    if(index >= 0 && pane->textures[index] == NULL && !pane->failed[index]) draw(pane, index);
    else draw(pane, pane->next);
}

static void show_image(ImagePane *pane, int index)
{
    g_atomic_int_set(&pane->shown, index);
    update(pane);
}

static void follow(ImagePane *pane, int word_index)
{
    pane->followed = document_image_at(pane->doc, word_index);
    g_atomic_int_set(&pane->next, document_image_after(pane->doc, word_index));
}

// Called for every word. TRUE if the text has reached an image that has not been shown
// yet, and should stop. An image picked with the arrows stays until then.
gboolean image_pane_follow(ImagePane *pane, int word_index)
{
    int before = pane->followed;
    follow(pane, word_index);
    int index = pane->followed;
    if(index < 0 || index == before) return FALSE;

    gboolean is_new = !pane->seen[index];
    pane->seen[index] = TRUE;
    pane->waiting = is_new;
    show_image(pane, index);
    return is_new;
}

// After a jump to another place in the text. Images that have been seen or jumped over do
// not stop the text again, the ones ahead do.
void image_pane_jump(ImagePane *pane, int word_index)
{
    follow(pane, word_index);
    GArray *cues = pane->doc->cues;
    for(guint i = 0; i < cues->len && g_array_index(cues, Cue, i).word_index <= word_index; i++)
        pane->seen[g_array_index(cues, Cue, i).image] = TRUE;
    pane->waiting = FALSE;
    show_image(pane, pane->followed);
}

// The text starts over: every image is new again
void image_pane_restart(ImagePane *pane)
{
    for(int i = 0; i < pane->count; i++) pane->seen[i] = FALSE;
}

void image_pane_set_waiting(ImagePane *pane, gboolean waiting)
{
    if(pane->waiting == waiting) return;
    pane->waiting = waiting;
    update(pane);
}

static void on_prev_image(GtkButton *button, gpointer user_data)
{
    ImagePane *pane = user_data;
    show_image(pane, MAX(pane->shown - 1, 0));
}

static void on_next_image(GtkButton *button, gpointer user_data)
{
    ImagePane *pane = user_data;
    show_image(pane, MIN(pane->shown + 1, pane->count - 1));
}

static GtkWidget* create_arrow(const char *text, GCallback clicked, ImagePane *pane)
{
    GtkWidget *button = gtk_button_new_with_label(text);
    gtk_widget_add_css_class(button, "small-button");
    gtk_widget_set_focusable(button, FALSE);
    g_signal_connect(button, "clicked", clicked, pane);
    return button;
}

// The pane owns doc from now on
ImagePane* image_pane_new(Document *doc, GtkWidget **widget)
{
    ImagePane *pane = g_atomic_rc_box_new0(ImagePane);
    pane->doc = doc;
    pane->count = doc->images->len;
    pane->shown = -1;
    follow(pane, -1);
    pane->seen = g_new0(gboolean, pane->count);
    pane->textures = g_new0(GdkTexture *, pane->count);
    pane->busy = g_new0(gboolean, pane->count);
    pane->failed = g_new0(gboolean, pane->count);

    pane->picture = gtk_picture_new();      // scales the image to fit, keeps its proportions
    gtk_picture_set_can_shrink(GTK_PICTURE(pane->picture), TRUE);
    gtk_widget_set_vexpand(pane->picture, TRUE);
    gtk_widget_set_hexpand(pane->picture, TRUE);
    gtk_widget_set_margin_start(pane->picture, 10);
    gtk_widget_set_margin_end(pane->picture, 10);
    gtk_widget_set_margin_top(pane->picture, 10);

    pane->label = gtk_label_new(NULL);
    gtk_widget_set_hexpand(pane->label, TRUE);
    pane->prev_button = create_arrow("‹", G_CALLBACK(on_prev_image), pane);
    pane->next_button = create_arrow("›", G_CALLBACK(on_next_image), pane);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(bar), pane->prev_button);
    gtk_box_append(GTK_BOX(bar), pane->label);
    gtk_box_append(GTK_BOX(bar), pane->next_button);

    *widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(*widget), pane->picture);
    gtk_box_append(GTK_BOX(*widget), bar);
    update(pane);
    return pane;
}

void image_pane_close(ImagePane *pane)
{
    pane->closed = TRUE;
    release_pane(pane);
}
