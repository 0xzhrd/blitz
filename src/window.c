#include <math.h>
#include <stdio.h>
#include "document.h"
#include "image_pane.h"
#include "orthographic.h"
#include "window.h"

#define DEFAULT_WPM      240
#define MAX_FONT_PX      113.0  // 85pt
#define WORD_COLUMNS      11.5  // letters that fit in the word area at normal size
#define SIDE_MARGIN_PX    12.0
#define REWIND_WORDS       3    // this early in a sentence, going back means the one before

typedef struct {
    Document *doc;
    int current_word;       // word on screen, -1 before the first one
    guint timer_id;         // 0 whenever the text is not advancing
    int wpm;
    GtkWidget *play_button;
    GtkWidget *word_area;
    GtkWidget *progress;    // the bar that shows and sets the position
    GtkWidget *progress_label;
    ImagePane *images;      // NULL if the document has no images
} WordDisplayData;

static gboolean display_next_word(gpointer user_data);

/* ---------- The word ---------- */

static void draw_word(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData *)user_data;

    if(data->current_word < 0) return;

    const char *word = document_word(data->doc, data->current_word);
    Anchor anchor = find_anchor(word);
    const char *red_start = g_utf8_offset_to_pointer(word, anchor.start);
    const char *red_end = g_utf8_offset_to_pointer(red_start, anchor.count);

    // Set as plain text with a color attribute, not as markup: &, < and > need no escaping
    PangoLayout *layout = gtk_widget_create_pango_layout(GTK_WIDGET(area), word);
    PangoFontDescription *font = pango_font_description_from_string("Monospace Bold");
    double font_px = MIN(MAX_FONT_PX, width / (WORD_COLUMNS * 0.6));     // a letter is 0.6 em wide
    pango_font_description_set_absolute_size(font, font_px * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);

    PangoAttribute *red = pango_attr_foreground_new(0xFFFF, 0, 0);
    red->start_index = red_start - word;
    red->end_index = red_end - word;
    PangoAttrList *colors = pango_attr_list_new();
    pango_attr_list_insert(colors, red);
    pango_layout_set_attributes(layout, colors);
    pango_attr_list_unref(colors);

    // Every word is centered as a whole, see docs/word-display.md
    int text_width, text_height;
    pango_layout_get_pixel_size(layout, &text_width, &text_height);

    // Shrink only the words that would run over an edge
    double scale = 1.0;
    if(text_width > 0) scale = MIN(scale, (width - 2 * SIDE_MARGIN_PX) / text_width);

    if(scale > 0)
    {
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_translate(cr, width / 2.0, height / 2.0);
        cairo_scale(cr, scale, scale);
        cairo_move_to(cr, -text_width / 2.0, -text_height / 2.0);
        pango_cairo_show_layout(cr, layout);
    }
    g_object_unref(layout);
}

/* ---------- Playing ---------- */

static int last_word(WordDisplayData *data)
{
    return (int)data->doc->words->len - 1;
}

static void stop_timer(WordDisplayData *data)
{
    if(data->timer_id != 0) g_source_remove(data->timer_id);
    data->timer_id = 0;
    gtk_button_set_label(GTK_BUTTON(data->play_button), "▶");
}

// Waits as long as the current word needs, then shows the next one
static void start_timer(WordDisplayData *data)
{
    if(data->timer_id != 0) g_source_remove(data->timer_id);

    double share = data->current_word < 0 ? 1 : document_word_time(data->doc, data->current_word);
    data->timer_id = g_timeout_add((guint)(share * 60000 / data->wpm), display_next_word, data);
    gtk_button_set_label(GTK_BUTTON(data->play_button), "⏸");
}

static void show_progress(WordDisplayData *data)
{
    int word = MAX(data->current_word, 0);
    gtk_range_set_value(GTK_RANGE(data->progress), word);

    double minutes = document_time_left(data->doc, word) / data->wpm;
    int percent = last_word(data) > 0 ? 100 * word / last_word(data) : 100;
    char text[64];
    if(minutes < 1) snprintf(text, sizeof(text), "%d%%  ·  %d s left", percent, (int)(minutes * 60));
    else            snprintf(text, sizeof(text), "%d%%  ·  %d min left", percent, (int)ceil(minutes));
    gtk_label_set_text(GTK_LABEL(data->progress_label), text);
}

