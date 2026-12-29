#_*_ makefile _*_

CC = gcc
PACKAGES = gtk4 poppler-glib glib-2.0
CFLAGS = -Wall $(shell pkg-config --cflags $(PACKAGES))
LDFLAGS = $(shell pkg-config --libs $(PACKAGES)) -lm

TARGET = blitz
BUILD = build
SOURCES = $(wildcard src/*.c)
OBJECTS = $(SOURCES:src/%.c=$(BUILD)/%.o) $(BUILD)/resources.o

.SILENT:

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

# -MMD notes which headers a file uses, so that only what has changed is compiled again
$(BUILD)/%.o: src/%.c | $(BUILD)
	$(CC) $(CFLAGS) -MMD -c $< -o $@

$(BUILD)/resources.o: $(BUILD)/resources.c
	$(CC) $(CFLAGS) -c $< -o $@

# puts the word list into the program; the tool comes with GLib
$(BUILD)/resources.c: data/blitz.gresource.xml data/lexicon.txt | $(BUILD)
	glib-compile-resources --generate-source --sourcedir=data --target=$@ data/blitz.gresource.xml

$(BUILD):
	mkdir -p $@

# everything but the window: make test
$(BUILD)/run_tests: tests/run_tests.c $(filter-out $(addprefix $(BUILD)/,main.o window.o image_pane.o),$(OBJECTS))
	$(CC) $(CFLAGS) -Isrc $^ -o $@ $(LDFLAGS)

test: $(BUILD)/run_tests
	$(BUILD)/run_tests

clean:
	rm -rf $(BUILD) $(TARGET)

rebuild: clean
	$(MAKE) --no-print-directory all

.PHONY: all test clean rebuild

-include $(OBJECTS:.o=.d)
