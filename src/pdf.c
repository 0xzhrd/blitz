#include <math.h>
#include <string.h>
#include "document.h"

// Finds out where the words and the images of a PDF are, and which word each image
// belongs to. All positions are in points from the top left corner of the page.

#define MIN_IMAGE_PT      36.0   // skip anything thinner than half an inch (icons, rules)
#define TOUCH_GAP_PT       4.0   // pieces closer than this belong to one image
#define LINE_TOLERANCE_PT  3.0
#define LOGO_MAX_SHARE     0.15  // a repeated image this small a part of the page is a logo
#define TEXT_LINE_WORDS    5     // a line this long is running text, not a label in a figure
#define WORD_GAP           0.9   // wider than this many line heights: not the same line (axis labels)
#define HEADER_GAP_PT     10.0   // empty paper between a page header and the figure below it
#define HEADER_ZONE        0.15  // this share of a page at the top and bottom can hold headers
#define INK_LEVEL        245     // darker than this is not empty paper

// A piece of a page that shows a picture
typedef struct {
    int page;
    PopplerRectangle area;
    double page_width;
    double page_height;
    int word_index;         // -1 until it is tied to a word
    gboolean unsure;        // Poppler's position for it cannot be trusted
} PageImage;

typedef struct {
    PopplerRectangle box;
    int first;              // index of its first word
    int count;
    gboolean is_text;       // running text, as opposed to a label in a figure
} Line;

// What running text looks like in this document
typedef struct {
    double height;          // of a word
    double line_width;
    gboolean two_columns;
} TextStyle;

static void grow(PopplerRectangle *box, const PopplerRectangle *other)
{
    box->x1 = MIN(box->x1, other->x1);
    box->y1 = MIN(box->y1, other->y1);
    box->x2 = MAX(box->x2, other->x2);
    box->y2 = MAX(box->y2, other->y2);
}

// Splits the page text into words. boxes gets one rectangle per word.
static void add_page_words(Document *doc, PopplerPage *page, GArray *boxes)
{
    char *text = poppler_page_get_text(page);
    if(text == NULL) return;

    PopplerRectangle *rects = NULL;     // one per character of text
    guint n_rects = 0;
    int first = doc->words->len;
    poppler_page_get_text_layout(page, &rects, &n_rects);

    const char *start = NULL;
    PopplerRectangle box = {0, 0, 0, 0};
    guint i = 0;

    for(const char *p = text; ; p = g_utf8_next_char(p), i++)
    {
        gboolean end = (*p == '\0');
        if(end || g_unichar_isspace(g_utf8_get_char(p)))
        {
            if(start != NULL)
            {
                PopplerRectangle *prev = boxes->len > (guint)first ?
                                         &g_array_index(boxes, PopplerRectangle, boxes->len - 1) : NULL;
                if(prev != NULL && (fabs(prev->y2 - box.y2) > LINE_TOLERANCE_PT || box.x1 < prev->x1))
                    g_array_index(doc->words, Word, doc->words->len - 1).flags |= WORD_LINE_END;

                document_add_word(doc, start, p - start, 0);
                g_array_append_val(boxes, box);
                start = NULL;
            }
            if(end) break;
            continue;
        }

        PopplerRectangle letter = (i < n_rects) ? rects[i] : box;
        if(start == NULL)
        {
            start = p;
            box = letter;
        }
        else
        {
            grow(&box, &letter);
        }
    }

    if((int)doc->words->len > first)
        g_array_index(doc->words, Word, doc->words->len - 1).flags |= WORD_LINE_END;

    g_free(rects);
    g_free(text);
}

static void add_page_images(PopplerPage *page, int page_no, GArray *found)
{
    double width, height;
    poppler_page_get_size(page, &width, &height);

    // Poppler (seen in 24.02) reports wrong image positions on pages that are turned by 90
    // degrees and on pages with an offset crop box. Remember that and show the whole page.
    PopplerRectangle crop;
    poppler_page_get_crop_box(page, &crop);
    gboolean turned = (width > height) != (crop.x2 - crop.x1 > crop.y2 - crop.y1);
    gboolean offset = fabs(crop.x1) > 1 || fabs(crop.y1) > 1;

    GList *mapping = poppler_page_get_image_mapping(page);
    for(GList *l = mapping; l != NULL; l = l->next)
    {
        PopplerRectangle a = ((PopplerImageMapping *)l->data)->area;
        PageImage image = {page_no, {0, 0, 0, 0}, width, height, -1, turned || offset};

        // flipped images have their corners swapped
        image.area.x1 = MIN(a.x1, a.x2);
        image.area.x2 = MAX(a.x1, a.x2);
        image.area.y1 = MIN(a.y1, a.y2);
        image.area.y2 = MAX(a.y1, a.y2);

        if(!image.unsure)
        {
            // cut off what is outside the page
            image.area.x1 = CLAMP(image.area.x1, 0, width);
            image.area.x2 = CLAMP(image.area.x2, 0, width);
            image.area.y1 = CLAMP(image.area.y1, 0, height);
            image.area.y2 = CLAMP(image.area.y2, 0, height);
        }
        if(image.area.x2 > image.area.x1 && image.area.y2 > image.area.y1)
            g_array_append_val(found, image);
    }
    poppler_page_free_image_mapping(mapping);
}

