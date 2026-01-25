#include "headers.h"

char* read_file_content(char *filename, long *size)
{
    const char *extension = strrchr(filename, '.');
    
    if(extension != NULL && (strcmp(extension, ".pdf") == 0 || strcmp(extension, ".PDF") == 0))
    {
        return read_pdf(filename, size);
    }
    else
    {
        FILE *file = fopen(filename, "rb");
        if(file == NULL) 
        {
            return NULL;
        }
        
        fseek(file, 0, SEEK_END);
        long buff = ftell(file);
        fseek(file, 0, SEEK_SET);
        
        char *buffer = malloc(buff + 1);
        if(buffer == NULL)
        {
            fclose(file);
            return NULL;
        }
        
        size_t bytes_read = fread(buffer, 1, buff, file);
        buffer[bytes_read] = '\0';
        fclose(file);
        
        *size = bytes_read;
        return buffer;
    }
}

char* read_pdf(char *filename, long *size)
{
    GError *error = NULL;

    char *absolute_path = realpath(filename, NULL);
    if(absolute_path == NULL)
    {
        fprintf(stderr, "Error: File '%s' not found\n", filename);
        return NULL;
    }

    char *uri = g_filename_to_uri(absolute_path, NULL, &error);
    free(absolute_path);

    if(uri == NULL)
    {
        if(error != NULL)
        {
            fprintf(stderr, "Error converting filename: %s\n", error->message);
            g_error_free(error);
        }
        return NULL;
    }

    PopplerDocument *document = poppler_document_new_from_file(uri, NULL, &error);
    g_free(uri);

    if(document == NULL)
    {
        if(error != NULL)
        {
            fprintf(stderr, "Error opening PDF: %s\n", error->message);
            g_error_free(error);
        }
        return NULL;
    }

    int num_pages = poppler_document_get_n_pages(document);
    GString *all_text = g_string_new("");

    for(int i = 0; i < num_pages; i++)
    {
        PopplerPage *page = poppler_document_get_page(document, i);
        if(page == NULL) 
            continue;

        char *page_text = poppler_page_get_text(page);
        if(page_text != NULL)
        {
            g_string_append(all_text, page_text);
            g_string_append_c(all_text, ' ');
            g_free(page_text);
        }
        g_object_unref(page);
    }

    g_object_unref(document);

    *size = all_text->len;
    char *result = g_strdup(all_text->str);
    g_string_free(all_text, TRUE);

    return result;
}

// Create markup for word with one random red letter before middle as anchor
char* create_word_markup(const char *word, int *anchor_index)
{
    int len = strlen(word);
    int middle = len / 2;
    
    // Allocate buffer for markup (original + markup tags)
    char *markup = malloc(len * 50); // Generous buffer for markup tags
    
    strcpy(markup, "<span font='85pt' font_weight='600'>");
    
    // Choose a random letter before the middle to highlight in red (the anchor)
    if(middle > 0)
    {
        *anchor_index = rand() % middle;
        
        // Add letters before the red one
        if(*anchor_index > 0)
        {
            strncat(markup, word, *anchor_index);
        }
        
        // Add the red letter (anchor point)
        strcat(markup, "<span foreground='#FF0000'>");
        char red_char[2] = {word[*anchor_index], '\0'};
        strcat(markup, red_char);
        strcat(markup, "</span>");
        
        // Add remaining letters
        strcat(markup, word + *anchor_index + 1);
    }
    else
    {
        // Word is too short, just display normally
        *anchor_index = 0;
        strcat(markup, word);
    }
    
    strcat(markup, "</span>");
    
    return markup;
}

