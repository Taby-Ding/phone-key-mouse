// tray.c - system tray icon, QR code popup window, config reload
#include "tray.h"
#include "config.h"
#include "wsock.h"
#include "qrcodegen.h"
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define WM_TRAYICON (WM_USER+1)
#define ID_TRAY 1
#define ID_MENU_OPEN 100
#define ID_MENU_RELOAD 101
#define ID_MENU_EXIT 102
#define WM_RELOAD_CONFIG (WM_USER+2)

LRESULT tray_handle_msg(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp);
static void show_menu(void);
static void show_qr_window(void);

// Chinese strings as explicit numeric wchar_t arrays in strdefs.h.
// (L"\x..." is unsafe: C's \x escape greedily consumes following hex digits,
//  which misaligned every code point and garbled the title on this toolchain.)
#include "strdefs.h"

static HWND g_hwnd=NULL;
static NOTIFYICONDATAW g_nid;
static HINSTANCE g_hinst=NULL;
static char g_url[256]={0};
static HICON g_hicon=NULL;

static void qr_paint(HWND hwnd,HDC hdc);

static void show_qr_window(void){
    if(g_hwnd){ ShowWindow(g_hwnd,SW_SHOW); SetForegroundWindow(g_hwnd); }
}

static void draw_qr_bitmap(HDC hdc, RECT *rc){
    // Encode URL into QR (use a mid-level ECC)
    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
    uint8_t temp[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
    if(!qrcodegen_encodeText(g_url,temp,qrcode,qrcodegen_Ecc_MEDIUM,
        qrcodegen_VERSION_MIN,6,qrcodegen_Mask_AUTO,true)) {
        TextOutA(hdc,10,10,"QR生成失败",11);
        return;
    }
    int size=qrcodegen_getSize(qrcode);
    int margin=4;
    int total=size+margin*2;
    int box_w=(rc->right-rc->left-20)/total;
    int box_h=(rc->bottom-rc->top-40)/total;
    int box=box_w<box_h?box_w:box_h;
    if(box<2) box=2;
    int ox=rc->left+(rc->right-rc->left-box*total)/2;
    int oy=rc->top+30+(rc->bottom-rc->top-40-box*total)/2;
    // White background
    HBRUSH white=CreateSolidBrush(RGB(255,255,255));
    RECT bg={ox,oy,ox+box*total,oy+box*total};
    FillRect(hdc,&bg,white);
    DeleteObject(white);
    // Modules
    HBRUSH black=CreateSolidBrush(RGB(0,0,0));
    for(int y=0;y<size;y++)for(int x=0;x<size;x++){
        if(qrcodegen_getModule(qrcode,x,y)){
            RECT r={ox+(margin+x)*box,oy+(margin+y)*box,
                    ox+(margin+x+1)*box,oy+(margin+y+1)*box};
            FillRect(hdc,&r,black);
        }
    }
    DeleteObject(black);
}

static void qr_paint(HWND hwnd,HDC hdc){
    (void)hwnd;
    RECT rc; GetClientRect(g_hwnd,&rc);
    FillRect(hdc,&rc,(HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(hdc,TRANSPARENT);
    HFONT f=CreateFontW(18,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,WSZ_FONT);
    HFONT old=(HFONT)SelectObject(hdc,f);
    SetTextColor(hdc,RGB(20,20,20));
    RECT tr=rc; tr.bottom=tr.top+30;
    DrawTextW(hdc,WSZ_SCAN, -1, &tr, DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    SelectObject(hdc,old); DeleteObject(f);
    draw_qr_bitmap(hdc,&rc);
    // URL text
    RECT ur=rc; ur.top=ur.bottom-26; ur.left+=8; ur.right-=8;
    SetTextColor(hdc,RGB(80,80,80));
    HFONT f2=CreateFontW(13,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,WSZ_FONT);
    old=(HFONT)SelectObject(hdc,f2);
    wchar_t wurl[256]; size_t un=0;
    for(const char *p=g_url;*p&&un<255;un++,p++) wurl[un]=(wchar_t)(unsigned char)*p;
    wurl[un]=0;
    DrawTextW(hdc,wurl,-1,&ur,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    SelectObject(hdc,old); DeleteObject(f2);
}

static LRESULT CALLBACK qr_wndproc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
        case WM_PAINT:{
            PAINTSTRUCT ps; HDC hdc=BeginPaint(hwnd,&ps);
            qr_paint(hwnd,hdc);
            EndPaint(hwnd,&ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_CLOSE: ShowWindow(hwnd,SW_HIDE); return 0;
        case WM_TRAYICON:
            // For NIF_MESSAGE callbacks, lParam carries the mouse message
            if(lp==WM_LBUTTONDBLCLK||lp==WM_LBUTTONUP) show_qr_window();
            else if(lp==WM_RBUTTONUP||lp==WM_CONTEXTMENU) show_menu();
            return 0;
        case WM_COMMAND:
            switch(LOWORD(wp)){
                case ID_MENU_OPEN: show_qr_window(); return 0;
                case ID_MENU_RELOAD:
                    config_load();
                    InvalidateRect(g_hwnd,NULL,TRUE);
                    return 0;
                case ID_MENU_EXIT: PostQuitMessage(0); return 0;
            }
            return 0;
        case WM_RELOAD_CONFIG:
            config_load();
            InvalidateRect(hwnd,NULL,TRUE);
            return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static int make_tray_icon(void){
    // Load the same multi-resolution icon embedded in the executable.
    g_hicon=(HICON)LoadImageW(g_hinst,MAKEINTRESOURCEW(1),IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_DEFAULTCOLOR);
    return g_hicon?0:-1;
}

static void add_tray(void){
    memset(&g_nid,0,sizeof(g_nid));
    g_nid.cbSize=sizeof(g_nid);
    g_nid.hWnd=g_hwnd;
    g_nid.uID=ID_TRAY;
    g_nid.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    g_nid.uCallbackMessage=WM_TRAYICON;
    g_nid.hIcon=g_hicon;
    wcscpy(g_nid.szTip,WSZ_TIP);
    Shell_NotifyIconW(NIM_ADD,&g_nid);
}

static void remove_tray(void){
    Shell_NotifyIconW(NIM_DELETE,&g_nid);
}

static void show_menu(void){
    POINT pt; GetCursorPos(&pt);
    HMENU m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING,ID_MENU_OPEN,WSZ_M_OPEN);
    AppendMenuW(m,MF_STRING,ID_MENU_RELOAD,WSZ_M_RELOAD);
    AppendMenuW(m,MF_SEPARATOR,0,NULL);
    AppendMenuW(m,MF_STRING,ID_MENU_EXIT,WSZ_M_EXIT);
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(m,TPM_RIGHTBUTTON,pt.x,pt.y,0,g_hwnd,NULL);
    DestroyMenu(m);
}

int tray_init(HINSTANCE hInst, const char *url){
    g_hinst=hInst;
    strncpy(g_url,url,sizeof(g_url)-1);
    if(make_tray_icon()!=0) return -1;

    WNDCLASSW wc; memset(&wc,0,sizeof(wc));
    wc.lpfnWndProc=qr_wndproc;
    wc.hInstance=hInst;
    wc.lpszClassName=L"RemoteTrayWnd";
    wc.hCursor=LoadCursor(NULL,IDC_ARROW);
    wc.hIcon=g_hicon;
    wc.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);
    RegisterClassW(&wc);

    int qrbox=340;
    g_hwnd=CreateWindowW(L"RemoteTrayWnd",WSZ_TITLE,
        WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,
        CW_USEDEFAULT,CW_USEDEFAULT,qrbox,qrbox+30,NULL,NULL,hInst,NULL);
    if(!g_hwnd) return -1;
    ShowWindow(g_hwnd,SW_SHOW);
    add_tray();
    return 0;
}

void tray_run(void){
    MSG msg;
    while(GetMessage(&msg,NULL,0,0)>0){
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

void tray_cleanup(void){
    remove_tray();
    if(g_hicon) DestroyIcon(g_hicon);
    if(g_hwnd) DestroyWindow(g_hwnd);
}

// Called from menu / tray handler. We expose a helper used by main via messages.
LRESULT tray_handle_msg(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    (void)hwnd;(void)msg;(void)lp;
    switch(LOWORD(wp)){
        case ID_MENU_OPEN: show_qr_window(); return 0;
        case ID_MENU_RELOAD:
            config_load();
            InvalidateRect(g_hwnd,NULL,TRUE);
            return 0;
        case ID_MENU_EXIT:
            PostQuitMessage(0);
            return 0;
        case WM_TRAYICON:
            if(lp==WM_LBUTTONDBLCLK) show_qr_window();
            else if(lp==WM_RBUTTONUP) show_menu();
            return 0;
    }
    return DefWindowProcW(g_hwnd,WM_NULL,wp,lp);
}