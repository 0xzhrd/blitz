#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <poppler.h>
#include <glib.h>
#include <math.h>

#define DEFAULT_WPM 240

/* ---------- The document ---------- */

#define WORD_LINE_END       1   // the last word of a printed line
#define WORD_PARAGRAPH_END  2
#define WORD_SKIP           4   // not to be read: page number, label in a figure ...

typedef struct {
    char *text;             // UTF-8
    guint flags;
} Word;

// One picture in the document and the word at which it comes on screen
typedef struct {
    int word_index;         // shown from this word until the next image's word_index
    int page;               // PDF page (0-based), -1 for an image file
    PopplerRectangle area;  // PDF: region of the page, in points from the top left
    char *path;             // text/markdown: the image file. EPUB: its name in the zip file
} DocImage;

typedef struct Zip Zip;

typedef struct {
    GArray *words;          // Word
    GArray *images;         // DocImage, sorted by word_index
    double *time;           // time[i]: reading time of all words before word i, 1 = a plain word
    PopplerDocument *pdf;   // stays open so images are rendered only when needed
    Zip *zip;               // the same for EPUB
    GMutex lock;            // Poppler can render only one thing at a time
} Document;

// Shared with the thread that loads the document
typedef struct {
    gint done;
    gint total;
    GCancellable *cancellable;
} Progress;

// document.c
Document* document_new(void);
void document_free(Document *doc);
void document_add_word(Document *doc, const char *text, gsize size, guint flags);
const char* document_word(Document *doc, int index);
Document* document_load(const char *filename, Progress *progress, GError **error);
int document_image_at(Document *doc, int word_index);
GdkTexture* document_render_image(Document *doc, int image_index);
int document_sentence_start(Document *doc, int word_index);
int document_next_sentence(Document *doc, int word_index);
double document_word_time(Document *doc, int word_index);
double document_time_left(Document *doc, int word_index);

// pdf.c, epub.c
Document* load_pdf(const char *filename, Progress *progress, GError **error);
Document* load_epub(const char *filename, Progress *progress, GError **error);
GBytes* zip_read(Zip *zip, const char *name, GError **error);
void zip_close(Zip *zip);

/* ---------- The letters that give a word away ---------- */

// The letters shown in red, counted in characters of the word
typedef struct {
    int start;
    int count;
} Anchor;

// orthographic.c
Anchor find_anchor(const char *word);
double anchor_certainty(const char *letters, int length, int from, int count);

// lexicon.c
void lexicon_init(void);
double lexicon_frequency(const char *word);
double lexicon_rivals(const char *letters, int length, int from, int count);

/* ---------- The window ---------- */

typedef struct ImagePane ImagePane;

typedef struct {
    Document *doc;
    int current_word;       // word on screen, -1 before the first one
    guint timer_id;         // 0 whenever the text is not advancing
    int wpm;
    GtkWidget *play_button;
    GtkWidget *word_area;
    GtkWidget *progress;    // the bar that shows and sets the position
    GtkWidget *progress_label;
    ImagePane *images;      // NULL if the document has no images
} WordDisplayData;

// images.c
ImagePane* image_pane_new(Document *doc, GtkWidget **widget);
void image_pane_close(ImagePane *pane);
gboolean image_pane_follow(ImagePane *pane, int word_index);
void image_pane_jump(ImagePane *pane, int word_index);
void image_pane_restart(ImagePane *pane);
void image_pane_set_waiting(ImagePane *pane, gboolean waiting);

// wpm.c
gboolean display_next_word(gpointer user_data);
void on_play_pause_clicked(GtkButton *button, gpointer user_data);
void on_wpm_label_update(GtkRange *range, gpointer user_data);
void on_wpm_changed(GtkRange *range, gpointer user_data);
void activate(GtkApplication *app, gpointer user_data);