// Timer callback function
gboolean display_next_word(gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData *)user_data;

    if (data->is_paused)
        return G_SOURCE_CONTINUE;

    if (data->current_word >= data->word_count)
    {
        // Cleanup
        for (int i = 0; i < data->word_count; i++)
        {
            free(data->words[i]);
        }
        free(data->words);
        data->timer_id = 0;
        return G_SOURCE_REMOVE;
    }

    const char *word = data->words[data->current_word];
    int word_len = strlen(word);

    int bold_len = get_bold_length(word);
    int anchor_pos = find_optimal_anchor(word, word_len);
    const int TARGET_ANCHOR_X = 380;

    GtkTextView *textview = data->text_view; 
    PangoLayout *layout = gtk_widget_create_pango_layout(GTK_WIDGET(textview), NULL);

    // Use same font settings as display 
    PangoFontDescription *font_desc = pango_font_description_from_string("Monospace Bold 85");
    pango_layout_set_font_description(layout, font_desc);

    // Measure a representative wide character (monospace → almost all same width)
    pango_layout_set_text(layout, "X", -1);
    int char_width_px, dummy_height;
    pango_layout_get_pixel_size(layout, &char_width_px, &dummy_height);

    // Clean up measurement objects
    pango_font_description_free(font_desc);
    g_object_unref(layout);

    // How many spaces do we need before the anchor letter?
    int spaces_before_anchor = (TARGET_ANCHOR_X / char_width_px) - anchor_pos;

    // Prevent negative / crazy values
    if (spaces_before_anchor < 0)
        spaces_before_anchor = 0;
    if (spaces_before_anchor > 120)   // reasonable safety limit
        spaces_before_anchor = 120;

    GString *markup = g_string_new(NULL);
    g_string_append(markup, "<span font_family='monospace' size='85000' weight='bold'>"); // ~85pt

    // leading spaces
    for (int i = 0; i < spaces_before_anchor; i++)
        g_string_append_c(markup, ' ');

    // the magic red anchor letter
    g_string_append_printf(markup, "<span foreground='#FF0000'>");
    for(int i = 0; i < bold_len && i < word_len; i++)
    {
        g_string_append_c(markup, word[i]);
    }
    g_string_append(markup, "</span>");

    // remaining letters
    if (bold_len < word_len)
        g_string_append(markup, word + bold_len);

    g_string_append(markup, "</span>");

    // Optional: vertical centering (adjust number of \n)
    char *final_markup = g_strdup_printf("\n%s\n\n", markup->str);

    gtk_text_buffer_set_text(data->buffer, "", -1);

    GtkTextIter start;
    gtk_text_buffer_get_start_iter(data->buffer, &start);
    gtk_text_buffer_insert_markup(data->buffer, &start, final_markup, -1);

    // Cleanup
    g_string_free(markup, TRUE);
    g_free(final_markup);

    data->current_word++;
    return G_SOURCE_CONTINUE;
}

// Pause/Play button callback
void on_play_pause_clicked(GtkButton *button, gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData*)user_data;
    
    data->is_paused = !data->is_paused;
    
    if(data->is_paused)
    {
        gtk_button_set_label(button, "▶");
    }
    else
    {
        gtk_button_set_label(button, "⏸");
    }
}

// WPM label update callback
void on_wpm_label_update(GtkRange *range, gpointer user_data)
{
    GtkLabel *label = GTK_LABEL(user_data);
    int wpm = (int)gtk_range_get_value(range);
    char text[32];
    snprintf(text, sizeof(text), "%d WPM", wpm);
    gtk_label_set_text(label, text);
}

// WPM slider callback
void on_wpm_changed(GtkRange *range, gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData*)user_data;
    
    // Get WPM value from slider
    int wpm = (int)gtk_range_get_value(range);
    
    // Calculate milliseconds per word: (60 seconds * 1000 ms) / words_per_minute
    int new_interval = (60000 / wpm);
    
    // Only restart timer if interval changed significantly
    if(new_interval != data->interval_ms)
    {
        data->interval_ms = new_interval;
        
        // Remove old timer and create new one with updated interval
        if(data->timer_id != 0)
        {
            g_source_remove(data->timer_id);
        }
        data->timer_id = g_timeout_add(data->interval_ms, display_next_word, data);
    }
}

