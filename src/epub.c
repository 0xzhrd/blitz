#include <string.h>
#include "document.h"

// An EPUB is a zip file with web pages in it. Three steps: read the zip, find the pages
// in reading order (container.xml -> the .opf file -> its "spine"), take the text and the
// images out of each page.

#define MAX_FILE_SIZE   (256u * 1024 * 1024)
#define SMALL_FILE      20000   // images with fewer bytes than this may be ornaments
#define SMALL_IMAGE_PX  64
#define ORNAMENT_USES   3

/* ---------- Zip ---------- */

typedef struct {
    guint32 offset;         // of its header in the zip file
    guint32 packed_size;
    guint32 size;
    guint16 method;         // 0 stored, 8 deflate
} ZipEntry;

struct Zip {
    GMappedFile *file;
    const guint8 *data;
    gsize size;
    GHashTable *entries;    // name -> ZipEntry*
};

static guint read16(const guint8 *p)
{
    return p[0] | p[1] << 8;
}

static guint32 read32(const guint8 *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (guint32)p[3] << 24;
}

void zip_close(Zip *zip)
{
    if(zip == NULL) return;
    g_hash_table_unref(zip->entries);
    g_mapped_file_unref(zip->file);
    g_free(zip);
}

static void broken(GError **error, const char *what)
{
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "This is not a readable EPUB: %s.", what);
}

static Zip* zip_open(const char *filename, GError **error)
{
    GMappedFile *file = g_mapped_file_new(filename, FALSE, error);
    if(file == NULL) return NULL;

    Zip *zip = g_new0(Zip, 1);
    zip->file = file;
    zip->data = (const guint8 *)g_mapped_file_get_contents(file);
    zip->size = g_mapped_file_get_length(file);
    zip->entries = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

    // The list of files is at the end. Its closing record is 22 bytes plus a comment.
    gsize end = 0;
    for(gsize back = 22; back <= zip->size && back <= 22 + 65535; back++)
    {
        if(read32(zip->data + zip->size - back) == 0x06054b50)
        {
            end = zip->size - back;
            break;
        }
    }
    if(end == 0)
    {
        broken(error, "it is not a zip file");
        zip_close(zip);
        return NULL;
    }

    guint count = read16(zip->data + end + 10);
    gsize p = read32(zip->data + end + 16);
    for(guint i = 0; i < count; i++)
    {
        if(p + 46 > zip->size || read32(zip->data + p) != 0x02014b50) break;
        const guint8 *record = zip->data + p;
        gsize name_size = read16(record + 28);
        gsize total = 46 + name_size + read16(record + 30) + read16(record + 32);
        if(p + total > zip->size) break;

        ZipEntry *entry = g_new(ZipEntry, 1);
        entry->method = read16(record + 10);
        entry->packed_size = read32(record + 20);
        entry->size = read32(record + 24);
        entry->offset = read32(record + 42);
        g_hash_table_replace(zip->entries, g_strndup((const char *)record + 46, name_size), entry);
        p += total;
    }
    return zip;
}

GBytes* zip_read(Zip *zip, const char *name, GError **error)
{
    ZipEntry *entry = g_hash_table_lookup(zip->entries, name);
    if(entry == NULL)
    {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "'%s' is missing in the EPUB.", name);
        return NULL;
    }

    gsize start = entry->offset;
    if(start + 30 <= zip->size) start += 30 + read16(zip->data + start + 26) + read16(zip->data + start + 28);
    if(start > zip->size || entry->packed_size > zip->size - start || entry->size > MAX_FILE_SIZE)
    {
        broken(error, "a file in it is damaged");
        return NULL;
    }

    if(entry->method == 0) return g_bytes_new(zip->data + start, entry->packed_size);
    if(entry->method != 8)
    {
        broken(error, "it uses an unknown compression");
        return NULL;
    }

    guint8 *text = g_malloc(entry->size + 1);
    GConverter *unpack = G_CONVERTER(g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW));
    gsize in = 0, out = 0;
    GConverterResult result = G_CONVERTER_CONVERTED;
    while(result == G_CONVERTER_CONVERTED)
    {
        gsize was_read = 0, was_written = 0;
        result = g_converter_convert(unpack, zip->data + start + in, entry->packed_size - in,
                                     text + out, entry->size + 1 - out, G_CONVERTER_INPUT_AT_END,
                                     &was_read, &was_written, error);
        in += was_read;
        out += was_written;
    }
    g_object_unref(unpack);
    if(result != G_CONVERTER_FINISHED)
    {
        if(error != NULL && *error == NULL) broken(error, "a file in it is damaged");
        g_free(text);
        return NULL;
    }
    return g_bytes_new_take(text, out);
}

