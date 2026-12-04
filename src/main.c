// main.c - entry point: init server, tray, QR window
#include "tray.h"
#include "config.h"
#include "server.h"
#include "wsock.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

// Chinese strings come from strdefs.h as explicit numeric wchar_t arrays.
// (L"\x..." macros removed: C's \x escape greedily consumes hex digits.)
#include "strdefs.h"

int WINAPI WinMain(HINSTANCE hInst,HINSTANCE hPrev,LPSTR cmd,int show){
    (void)hPrev;(void)cmd;(void)show;
    // Allow single instance
    HANDLE mutex=CreateMutexA(NULL,TRUE,"RemoteControl_SingleInstance");
    if(GetLastError()==ERROR_ALREADY_EXISTS){
        MessageBoxW(NULL,WSZ_RUNNING,WSZ_TIPBOX,MB_OK|MB_ICONINFORMATION);
        return 0;
    }

    config_load();

    // Start HTTP + WebSocket server (spawns accept thread, inits Winsock)
    if(server_start(g_port)!=0){
        MessageBoxW(NULL,WSZ_BINDFAIL,WSZ_ERROR,MB_OK|MB_ICONERROR);
        return 1;
    }

    // Get LAN IP for QR URL
    char ip[64];
    get_lan_ip(ip,sizeof(ip));
    char url[256];
    snprintf(url,sizeof(url),"http://%s:%d",ip,g_port);

    // Init tray + QR window
    if(tray_init(hInst,url)!=0){
        MessageBoxW(NULL,WSZ_TRAYFAIL,WSZ_ERROR,MB_OK|MB_ICONERROR);
        server_stop();
        return 1;
    }

    // Run message loop (blocking until exit)
    tray_run();

    tray_cleanup();
    server_stop();
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}