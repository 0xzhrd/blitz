#ifndef DOCUMENT_H
#define DOCUMENT_H

#include <gdk/gdk.h>
#include <poppler.h>

/* ---------- The document ---------- */

#define WORD_LINE_END       1   // the last word of a printed line
#define WORD_PARAGRAPH_END  2
#define WORD_SKIP           4   // not to be read: page number, label in a figure ...
#define WORD_CAPTION        8   // part of the caption below a figure

typedef struct {
    char *text;             // UTF-8
    guint flags;
} Word;

// One picture in the document. The images are in the order of the pages.
typedef struct {
    int word_index;         // the first word of its caption, or where it stands in the text
    int page;               // PDF page (0-based), -1 for an image file
    PopplerRectangle area;  // PDF: region of the page, in points from the top left
    char *path;             // text/markdown: the image file. EPUB: its name in the zip file
} DocImage;

// "From this word on, show that image." An image can have two: where the text first
// mentions it, and at its caption.
typedef struct {
    int word_index;
    int image;              // index in images
} Cue;

typedef struct Zip Zip;

typedef struct {
    GArray *words;          // Word
    GArray *images;         // DocImage
    GArray *cues;           // Cue, sorted by word_index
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
Document* document_load(const char *filename, Progress *progress, GError **error);
void document_free(Document *doc);
const char* document_word(Document *doc, int index);
int document_image_at(Document *doc, int word_index);
int document_image_after(Document *doc, int word_index);
GdkTexture* document_render_image(Document *doc, int image_index);
int document_sentence_start(Document *doc, int word_index);
int document_next_sentence(Document *doc, int word_index);
double document_word_time(Document *doc, int word_index);
double document_time_left(Document *doc, int word_index);

/* ---------- For the files that load a document ---------- */

Document* document_new(void);
void document_add_word(Document *doc, const char *text, gsize size, guint flags);

// text.c, pdf.c, epub.c: one file for each kind of document
Document* load_text(const char *filename, GError **error);
Document* load_pdf(const char *filename, Progress *progress, GError **error);
Document* load_epub(const char *filename, Progress *progress, GError **error);
GBytes* zip_read(Zip *zip, const char *name, GError **error);
void zip_close(Zip *zip);

// mentions.c
void document_set_cues(Document *doc);

#endif
