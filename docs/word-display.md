# How Blitz shows a word

Blitz shows a text one word at a time. For each word it decides three things: where the word goes, which letters are
red, and how long it stays.

## Where: every word is centered

The whole word, with its punctuation, is centered in its part of the window, sideways and from top to bottom. The part
is the full width, or the left side if the document has images.

All words have the same size. It follows the width of the window, so that at least 11 letters fit. Only a word that is
too long for this is made smaller, and only as much as it needs to stay 12 pixels away from both edges.

The red letters do not move the word. Since their choice prefers the middle of the word, they are usually close to the
middle of the screen, but not at one fixed spot. In the four test texts below, 86 to 89% of the words have their red
letters within half a letter of the middle, and 94 to 95% within one letter.

In the code: `draw_word()` in `src/window.c`.

## Which letters are red: the ones that give the word away

One look at a word tells a reader

- how long it is,
- its first and its last letter,
- the letters nearest to the point the eye is on.

This is the model of Clark and O'Regan [1]. The more words of the language fit what was seen, the less is known after
the look. Blitz turns the question around: which neighbouring letters does a reader have to see, so that only this one
word is left?

Words that fit do not all count the same. A common word is a likelier alternative than a rare one, so they are weighed
by how common they are, as in the model of Carr et al. [2]:

```
                              frequency(word)
certainty = ---------------------------------------------------------
             frequency(word) + frequency(all other words that fit)
```

"Fit" means: the same length, the same first and last letter, and the same letters in the run.

The steps, for a word of five or more letters:

1. Try every run of two neighbouring letters between the first and the last letter.
2. If one or more reach a certainty of 0.9, take the one closest to the middle of the word. Between two that are
   equally close, the left one wins.
3. If none does, try runs of three letters, then of four.
4. If that is not enough either, take the run with the highest certainty. A longer run has to be at least 0.02 better
   than a shorter one.

Example, with the certainty of each run of two. The run that Blitz takes is bold:

| `course` | | also fits | `coarse` | | also fits |
|---|---|---|---|---|---|
| `c[ou]rse` | 0.64 | couple | **`c[oa]rse`** | **1.00** | |
| **`co[ur]se`** | **1.00** | | `co[ar]se` | 0.02 | charge, Clarke |
| `cou[rs]e` | 0.99 | coarse | `coa[rs]e` | 0.01 | course |

`course` gets its middle letters. The middle letters of `coarse` would hardly help, because the far more common `charge`
has them in the same place. So the run moves one letter to the left.

Other cases:

| | |
|---|---|
| 1 or 2 letters | all of them |
| 3 letters | the first two |
| 4 letters | the two in the middle; with both ends that is the whole word |
| capitals and accents | ignored for the search: `É` counts as `e` |
| `company's`, `trace-based` | only the longest part is looked at, the first one if two are equally long |
| numbers, dashes, other scripts | the two characters in the middle |
| words that are not in the list, other languages | the same search; often nothing else fits, which leaves the middle |

In the code: `src/orthographic.c` for the choice, `src/lexicon.c` for the words that fit. The word list has the 50,000 most
common English words. A search takes about 0.02 ms.

## How long

A word stays for its share of the speed on the slider:

| | |
|---|---|
| ends with `. , ; : ! ?`, a long dash or an ellipsis, or ends a paragraph | twice as long, as in the study of Castelhano and Muter [3] |
| more than 8 letters | 6% longer for each further letter, at most 1.5 times (our own choice, not from a study) |

These times are then scaled so that the average over the whole document is exactly the speed on the slider. An
abbreviation such as `Fig.` or `e.g.` does not count as the end of a sentence.

In the code: `word_weight()` and `document_word_time()` in `src/document.c`.

## How well the letters are chosen

The share of words that reach a certainty of 0.9, counting the words with five or more letters that are in the word list.
The first version of Blitz coloured everything from the start of the word up to a letter that it picked by position,
vowels and word endings.

| Text | Words | Now: 2.0 red letters on average | First version: 3.5 to 3.6 |
|---|---|---|---|
| `examples/matrix.txt` | 299 | 100.0% | 77.9% |
| Gal et al. 2009, TraceMonkey (PLDI) | 5,423 | 99.7% | 66.7% |
| Vaswani et al. 2017, arXiv 1706.03762 | 2,344 | 99.4% | 76.2% |
| Girshick et al. 2014, arXiv 1311.2524 | 4,773 | 100.0% | 78.1% |

What this does not show:

- The numbers come from the model, not from readers. Reading speed and understanding with Blitz have not been measured.
- Coloured or bold letters may not make reading faster at all. A test of text with the first half of each word in bold
  found no significant difference in reading time [4]. That was normal text, not one word at a time, and not letters chosen this way.

## What to change where

| Setting | File | Value |
|---|---|---|
| `SURE` | `src/orthographic.c` | 0.9, the certainty that ends the search |
| `SHORTEST_RUN`, `LONGEST_RUN` | `src/orthographic.c` | 2 and 4 red letters |
| `MAX_FONT_PX`, `WORD_COLUMNS` | `src/window.c` | 113 pixels at most, 11.5 letters to a line |
| `SIDE_MARGIN_PX` | `src/window.c` | 12 pixels |
| `PUNCTUATION_TIME`, `LONG_WORD`, `EXTRA_LETTER_TIME`, `MAX_LENGTH_TIME` | `src/document.c` | 2.0, 8, 0.06, 1.5 |

## Sources

1. J. J. Clark, J. K. O'Regan (1999). Word ambiguity and the optimal viewing position in reading. *Vision Research*.
   https://doi.org/10.1016/s0042-6989%2898%2900203-x
2. J. W. Carr, M. Fantini, L. Perrotti, D. Crepaldi (2024). Readers target words where they expect to minimize
   uncertainty. *Journal of Memory and Language*. https://doi.org/10.1016/j.jml.2024.104530
3. M. S. Castelhano, P. Muter (2001). Optimizing the reading of electronic text using rapid serial visual presentation.
   *Behaviour & Information Technology*. https://doi.org/10.1080/01449290110069400
4. J. Snell (2024). No, Bionic Reading does not work. *Acta Psychologica*. https://doi.org/10.1016/j.actpsy.2024.104304
