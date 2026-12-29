#include <gio/gio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "orthographic.h"

// The English word list in data/lexicon.txt, which is built into the program. It answers one
// question: if a reader has seen only some letters of a word, which other words could it be?

#define MAX_LENGTH 24

// All words of one length, one after the other in one block
typedef struct {
    GString *letters;
    GArray *frequencies;    // float: share of this word in ordinary English
} WordsOfLength;

static WordsOfLength by_length[MAX_LENGTH + 1];
static GHashTable *frequency_of;    // word -> float

static gpointer load_lexicon(gpointer unused)
{
    frequency_of = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    for(int i = 0; i <= MAX_LENGTH; i++)
    {
        by_length[i].letters = g_string_new(NULL);
        by_length[i].frequencies = g_array_new(FALSE, FALSE, sizeof(float));
    }

    GBytes *file = g_resources_lookup_data("/blitz/lexicon.txt", G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    if(file == NULL) return NULL;
    char *text = g_strndup(g_bytes_get_data(file, NULL), g_bytes_get_size(file));
    g_bytes_unref(file);

    // a line is a number n and all words with the frequency 10^(-n/100)
    float frequency = 0;
    char *save = NULL;
    for(char *line = strtok_r(text, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        if(line[0] == '#') continue;
        char *save_word = NULL;
        for(char *word = strtok_r(line, " ", &save_word); word != NULL; word = strtok_r(NULL, " ", &save_word))
        {
            if(g_ascii_isdigit(word[0]))
            {
                frequency = pow(10, -atoi(word) / 100.0);
                continue;
            }
            int length = strlen(word);
            if(length > MAX_LENGTH) continue;
            g_string_append(by_length[length].letters, word);
            g_array_append_val(by_length[length].frequencies, frequency);

            float *value = g_new(float, 1);
            *value = frequency;
            g_hash_table_insert(frequency_of, g_strdup(word), value);
        }
    }
    g_free(text);
    return NULL;
}

// Reads the list on the first call, from whichever thread that is
void lexicon_init(void)
{
    static GOnce once = G_ONCE_INIT;
    g_once(&once, load_lexicon, NULL);
}

// How common a word is, 0 if it is not in the list. Lower case, a-z.
double lexicon_frequency(const char *word)
{
    lexicon_init();
    float *frequency = g_hash_table_lookup(frequency_of, word);
    return frequency != NULL ? *frequency : 0;
}

// Seen: the length, the first and the last letter, and count letters from position from.
// Returns how common all OTHER words together are that look the same so far.
double lexicon_rivals(const char *letters, int length, int from, int count)
{
    lexicon_init();
    if(length < 1 || length > MAX_LENGTH) return 0;

    WordsOfLength *words = &by_length[length];
    double sum = 0;
    for(guint i = 0; i < words->frequencies->len; i++)
    {
        const char *other = words->letters->str + (gsize)i * length;
        if(other[0] == letters[0] && other[length - 1] == letters[length - 1] &&
           memcmp(other + from, letters + from, count) == 0 && memcmp(other, letters, length) != 0)
        {
            sum += g_array_index(words->frequencies, float, i);
        }
    }
    return sum;
}
