#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <poppler.h>
#include <glib.h>
#include <time.h>

typedef struct {
    int positions[3];
    int count;
} AnchorSet;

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
char* read_pdf(char *filename, long *size);
int is_suffix_position(const char *word, int pos, int len);
int is_function_word(const char *word);
int get_orthographic_score(const char *word, int pos, int len);
int find_optimal_anchor(const char *word, int word_len);
int get_bold_length(const char *word);
gboolean display_next_word(gpointer user_data);
void on_play_pause_clicked(GtkButton *button, gpointer user_data);
void on_wpm_label_update(GtkRange *range, gpointer user_data);
void on_wpm_changed(GtkRange *range, gpointer user_data);
void activate(GtkApplication *app, gpointer user_data);