static double area_of(const PopplerRectangle *r)
{
    return (r->x2 - r->x1) * (r->y2 - r->y1);
}

// A small image at the same spot on a third of the pages is a logo, not content
static gboolean is_logo(GArray *found, guint index, int n_pages)
{
    PageImage *image = &g_array_index(found, PageImage, index);
    if(area_of(&image->area) > LOGO_MAX_SHARE * image->page_width * image->page_height) return FALSE;

    int pages = 0;
    int last_page = -1;
    for(guint i = 0; i < found->len; i++)
    {
        PageImage *other = &g_array_index(found, PageImage, i);
        if(other->page != last_page &&
           fabs(other->area.x1 - image->area.x1) < 2 && fabs(other->area.y1 - image->area.y1) < 2 &&
           fabs(other->area.x2 - image->area.x2) < 2 && fabs(other->area.y2 - image->area.y2) < 2)
        {
            pages++;
            last_page = other->page;
        }
    }
    return pages >= 3 && pages * 3 >= n_pages;
}

static gboolean is_too_small(const PopplerRectangle *r)
{
    return r->x2 - r->x1 < MIN_IMAGE_PT || r->y2 - r->y1 < MIN_IMAGE_PT;
}

static gboolean touching(const PopplerRectangle *a, const PopplerRectangle *b)
{
    return a->x1 - TOUCH_GAP_PT <= b->x2 && b->x1 - TOUCH_GAP_PT <= a->x2 &&
           a->y1 - TOUCH_GAP_PT <= b->y2 && b->y1 - TOUCH_GAP_PT <= a->y2;
}

// Many PDF writers cut one picture into strips or tiles: join them again
static void join_pieces(GArray *images)
{
    for(guint i = 0; i < images->len; i++)
    {
        for(guint j = i + 1; j < images->len; )
        {
            PageImage *a = &g_array_index(images, PageImage, i);
            PageImage *b = &g_array_index(images, PageImage, j);
            if(a->page == b->page && touching(&a->area, &b->area))
            {
                grow(&a->area, &b->area);
                g_array_remove_index_fast(images, j);
                j = i + 1;      // the bigger area may touch pieces already passed
            }
            else
            {
                j++;
            }
        }
    }
}

/* ---------- Figures with a caption ---------- */

// Most figures in papers and books are not one bitmap: lines are drawn as vectors and
// labels are text. What marks them is the caption "Figure 3" below. The figure is what
// lies between the caption and the next line of running text above it.

static GArray* find_lines(GArray *boxes, int first, int end)
{
    GArray *lines = g_array_new(FALSE, FALSE, sizeof(Line));
    for(int i = first; i < end; i++)
    {
        PopplerRectangle *w = &g_array_index(boxes, PopplerRectangle, i);
        Line *line = lines->len > 0 ? &g_array_index(lines, Line, lines->len - 1) : NULL;
        double height = w->y2 - w->y1;

        if(line != NULL && fabs(line->box.y2 - w->y2) <= LINE_TOLERANCE_PT &&
           w->x1 >= line->box.x2 - LINE_TOLERANCE_PT && w->x1 - line->box.x2 < WORD_GAP * height)
        {
            grow(&line->box, w);
            line->count++;
        }
        else
        {
            Line start = {*w, i, 1, FALSE};
            g_array_append_val(lines, start);
        }
    }
    return lines;
}

// Does the line start like "Figure 3", "Fig. 3:" or "Table 3"?
static gboolean starts_with_number_of(Document *doc, const Line *line, const char *const *names)
{
    if(line->count < 2) return FALSE;
    const char *word = document_word(doc, line->first);
    const char *number = document_word(doc, line->first + 1);

    for(int i = 0; names[i] != NULL; i++)
    {
        if(g_ascii_strcasecmp(word, names[i]) == 0)
            return g_ascii_isdigit(number[0]) ||
                   (g_ascii_isupper(number[0]) && strpbrk(number, "0123456789") != NULL);     // S1, A.2
    }
    return FALSE;
}

