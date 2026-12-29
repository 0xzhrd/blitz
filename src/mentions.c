#include <stdlib.h>
#include <string.h>
#include "document.h"

// Decides at which word each image comes on screen.
//
// Every image has a place in the text: its caption, or for a book the place where it
// stands. A figure is often discussed long before its caption comes, so it already comes up
// where the text first mentions it: "(see Fig. 3)". When the text reaches the caption, the
// figure comes back.

// What makes a "List of Figures": this many entries, with no more words between them
#define LIST_ENTRIES    3
#define START_GAP      40   // from one "Figure 3" at the start of a line to the next
#define ROW_GAP       200   // from one row of dots to the next; some lists hold whole captions
#define ROW_DOTS        4

#define MAX_RANGE      10   // figures brought up by one "Figures 2 to 40"

// The "3b" of "Figure 3b"
typedef struct {
    char number[24];        // "3", "2.1", "s1", "g.4", or "2-1" in books that count like that
    char part;              // 'b', or 0
} FigureName;

/* ---------- Reading "Figure 3" ---------- */

static const char* skip_opening(const char *text)
{
    while(*text != '\0' && !g_unichar_isalnum(g_utf8_get_char(text))) text = g_utf8_next_char(text);
    return text;
}

// The rest of the word behind "Figure", "Figs." and so on: "" for the plain word, "3)" for
// "(Fig.3)". NULL if it is another word.
static const char* behind_figure(const char *text, gboolean *plural)
{
    static const char *const names[] = {"figures", "figure", "figs", "fig", NULL};
    text = skip_opening(text);
    for(int i = 0; names[i] != NULL; i++)
    {
        gsize size = strlen(names[i]);
        if(g_ascii_strncasecmp(text, names[i], size) != 0) continue;
        if(g_unichar_isalpha(g_utf8_get_char(text + size))) return NULL;    // "figured"
        text += size;
        *plural = names[i][size - 1] == 's';
        return *text == '.' ? text + 1 : text;
    }
    return NULL;
}

static gboolean is_dash(const char *p, gsize *size)
{
    gunichar c = g_utf8_get_char(p);
    *size = g_utf8_next_char(p) - p;
    return c == '-' || (c >= 0x2010 && c <= 0x2015);
}

// Reads a figure number. dash_counts: "2-1" is one number and not "2 to 1". Returns what
// follows it, NULL if there is no number.
static const char* read_name(const char *text, gboolean dash_counts, FigureName *name)
{
    const char *p = skip_opening(text);
    gsize size = 0;
    memset(name, 0, sizeof(FigureName));

    if(g_ascii_isalpha(p[0]) && (g_ascii_isdigit(p[1]) || (p[1] == '.' && g_ascii_isdigit(p[2]))))
        name->number[size++] = g_ascii_tolower(*p++);       // S1, G.4
    else if(!g_ascii_isdigit(p[0]))
        return NULL;

    while(size < sizeof(name->number) - 1)
    {
        gsize dash = 0;
        if(g_ascii_isdigit(p[0]) || (p[0] == '.' && g_ascii_isdigit(p[1])))
        {
            name->number[size++] = *p++;
        }
        else if(dash_counts && is_dash(p, &dash) && g_ascii_isdigit(p[dash]))
        {
            name->number[size++] = '-';
            p += dash;
        }
        else break;
    }

    const char *part = *p == '(' ? p + 1 : p;       // 3b, 3(b)
    if(g_ascii_isalpha(part[0]) && !g_ascii_isalpha(part[1]))
    {
        name->part = g_ascii_tolower(part[0]);
        p = part + 1;
    }
    return p;
}

static gboolean same_figure(const FigureName *a, const FigureName *b)
{
    return strcmp(a->number, b->number) == 0 && (a->part == 0 || b->part == 0 || a->part == b->part);
}

/* ---------- Which figures have a caption ---------- */

static gboolean read_caption(Document *doc, int index, gboolean dash_counts, FigureName *name)
{
    if(index + 1 >= (int)doc->words->len) return FALSE;
    gboolean plural;
    const char *rest = behind_figure(document_word(doc, index), &plural);
    if(rest == NULL) return FALSE;
    return read_name(*rest != '\0' ? rest : document_word(doc, index + 1), dash_counts, name) != NULL;
}

// Some books call their figures 2-1 and 2-2. There a dash is not "from ... to".
static gboolean numbers_have_dashes(Document *doc)
{
    for(guint i = 0; i < doc->images->len; i++)
    {
        FigureName name;
        int index = g_array_index(doc->images, DocImage, i).word_index;
        if(read_caption(doc, index, TRUE, &name) && strchr(name.number, '-') != NULL) return TRUE;
    }
    return FALSE;
}

/* ---------- Mentions that do not count ---------- */

static gboolean starts_line(Document *doc, int index)
{
    return index == 0 ||
           (g_array_index(doc->words, Word, index - 1).flags & (WORD_LINE_END | WORD_PARAGRAPH_END)) != 0;
}