static char* zip_read_text(Zip *zip, const char *name, GError **error)
{
    GBytes *bytes = zip_read(zip, name, error);
    if(bytes == NULL) return NULL;
    char *text = g_utf8_make_valid(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
    g_bytes_unref(bytes);
    return text;
}

/* ---------- Tags ---------- */

// Books contain a lot of sloppy HTML, so this only looks for tags and does not check them
typedef struct {
    char name[24];          // lower case, without a prefix: "opf:item" -> "item"
    gboolean closing;       // </p>
    gboolean empty;         // <br/>
    const char *start;      // the whole tag from < to behind >
    const char *end;
} Tag;

static gboolean next_tag(const char *p, Tag *tag)
{
    while((p = strchr(p, '<')) != NULL)
    {
        const char *skip = NULL;
        if(g_str_has_prefix(p, "<!--"))             skip = "-->";
        else if(g_str_has_prefix(p, "<![CDATA["))   skip = "]]>";
        else if(p[1] == '!' || p[1] == '?')
        {
            // <!DOCTYPE html [ ... ]> can have more tags inside
            gsize to_bracket = strcspn(p, "[>");
            skip = p[to_bracket] == '[' ? "]>" : ">";
        }

        const char *name = p + 1;
        if(skip != NULL)
        {
            // reported as a tag without a name, so that it does not end up in the text
            const char *end = strstr(p, skip);
            if(end == NULL) return FALSE;
            *tag = (Tag){"", FALSE, TRUE, p, end + strlen(skip)};
            return TRUE;
        }

        gboolean closing = (*name == '/');
        if(closing) name++;
        if(!g_ascii_isalpha(*name))     // a lone "<"
        {
            p++;
            continue;
        }

        const char *end = name;
        char quote = '\0';              // a ">" within quotes does not end the tag
        for(; *end != '\0' && (quote != '\0' || *end != '>'); end++)
        {
            if(quote != '\0') { if(*end == quote) quote = '\0'; }
            else if(*end == '"' || *end == '\'') quote = *end;
        }
        if(*end == '\0') return FALSE;

        gsize size = strcspn(name, " \t\r\n/>");
        const char *colon = memchr(name, ':', size);
        if(colon != NULL)
        {
            size -= colon + 1 - name;
            name = colon + 1;
        }
        memset(tag, 0, sizeof(Tag));
        for(gsize i = 0; i < size && i < sizeof(tag->name) - 1; i++) tag->name[i] = g_ascii_tolower(name[i]);
        tag->closing = closing;
        tag->empty = end[-1] == '/';
        tag->start = p;
        tag->end = end + 1;
        return TRUE;
    }
    return FALSE;
}

static void append_text(GString *out, const char *from, const char *to);

// The value of an attribute, NULL if the tag does not have it
static char* get_attribute(const Tag *tag, const char *name)
{
    gsize size = strlen(name);
    for(const char *p = tag->start; p + size < tag->end; p++)
    {
        if(!g_ascii_isspace(p[0]) || g_ascii_strncasecmp(p + 1, name, size) != 0) continue;
        const char *value = p + 1 + size;
        while(g_ascii_isspace(*value)) value++;
        if(*value != '=') continue;
        value++;
        while(g_ascii_isspace(*value)) value++;
        if(*value != '"' && *value != '\'') return NULL;
        const char *end = strchr(value + 1, *value);
        if(end == NULL || end > tag->end) return NULL;

        GString *text = g_string_new(NULL);
        append_text(text, value + 1, end);
        return g_string_free(text, FALSE);
    }
    return NULL;
}

static gunichar entity(const char *name, gsize size)
{
    static const struct { const char *name; gunichar character; } known[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '}, {"shy", 0xAD},
        {"ensp", ' '}, {"emsp", ' '}, {"thinsp", ' '}, {"ndash", 0x2013}, {"mdash", 0x2014}, {"hellip", 0x2026},
        {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"laquo", 0xAB}, {"raquo", 0xBB},
        {"bull", 0x2022}, {"middot", 0xB7}, {"copy", 0xA9}, {"reg", 0xAE}, {"trade", 0x2122}, {"deg", 0xB0},
        {"times", 0xD7}, {"pound", 0xA3}, {"euro", 0x20AC}, {"sect", 0xA7}, {"eacute", 0xE9}, {"egrave", 0xE8},
        {"agrave", 0xE0}, {"aacute", 0xE1}, {"ccedil", 0xE7}, {"ntilde", 0xF1}, {"ouml", 0xF6}, {"uuml", 0xFC},
        {"auml", 0xE4}, {"iuml", 0xEF}, {"ocirc", 0xF4}, {"ecirc", 0xEA}, {"szlig", 0xDF}
    };
    if(size > 1 && name[0] == '#')
    {
        gboolean hex = name[1] == 'x' || name[1] == 'X';
        guint64 number = g_ascii_strtoull(name + (hex ? 2 : 1), NULL, hex ? 16 : 10);
        return number > 0 && number < 0x110000 && g_unichar_validate(number) ? (gunichar)number : 0;
    }
    for(guint i = 0; i < G_N_ELEMENTS(known); i++)
        if(strlen(known[i].name) == size && strncmp(known[i].name, name, size) == 0) return known[i].character;
    return 0;
}

// Copies text and turns &amp; and the like into characters
static void append_text(GString *out, const char *from, const char *to)
{
    while(from < to)
    {
        if(*from == '&')
        {
            const char *end = memchr(from, ';', MIN(to - from, 12));
            gunichar c = end != NULL ? entity(from + 1, end - from - 1) : 0;
            if(c != 0)
            {
                g_string_append_unichar(out, c);
                from = end + 1;
                continue;
            }
        }
        g_string_append_c(out, *from++);
    }
}

/* ---------- Pages ---------- */

// "OEBPS/text/ch1.xhtml" + "../img/a%20b.png#x" -> "OEBPS/img/a b.png"
static char* resolve(const char *base, const char *link)
{
    char *plain = g_strndup(link, strcspn(link, "#?"));
    char *decoded = g_uri_unescape_string(plain, NULL);
    char *folder = g_path_get_dirname(base);
    char *joined = g_strconcat(strcmp(folder, ".") == 0 ? "" : folder, "/", decoded != NULL ? decoded : plain, NULL);

    GPtrArray *parts = g_ptr_array_new();
    char **all = g_strsplit(joined, "/", -1);
    for(int i = 0; all[i] != NULL; i++)
    {
        if(all[i][0] == '\0' || strcmp(all[i], ".") == 0) continue;
        if(strcmp(all[i], "..") != 0) g_ptr_array_add(parts, all[i]);
        else if(parts->len > 0)       g_ptr_array_remove_index(parts, parts->len - 1);
    }
    g_ptr_array_add(parts, NULL);
    char *path = g_strjoinv("/", (char **)parts->pdata);

    g_strfreev(all);
    g_ptr_array_unref(parts);
    g_free(joined);
    g_free(folder);
    g_free(decoded);
    g_free(plain);
    return path;
}

static gboolean is_one_of(const char *name, const char *const *names)
{
    for(int i = 0; names[i] != NULL; i++)
        if(strcmp(name, names[i]) == 0) return TRUE;
    return FALSE;
}

// Text that has been collected so far becomes words. The last piece may go on behind
// the next tag ("<i>un</i>happy"), so it stays unless finish is set.
static void take_words(Document *doc, GString *text, gboolean finish)
{
    char *p = text->str;
    char *start = NULL;
    for(;; p = g_utf8_next_char(p))
    {
        gboolean end = (*p == '\0');
        if(!end && !g_unichar_isspace(g_utf8_get_char(p)))
        {
            if(start == NULL) start = p;
            continue;
        }
        if(end && !finish) break;
        if(start != NULL) document_add_word(doc, start, p - start, 0);
        start = NULL;
        if(end) break;
    }
    g_string_erase(text, 0, start != NULL ? start - text->str : (gssize)text->len);
}

// Jumps behind the matching end of a tag like <script>
static const char* behind_closing_tag(const Tag *open)
{
    Tag tag;
    const char *p = open->end;

    // scripts and styles are not HTML: "if(a<b)" in there is no tag
    if(strcmp(open->name, "script") == 0 || strcmp(open->name, "style") == 0)
    {
        gsize size = strlen(open->name);
        for(p = strstr(p, "</"); p != NULL; p = strstr(p + 2, "</"))
            if(g_ascii_strncasecmp(p + 2, open->name, size) == 0) break;
        const char *end = p != NULL ? strchr(p, '>') : NULL;
        return end != NULL ? end + 1 : open->end + strlen(open->end);
    }

    int depth = 1;
    while(next_tag(p, &tag))
    {
        p = tag.end;
        if(strcmp(tag.name, open->name) != 0 || tag.empty) continue;
        depth += tag.closing ? -1 : 1;
        if(depth == 0) return p;
    }
    return open->end + strlen(open->end);
}

// <sup><a href="#note1">1</a></sup> would read as a part of the word before it
static gboolean is_note_mark(const Tag *tag)
{
    if(strcmp(tag->name, "a") == 0)
    {
        char *type = get_attribute(tag, "epub:type");
        gboolean mark = type != NULL && strstr(type, "noteref") != NULL;
        g_free(type);
        return mark;
    }
    Tag inner;
    return strcmp(tag->name, "sup") == 0 && next_tag(tag->end, &inner) && !inner.closing && strcmp(inner.name, "a") == 0;
}

static void add_page(Document *doc, const char *name, const char *html)
{
    static const char *const hidden[] = {"head", "script", "style", "title", "rt", "rp", NULL};
    static const char *const inner[] = {"a", "abbr", "b", "bdi", "bdo", "big", "cite", "code", "del", "dfn", "em", "font",
        "i", "ins", "kbd", "mark", "q", "s", "samp", "small", "span", "strong", "sub", "sup", "tt", "u", "var", "", NULL};
    static const char *const not_paragraph[] = {"br", "td", "th", "img", "image", "svg", "wbr", NULL};

    GString *text = g_string_new(NULL);
    const char *p = html;
    Tag tag;
    while(next_tag(p, &tag))
    {
        append_text(text, p, tag.start);
        p = tag.end;
        take_words(doc, text, FALSE);

        if(!tag.closing && !tag.empty && (is_one_of(tag.name, hidden) || is_note_mark(&tag)))
        {
            p = behind_closing_tag(&tag);
            continue;
        }
        if(strcmp(tag.name, "sup") == 0 && !tag.closing && text->len > 0 &&
           g_ascii_isalnum(text->str[text->len - 1]) && (g_ascii_isdigit(*p) || *p == '-'))
        {
            g_string_append_c(text, '^');           // 10^6, not 106
        }
        if(is_one_of(tag.name, inner)) continue;    // does not end a word

        take_words(doc, text, TRUE);
        if(!is_one_of(tag.name, not_paragraph) && doc->words->len > 0)
            g_array_index(doc->words, Word, doc->words->len - 1).flags |= WORD_PARAGRAPH_END;

        gboolean html_image = strcmp(tag.name, "img") == 0;
        if((html_image || strcmp(tag.name, "image") == 0) && !tag.closing)
        {
            char *link = get_attribute(&tag, html_image ? "src" : "xlink:href");
            if(link == NULL && !html_image) link = get_attribute(&tag, "href");
            if(link != NULL)
            {
                DocImage image = {doc->words->len, -1, {0, 0, 0, 0}, resolve(name, link)};
                g_array_append_val(doc->images, image);
            }
            g_free(link);
        }
    }
    append_text(text, p, p + strlen(p));
    take_words(doc, text, TRUE);
    if(doc->words->len > 0) g_array_index(doc->words, Word, doc->words->len - 1).flags |= WORD_PARAGRAPH_END;
    g_string_free(text, TRUE);
}

// Lines between chapters, bullets and other decoration, and images that are missing
static gboolean is_ornament(Document *doc, const DocImage *image, GHashTable *uses)
{
    ZipEntry *entry = g_hash_table_lookup(doc->zip->entries, image->path);
    if(entry == NULL) return TRUE;
    if(GPOINTER_TO_INT(g_hash_table_lookup(uses, image->path)) >= ORNAMENT_USES) return TRUE;
    if(entry->size > SMALL_FILE) return FALSE;

    GBytes *bytes = zip_read(doc->zip, image->path, NULL);
    GdkTexture *texture = bytes != NULL ? gdk_texture_new_from_bytes(bytes, NULL) : NULL;
    gboolean small = texture == NULL || gdk_texture_get_width(texture) < SMALL_IMAGE_PX ||
                     gdk_texture_get_height(texture) < SMALL_IMAGE_PX;
    g_clear_object(&texture);
    if(bytes != NULL) g_bytes_unref(bytes);
    return small;
}

static void remove_ornaments(Document *doc)
{
    GHashTable *uses = g_hash_table_new(g_str_hash, g_str_equal);
    for(guint i = 0; i < doc->images->len; i++)
    {
        char *path = g_array_index(doc->images, DocImage, i).path;
        int count = GPOINTER_TO_INT(g_hash_table_lookup(uses, path));
        g_hash_table_insert(uses, path, GINT_TO_POINTER(count + 1));
    }

    GArray *drop = g_array_new(FALSE, FALSE, sizeof(guint));
    for(guint i = 0; i < doc->images->len; i++)
        if(is_ornament(doc, &g_array_index(doc->images, DocImage, i), uses)) g_array_append_val(drop, i);
    g_hash_table_unref(uses);       // its keys belong to the images, so it goes first
    for(guint i = drop->len; i > 0; i--)
        g_array_remove_index(doc->images, g_array_index(drop, guint, i - 1));
    g_array_unref(drop);
}

/* ---------- Reading order ---------- */

// The names of the pages in reading order, NULL on failure
static GPtrArray* find_pages(Zip *zip, GError **error)
{
    char *container = zip_read_text(zip, "META-INF/container.xml", error);
    if(container == NULL) return NULL;
    char *opf_name = NULL;
    Tag tag;
    for(const char *p = container; opf_name == NULL && next_tag(p, &tag); p = tag.end)
        if(strcmp(tag.name, "rootfile") == 0) opf_name = get_attribute(&tag, "full-path");
    g_free(container);

    char *opf = opf_name != NULL ? zip_read_text(zip, opf_name, error) : NULL;
    if(opf == NULL)
    {
        if(opf_name == NULL) broken(error, "it has no table of contents");
        g_free(opf_name);
        return NULL;
    }

    GHashTable *manifest = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);  // id -> file name
    GPtrArray *pages = g_ptr_array_new_with_free_func(g_free);
    for(const char *p = opf; next_tag(p, &tag); p = tag.end)
    {
        if(tag.closing) continue;
        if(strcmp(tag.name, "item") == 0)
        {
            char *id = get_attribute(&tag, "id");
            char *link = get_attribute(&tag, "href");
            char *properties = get_attribute(&tag, "properties");
            gboolean contents = properties != NULL && strstr(properties, "nav") != NULL;
            if(id != NULL && link != NULL && !contents)
                g_hash_table_replace(manifest, g_strdup(id), resolve(opf_name, link));
            g_free(id);
            g_free(link);
            g_free(properties);
        }
        else if(strcmp(tag.name, "itemref") == 0)
        {
            char *id = get_attribute(&tag, "idref");
            char *linear = get_attribute(&tag, "linear");
            const char *name = id != NULL ? g_hash_table_lookup(manifest, id) : NULL;
            if(name != NULL && g_strcmp0(linear, "no") != 0) g_ptr_array_add(pages, g_strdup(name));
            g_free(id);
            g_free(linear);
        }
    }
    g_hash_table_unref(manifest);
    g_free(opf);
    g_free(opf_name);
    return pages;
}

