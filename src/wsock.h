// wsock.h - WebSocket + HTTP server core
#ifndef WSOCK_H
#define WSOCK_H
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdint.h>
#include <stddef.h>

#define WS_MAGIC "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
#define WS_MAX_FRAME (1024*1024*4)  // 4MB max frame (for file chunks)
#define WS_MAX_MSG   (1024*1024*4)

typedef struct {
    SOCKET sock;
    volatile int active;
} WsClient;

// Server bind/listen lives in server.c. wsock.c only provides handshake,
// frame IO and LAN-IP discovery.
// Upgrade HTTP -> WebSocket. Returns 0 on success.
int ws_handshake(SOCKET s, const char *request);
// Read one complete WS frame (handles fragmentation, control frames). 
// Returns opcode (1=text,2=bin,-1=closed,-2=error).
int ws_read_frame(SOCKET s, uint8_t *buf, size_t buf_cap, size_t *out_len);
// Send one WS frame (text or binary).
int ws_send_frame(SOCKET s, int opcode, const uint8_t *data, size_t len);
// Send full HTTP response.
int http_send_response(SOCKET s, int code, const char *ctype, const uint8_t *body, size_t body_len);

// Get local IP for QR (best-effort). Port comes from get_lan_port() in server.c.
int get_lan_ip(char *out, size_t out_cap);
int get_lan_port(void);

#endif