// filexfer.h - file upload/download
#ifndef FILEXFER_H
#define FILEXFER_H
#include <stddef.h>
#include <stdint.h>

// Open a save dialog and return selected full path (malloc, caller frees) or NULL.
// suggested_name: default filename.
char *file_pick_save(const char *suggested_name);
// Open a file dialog for choosing an existing file to send. Returns malloc path or NULL.
char *file_pick_open(void);
// Read a chunk of a file. Returns bytes read (0=EOF, -1=err).
int file_read_chunk(const char *path, uint64_t offset, uint8_t *buf, size_t buf_cap);
// Write a chunk to a file (creates/truncates on offset==0). Returns 0 ok.
int file_write_chunk(const char *path, uint64_t offset, const uint8_t *data, size_t len);
#endif