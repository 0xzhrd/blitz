// Checks everything behind the window. Run it with: make test

#include <cairo-pdf.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "document.h"
#include "orthographic.h"

static int n_checks = 0;
static int n_failed = 0;
static char *folder;        // for the files the tests write

#define CHECK(condition) check((condition) != 0, #condition, __LINE__)

static void check(gboolean ok, const char *what, int line)
{
    n_checks++;
    if(ok) return;
    n_failed++;
    printf("  FAILED, line %d: %s\n", line, what);
}

/* ---------- Helpers ---------- */

static Document* load(const char *path)
{
    Progress progress = {0, 0, g_cancellable_new()};
    GError *error = NULL;
    Document *doc = document_load(path, &progress, &error);
    if(error != NULL) printf("  %s: %s\n", path, error->message);
    g_clear_error(&error);
    g_object_unref(progress.cancellable);
    return doc;
}

static Document* load_from_text(const char *text)
{
    char *path = g_build_filename(folder, "test.md", NULL);
    g_file_set_contents(path, text, -1, NULL);
    Document *doc = load(path);
    g_unlink(path);
    g_free(path);
    return doc;
}

static int count_words(Document *doc, const char *text)
{
    int count = 0;
    for(guint i = 0; i < doc->words->len; i++) if(strcmp(document_word(doc, i), text) == 0) count++;
    return count;
}

static gboolean anchor_is(const char *word, int start, int count)
{
    Anchor anchor = find_anchor(word);
    if(anchor.start == start && anchor.count == count) return TRUE;
    printf("  %s: %d letters from %d\n", word, anchor.count, anchor.start);
    return FALSE;
}

// The cues of a document as text: "image:word image:word ...". Images count from 1.
static gboolean cues_are(Document *doc, const char *expected)
{
    GString *found = g_string_new(NULL);
    for(guint i = 0; i < doc->cues->len; i++)
    {
        Cue *cue = &g_array_index(doc->cues, Cue, i);
        g_string_append_printf(found, "%s%d:%s", i == 0 ? "" : " ", cue->image + 1, document_word(doc, cue->word_index));
    }
    gboolean same = strcmp(found->str, expected) == 0;
    if(!same) printf("  expected  %s\n  found     %s\n", expected, found->str);
    g_string_free(found, TRUE);
    return same;
}

// Text in front of figures 1 to 4, which stand at the end of the document
static gboolean mentions_are(const char *text, const char *expected)
{
    char *all = g_strconcat(text, "\n\n"
        "![](one.png)\nFigure 1: like Figure 4\n\n![](two.png)\nFigure 2: b\n\n"
        "![](one.png)\nFigure 3: c\n\n![](two.png)\nFigure 4: d\n", NULL);
    Document *doc = load_from_text(all);
    char *cues = g_strconcat(expected, *expected != '\0' ? " " : "", "1:Figure 2:Figure 3:Figure 4:Figure", NULL);
    gboolean same = cues_are(doc, cues);
    g_free(cues);
    g_free(all);
    document_free(doc);
    return same;
}

/* ---------- The tests ---------- */

static void test_anchors(void)
{
    CHECK(anchor_is("a", 0, 1));
    CHECK(find_anchor("reading").count >= 2);
    CHECK(find_anchor("reading").count <= 4);
    CHECK(find_anchor("(reading),").start == find_anchor("reading").start + 1);
    CHECK(lexicon_frequency("the") > lexicon_frequency("reading"));
    CHECK(lexicon_frequency("reading") > lexicon_frequency("zzxqj"));

    const char *odd[] = {"", "-", "...", "1984", "\xC3\xA9t\xC3\xA9", "\xE4\xB8\xAD\xE6\x96\x87", "don't", "x=y"};
    for(guint i = 0; i < G_N_ELEMENTS(odd); i++)
    {
        Anchor anchor = find_anchor(odd[i]);
        CHECK(anchor.start >= 0 && anchor.count >= 0);
        CHECK(anchor.start + anchor.count <= (int)g_utf8_strlen(odd[i], -1));
    }
}

