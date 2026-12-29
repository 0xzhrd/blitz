#include <stdio.h>
#include <string.h>
#include "document.h"

// Plain text and markdown files. Images are written as ![description](picture.png).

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

Document* load_text(const char *filename, GError **error)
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