// Timer callback function
static gboolean display_next_word(gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData *)user_data;
    data->timer_id = 0;     // this timer is used up, every word starts its own

    if(data->current_word >= last_word(data))
    {
        // The end. The words stay in memory: play starts over from the top.
        stop_timer(data);
        return G_SOURCE_REMOVE;
    }

    data->current_word++;
    gtk_widget_queue_draw(data->word_area);
    show_progress(data);

    if(data->images != NULL && image_pane_follow(data->images, data->current_word))
        stop_timer(data);   // a new image: wait until the reader has looked at it
    else
        start_timer(data);
    return G_SOURCE_REMOVE;
}

// Moves to another place in the text. It goes on playing if it was playing.
static void jump_to(WordDisplayData *data, int word)
{
    data->current_word = CLAMP(word, 0, last_word(data));
    gtk_widget_queue_draw(data->word_area);
    show_progress(data);
    if(data->images != NULL) image_pane_jump(data->images, data->current_word);
    if(data->timer_id != 0) start_timer(data);
}

static void previous_sentence(WordDisplayData *data)
{
    int start = document_sentence_start(data->doc, data->current_word);
    if(data->current_word - start < REWIND_WORDS && start > 0)
        start = document_sentence_start(data->doc, start - 1);
    jump_to(data, start);
}

static void next_sentence(WordDisplayData *data)
{
    jump_to(data, document_next_sentence(data->doc, data->current_word));
}

static void toggle_play(WordDisplayData *data)
{
    if(data->images != NULL) image_pane_set_waiting(data->images, FALSE);
    if(data->timer_id != 0)
    {
        stop_timer(data);
        return;
    }
    if(data->current_word >= last_word(data))
    {
        if(data->images != NULL) image_pane_restart(data->images);
        jump_to(data, 0);
    }
    start_timer(data);
}

// Pause/Play button callback
static void on_play_pause_clicked(GtkButton *button, gpointer user_data)
{
    toggle_play((WordDisplayData *)user_data);
}

static void on_previous_clicked(GtkButton *button, gpointer user_data)
{
    previous_sentence((WordDisplayData *)user_data);
}

static void on_next_clicked(GtkButton *button, gpointer user_data)
{
    next_sentence((WordDisplayData *)user_data);
}

// Space pauses and plays, the left and right arrow go by sentence, wherever the focus is
static gboolean on_key_pressed(GtkEventControllerKey *controller, guint key, guint code,
                               GdkModifierType state, gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData *)user_data;
    switch(key)
    {
        case GDK_KEY_space: toggle_play(data);       return TRUE;
        case GDK_KEY_Left:  previous_sentence(data); return TRUE;
        case GDK_KEY_Right: next_sentence(data);     return TRUE;
        default:            return FALSE;
    }
}

// Only for clicking and dragging. The timer moves the bar without this signal.
static gboolean on_progress_moved(GtkRange *range, GtkScrollType scroll, double value, gpointer user_data)
{
    jump_to((WordDisplayData *)user_data, (int)round(value));
    return TRUE;
}

static void on_wpm_label_update(GtkRange *range, gpointer user_data)
{
    GtkLabel *label = GTK_LABEL(user_data);
    int wpm = (int)gtk_range_get_value(range);
    char text[32];
    snprintf(text, sizeof(text), "%d WPM", wpm);
    gtk_label_set_text(label, text);
}

// Counts from the next word on, the timer of the current one keeps running
static void on_wpm_changed(GtkRange *range, gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData*)user_data;
    data->wpm = (int)gtk_range_get_value(range);
    show_progress(data);
}

static void on_window_destroy(GtkWidget *window, gpointer user_data)
{
    WordDisplayData *data = (WordDisplayData *)user_data;
    if(data->timer_id != 0) g_source_remove(data->timer_id);
    if(data->images != NULL) image_pane_close(data->images);    // takes the document with it
    else                     document_free(data->doc);
    g_free(data);
}

/* ---------- The window ---------- */

static void load_css(void)
{
    GtkCssProvider *css_provider = gtk_css_provider_new();
    const char *css_data = 
        "window {"
        "  background-color: #000000;"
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
        "}"
        "button.small-button {"
        "  font-size: 24px;"
        "  min-width: 48px;"
        "}"
        "button.small-button:disabled label {"
        "  color: #555555;"
        "}"
        "label.loading {"
        "  font-size: 28px;"
        "}"
        "spinner {"
        "  color: #FFFFFF;"
        "}"
        "paned > separator {"
        "  background-color: #333333;"
        "}";
    
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(css_provider, css_data);
#else
    gtk_css_provider_load_from_data(css_provider, css_data, -1);    // Debian 12, Ubuntu 22.04
#endif
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css_provider);
}