static gboolean is_figure_caption(Document *doc, const Line *line)
{
    static const char *const names[] = {"figure", "fig.", "fig", NULL};
    return starts_with_number_of(doc, line, names);
}

static gboolean is_table_caption(Document *doc, const Line *line)
{
    static const char *const names[] = {"table", "tab.", NULL};
    return starts_with_number_of(doc, line, names);
}

// Running text has lines of many words, mostly not numbers, about as wide as the column.
// Labels, chart titles and rows of numbers fail at least one of these.
static void mark_running_text(Document *doc, GArray *lines, const TextStyle *style)
{
    for(guint i = 0; i < lines->len; i++)
    {
        Line *line = &g_array_index(lines, Line, i);
        double height = line->box.y2 - line->box.y1;
        int letters = 0;
        for(int k = 0; k < line->count; k++)
        {
            const char *word = document_word(doc, line->first + k);
            if(g_unichar_isalpha(g_utf8_get_char(word))) letters++;
        }

        line->is_text = line->count >= TEXT_LINE_WORDS && letters * 2 >= line->count &&
                        line->box.x2 - line->box.x1 > 0.6 * style->line_width &&
                        height > 0.7 * style->height && height < 2 * style->height;
        if(is_figure_caption(doc, line) || is_table_caption(doc, line)) line->is_text = TRUE;

        // the short last line of a paragraph sits right below a long one
        if(i > 0 && !line->is_text)
        {
            Line *prev = &g_array_index(lines, Line, i - 1);
            double prev_height = prev->box.y2 - prev->box.y1;
            line->is_text = prev->is_text && line->box.y1 > prev->box.y1 &&
                            line->box.y1 - prev->box.y2 < 0.4 * height &&
                            fabs(line->box.x1 - prev->box.x1) < 2 * style->height &&
                            fabs(height - prev_height) < 0.2 * style->height;
        }
    }
}

static gboolean overlap(double a1, double a2, double b1, double b2)
{
    return a1 < b2 && b1 < a2;
}

// Cuts the empty paper off around a figure. FALSE if nothing is left.
static gboolean trim_to_ink(cairo_surface_t *paper, PopplerRectangle *area)
{
    const unsigned char *pixels = cairo_image_surface_get_data(paper);
    int stride = cairo_image_surface_get_stride(paper);
    int x1 = MAX(0, (int)area->x1), x2 = MIN(cairo_image_surface_get_width(paper), (int)area->x2);
    int y1 = MAX(0, (int)area->y1), y2 = MIN(cairo_image_surface_get_height(paper), (int)area->y2);
    int left = x2, right = x1 - 1, top = y2, bottom = y1 - 1;

    for(int y = y1; y < y2; y++)
    {
        const unsigned char *row = pixels + (gsize)y * stride;
        for(int x = x1; x < x2; x++)
        {
            const unsigned char *p = row + 4 * x;
            if(p[0] >= INK_LEVEL && p[1] >= INK_LEVEL && p[2] >= INK_LEVEL) continue;
            left = MIN(left, x);
            right = MAX(right, x);
            top = MIN(top, y);
            bottom = MAX(bottom, y);
        }
    }
    if(right < left || bottom < top) return FALSE;

    area->x1 = MAX(area->x1, left - 2);
    area->x2 = MIN(area->x2, right + 3);
    area->y1 = MAX(area->y1, top - 2);
    area->y2 = MIN(area->y2, bottom + 3);
    return TRUE;
}

static cairo_surface_t* paint_page(PopplerPage *page, double width, double height)
{
    cairo_surface_t *paper = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)ceil(width), (int)ceil(height));
    cairo_t *cr = cairo_create(paper);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    poppler_page_render(page, cr);
    cairo_destroy(cr);
    cairo_surface_flush(paper);
    return paper;
}

// The whole caption: the rest of its first line and the lines right below. The first
// line alone can be as short as "FIG. 3." and says little about how wide the figure is.
static PopplerRectangle caption_box(GArray *lines, guint index)
{
    PopplerRectangle box = g_array_index(lines, Line, index).box;
    double height = box.y2 - box.y1;

    for(guint i = index + 1; i < lines->len; i++)
    {
        PopplerRectangle *next = &g_array_index(lines, Line, i).box;
        gboolean same_line = fabs(next->y2 - box.y2) <= LINE_TOLERANCE_PT &&
                             next->x1 >= box.x2 - LINE_TOLERANCE_PT && next->x1 - box.x2 < 3 * height;
        gboolean line_below = next->y1 > box.y1 + LINE_TOLERANCE_PT && next->y1 - box.y2 < 0.4 * height &&
                              overlap(next->x1, next->x2, box.x1, box.x2) &&
                              fabs(next->y2 - next->y1 - height) < 0.2 * height;
        if(!same_line && !line_below) break;
        grow(&box, next);
    }
    return box;
}

