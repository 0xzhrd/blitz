#include "headers.h"

int is_suffix_position(const char *word, int pos, int len)
{
    if(pos < (len - 4)) return(0);

    const char *suffix_start = word + pos;
    int rem = len - pos;

    if(rem == 4)
    {
        if(strncmp(suffix_start, "tion", 4) == 0 || strncmp(suffix_start, "ness", 4) == 0 || 
            strncmp(suffix_start, "ment", 4) == 0 || strncmp(suffix_start, "less", 4) == 0)
        {
            return(1);     
        }
    }

    if(rem == 3)
    {
        if(strncmp(suffix_start, "ing", 3) == 0 || strncmp(suffix_start, "ful", 3) == 0 || strncmp(suffix_start, "ish", 3) == 0 ||
            strncmp(suffix_start, "ous", 3) == 0 || strncmp(suffix_start, "est", 3) == 0 || strncmp(suffix_start, "ity", 3) == 0 ||
            strncmp(suffix_start, "ive", 3) == 0 || strncmp(suffix_start, "ion", 3) == 0)
        {
            return(1);     
        }
    }

    if(rem == 2)
    {
        if(strncmp(suffix_start, "ed", 2) == 0 || strncmp(suffix_start, "er", 2) == 0 || 
        strncmp(suffix_start, "ly", 2) == 0 || strncmp(suffix_start, "al", 2) == 0)
        {
            return(1);
        }
    }
    return(0);
}

int is_function_word(const char *word)  //articles, prepositions, conjuctions
{
    const char *function_words[] = {
        "the", "a", "an", "and", "or", "but", "of",
        "for", "with", "from", "by", "as", "is", "was",
        "are", "were", "be", "been", "have", "has", "had",
        "do", "does", "did", "will", "would", "could", "should",
        "can", "may", "might", "this", "that", "these", "it",
        "to", "in", "on", "at", "am", "being", "must",
        "shall", "him", "her", "his", "we", "us", "our",
        "they", "them", "their", "my", "your", "i", "me",
        "who", "what", "where", "when", "why", "how", "not",
        "its", "he", "she", "no", "yes", "so", "if", NULL
    };

    for(int i = 0; function_words[i] != NULL; i++)
    {
        if(strcasecmp(word, function_words[i]) == 0)   return(1);
    }
    return(0);
}

int get_orthographic_score(const char *word, int pos, int len)
{
    char c = tolower(word[pos]);
    int score = 0;

    int is_vowel = (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u');

    if(!is_vowel)
    {
        score += 5;
    }
    else
    {
        score += 2;
    }

    float optimal_ratio = 0.4;
    int optimal_pos = (int)(len * optimal_ratio);
    int distance_from_optimal = abs(pos - optimal_pos);

    if(distance_from_optimal == 0)
    {
        score += 10;
    }
    else if(distance_from_optimal == 1)
    {
        score += 7;
    }
    else if(distance_from_optimal == 2)
    {
        score += 4;
    }
    else
    {
        int bonus = 3 - distance_from_optimal;
        if(bonus > 0) score += bonus;
    }

    if(is_suffix_position(word, pos, len))
    {
        score -= 8;
    }

    if(pos > 0 && pos < (len - 1))
    {
        char prev = tolower(word[pos - 1]); 
        char next = tolower(word[pos + 1]);

        int prev_is_vowel = (prev == 'a' || prev == 'e' || prev == 'i' || prev == 'o' || prev == 'u');
        int next_is_vowel = (next == 'a' || next == 'e' || next == 'i' || next == 'o' || next == 'u');

        if(!is_vowel && !prev_is_vowel && !next_is_vowel)
        {
            score += 4;
        }
        else if(is_vowel && !prev_is_vowel && !next_is_vowel)
        {
            score += 2;
        }
    }

    if(c == 'q' || c == 'x' || c == 'z' || c == 'j')
    {
        score += 6;
    }
    else if(c == 'k' || c == 'v' || c == 'w' || c == 'y')
    {
        score += 3;
    }

    if(pos == 0 && len > 3)
    {
        score -= 2;
    }

    return(score);
}

int find_optimal_anchor(const char *word, int word_len)
{
    if(word_len <= 2)
    {
        return(1);
    }

    if(is_function_word(word))
    {
        return (word_len <= 3) ? 1 : 2;
    }

    int search_end = (int)(word_len * 0.6);
    if(search_end < 2) search_end = 2;
    if(search_end >= word_len) search_end = word_len - 1;

    int best_pos = 1;
    int best_score = -1;

    for(int i = 0; i <= search_end; i++)
    {
        int score = get_orthographic_score(word, i, word_len);

        if(score > best_score)
        {
            best_score = score;
            best_pos = i;
        }
    }

    if(best_pos >= word_len - 1 && word_len > 2)
    {
        best_pos = word_len - 2;
    }

    return(best_pos);
}

int get_bold_length(const char *word)
{
    int len = strlen(word);
    int anchor = find_optimal_anchor(word, len);

    return(anchor + 1);
}