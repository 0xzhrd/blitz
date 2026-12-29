#include "headers.h"

#define PUNCTUATION_TIME    2.0  // Castelhano & Muter 2001 showed such words twice as long
#define LONG_WORD           8    // longer words get extra time ...
#define EXTRA_LETTER_TIME   0.06 // ... this much per letter
#define MAX_LENGTH_TIME     1.5
#define RENDER_MAX_PX    1600.0
#define RENDER_MAX_SCALE    4.0

static void clear_word(gpointer item)
{
    g_free(((Word *)item)->text);
}

static void clear_image(gpointer item)
{
    g_free(((DocImage *)item)->path);
}

Document* document_new(void)
{
    Document *doc = g_new0(Document, 1);
    doc->words = g_array_new(FALSE, TRUE, sizeof(Word));
    g_array_set_clear_func(doc->words, clear_word);
    doc->images = g_array_new(FALSE, TRUE, sizeof(DocImage));
    g_array_set_clear_func(doc->images, clear_image);
    g_mutex_init(&doc->lock);
    return doc;
}

void document_free(Document *doc)
{
    if(doc == NULL) return;
    g_array_unref(doc->words);
    g_array_unref(doc->images);
    g_free(doc->time);
    g_clear_object(&doc->pdf);
    zip_close(doc->zip);
    g_mutex_clear(&doc->lock);
    g_free(doc);
}

void document_add_word(Document *doc, const char *text, gsize size, guint flags)
{
    GString *clean = g_string_new_len(text, size);
    // a soft hyphen in the middle only marks where the word could be broken
    for(char *p = strstr(clean->str, "\xC2\xAD"); p != NULL && p[2] != '\0'; p = strstr(clean->str, "\xC2\xAD"))
        g_string_erase(clean, p - clean->str, 2);

    Word word = {g_string_free(clean, FALSE), flags};
    g_array_append_val(doc->words, word);
}

const char* document_word(Document *doc, int index)
{
    return g_array_index(doc->words, Word, index).text;
}

// The image that belongs on screen at this word: the last one that starts at or
// before it. -1 if no image has come up yet.
int document_image_at(Document *doc, int word_index)
{
    int found = -1;
    for(guint i = 0; i < doc->images->len; i++)
    {
        if(g_array_index(doc->images, DocImage, i).word_index > word_index) break;
        found = i;
    }
    return found;
}

/* ---------- Words broken at the end of a line ---------- */

// The word in lower case, without the punctuation around it. Used to compare words.
static char* bare_word(const char *text)
{
    const char *start = text, *end = text + strlen(text);
    while(*start != '\0' && !g_unichar_isalnum(g_utf8_get_char(start))) start = g_utf8_next_char(start);
    while(end > start)
    {
        const char *last = g_utf8_prev_char(end);
        if(g_unichar_isalnum(g_utf8_get_char(last))) break;
        end = last;
    }
    return g_utf8_strdown(start, end - start);
}

// Is it a word: in the word list, or used on its own somewhere in the document?
static gboolean is_known(GHashTable *all, const char *text)
{
    char *bare = bare_word(text);
    gboolean known = bare[0] != '\0' && (lexicon_frequency(bare) > 0 || g_hash_table_contains(all, bare));
    g_free(bare);
    return known;
}

static gboolean is_ending(const char *text)
{
    static const char *const endings[] = {
        "ing", "ings", "ed", "er", "ers", "es", "ly", "al", "ally", "able", "ible", "ity", "ous", "ive", "ary",
        "tion", "tions", "sion", "sions", "ment", "ments", "ness", "ized", "ised", "izes", "ises", "ist", "ists", NULL
    };
    char *bare = bare_word(text);
    gboolean found = FALSE;
    for(int i = 0; endings[i] != NULL && !found; i++) found = strcmp(bare, endings[i]) == 0;
    g_free(bare);
    return found;
}

static gboolean is_label(const char *text)
{
    return g_str_has_prefix(text, "Fig") || g_str_has_prefix(text, "Table") || g_str_has_prefix(text, "Algorithm");
}