static PopplerRectangle space_above(Document *doc, const PopplerRectangle *caption, GArray *lines,
                                    const TextStyle *style, double page_width, double page_height)
{
    PopplerRectangle area = {0, 0, page_width, caption->y1};
    double middle = page_width / 2;

    // in a two-column paper, a caption inside one column belongs to a figure of that column
    if(style->two_columns)
    {
        if(caption->x2 <= middle + 10)      area.x2 = MAX(middle, caption->x2);
        else if(caption->x1 >= middle - 10) area.x1 = MIN(middle, caption->x1);
    }

    // two figures side by side: split halfway between their captions
    for(guint i = 0; i < lines->len; i++)
    {
        Line *other = &g_array_index(lines, Line, i);
        if(fabs(other->box.y1 - caption->y1) > page_height / 8) continue;
        if(!is_figure_caption(doc, other) && !is_table_caption(doc, other)) continue;

        if(other->box.x2 <= caption->x1)
            area.x1 = MAX(area.x1, (other->box.x2 + caption->x1) / 2);
        else if(other->box.x1 >= caption->x2)
            area.x2 = MIN(area.x2, (other->box.x1 + caption->x2) / 2);
    }

    // up to the closest running text above the caption
    for(guint i = 0; i < lines->len; i++)
    {
        Line *line = &g_array_index(lines, Line, i);
        if(line->is_text && line->box.y2 <= caption->y1 + LINE_TOLERANCE_PT &&
           overlap(line->box.x1, line->box.x2, caption->x1, caption->x2))
        {
            area.y1 = MAX(area.y1, line->box.y2);
        }
    }

    // text that flows around the figure: stay beside it
    for(int side = 0; side < 2; side++)
    {
        int count = 0;
        double edge = side == 0 ? area.x1 : area.x2;
        double lowest = area.y1;
        for(guint i = 0; i < lines->len; i++)
        {
            Line *line = &g_array_index(lines, Line, i);
            gboolean beside = side == 0 ? line->box.x2 <= caption->x1 : line->box.x1 >= caption->x2;
            if(!line->is_text || !beside) continue;
            if(!overlap(line->box.x1, line->box.x2, area.x1, area.x2)) continue;
            if(!overlap(line->box.y1, line->box.y2, area.y1, area.y2)) continue;
            count++;
            edge = side == 0 ? MAX(edge, line->box.x2) : MIN(edge, line->box.x1);
            lowest = MAX(lowest, line->box.y2);
        }
        if(count >= 3)
        {
            if(side == 0) area.x1 = edge + 1;
            else          area.x2 = edge - 1;
        }
        else if(count > 0)
        {
            area.y1 = lowest;   // a few lines only: the columns end at different heights
        }
    }
    return area;
}

static gboolean is_empty_row(cairo_surface_t *paper, const PopplerRectangle *area, int y)
{
    PopplerRectangle row = {area->x1, y, area->x2, y + 1};
    return !trim_to_ink(paper, &row);
}

// Share of the rows y1..y2 that hold words of normal size, several to a line
static double text_share(GArray *lines, const TextStyle *style, const PopplerRectangle *area, int y1, int y2)
{
    int rows = 0;
    for(int y = y1; y <= y2; y++)
    {
        for(guint i = 0; i < lines->len; i++)
        {
            Line *line = &g_array_index(lines, Line, i);
            double height = line->box.y2 - line->box.y1;
            if(line->box.y1 <= y + 1 && line->box.y2 >= y && (line->count > 1 || height > 0.9 * style->height) &&
               height > 0.7 * style->height && height < 2 * style->height &&
               overlap(line->box.x1, line->box.x2, area->x1, area->x2))
            {
                rows++;
                break;
            }
        }
    }
    return (double)rows / (y2 - y1 + 1);
}