static void test_text(void)
{
    Document *doc = load_from_text("Dr. Smith came home. He read a mar-\nvellous book!\n\nThe end");
    CHECK(count_words(doc, "marvellous") == 1);
    CHECK(document_sentence_start(doc, 2) == 0);                // "Dr." does not end the sentence
    CHECK(document_sentence_start(doc, 6) == 4);
    CHECK(document_next_sentence(doc, 0) == 4);
    CHECK(document_word_time(doc, 3) > document_word_time(doc, 4));     // "home." is followed by a pause
    CHECK(document_time_left(doc, 0) > document_time_left(doc, 5));
    CHECK(fabs(document_time_left(doc, doc->words->len - 1)) <= document_word_time(doc, doc->words->len - 1));
    CHECK(doc->images->len == 0 && document_image_at(doc, 3) == -1);
    document_free(doc);
}

static void test_mentions(void)
{
    // the figure comes up at its number, and again at its caption
    CHECK(mentions_are("see Figure 3 here", "3:3"));
    CHECK(mentions_are("see (Fig. 2) here", "2:2)"));
    CHECK(mentions_are("see (Fig.2) here", "2:(Fig.2)"));
    CHECK(mentions_are("see fig. 3(b), here", "3:3(b),"));
    CHECK(mentions_are("Figure 3 and again Figure 3 here", "3:3"));
    CHECK(mentions_are("nothing here", ""));

    // several at once
    CHECK(mentions_are("Figures 2 and 3 show", "2:2 3:3"));
    CHECK(mentions_are("Figures 1, 2, and 4 show", "1:1, 2:2, 4:4"));
    CHECK(mentions_are("Figs. 2 to 4 show it", "2:2 3:4 4:show"));
    CHECK(mentions_are("Figs. 2\xE2\x80\x93" "4 show it all", "2:2\xE2\x80\x93" "4 3:show 4:it"));

    // not a figure, or not one of ours
    CHECK(mentions_are("In Figure 1, 2 of them show", "1:1,"));
    CHECK(mentions_are("we figured 3 out", ""));
    CHECK(mentions_are("Figure 12 is not there", ""));
    CHECK(mentions_are("Figure 2 of [12] shows", ""));
    CHECK(mentions_are("Figure 2 in Paper IV shows", ""));
    CHECK(mentions_are("Figure 2 in Section 4 shows", "2:2"));

    // a list of figures at the front
    CHECK(mentions_are("Figure 1 One . . . . . 3\nFigure 2 Two . . . . . 4\nFigure 3 Three . . . . . 5", ""));
    CHECK(mentions_are("Figure 1: One 3\nFigure 2: Two 4\nFigure 3: Three 5", ""));
    CHECK(mentions_are("One, see Figure 2 . . . . . 3\nTwo . . . . . 4\nThree . . . . . 5", ""));
}

static void test_image_order(void)
{
    Document *doc = load_from_text("a b Figure 2 c\n\n![](one.png)\nFigure 1. x\n\n![](two.png)\nFigure 2. y");
    CHECK(doc->images->len == 2);
    CHECK(document_image_at(doc, 2) == -1 && document_image_after(doc, 2) == 1);
    CHECK(document_image_at(doc, 3) == 1 && document_image_after(doc, 3) == 0);
    CHECK(document_image_at(doc, 5) == 0 && document_image_after(doc, 5) == 1);
    CHECK(document_image_at(doc, 8) == 1 && document_image_after(doc, 8) == -1);
    document_free(doc);

    // every image gets a word of its own, also behind the last word and side by side
    doc = load_from_text("a b c d\n![](one.png) ![](two.png) ![](one.png)");
    CHECK(cues_are(doc, "1:b 2:c 3:d"));
    document_free(doc);

    doc = load_from_text("a ![](missing-on-purpose.png) b ![](two.png)");
    CHECK(doc->images->len == 1);
    document_free(doc);
}

static void test_epub(void)
{
    Document *doc = load("tests/sample.epub");
    CHECK(doc != NULL);
    if(doc == NULL) return;
    CHECK(count_words(doc, "caf\xC3\xA9") == 1);
    CHECK(count_words(doc, "not") == 0);                        // the title is not text
    CHECK(cues_are(doc, "1:1 1:Figure"));
    GdkTexture *texture = document_render_image(doc, 0);
    CHECK(texture != NULL && gdk_texture_get_width(texture) == 120 && gdk_texture_get_height(texture) == 80);
    g_clear_object(&texture);
    document_free(doc);
}

