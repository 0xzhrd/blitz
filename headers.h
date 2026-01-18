#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    char **words;
    int word_count;
    int current_word;
    GtkTextBuffer *buffer;
    gboolean is_paused;
    guint timer_id;
    int interval_ms;
    GtkWidget *play_button;
    GtkWidget *text_view;
} WordDisplayData;

char* read_file_content(char *filename, long *size);
char* create_word_markup(const char *word, int *anchor_index);
static gboolean display_next_word(gpointer user_data);
void on_play_pause_clicked(GtkButton *button, gpointer user_data);
void on_wpm_label_update(GtkRange *range, gpointer user_data);
void on_wpm_changed(GtkRange *range, gpointer user_data);
void activate(GtkApplication *app, gpointer user_data);