// At the top of a page the space above a caption also holds the page header, the page
// number or the title. Cuts off blocks that are only text and stand apart from the rest.
static void cut_header(cairo_surface_t *paper, GArray *lines, const TextStyle *style,
                       PopplerRectangle *area, double limit)
{
    while(area->y1 < limit)
    {
        // the first block of ink, down to an empty band
        int y = (int)area->y1;
        while(y < area->y2 && is_empty_row(paper, area, y)) y++;
        int top = y, bottom = y;
        for(; y < area->y2 && y - bottom <= HEADER_GAP_PT; y++)
            if(!is_empty_row(paper, area, y)) bottom = y;

        if(y >= area->y2 || bottom > limit || text_share(lines, style, area, top, bottom) < 0.7) return;
        area->y1 = bottom + 1;
    }
}

// "Figure 11 shows ..." below a heading looks like a caption below a small figure
static gboolean is_only_text(cairo_surface_t *paper, GArray *lines, const PopplerRectangle *area)
{
    int count = 0;
    for(guint i = 0; i < lines->len; i++)
    {
        PopplerRectangle *box = &g_array_index(lines, Line, i).box;
        if(overlap(box->x1, box->x2, area->x1, area->x2) && overlap(box->y1, box->y2, area->y1, area->y2)) count++;
    }
    if(count == 0 || count > 3) return FALSE;

    int ink = 0, text = 0;
    for(int y = (int)area->y1; y < area->y2; y++)
    {
        if(is_empty_row(paper, area, y)) continue;
        ink++;
        for(guint i = 0; i < lines->len; i++)
        {
            PopplerRectangle *box = &g_array_index(lines, Line, i).box;
            if(y >= box->y1 - 1 && y <= box->y2 + 1 && overlap(box->x1, box->x2, area->x1, area->x2))
            {
                text++;
                break;
            }
        }
    }
    return text >= 0.85 * ink;
}

static void mark_caption(Document *doc, GArray *lines, const PopplerRectangle *box)
{
    for(guint i = 0; i < lines->len; i++)
    {
        Line *line = &g_array_index(lines, Line, i);
        if(line->box.x1 < box->x1 || line->box.x2 > box->x2 || line->box.y1 < box->y1 || line->box.y2 > box->y2) continue;
        for(int k = 0; k < line->count; k++)
            g_array_index(doc->words, Word, line->first + k).flags |= WORD_CAPTION;
    }
}

static void find_figures(Document *doc, int page_no, GArray *lines, const TextStyle *style, GArray *figures)
{
    PopplerPage *page = NULL;
    cairo_surface_t *paper = NULL;
    double width = 0, height = 0;

    for(guint i = 0; i < lines->len; i++)
    {
        Line *caption = &g_array_index(lines, Line, i);
        if(!is_figure_caption(doc, caption)) continue;

        if(page == NULL)
        {
            page = poppler_document_get_page(doc->pdf, page_no);
            if(page == NULL) break;
            poppler_page_get_size(page, &width, &height);
            paper = paint_page(page, width, height);
        }

        PopplerRectangle box = caption_box(lines, i);
        PageImage figure = {page_no, space_above(doc, &box, lines, style, width, height),
                            width, height, caption->first, FALSE};
        if(is_too_small(&figure.area)) continue;    // "Figure 3 shows ..." in the middle of the text
        cut_header(paper, lines, style, &figure.area, page_no == 0 ? 0.35 * height : 0.13 * height);
        if(!trim_to_ink(paper, &figure.area) || is_too_small(&figure.area)) continue;
        if(is_only_text(paper, lines, &figure.area)) continue;
        mark_caption(doc, lines, &box);

        g_array_append_val(figures, figure);
    }

    if(paper != NULL) cairo_surface_destroy(paper);
    g_clear_object(&page);
}

