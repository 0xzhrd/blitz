# Blitz - Speed Reading tool

https://github.com/user-attachments/assets/ac2c6784-2e98-4684-8212-8e33891ec57e

Displays text one word at a time in the middle of the window. In every word, the letters that give it away at a glance
are red. If the text has images, they are shown next to it.

- Opens .txt, .md, .pdf and .epub files (EPUBs with copy protection cannot be opened)
- Adjustable speed: control reading speed from 200wpm to 500wpm
- Images: if the document has images, the window splits. When the text reaches an image it stops, so there is time to
  look. Space goes on, and the image stays until the next one comes up.
  - PDF: figures with a "Figure 1" / "Fig. 1" caption below them (drawn or bitmap), and bitmaps without a caption
  - .txt and .md: `![description](picture.png)`, with the path relative to the document
- Words with punctuation stay twice as long and long words a bit longer. The other words are a little faster in return,
  so the speed on the slider is the real average.
- PDF: labels in figures, page headers and page numbers are left out, words broken at the end of a line are joined

## Keys

| Key | |
|---|---|
| Space | pause / play, start over at the end |
| Left | back to the start of the sentence, again: the one before |
| Right | next sentence |

The bar shows how far the text is. Click or drag it to go elsewhere. The arrows below an image go through the images.

## How a word is shown

Every word is centered. Red are the letters which, together with the length of the word and its first and last letter,
leave no other likely word: `co[ur]se`, but `c[oa]rse`. This follows research on how a word is recognized in one look
([Clark & O'Regan 1999](https://doi.org/10.1016/s0042-6989%2898%2900203-x),
[Carr et al. 2024](https://doi.org/10.1016/j.jml.2024.104530)). It has not been tested whether it makes anyone read
faster.

[docs/word-display.md](docs/word-display.md) explains the rules, the numbers behind them and where to change them.

## Installation & Usage

MacOS:
  - ```brew update```
  - ```brew install gtk4 poppler```
  - ```make```
  - ./blitz [filename]

Linux(Debian):
  - ```sudo apt-get update```
  - ```sudo apt-get install build-essential libgtk-4-dev libpoppler-glib-dev```
  - make
  - ./blitz [filename]

Windows:
(Using MSYS2)
  - Install MSYS2
  - OpenMSYS2 terminal and install dependencies
    ```pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-gtk4 mingw-w64-x86_64-poppler```
  - make
  - ./blitz.exe [filename]

(Using WSL)
  - Follow the Linux(Debian) instructions within your WSL environment
  - ./blitz [filename]

## License

Copyright (C) 2026 0xzhrd

Blitz is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License,
version 3, as published by the Free Software Foundation. It comes without any warranty. The full text is in
[LICENSE](LICENSE).

The word list `lexicon.txt` has its own license, [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). It is
made from [wordfreq](https://github.com/rspeer/wordfreq) by Robyn Speer, which contains SUBTLEX data by Marc Brysbaert,
Boris New, Emmanuel Keuleers and others.
