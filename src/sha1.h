// sha1.h - SHA1 + Base64 for WebSocket handshake
#ifndef SHA1_H
#define SHA1_H
#include <stdint.h>
void sha1(const uint8_t *msg, size_t msg_len, uint8_t out[20]);
void base64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap);
#endif