// "exam-" + "ple" -> "example", but "well-" + "known" -> "well-known". Which one it is
// comes from the word list and from the rest of the document. NULL if the two halves do
// not belong together, for example because a figure caption lies in between.
static char* join_halves(GHashTable *all, const char *first, const char *second)
{
    const char *hyphen = g_utf8_prev_char(first + strlen(first));
    gboolean soft = g_utf8_get_char(hyphen) == 0x00AD;      // a soft hyphen always goes away
    gboolean lower = g_unichar_islower(g_utf8_get_char(second));

    char *stem = g_strndup(first, hyphen - first);
    char *part = g_strndup(second, strcspn(second, "-"));   // of "to-trace" only "to"
    char *joined = g_strconcat(stem, part, NULL);
    char *hyphenated = g_strconcat(stem, "-", second, NULL);

    char *bare = bare_word(hyphenated);
    gboolean seen_hyphenated = g_hash_table_contains(all, bare);
    g_free(bare);
    gboolean stem_known = g_utf8_strlen(stem, -1) > 2 && is_known(all, stem);
    gboolean part_known = is_known(all, part) && !is_ending(part);

    enum {APART, WITHOUT_HYPHEN, WITH_HYPHEN} way;
    if(is_label(second))                    way = APART;
    else if(soft)                           way = WITHOUT_HYPHEN;
    else if(strchr(stem, '-') != NULL)      way = WITH_HYPHEN;      // state-of-the- art
    else if(!lower && seen_hyphenated)      way = WITH_HYPHEN;      // JFT- 300M
    else if(is_known(all, joined))          way = WITHOUT_HYPHEN;   // exam- ple, Trace- Monkey
    else if(seen_hyphenated)                way = WITH_HYPHEN;
    else if(!lower)                         way = stem_known ? WITH_HYPHEN : APART;     // Max- Planck
    else if(stem_known && part_known)       way = WITH_HYPHEN;      // well- known
    else if(!stem_known && part_known)      way = APART;            // "hier-" and then a new column: "debated"
    else                                    way = WITHOUT_HYPHEN;   // a rare word or a name

    char *whole = way == WITH_HYPHEN ? g_strdup(hyphenated) : way == WITHOUT_HYPHEN ? g_strconcat(stem, second, NULL) : NULL;
    g_free(stem);
    g_free(part);
    g_free(joined);
    g_free(hyphenated);
    return whole;
}

static gboolean is_broken(const Word *word)
{
    if(!(word->flags & WORD_LINE_END) || g_utf8_strlen(word->text, -1) < 2) return FALSE;
    const char *last = g_utf8_prev_char(word->text + strlen(word->text));
    gunichar c = g_utf8_get_char(last);
    if(c != '-' && c != 0x2010 && c != 0x00AD) return FALSE;
    return g_unichar_isalpha(g_utf8_get_char(g_utf8_prev_char(last)));
}

static void join_broken_words(Document *doc)
{
    GHashTable *all = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    gboolean half = FALSE;      // the halves themselves prove nothing, so leave them out
    for(guint i = 0; i < doc->words->len; i++)
    {
        Word *word = &g_array_index(doc->words, Word, i);
        if(word->flags & WORD_SKIP) continue;
        if(!half && !is_broken(word)) g_hash_table_add(all, bare_word(word->text));
        half = is_broken(word);
    }

    for(guint i = 0; i < doc->words->len; i++)
    {
        Word *word = &g_array_index(doc->words, Word, i);
        if((word->flags & WORD_SKIP) || !is_broken(word)) continue;

        guint next = i + 1;     // page numbers and the like may lie in between
        while(next < doc->words->len && (g_array_index(doc->words, Word, next).flags & WORD_SKIP)) next++;
        if(next >= doc->words->len) break;

        Word *rest = &g_array_index(doc->words, Word, next);
        char *whole = join_halves(all, word->text, rest->text);
        if(whole == NULL) continue;
        g_free(word->text);
        word->text = whole;
        word->flags = rest->flags;
        rest->flags |= WORD_SKIP;
    }
    g_hash_table_unref(all);
}

static void remove_skipped_words(Document *doc)
{
    int *kept_before = g_new(int, doc->words->len + 1);
    GArray *kept = g_array_sized_new(FALSE, TRUE, sizeof(Word), doc->words->len);
    g_array_set_clear_func(kept, clear_word);

    for(guint i = 0; i < doc->words->len; i++)
    {
        Word *word = &g_array_index(doc->words, Word, i);
        kept_before[i] = kept->len;
        if(word->flags & WORD_SKIP) continue;
        g_array_append_val(kept, *word);
        word->text = NULL;      // moved, not copied
    }
    kept_before[doc->words->len] = kept->len;

    for(guint i = 0; i < doc->images->len; i++)
    {
        DocImage *image = &g_array_index(doc->images, DocImage, i);
        image->word_index = kept_before[image->word_index];
    }
    g_free(kept_before);
    g_array_unref(doc->words);
    doc->words = kept;
}