static void draw_lines(cairo_t *cr, double y, const char *const *lines)
{
    for(; *lines != NULL; lines++, y += 14)
    {
        cairo_move_to(cr, 72, y);
        cairo_show_text(cr, *lines);
    }
}

// Two pages: figure 1 is mentioned on the first and drawn on the second
static void test_pdf(void)
{
    static const char *const first[] = {
        "The first page has only text. The result is shown in Figure 1 on the",
        "next page, and this line is here so that the page looks like the page of a",
        "paper, with lines that are about as long as they would be in one.", NULL};
    static const char *const above[] = {
        "The second page starts with a paragraph of text above the figure, which",
        "has to stay out of the picture that is cut out of the page.", NULL};
    static const char *const caption[] = {"Figure 1: A circle in a box.", NULL};
    static const char *const below[] = {
        "The text goes on below the caption with some more words, and ends with",
        "a second line that is about as long as the first one was.", NULL};

    char *path = g_build_filename(folder, "test.pdf", NULL);
    cairo_surface_t *surface = cairo_pdf_surface_create(path, 595, 842);
    cairo_t *cr = cairo_create(surface);
    cairo_select_font_face(cr, "Helvetica", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11);
    draw_lines(cr, 90, first);
    cairo_show_page(cr);
    draw_lines(cr, 90, above);
    cairo_rectangle(cr, 180, 160, 240, 200);
    cairo_stroke(cr);
    cairo_arc(cr, 300, 260, 70, 0, 2 * G_PI);
    cairo_fill(cr);
    draw_lines(cr, 390, caption);
    draw_lines(cr, 430, below);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);

    Document *doc = load(path);
    CHECK(doc != NULL && doc->images->len == 1);
    if(doc != NULL && doc->images->len == 1)
    {
        PopplerRectangle area = g_array_index(doc->images, DocImage, 0).area;
        CHECK(area.x1 <= 180 && area.x2 >= 420 && area.y1 <= 160 && area.y2 >= 360);    // the whole box
        CHECK(area.y1 > 104);                                                           // no text above it
        CHECK(cues_are(doc, "1:1 1:Figure"));
        GdkTexture *texture = document_render_image(doc, 0);
        CHECK(texture != NULL);
        g_clear_object(&texture);
    }
    if(doc != NULL) document_free(doc);
    g_unlink(path);
    g_free(path);
}

static void test_errors(void)
{
    const char *const contents[] = {"", "%PDF-1.4\nbroken", "PK\x03\x04 broken"};
    const char *const names[] = {"empty.txt", "broken.pdf", "broken.epub"};
    for(guint i = 0; i < G_N_ELEMENTS(names); i++)
    {
        char *path = g_build_filename(folder, names[i], NULL);
        g_file_set_contents(path, contents[i], -1, NULL);
        Progress progress = {0, 0, g_cancellable_new()};
        GError *error = NULL;
        CHECK(document_load(path, &progress, &error) == NULL);
        CHECK(error != NULL);
        g_clear_error(&error);
        g_object_unref(progress.cancellable);
        g_unlink(path);
        g_free(path);
    }
}

static void write_png(const char *name)
{
    char *path = g_build_filename(folder, name, NULL);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 20, 10);
    cairo_surface_write_to_png(surface, path);
    cairo_surface_destroy(surface);
    g_free(path);
}

static void remove_png(const char *name)
{
    char *path = g_build_filename(folder, name, NULL);
    g_unlink(path);
    g_free(path);
}

int main(void)
{
    static const struct { const char *name; void (*run)(void); } tests[] = {
        {"red letters", test_anchors},
        {"text and sentences", test_text},
        {"first mention of a figure", test_mentions},
        {"order of the images", test_image_order},
        {"EPUB", test_epub},
        {"PDF", test_pdf},
        {"broken files", test_errors},
    };

    folder = g_dir_make_tmp("blitz-test-XXXXXX", NULL);
    lexicon_init();
    write_png("one.png");
    write_png("two.png");
    for(guint i = 0; i < G_N_ELEMENTS(tests); i++)
    {
        int failed = n_failed;
        tests[i].run();
        printf("%-6s  %s\n", n_failed == failed ? "ok" : "FAILED", tests[i].name);
    }
    remove_png("one.png");
    remove_png("two.png");
    g_rmdir(folder);
    g_free(folder);

    printf("%d checks, %d failed\n", n_checks, n_failed);
    return n_failed > 0;
}
