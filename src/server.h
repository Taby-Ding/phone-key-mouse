// server.h
#ifndef SERVER_H
#define SERVER_H
#include <winsock2.h>
#include <stdint.h>
#include <stddef.h>
int server_start(int port);   // spawn accept thread
void server_stop(void);
// JSON escape helper: writes escaped src into dst (cap), returns dst
void json_escape(const char *src, char *dst, size_t cap);
#endif