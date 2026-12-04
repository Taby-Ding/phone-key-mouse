// clipboard.h - clipboard text get/set
#ifndef CLIPBOARD_H
#define CLIPBOARD_H
#include <stddef.h>
// Returns malloc'd UTF-8 string (caller frees), or NULL on failure. Sets *out_len.
char *clip_get_text(size_t *out_len);
int clip_set_text(const char *utf8, size_t len);
#endif