static GtkWidget* create_sentence_button(const char *text, const char *hint, GCallback clicked, WordDisplayData *data)
{
    GtkWidget *button = gtk_button_new_with_label(text);
    gtk_widget_add_css_class(button, "small-button");
    gtk_widget_set_tooltip_text(button, hint);
    g_signal_connect(button, "clicked", clicked, data);
    return button;
}

// The bar over the whole width: shows how far the text is, click or drag to go elsewhere
static GtkWidget* create_progress(WordDisplayData *data)
{
    data->progress = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, MAX(last_word(data), 1), 1);
    gtk_scale_set_draw_value(GTK_SCALE(data->progress), FALSE);
    gtk_widget_set_hexpand(data->progress, TRUE);
    gtk_widget_set_focusable(data->progress, FALSE);
    g_signal_connect(data->progress, "change-value", G_CALLBACK(on_progress_moved), data);

    data->progress_label = gtk_label_new(NULL);
    gtk_label_set_width_chars(GTK_LABEL(data->progress_label), 20);     // so the bar keeps its length
    gtk_label_set_xalign(GTK_LABEL(data->progress_label), 1);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(row, 20);
    gtk_widget_set_margin_end(row, 20);
    gtk_widget_set_margin_top(row, 10);
    gtk_box_append(GTK_BOX(row), data->progress);
    gtk_box_append(GTK_BOX(row), data->progress_label);
    return row;
}

static GtkWidget* create_controls(WordDisplayData *data)
{
    // Control panel horizontal box (bottom left)
    GtkWidget *control_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(control_box, "control-box");
    gtk_widget_set_margin_start(control_box, 10);
    gtk_widget_set_margin_end(control_box, 10);
    gtk_widget_set_margin_bottom(control_box, 10);
    gtk_widget_set_halign(control_box, GTK_ALIGN_START);

    data->play_button = gtk_button_new_with_label("⏸");
    gtk_widget_set_size_request(data->play_button, 100, 100);

    GtkWidget *wpm_label = gtk_label_new(NULL);
    gtk_widget_set_size_request(wpm_label, 80, -1);

    GtkWidget *wpm_slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 200, 500, 10);
    gtk_range_set_value(GTK_RANGE(wpm_slider), DEFAULT_WPM);
    gtk_scale_set_draw_value(GTK_SCALE(wpm_slider), FALSE);
    gtk_widget_set_size_request(wpm_slider, 300, -1);
    on_wpm_label_update(GTK_RANGE(wpm_slider), wpm_label);

    g_signal_connect(data->play_button, "clicked", G_CALLBACK(on_play_pause_clicked), data);
    g_signal_connect(wpm_slider, "value-changed", G_CALLBACK(on_wpm_changed), data);
    g_signal_connect(wpm_slider, "value-changed", G_CALLBACK(on_wpm_label_update), wpm_label);

    gtk_box_append(GTK_BOX(control_box),
                   create_sentence_button("«", "Back a sentence (left arrow)", G_CALLBACK(on_previous_clicked), data));
    gtk_box_append(GTK_BOX(control_box), data->play_button);
    gtk_box_append(GTK_BOX(control_box),
                   create_sentence_button("»", "On to the next sentence (right arrow)", G_CALLBACK(on_next_clicked), data));
    gtk_box_append(GTK_BOX(control_box), wpm_label);
    gtk_box_append(GTK_BOX(control_box), wpm_slider);
    return control_box;
}

static void show_reader(GtkWidget *window, Document *doc)
{
    WordDisplayData *data = g_new0(WordDisplayData, 1);
    data->doc = doc;
    data->current_word = -1;
    data->wpm = DEFAULT_WPM;

    data->word_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(data->word_area, TRUE);
    gtk_widget_set_vexpand(data->word_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(data->word_area), draw_word, data, NULL);

    GtkWidget *content = data->word_area;
    if(doc->images->len > 0)
    {
        // Split from the start, so the word does not jump when the first image comes up
        GtkWidget *pane;
        data->images = image_pane_new(doc, &pane);
        gtk_window_set_default_size(GTK_WINDOW(window), 1200, 700);
        content = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_paned_set_start_child(GTK_PANED(content), data->word_area);
        gtk_paned_set_end_child(GTK_PANED(content), pane);
        gtk_paned_set_shrink_start_child(GTK_PANED(content), FALSE);
        gtk_paned_set_shrink_end_child(GTK_PANED(content), FALSE);
        gtk_widget_set_size_request(data->word_area, 300, -1);
        gtk_paned_set_position(GTK_PANED(content), 600);
    }

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(vbox), content);
    gtk_box_append(GTK_BOX(vbox), create_progress(data));
    gtk_box_append(GTK_BOX(vbox), create_controls(data));
    gtk_window_set_child(GTK_WINDOW(window), vbox);

    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), data);
    gtk_widget_add_controller(window, keys);
    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), data);

    show_progress(data);
    start_timer(data);
}

