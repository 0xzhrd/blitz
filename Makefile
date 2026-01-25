#_*_ makefile _*_

CC = gcc
CFLAGS = -Wall $(shell pkg-config --cflags gtk4 poppler-glib glib-2.0)
LDFLAGS = $(shell pkg-config --libs gtk4 poppler-glib glib-2.0)

TARGET = blitz
SOURCES = main.c wpm.c orthographic.c
HEADERS = headers.h
OBJECTS = $(SOURCES:.c=.o)

.SILENT:

all: $(TARGET)
	rm -f $(OBJECTS)

$(TARGET): $(OBJECTS)
	$(CC) $(OBJECTS) -o $(TARGET) $(LDFLAGS)

%.o: %.c $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJECTS) 

rebuild: clean all

.PHONY: all clean rebuild