// Every image needs a word of its own, or it would be replaced before anyone sees it
static void separate_images(Document *doc)
{
    int n = doc->images->len;
    int last = -1;
    for(int i = 0; i < n; i++)
    {
        DocImage *image = &g_array_index(doc->images, DocImage, i);
        image->word_index = MAX(image->word_index, last + 1);
        last = image->word_index;
    }
    int limit = (int)doc->words->len - 1;       // images behind the last word: move them up
    for(int i = n - 1; i >= 0; i--, limit--)
    {
        DocImage *image = &g_array_index(doc->images, DocImage, i);
        if(image->word_index <= limit) break;
        image->word_index = MAX(0, limit);
    }
}

/* ---------- Sentences and time ---------- */

// The last character that is not a closing quote or bracket
static gunichar last_character(const char *text, const char **position)
{
    const char *p = text + strlen(text);
    gunichar c = 0;
    while(p > text)
    {
        p = g_utf8_prev_char(p);
        c = g_utf8_get_char(p);
        if(c != '"' && c != '\'' && c != ')' && c != ']' && c != '}' &&
           c != 0x201D && c != 0x2019 && c != 0x00BB) break;
    }
    if(position != NULL) *position = p;
    return c;
}

// "Dr.", "e.g.", "J." end with a dot but not a sentence
static gboolean is_abbreviation(const char *text, const char *dot)
{
    static const char *const known[] = {
        "mr", "mrs", "ms", "dr", "prof", "st", "vs", "cf", "al", "fig", "figs", "eq", "eqs", "sec", "no",
        "vol", "pp", "ed", "eds", "ch", "e.g", "i.e", "etc", "approx", "resp", "dept", "inc", "ltd", "jr", "sr", NULL
    };
    char *before = g_strndup(text, dot - text);
    char *start = before;
    while(*start != '\0' && !g_unichar_isalnum(g_utf8_get_char(start))) start = g_utf8_next_char(start);
    char *lower = g_utf8_strdown(start, -1);

    // initials: "J." and "T.S."
    gboolean found = g_unichar_isupper(g_utf8_get_char(start));
    for(const char *p = start; found && *p != '\0'; p = g_utf8_next_char(p))
    {
        gboolean dot_expected = g_utf8_pointer_to_offset(start, p) % 2 == 1;
        found = dot_expected == (*p == '.');
    }
    for(int i = 0; known[i] != NULL && !found; i++)
        found = strcmp(lower, known[i]) == 0;

    g_free(lower);
    g_free(before);
    return found;
}

static gboolean ends_sentence(Document *doc, int index)
{
    if(index + 1 >= (int)doc->words->len) return TRUE;
    Word *word = &g_array_index(doc->words, Word, index);
    if(word->flags & WORD_PARAGRAPH_END) return TRUE;

    const char *position;
    gunichar c = last_character(word->text, &position);
    if(c == '!' || c == '?' || c == 0x2026) return TRUE;
    if(c != '.') return FALSE;
    return !is_abbreviation(word->text, position) && !g_unichar_islower(g_utf8_get_char(document_word(doc, index + 1)));
}

int document_sentence_start(Document *doc, int word_index)
{
    int i = CLAMP(word_index, 0, (int)doc->words->len - 1);
    while(i > 0 && !ends_sentence(doc, i - 1)) i--;
    return i;
}

int document_next_sentence(Document *doc, int word_index)
{
    int last = (int)doc->words->len - 1;
    int i = CLAMP(word_index, 0, last);
    while(i < last && !ends_sentence(doc, i)) i++;
    return MIN(i + 1, last);
}

