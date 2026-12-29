#include <stdio.h>
#include "window.h"

int main(int argc, char *argv[])
{
    if(argc < 2)
    {
        fprintf(stderr, "Incomplete number of arguments\n");
        fprintf(stderr, "Usage:\t %s <filename>\n", argv[0]);
        return 1;
    }

    // NON_UNIQUE: otherwise a second blitz hands over to the first one,
    // which then opens its own file again instead of the new one
    GtkApplication *app = gtk_application_new("com.example.fileviewer", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(activate), argv[1]);
    
    int status = g_application_run(G_APPLICATION(app), 0, NULL);
    g_object_unref(app);
    
    return status;
}
