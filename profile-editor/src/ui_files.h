#ifndef PE_UI_FILES_H
#define PE_UI_FILES_H

/* The UI files (ui\*), embedded at build time by tools\embed.c into the
 * generated build\ui_files.c, so profile-editor.exe is a single file. */
typedef struct {
    const char          *path;      /* URL path, e.g. "/index.html" */
    const char          *ctype;
    const unsigned char *data;
    unsigned             len;
} ui_file_t;

extern const ui_file_t g_ui_files[];
extern const int       g_ui_nfiles;

#endif