static int by_value(gconstpointer a, gconstpointer b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

static double middle_value(GArray *values)
{
    if(values->len == 0) return 0;
    g_array_sort(values, by_value);
    return g_array_index(values, float, values->len / 2);
}

static TextStyle find_text_style(GArray *boxes, GPtrArray *page_lines, double page_width)
{
    GArray *heights = g_array_new(FALSE, FALSE, sizeof(float));
    for(guint i = 0; i < boxes->len; i++)
    {
        PopplerRectangle *w = &g_array_index(boxes, PopplerRectangle, i);
        float height = w->y2 - w->y1;
        g_array_append_val(heights, height);
    }

    GArray *widths = g_array_new(FALSE, FALSE, sizeof(float));
    for(guint p = 0; p < page_lines->len; p++)
    {
        GArray *lines = g_ptr_array_index(page_lines, p);
        for(guint i = 0; i < lines->len; i++)
        {
            Line *line = &g_array_index(lines, Line, i);
            float width = line->box.x2 - line->box.x1;
            if(line->count >= TEXT_LINE_WORDS) g_array_append_val(widths, width);
        }
    }

    TextStyle style = {middle_value(heights), middle_value(widths), FALSE};
    style.two_columns = style.line_width > 0 && style.line_width < 0.45 * page_width;
    g_array_unref(heights);
    g_array_unref(widths);
    return style;
}

// Is this bitmap a part of a figure we already have? A small overlap is enough: a
// bitmap can be larger than what the page shows of it.
static gboolean in_figure(const PageImage *image, GArray *figures, guint n_figures)
{
    for(guint i = 0; i < n_figures; i++)
    {
        PageImage *figure = &g_array_index(figures, PageImage, i);
        if(figure->page != image->page) continue;
        double w = MIN(image->area.x2, figure->area.x2) - MAX(image->area.x1, figure->area.x1);
        double h = MIN(image->area.y2, figure->area.y2) - MAX(image->area.y1, figure->area.y1);
        if(w > 0 && h > 0 && w * h > 0.1 * area_of(&image->area)) return TRUE;
    }
    return FALSE;
}

/* ---------- Text that nobody wants to read one word at a time ---------- */

static void skip_line(Document *doc, const Line *line)
{
    for(int k = 0; k < line->count; k++)
        g_array_index(doc->words, Word, line->first + k).flags |= WORD_SKIP;
}

static gboolean is_skipped(Document *doc, const Line *line)
{
    return g_array_index(doc->words, Word, line->first).flags & WORD_SKIP;
}

// The labels in a figure: they are in the picture. Running text stays, whatever happens.
static void skip_figure_labels(Document *doc, GPtrArray *page_lines, GArray *figures)
{
    for(guint f = 0; f < figures->len; f++)
    {
        PageImage *figure = &g_array_index(figures, PageImage, f);
        GArray *lines = g_ptr_array_index(page_lines, figure->page);
        for(guint i = 0; i < lines->len; i++)
        {
            Line *line = &g_array_index(lines, Line, i);
            double x = (line->box.x1 + line->box.x2) / 2;
            double y = (line->box.y1 + line->box.y2) / 2;
            if(!line->is_text && x > figure->area.x1 && x < figure->area.x2 &&
               y > figure->area.y1 && y < figure->area.y2)
            {
                skip_line(doc, line);
            }
        }
    }
}

// The line with every number replaced by #, so that "12 Chapter One" equals "14 Chapter One"
static char* line_pattern(Document *doc, const Line *line, gboolean top)
{
    GString *pattern = g_string_new(top ? "top " : "bottom ");
    for(int k = 0; k < line->count; k++)
    {
        for(const char *p = document_word(doc, line->first + k); *p != '\0'; p++)
        {
            if(!g_ascii_isdigit(*p)) g_string_append_c(pattern, g_ascii_tolower(*p));
            else if(pattern->str[pattern->len - 1] != '#') g_string_append_c(pattern, '#');
        }
        g_string_append_c(pattern, ' ');
    }
    return g_string_free(pattern, FALSE);
}

// The lines on the outermost row of a page that is not skipped yet, if it is in the margin
static GPtrArray* outermost_lines(Document *doc, GArray *lines, gboolean top, double page_height)
{
    double edge = top ? page_height * HEADER_ZONE : page_height * (1 - HEADER_ZONE);
    double limit = edge;
    for(guint i = 0; i < lines->len; i++)
    {
        Line *line = &g_array_index(lines, Line, i);
        if(is_skipped(doc, line)) continue;
        limit = top ? MIN(limit, line->box.y2) : MAX(limit, line->box.y1);
    }

    GPtrArray *found = g_ptr_array_new();
    if(limit == edge) return found;
    for(guint i = 0; i < lines->len; i++)
    {
        Line *line = &g_array_index(lines, Line, i);
        if(is_skipped(doc, line)) continue;
        if(top ? line->box.y2 <= limit + LINE_TOLERANCE_PT : line->box.y1 >= limit - LINE_TOLERANCE_PT)
            g_ptr_array_add(found, line);
    }
    return found;
}

// Page headers, footers and page numbers: the same line, apart from the numbers in it, at
// the very top or bottom of at least three pages. Runs a few times as there may be more rows.
static void skip_headers(Document *doc, GPtrArray *page_lines, double page_height)
{
    for(int round = 0; round < 6; round++)
    {
        gboolean top = round % 2 == 0;
        GHashTable *count = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        for(int pass = 0; pass < 2; pass++)     // first count the patterns, then skip
        {
            for(guint i = 0; i < page_lines->len; i++)
            {
                GPtrArray *outer = outermost_lines(doc, g_ptr_array_index(page_lines, i), top, page_height);
                for(guint k = 0; k < outer->len; k++)
                {
                    Line *line = g_ptr_array_index(outer, k);
                    char *pattern = line_pattern(doc, line, top);
                    int seen = GPOINTER_TO_INT(g_hash_table_lookup(count, pattern));
                    if(pass == 0)
                    {
                        g_hash_table_replace(count, pattern, GINT_TO_POINTER(seen + 1));
                        continue;
                    }
                    if(seen >= 3) skip_line(doc, line);
                    g_free(pattern);
                }
                g_ptr_array_unref(outer);
            }
        }
        g_hash_table_unref(count);
    }
}

// The stamp along the edge of arXiv papers: tall narrow words on a page of normal ones
static void skip_sideways_text(Document *doc, GArray *boxes, int first, int end)
{
    GArray *sideways = g_array_new(FALSE, FALSE, sizeof(int));
    for(int i = first; i < end; i++)
    {
        PopplerRectangle *w = &g_array_index(boxes, PopplerRectangle, i);
        if(g_utf8_strlen(document_word(doc, i), -1) >= 3 && w->y2 - w->y1 > 1.5 * (w->x2 - w->x1))
            g_array_append_val(sideways, i);
    }
    if((int)sideways->len * 5 < end - first)    // otherwise it is a turned page, leave it
    {
        for(guint k = 0; k < sideways->len; k++)
        {
            int i = g_array_index(sideways, int, k);
            g_array_index(doc->words, Word, i).flags |= WORD_SKIP;
            // a word of one or two letters in between, like the 2 in "2 Aug 2023"
            if(k > 0 && g_array_index(sideways, int, k - 1) == i - 2)
                g_array_index(doc->words, Word, i - 1).flags |= WORD_SKIP;
        }
    }
    g_array_unref(sideways);
}

/* ---------- Tying images to words ---------- */

// Which word should bring the image up? first..end are the words of its page.
// Looks for the closest line above and below in the same column. The image starts
// with the first word of the line below, or right after the line above.
static int find_image_word(const PopplerRectangle *area, GArray *boxes, int first, int end)
{
    int above = -1, below = -1;
    double gap_above = G_MAXDOUBLE, gap_below = G_MAXDOUBLE;

    for(int i = first; i < end; i++)
    {
        PopplerRectangle *w = &g_array_index(boxes, PopplerRectangle, i);
        if(w->x2 < area->x1 || w->x1 > area->x2) continue;

        double gap = area->y1 - w->y2;
        if(gap > -LINE_TOLERANCE_PT && gap <= gap_above + LINE_TOLERANCE_PT)
        {
            above = i;
            gap_above = MIN(gap, gap_above);
        }
        gap = w->y1 - area->y2;
        if(gap > -LINE_TOLERANCE_PT && gap < gap_below - LINE_TOLERANCE_PT)
        {
            below = i;
            gap_below = gap;
        }
    }

    if(below >= 0 && gap_below <= gap_above)
    {
        // back to the start of that line, it may begin left of the image
        while(below > first)
        {
            PopplerRectangle *w = &g_array_index(boxes, PopplerRectangle, below);
            PopplerRectangle *prev = &g_array_index(boxes, PopplerRectangle, below - 1);
            if(fabs(prev->y2 - w->y2) > LINE_TOLERANCE_PT || prev->x1 > w->x1) break;
            below--;
        }
        return below;
    }
    if(above >= 0)
    {
        while(above + 1 < end)
        {
            PopplerRectangle *w = &g_array_index(boxes, PopplerRectangle, above);
            PopplerRectangle *next = &g_array_index(boxes, PopplerRectangle, above + 1);
            if(fabs(next->y2 - w->y2) > LINE_TOLERANCE_PT || next->x1 < w->x1) break;
            above++;
        }
        return above + 1;
    }
    return first;
}

static int by_word(gconstpointer a, gconstpointer b)
{
    const DocImage *x = a, *y = b;
    if(x->word_index != y->word_index) return x->word_index - y->word_index;
    if(x->page != y->page) return x->page - y->page;
    return (x->area.y1 > y->area.y1) - (x->area.y1 < y->area.y1);
}

static void step(Progress *progress)
{
    g_atomic_int_inc(&progress->done);
}

static void place_images(Document *doc, GArray *found, GArray *boxes, const int *page_start,
                         int n_pages, double page_width, double page_height, Progress *progress)
{
    GArray *images = g_array_new(FALSE, FALSE, sizeof(PageImage));

    GPtrArray *page_lines = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
    for(int i = 0; i < n_pages; i++)
        g_ptr_array_add(page_lines, find_lines(boxes, page_start[i], page_start[i + 1]));

    TextStyle style = find_text_style(boxes, page_lines, page_width);
    for(int i = 0; i < n_pages && !g_cancellable_is_cancelled(progress->cancellable); i++, step(progress))
    {
        GArray *lines = g_ptr_array_index(page_lines, i);
        mark_running_text(doc, lines, &style);
        find_figures(doc, i, lines, &style, images);
    }

    skip_figure_labels(doc, page_lines, images);
    skip_headers(doc, page_lines, page_height);
    for(int i = 0; i < n_pages; i++)
        skip_sideways_text(doc, boxes, page_start[i], page_start[i + 1]);
    g_ptr_array_unref(page_lines);

    // Bitmaps without a caption
    GArray *loose = g_array_new(FALSE, FALSE, sizeof(PageImage));
    for(guint i = 0; i < found->len; i++)
    {
        PageImage image = g_array_index(found, PageImage, i);
        if(is_logo(found, i, n_pages)) continue;
        if(image.unsure)
        {
            if(is_too_small(&image.area)) continue;
            image.area = (PopplerRectangle){0, 0, image.page_width, image.page_height};
        }
        if(!in_figure(&image, images, images->len)) g_array_append_val(loose, image);
    }
    join_pieces(loose);
    guint n_figures = images->len;
    for(guint i = 0; i < loose->len; i++)
    {
        PageImage *image = &g_array_index(loose, PageImage, i);
        if(!in_figure(image, images, n_figures)) g_array_append_val(images, *image);
    }
    g_array_unref(loose);

    for(guint i = 0; i < images->len; i++)
    {
        PageImage *image = &g_array_index(images, PageImage, i);
        if(is_too_small(&image->area)) continue;

        DocImage placed = {image->word_index, image->page, image->area, NULL};
        if(placed.word_index < 0)
            placed.word_index = find_image_word(&image->area, boxes,
                                                page_start[image->page], page_start[image->page + 1]);

        // no text between two images of a page: they are one picture, e.g. (a) and (b)
        gboolean joined = FALSE;
        for(guint j = 0; j < doc->images->len && !joined; j++)
        {
            DocImage *other = &g_array_index(doc->images, DocImage, j);
            if(other->page == placed.page && other->word_index == placed.word_index && image->word_index < 0)
            {
                grow(&other->area, &placed.area);
                joined = TRUE;
            }
        }
        if(!joined) g_array_append_val(doc->images, placed);
    }
    g_array_unref(images);
    g_array_sort(doc->images, by_word);
}

Document* load_pdf(const char *filename, Progress *progress, GError **error)
{
    char *path = g_canonicalize_filename(filename, NULL);
    char *uri = g_filename_to_uri(path, NULL, error);
    g_free(path);
    if(uri == NULL) return NULL;

    PopplerDocument *pdf = poppler_document_new_from_file(uri, NULL, error);
    g_free(uri);
    if(pdf == NULL) return NULL;

    Document *doc = document_new();
    doc->pdf = pdf;

    int n_pages = poppler_document_get_n_pages(pdf);
    int *page_start = g_new0(int, n_pages + 1);     // index of each page's first word
    GArray *boxes = g_array_new(FALSE, FALSE, sizeof(PopplerRectangle));
    GArray *found = g_array_new(FALSE, FALSE, sizeof(PageImage));

    double page_width = 0, page_height = 0;

    g_atomic_int_set(&progress->total, 2 * n_pages);    // once for the words, once for the figures
    for(int i = 0; i < n_pages && !g_cancellable_is_cancelled(progress->cancellable); i++, step(progress))
    {
        page_start[i] = doc->words->len;
        PopplerPage *page = poppler_document_get_page(pdf, i);
        if(page == NULL) continue;
        if(page_width == 0) poppler_page_get_size(page, &page_width, &page_height);
        add_page_words(doc, page, boxes);
        add_page_images(page, i, found);
        g_object_unref(page);
    }
    page_start[n_pages] = doc->words->len;

    if(!g_cancellable_is_cancelled(progress->cancellable))
        place_images(doc, found, boxes, page_start, n_pages, page_width, page_height, progress);

    g_array_unref(found);
    g_array_unref(boxes);
    g_free(page_start);

    if(g_cancellable_set_error_if_cancelled(progress->cancellable, error))
    {
        document_free(doc);
        return NULL;
    }
    return doc;
}