// How long a word stays, compared with a short word in the middle of a sentence
static double word_weight(const Word *word)
{
    const char *position;
    gunichar c = last_character(word->text, &position);
    gboolean pause = (word->flags & WORD_PARAGRAPH_END) || c == ',' || c == ';' || c == ':' || c == '!' ||
                     c == '?' || c == 0x2026 || c == 0x2014 ||
                     (c == '.' && !is_abbreviation(word->text, position));

    int extra = (int)g_utf8_strlen(word->text, -1) - LONG_WORD;
    double weight = 1 + MAX(0, extra) * EXTRA_LETTER_TIME;
    return MIN(weight, MAX_LENGTH_TIME) * (pause ? PUNCTUATION_TIME : 1);
}

static void set_times(Document *doc)
{
    doc->time = g_new(double, doc->words->len + 1);
    doc->time[0] = 0;
    for(guint i = 0; i < doc->words->len; i++)
        doc->time[i + 1] = doc->time[i] + word_weight(&g_array_index(doc->words, Word, i));
}

// Both in units of the average word, so that the words per minute on the slider stay
// true: what the pauses take, the other words give back.
double document_word_time(Document *doc, int word_index)
{
    double average = doc->time[doc->words->len] / doc->words->len;
    return (doc->time[word_index + 1] - doc->time[word_index]) / average;
}

double document_time_left(Document *doc, int word_index)
{
    double average = doc->time[doc->words->len] / doc->words->len;
    return (doc->time[doc->words->len] - doc->time[word_index]) / average;
}

/* ---------- Text files, with markdown images: ![description](picture.png) ---------- */

// If p starts an image reference, returns its file name and moves *next behind it
static char* parse_image_reference(const char *p, const char **next)
{
    if(!g_str_has_prefix(p, "![")) return NULL;

    const char *open = strstr(p, "](");
    const char *line_end = strchr(p, '\n');
    if(open == NULL || (line_end != NULL && line_end < open)) return NULL;

    const char *close = strchr(open, ')');
    if(close == NULL || (line_end != NULL && line_end < close)) return NULL;

    char *target = g_strndup(open + 2, close - open - 2);
    char *title = strstr(target, " \"");        // ![description](file "title")
    if(title != NULL) *title = '\0';

    *next = close + 1;
    return g_strstrip(target);
}

static Document* load_text(const char *filename, GError **error)
{
    char *text = NULL;
    gsize size = 0;
    if(!g_file_get_contents(filename, &text, &size, error)) return NULL;

    if(!g_utf8_validate(text, size, NULL))
    {
        // not UTF-8: old Windows text files are the usual case
        char *converted = g_convert_with_fallback(text, size, "UTF-8", "WINDOWS-1252", "?", NULL, NULL, error);
        g_free(text);
        if(converted == NULL) return NULL;
        text = converted;
    }

    Document *doc = document_new();
    char *folder = g_path_get_dirname(filename);
    const char *p = g_str_has_prefix(text, "\xEF\xBB\xBF") ? text + 3 : text;   // skip a BOM
    int newlines = 0;

    while(*p != '\0')
    {
        if(g_unichar_isspace(g_utf8_get_char(p)))
        {
            if(*p == '\n' && doc->words->len > 0)
            {
                Word *word = &g_array_index(doc->words, Word, doc->words->len - 1);
                word->flags |= (++newlines >= 2) ? WORD_PARAGRAPH_END : WORD_LINE_END;
            }
            p = g_utf8_next_char(p);
            continue;
        }
        newlines = 0;

        const char *next = NULL;
        char *target = parse_image_reference(p, &next);
        if(target != NULL)
        {
            char *path = g_path_is_absolute(target) ? g_strdup(target) : g_build_filename(folder, target, NULL);
            if(g_file_test(path, G_FILE_TEST_IS_REGULAR))
            {
                DocImage image = {doc->words->len, -1, {0, 0, 0, 0}, path};
                g_array_append_val(doc->images, image);
            }
            else
            {
                fprintf(stderr, "Skipping image '%s': file not found\n", target);
                g_free(path);
            }
            g_free(target);
            p = next;
            continue;
        }

        const char *start = p;
        while(*p != '\0' && !g_unichar_isspace(g_utf8_get_char(p)) && (p == start || !g_str_has_prefix(p, "![")))
            p = g_utf8_next_char(p);
        document_add_word(doc, start, p - start, 0);
    }

    g_free(folder);
    g_free(text);
    return doc;
}