// "....", or the first of the dots in ". . . . ."
static gboolean is_dot_row(Document *doc, int index)
{
    int dots = 0;
    for(int i = index; i < (int)doc->words->len && dots < ROW_DOTS; i++)
    {
        const char *text = document_word(doc, i);
        gsize size = strspn(text, ".");
        if(text[size] != '\0') return FALSE;
        dots += size;
    }
    return dots >= ROW_DOTS;
}

// Marks the words from..to if they hold enough entries to be a list
static void mark_list(gboolean *listed, int entries, int from, int to)
{
    if(entries < LIST_ENTRIES) return;
    for(int i = MAX(0, from); i <= to; i++) listed[i] = TRUE;
}

// The "List of Figures" at the front of a book names every figure. It has a row of dots in
// every entry, or else one entry after the other that starts with "Figure 3".
static void find_lists(Document *doc, gboolean *listed)
{
    int n_words = doc->words->len;
    int rows = 0, first_row = 0, last_row = 0;
    int starts = 0, first_start = 0, last_start = 0;

    for(int i = 0; i < n_words; i++)
    {
        FigureName name;
        if(is_dot_row(doc, i))
        {
            if(rows > 0 && i - last_row > ROW_GAP)
            {
                mark_list(listed, rows, first_row - START_GAP, last_row);
                rows = 0;
            }
            if(rows++ == 0) first_row = i;
            while(i + 1 < n_words && is_dot_row(doc, i + 1)) i++;
            last_row = i;
        }
        else if(starts_line(doc, i) && read_caption(doc, i, TRUE, &name) &&
                !(g_array_index(doc->words, Word, i).flags & WORD_CAPTION))
        {
            if(starts > 0 && i - last_start > START_GAP)
            {
                mark_list(listed, starts, first_start, last_start + 1);
                starts = 0;
            }
            if(starts++ == 0) first_start = i;
            last_start = i;
        }
    }
    mark_list(listed, rows, first_row - START_GAP, last_row);
    mark_list(listed, starts, first_start, last_start + 1);
}

// "Figure 2 of [12]", "Figure 4 in Paper IV", "Fig. 3 from Smith et al.": not our figure
static gboolean is_from_elsewhere(Document *doc, int number_index)
{
    static const char *const own[] = {"Section", "Sec", "Sect", "Appendix", "App", "Chapter", "Ch", "Part",
                                      "Supplementary", "Supplement", "Supporting", "Figure", "Fig", NULL};
    if(number_index + 2 >= (int)doc->words->len) return FALSE;

    const char *number = document_word(doc, number_index);
    if(strchr(".,;:)", number[strlen(number) - 1]) != NULL) return FALSE;      // the sentence goes on
    const char *link = document_word(doc, number_index + 1);
    if(strcmp(link, "of") != 0 && strcmp(link, "in") != 0 && strcmp(link, "from") != 0) return FALSE;

    const char *source = document_word(doc, number_index + 2);
    if(source[0] == '[') return TRUE;
    if(!g_unichar_isupper(g_utf8_get_char(source))) return FALSE;
    for(int i = 0; own[i] != NULL; i++)
    {
        gsize size = strlen(own[i]);
        if(strncmp(source, own[i], size) == 0 && !g_ascii_isalpha(source[size])) return FALSE;
    }
    return TRUE;
}

/* ---------- Finding the first mentions ---------- */

typedef struct {
    Document *doc;
    FigureName *names;      // of every image, number "" if it has none
    int *mention;           // word of the first mention of every image, -1 if there is none
} Search;

static void note_mention(Search *search, const FigureName *name, int index)
{
    GArray *images = search->doc->images;
    for(guint i = 0; i < images->len; i++)
    {
        if(search->names[i].number[0] == '\0' || !same_figure(&search->names[i], name)) continue;

        // The caption has come already, so the figure has been on screen. If a later figure
        // has the same number, as in the next chapter, nobody can tell which one is meant.
        if(g_array_index(images, DocImage, i).word_index <= index) return;
        if(search->mention[i] < 0) search->mention[i] = index;
        if(search->names[i].part == 0 || name->part != 0) return;   // else also 3b, 3c ...
    }
}

// The figures between the two ends of "2 to 5", and the last one
static void note_range(Search *search, const FigureName *from, const FigureName *to, int index)
{
    gboolean plain = strspn(from->number, "0123456789") == strlen(from->number) && strlen(from->number) <= 3 &&
                     strspn(to->number, "0123456789") == strlen(to->number) && strlen(to->number) <= 3;
    if(plain)
    {
        int last = MIN(atoi(to->number) - 1, atoi(from->number) + MAX_RANGE);
        for(int n = atoi(from->number) + 1; n <= last; n++)
        {
            FigureName between = {"", 0};
            g_snprintf(between.number, sizeof(between.number), "%d", n);
            note_mention(search, &between, index);
        }
    }
    note_mention(search, to, index);
}