void activate(GtkApplication *app, gpointer user_data)
{
    char *filename = (char *)user_data;
    
    // Create window
    GtkWidget *window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Blitz");
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 600);
    
    // Create CSS provider for styling
    GtkCssProvider *css_provider = gtk_css_provider_new();
    const char *css_data = 
        "window {"
        "  background-color: #000000;"
        "}"
        "scrolledwindow {"
        "  background-color: #000000;"
        "}"
        "textview {"
        "  background-color: #000000;"
        "  color: #FFFFFF;"
        "  font-size: 85pt;"
        "  font-weight: 600;"
        "  caret-color: transparent;"
        "}"
        "textview text {"
        "  background-color: #000000;"
        "  color: #FFFFFF;"
        "}"
        "window headerbar {"
        "  background-color: #000000;"
        "}"
        "headerbar .title {"
        "  color: #FFFFFF;"
        "}"
        "box {"
        "  background-color: #000000;"
        "}"
        ".control-box {"
        "  background-color: #000000;"
        "  background-image: none;"
        "}"
        "button {"
        "  background-color: #000000;"
        "  background-image: none;"
        "  color: #FFFFFF;"
        "  font-size: 50px;"
        "  border: none;"
        "  min-width: 100px;"
        "}"
        "button:hover {"
        "  background-color: #000000;"
        "  background-image: none;"
        "}"
        "scale {"
        "  background-color: transparent;"
        "  color: #FFFFFF;"
        "}"
        "scale trough {"
        "  background-color: #1a1a1a;"
        "  border-radius: 3px;"
        "  min-height: 8px;"
        "}"
        "scale highlight {"
        "  background-color: #FFFFFF;"
        "  border-radius: 3px;"
        "}"
        "scale slider {"
        "  background-color: #FFFFFF;"
        "  border: 2px solid #FFFFFF;"
        "  border-radius: 50%;"
        "  min-width: 18px;"
        "  min-height: 18px;"
        "}"
        "label {"
        "  color: #FFFFFF;"
        "}";
    
    gtk_css_provider_load_from_string(css_provider, css_data);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    
    // Create main vertical box
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    
    // Create scrolled window
    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scrolled, TRUE);
    
    // Create text view
    GtkWidget *text_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(text_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(text_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text_view), GTK_WRAP_NONE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(text_view), FALSE);
    gtk_text_view_set_justification(GTK_TEXT_VIEW(text_view), GTK_JUSTIFY_LEFT);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(text_view), 0);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(text_view), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(text_view), 200);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(text_view), 10);
    
    // Get text buffer
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
    
    // Create control panel horizontal box (bottom left)
    GtkWidget *control_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(control_box, "control-box");
    gtk_widget_set_margin_start(control_box, 10);
    gtk_widget_set_margin_end(control_box, 10);
    gtk_widget_set_margin_top(control_box, 10);
    gtk_widget_set_margin_bottom(control_box, 10);
    gtk_widget_set_halign(control_box, GTK_ALIGN_START);
    
    // Create play/pause button
    GtkWidget *play_button = gtk_button_new_with_label("⏸");
    gtk_widget_set_size_request(play_button, 100, 100);
    
    // Create WPM label
    GtkWidget *wpm_label = gtk_label_new("300 WPM");
    gtk_widget_set_size_request(wpm_label, 80, -1);
    
    // WPM slider (300-500 WPM)
    GtkWidget *wpm_slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 200, 500, 10);
    gtk_range_set_value(GTK_RANGE(wpm_slider), 240); 
    gtk_scale_set_draw_value(GTK_SCALE(wpm_slider), FALSE);
    gtk_widget_set_size_request(wpm_slider, 300, -1);
    
    // Pack controls
    gtk_box_append(GTK_BOX(control_box), play_button);
    gtk_box_append(GTK_BOX(control_box), wpm_label);
    gtk_box_append(GTK_BOX(control_box), wpm_slider);
    
    // Read file content
    long size;
    char *content = read_file_content(filename, &size);
    
    if(content != NULL)
    {
        // Split content into words
        int word_count = 0;
        int capacity = 1000;
        char **words = malloc(sizeof(char*) * capacity);
        
        char *content_copy = strdup(content);
        char *token = strtok(content_copy, " \t\n\r");
        while(token != NULL)
        {
            if(word_count >= capacity)
            {
                capacity *= 2;
                words = realloc(words, sizeof(char*) * capacity);
            }
            words[word_count++] = strdup(token);
            token = strtok(NULL, " \t\n\r");
        }
        free(content_copy);
        free(content);
        
        // Create word display data
        WordDisplayData *data = malloc(sizeof(WordDisplayData));
        data->words = words;
        data->word_count = word_count;
        data->current_word = 0;
        data->buffer = buffer;
        data->is_paused = FALSE;
        data->interval_ms = 250;  // Start with 240 WPM (60000/240 = 250ms)
        data->play_button = play_button;
        data->text_view = text_view;
        
        // Connect button signal
        g_signal_connect(play_button, "clicked", G_CALLBACK(on_play_pause_clicked), data);
        
        // Connect slider signals
        g_signal_connect(wpm_slider, "value-changed", G_CALLBACK(on_wpm_changed), data);
        g_signal_connect(wpm_slider, "value-changed", G_CALLBACK(on_wpm_label_update), wpm_label);
        
        // Start timer
        data->timer_id = g_timeout_add(data->interval_ms, display_next_word, data);
    }
    else
    {
        char error_msg[512];
        snprintf(error_msg, sizeof(error_msg), "Error: Could not read file '%s'.\n", filename);
        gtk_text_buffer_set_text(buffer, error_msg, -1);
    }
    
    // Pack widgets
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), text_view);
    gtk_box_append(GTK_BOX(vbox), scrolled);
    gtk_box_append(GTK_BOX(vbox), control_box);
    gtk_window_set_child(GTK_WINDOW(window), vbox);
    
    // Show window
    gtk_window_present(GTK_WINDOW(window));
    
    // Cleanup CSS provider
    g_object_unref(css_provider);
}