#_*_ makefile _*_

CC = gcc
CFLAGS = -Wall $(shell pkg-config --cflags gtk4 poppler-glib glib-2.0)
LDFLAGS = $(shell pkg-config --libs gtk4 poppler-glib glib-2.0) -lm

TARGET = blitz
SOURCES = main.c wpm.c images.c orthographic.c lexicon.c document.c pdf.c epub.c resources.c
HEADERS = headers.h
OBJECTS = $(SOURCES:.c=.o)

.SILENT:

all: $(TARGET)
	rm -f $(OBJECTS)

$(TARGET): $(OBJECTS)
	$(CC) $(OBJECTS) -o $(TARGET) $(LDFLAGS)

%.o: %.c $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

# puts the word list into the program; the tool comes with GLib
resources.c: blitz.gresource.xml lexicon.txt
	glib-compile-resources --generate-source --target=$@ blitz.gresource.xml

clean:
	rm -f $(OBJECTS) $(TARGET) resources.c

rebuild: clean all

.PHONY: all clean rebuild
