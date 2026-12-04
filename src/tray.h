// tray.h - system tray + QR window + config
#ifndef TRAY_H
#define TRAY_H
#include <windows.h>
// Create tray icon and QR window. Returns 0 on success.
int tray_init(HINSTANCE hInst, const char *url);
void tray_run(void); // message loop
void tray_cleanup(void);
// Reload config from disk into globals
void config_load(void);
#endif