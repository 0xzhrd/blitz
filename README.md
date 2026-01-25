Blitz - Speed Reading tool

https://github.com/user-attachments/assets/ac2c6784-2e98-4684-8212-8e33891ec57e

Displays text one word at a time with an optimally positioned anchor point(highlighted in red)
using orthographic anlysis.
(This works by analyzing each words structure (vowels, suffixes and position) to determine the optimal anchor point)

- Adjustable speed: control reading speed from 200wpm to 500wpm
- File extension support: can open .txt and .pdf files

Installation & Usage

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
