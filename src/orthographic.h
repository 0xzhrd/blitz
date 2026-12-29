#ifndef ORTHOGRAPHIC_H
#define ORTHOGRAPHIC_H

#include <glib.h>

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

#endif