// "3", "3 and 4", "2, 3, and 5", "2a,b", "2 to 4", "2–4". index is the word with the first
// number. Only "Figures" goes on after a comma: "In Figure 3, 10 models ..." has one figure.
static void read_list(Search *search, const char *text, int index, gboolean plural, gboolean dash_counts)
{
    int n_words = search->doc->words->len;
    FigureName before, name;
    gboolean is_range = FALSE;
    for(;;)
    {
        const char *rest = read_name(text, dash_counts, &name);
        if(rest == NULL || is_from_elsewhere(search->doc, index)) return;
        if(is_range) note_range(search, &before, &name, index);
        else note_mention(search, &name, index);

        gsize dash = 0;
        FigureName end;
        if(*rest != '\0' && is_dash(rest, &dash) && read_name(rest + dash, dash_counts, &end) != NULL)
            note_range(search, &name, &end, index);

        // does another number follow? A word that ends with ")" or "." closes the list
        const char *word = document_word(search->doc, index);
        char closing = word[strlen(word) - 1];
        if(strchr(").;:", closing) != NULL || index + 2 >= n_words) return;

        const char *next = document_word(search->doc, index + 1);
        gsize size = 0;
        is_range = strcmp(next, "to") == 0 || strcmp(next, "through") == 0 ||
                   (is_dash(next, &size) && next[size] == '\0');
        gboolean linked = is_range || strcmp(next, "and") == 0 || strcmp(next, "or") == 0 || strcmp(next, "&") == 0;
        if(!linked && !(plural && closing == ',')) return;

        before = name;
        index += linked ? 2 : 1;
        text = document_word(search->doc, index);
    }
}

static void find_first_mentions(Document *doc, int *mention)
{
    int n_words = doc->words->len;
    gboolean dash_counts = numbers_have_dashes(doc);
    FigureName *names = g_new0(FigureName, doc->images->len);
    gboolean any = FALSE;
    for(guint i = 0; i < doc->images->len; i++)
    {
        int index = g_array_index(doc->images, DocImage, i).word_index;
        if(!read_caption(doc, index, dash_counts, &names[i]))
        {
            names[i].number[0] = '\0';
            continue;
        }
        any = TRUE;
        // in a PDF the captions are marked already, in the others they are a paragraph
        for(int k = index; g_array_index(doc->images, DocImage, i).page < 0 && k < n_words; k++)
        {
            Word *word = &g_array_index(doc->words, Word, k);
            word->flags |= WORD_CAPTION;
            if(word->flags & WORD_PARAGRAPH_END) break;
        }
    }

    if(any)
    {
        gboolean *listed = g_new0(gboolean, n_words);
        find_lists(doc, listed);

        Search search = {doc, names, mention};
        for(int i = 0; i < n_words; i++)
        {
            // one caption that mentions another figure does not bring that one up
            if(listed[i] || (g_array_index(doc->words, Word, i).flags & WORD_CAPTION)) continue;
            gboolean plural;
            const char *rest = behind_figure(document_word(doc, i), &plural);
            if(rest == NULL) continue;
            if(*rest != '\0')        read_list(&search, rest, i, plural, dash_counts);
            else if(i + 1 < n_words) read_list(&search, document_word(doc, i + 1), i + 1, plural, dash_counts);
        }
        g_free(listed);
    }
    g_free(names);
}

/* ---------- The cues ---------- */

static int by_word(gconstpointer a, gconstpointer b)
{
    const Cue *x = a, *y = b;
    return x->word_index != y->word_index ? x->word_index - y->word_index : x->image - y->image;
}

// Every cue needs a word of its own, or it would be replaced before anyone sees the image
static void separate_cues(Document *doc)
{
    int n = doc->cues->len;
    int last = -1;
    for(int i = 0; i < n; i++)
    {
        Cue *cue = &g_array_index(doc->cues, Cue, i);
        cue->word_index = MAX(cue->word_index, last + 1);
        last = cue->word_index;
    }
    int limit = (int)doc->words->len - 1;       // images behind the last word: move them up
    for(int i = n - 1; i >= 0; i--, limit--)
    {
        Cue *cue = &g_array_index(doc->cues, Cue, i);
        if(cue->word_index <= limit) break;
        cue->word_index = MAX(0, limit);
    }
}

void document_set_cues(Document *doc)
{
    int *mention = g_new(int, doc->images->len + 1);
    for(guint i = 0; i < doc->images->len; i++) mention[i] = -1;
    find_first_mentions(doc, mention);

    for(guint i = 0; i < doc->images->len; i++)
    {
        Cue caption = {g_array_index(doc->images, DocImage, i).word_index, i};
        g_array_append_val(doc->cues, caption);
        if(mention[i] >= 0)
        {
            Cue first = {mention[i], i};
            g_array_append_val(doc->cues, first);
        }
    }
    g_free(mention);

    g_array_sort(doc->cues, by_word);
    separate_cues(doc);
}