// Runs in a thread of its own, so nothing in here may touch the window
Document* document_load(const char *filename, Progress *progress, GError **error)
{
    lexicon_init();

    const char *extension = strrchr(filename, '.');
    Document *doc;
    if(extension != NULL && g_ascii_strcasecmp(extension, ".pdf") == 0)
        doc = load_pdf(filename, progress, error);
    else if(extension != NULL && g_ascii_strcasecmp(extension, ".epub") == 0)
        doc = load_epub(filename, progress, error);
    else
        doc = load_text(filename, error);
    if(doc == NULL) return NULL;

    join_broken_words(doc);
    remove_skipped_words(doc);

    if(doc->words->len == 0)
    {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                    "There is no text in it. A scanned PDF has to go through OCR first.");
        document_free(doc);
        return NULL;
    }
    separate_images(doc);
    set_times(doc);
    return doc;
}

/* ---------- Turning an image into something GTK can show ---------- */

static GdkTexture* texture_from_surface(cairo_surface_t *surface)
{
    cairo_surface_flush(surface);
    int width = cairo_image_surface_get_width(surface);
    int height = cairo_image_surface_get_height(surface);
    int stride = cairo_image_surface_get_stride(surface);

    // the texture takes over the surface and frees it with its last reference
    GBytes *bytes = g_bytes_new_with_free_func(cairo_image_surface_get_data(surface), (gsize)stride * height,
                                               (GDestroyNotify)cairo_surface_destroy, surface);
    GdkTexture *texture = gdk_memory_texture_new(width, height, GDK_MEMORY_DEFAULT, bytes, stride);
    g_bytes_unref(bytes);
    return texture;
}

// Draws the image's part of the page. This gives what a reader sees on paper: labels
// drawn on top of a picture, transparency and rotation included.
static GdkTexture* render_page_area(PopplerDocument *pdf, const DocImage *image)
{
    PopplerPage *page = poppler_document_get_page(pdf, image->page);
    if(page == NULL) return NULL;

    double width = image->area.x2 - image->area.x1;
    double height = image->area.y2 - image->area.y1;
    double scale = MIN(RENDER_MAX_SCALE, RENDER_MAX_PX / MAX(width, height));

    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                          (int)ceil(width * scale), (int)ceil(height * scale));
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_scale(cr, scale, scale);
    cairo_translate(cr, -image->area.x1, -image->area.y1);
    poppler_page_render(page, cr);
    cairo_destroy(cr);
    g_object_unref(page);

    return texture_from_surface(surface);
}

static GdkTexture* load_picture(Document *doc, const DocImage *image, GError **error)
{
    if(doc->zip == NULL) return gdk_texture_new_from_filename(image->path, error);

    GBytes *bytes = zip_read(doc->zip, image->path, error);
    if(bytes == NULL) return NULL;
    GdkTexture *texture = gdk_texture_new_from_bytes(bytes, error);
    g_bytes_unref(bytes);
    return texture;
}

// Also runs outside the main thread. NULL if the image cannot be shown.
GdkTexture* document_render_image(Document *doc, int image_index)
{
    DocImage *image = &g_array_index(doc->images, DocImage, image_index);
    if(image->page >= 0)
    {
        g_mutex_lock(&doc->lock);
        GdkTexture *texture = render_page_area(doc->pdf, image);
        g_mutex_unlock(&doc->lock);
        return texture;
    }

    GError *error = NULL;
    GdkTexture *file = load_picture(doc, image, &error);
    if(file == NULL)
    {
        // some damaged pictures fail without saying why
        fprintf(stderr, "Cannot show '%s': %s\n", image->path, error != NULL ? error->message : "damaged file");
        g_clear_error(&error);
        return NULL;
    }

    // White behind transparent pictures: black lines would vanish on the black window
    int width = gdk_texture_get_width(file);
    int height = gdk_texture_get_height(file);
    cairo_surface_t *pixels = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    if(cairo_surface_status(pixels) != CAIRO_STATUS_SUCCESS)    // larger than cairo can handle
    {
        cairo_surface_destroy(pixels);
        return file;
    }
    gdk_texture_download(file, cairo_image_surface_get_data(pixels), cairo_image_surface_get_stride(pixels));
    cairo_surface_mark_dirty(pixels);
    g_object_unref(file);

    cairo_t *cr = cairo_create(pixels);
    cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OVER);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_destroy(cr);
    return texture_from_surface(pixels);
}
