#include <math.h>
#include "orthographic.h"

// Finds the letters that give a word away at a glance. These are shown in red. The word
// itself is centered on the screen, so letters near its middle are the easiest to see.
// docs/word-display.md explains all of this at more length.
//
// The idea comes from research on where the eye should land in a word:
//
//  - Clark & O'Regan (1999), "Word ambiguity and the optimal viewing position in reading",
//    https://doi.org/10.1016/s0042-6989(98)00203-x
//    One look gives a reader the length of a word, its first and last letter, and the two
//    letters nearest to the point the eye is on. The more words fit these, the more
//    ambiguous the look.
//  - Carr et al. (2024), "Readers target words where they expect to minimize uncertainty",
//    https://doi.org/10.1016/j.jml.2024.104530
//    Weighs the words that fit by how common they are, as a reader does (Bayes).
//
// Put together: look for the shortest run of neighbouring letters after which the word is
// practically certain,
//
//                                     frequency(word)
//     certainty = ----------------------------------------------------------- >= SURE
//                  frequency(word) + frequency(all other words that also fit)
//
// and among equally short runs take the one closest to the middle of the word.

#define SURE            0.9
#define SHORTEST_RUN    2       // the two letters of Clark & O'Regan
#define LONGEST_RUN     4       // more than this is no longer one glance
#define RARE            1e-8    // frequency of a word that is not in the list

double anchor_certainty(const char *letters, int length, int from, int count)
{
    double own = MAX(lexicon_frequency(letters), RARE);
    return own / (own + lexicon_rivals(letters, length, from, count));
}

// letters: one word in lower case a-z
static Anchor find_run(const char *letters, int length)
{
    if(length <= 2) return (Anchor){0, length};
    if(length == 3) return (Anchor){0, 2};
    if(length == 4) return (Anchor){1, 2};      // with the two ends that is the whole word

    double middle = (length - 1) / 2.0;
    Anchor best = {0, 0};
    double best_certainty = -1;

    for(int count = SHORTEST_RUN; count <= LONGEST_RUN; count++)
    {
        Anchor sure = {0, 0};
        double sure_distance = G_MAXDOUBLE;

        // the first and the last letter are seen anyway, so the run lies between them
        for(int from = 1; from + count <= length - 1; from++)
        {
            double certainty = anchor_certainty(letters, length, from, count);
            double distance = fabs(from + (count - 1) / 2.0 - middle);

            if(certainty >= SURE && distance < sure_distance)
            {
                sure = (Anchor){from, count};
                sure_distance = distance;
            }
            if(certainty > best_certainty + 0.02)   // a longer run must earn its place
            {
                best = (Anchor){from, count};
                best_certainty = certainty;
            }
        }
        if(sure.count > 0) return sure;
    }
    return best;    // no run is certain: take the one that tells the most
}

// The run is counted in characters of the word as it is shown. Capitals and accents are
// ignored, and of "(state-of-the-art)" or "company's" only the longest part is looked at.
Anchor find_anchor(const char *word)
{
    int total = (int)g_utf8_strlen(word, -1);
    char *letters = g_malloc0(total + 1);
    int i = 0;
    for(const char *p = word; *p != '\0'; p = g_utf8_next_char(p), i++)
    {
        gunichar base = g_utf8_get_char(p);
        g_unichar_fully_decompose(base, FALSE, &base, 1);       // é -> e
        base = g_unichar_tolower(base);
        letters[i] = (base >= 'a' && base <= 'z') ? (char)base : ' ';
    }

    int start = 0, length = 0;
    for(int from = 0; from < total; )
    {
        int to = from;
        while(to < total && letters[to] != ' ') to++;
        if(to - from > length)
        {
            start = from;
            length = to - from;
        }
        from = to + 1;
    }

    Anchor anchor;
    if(length > 0)
    {
        letters[start + length] = '\0';
        anchor = find_run(letters + start, length);
        anchor.start += start;
    }
    else
    {
        // a number, a dash, or another script: the two characters in the middle
        anchor.count = MIN(2, total);
        anchor.start = (total - anchor.count) / 2;
    }
    g_free(letters);
    return anchor;
}