// Some books list encrypted fonts there, which does not matter. Encrypted pages do.
static gboolean is_locked(Zip *zip, GPtrArray *pages)
{
    char *list = zip_read_text(zip, "META-INF/encryption.xml", NULL);
    if(list == NULL) return FALSE;
    gboolean locked = FALSE;
    Tag tag;
    for(const char *p = list; !locked && next_tag(p, &tag); p = tag.end)
    {
        if(tag.closing || strcmp(tag.name, "cipherreference") != 0) continue;
        char *link = get_attribute(&tag, "URI");
        char *name = link != NULL ? resolve("", link) : NULL;
        for(guint i = 0; name != NULL && i < pages->len && !locked; i++)
            locked = strcmp(name, g_ptr_array_index(pages, i)) == 0;
        g_free(name);
        g_free(link);
    }
    g_free(list);
    return locked;
}

Document* load_epub(const char *filename, Progress *progress, GError **error)
{
    Zip *zip = zip_open(filename, error);
    if(zip == NULL) return NULL;

    GPtrArray *pages = find_pages(zip, error);
    if(pages != NULL && is_locked(zip, pages))
    {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_PERM, "This EPUB has copy protection (DRM).");
        g_clear_pointer(&pages, g_ptr_array_unref);
    }
    if(pages == NULL)
    {
        zip_close(zip);
        return NULL;
    }

    Document *doc = document_new();
    doc->zip = zip;
    g_atomic_int_set(&progress->total, pages->len);
    for(guint i = 0; i < pages->len && !g_cancellable_is_cancelled(progress->cancellable); i++)
    {
        const char *name = g_ptr_array_index(pages, i);
        char *html = zip_read_text(zip, name, NULL);
        if(html != NULL) add_page(doc, name, html);
        g_free(html);
        g_atomic_int_inc(&progress->done);
    }
    g_ptr_array_unref(pages);

    if(g_cancellable_set_error_if_cancelled(progress->cancellable, error))
    {
        document_free(doc);
        return NULL;
    }
    remove_ornaments(doc);
    return doc;
}