/* ---------- Loading ---------- */

// The document is read in a thread of its own. Meanwhile the window is there and says so.
typedef struct {
    char *filename;
    Progress progress;
    GtkWidget *window;      // NULL once it has been closed
    GtkWidget *label;
    guint timer_id;
} Loader;

static void load_in_thread(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    Loader *loader = task_data;
    GError *error = NULL;
    Document *doc = document_load(loader->filename, &loader->progress, &error);
    if(doc != NULL) g_task_return_pointer(task, doc, (GDestroyNotify)document_free);
    else            g_task_return_error(task, error);
}

static gboolean show_loading_progress(gpointer user_data)
{
    Loader *loader = user_data;
    int total = g_atomic_int_get(&loader->progress.total);
    int done = g_atomic_int_get(&loader->progress.done);
    char text[64];
    if(total > 0) snprintf(text, sizeof(text), "Loading… %d%%", 100 * done / total);
    else          snprintf(text, sizeof(text), "Loading…");
    gtk_label_set_text(GTK_LABEL(loader->label), text);
    return G_SOURCE_CONTINUE;
}

static void stop_loading_view(Loader *loader)
{
    if(loader->timer_id != 0) g_source_remove(loader->timer_id);
    loader->timer_id = 0;
}

static void on_closed_while_loading(GtkWidget *window, gpointer user_data)
{
    Loader *loader = user_data;
    stop_loading_view(loader);
    loader->window = NULL;
    g_cancellable_cancel(loader->progress.cancellable);
}

static void on_loaded(GObject *source, GAsyncResult *result, gpointer user_data)
{
    Loader *loader = user_data;
    GError *error = NULL;
    Document *doc = g_task_propagate_pointer(G_TASK(result), &error);

    if(loader->window == NULL)
    {
        document_free(doc);
        g_clear_error(&error);
    }
    else
    {
        stop_loading_view(loader);
        g_signal_handlers_disconnect_by_func(loader->window, on_closed_while_loading, loader);
        if(doc != NULL)
        {
            show_reader(loader->window, doc);
        }
        else
        {
            char *message = g_strdup_printf("Could not open '%s'.\n%s", loader->filename, error->message);
            fprintf(stderr, "%s\n", message);
            GtkWidget *label = gtk_label_new(message);
            gtk_label_set_wrap(GTK_LABEL(label), TRUE);
            gtk_window_set_child(GTK_WINDOW(loader->window), label);
            g_free(message);
            g_error_free(error);
        }
    }

    g_object_unref(loader->progress.cancellable);
    g_free(loader->filename);
    g_free(loader);
    g_application_release(g_application_get_default());
}

void activate(GtkApplication *app, gpointer user_data)
{
    load_css();

    Loader *loader = g_new0(Loader, 1);
    loader->filename = g_strdup((char *)user_data);
    loader->progress.cancellable = g_cancellable_new();

    loader->window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(loader->window), "Blitz");
    gtk_window_set_default_size(GTK_WINDOW(loader->window), 800, 600);

    GtkWidget *spinner = gtk_spinner_new();
    gtk_spinner_start(GTK_SPINNER(spinner));
    gtk_widget_set_size_request(spinner, 48, 48);
    loader->label = gtk_label_new("Loading…");
    gtk_widget_add_css_class(loader->label, "loading");

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 20);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), spinner);
    gtk_box_append(GTK_BOX(box), loader->label);
    gtk_window_set_child(GTK_WINDOW(loader->window), box);
    g_signal_connect(loader->window, "destroy", G_CALLBACK(on_closed_while_loading), loader);
    loader->timer_id = g_timeout_add(100, show_loading_progress, loader);
    gtk_window_present(GTK_WINDOW(loader->window));

    g_application_hold(G_APPLICATION(app));     // released in on_loaded
    GTask *task = g_task_new(NULL, NULL, on_loaded, loader);
    g_task_set_task_data(task, loader, NULL);
    g_task_run_in_thread(task, load_in_thread);
    g_object_unref(task);
}
