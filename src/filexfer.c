// filexfer.c - file pick dialogs and chunked read/write
#include "filexfer.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// Convert a Windows wide path to UTF-8 malloc'd string
static char *wide_to_utf8(const wchar_t *w){
    int need=WideCharToMultiByte(CP_UTF8,0,w,-1,NULL,0,NULL,NULL);
    if(need<=0) return NULL;
    char *s=(char*)malloc((size_t)need);
    if(s) WideCharToMultiByte(CP_UTF8,0,w,-1,s,need,NULL,NULL);
    return s;
}
// Convert UTF-8 to wide (malloc'd). Returns NULL on fail.
static wchar_t *utf8_to_wide(const char *u){
    int need=MultiByteToWideChar(CP_UTF8,0,u,-1,NULL,0);
    if(need<=0) return NULL;
    wchar_t *w=(wchar_t*)malloc((size_t)need*sizeof(wchar_t));
    if(w) MultiByteToWideChar(CP_UTF8,0,u,-1,w,need);
    return w;
}

char *file_pick_save(const char *suggested_name){
    OPENFILENAMEW ofn; memset(&ofn,0,sizeof(ofn));
    wchar_t fname[MAX_PATH]={0};
    if(suggested_name){
        wchar_t *sw=utf8_to_wide(suggested_name);
        if(sw){ wcsncpy(fname,sw,MAX_PATH-1); fname[MAX_PATH-1]=0; free(sw); }
    }
    wchar_t file_buf[MAX_PATH]; wcsncpy(file_buf,fname,MAX_PATH-1); file_buf[MAX_PATH-1]=0;
    ofn.lStructSize=sizeof(ofn);
    ofn.hwndOwner=GetActiveWindow();
    ofn.lpstrFile=file_buf;
    ofn.nMaxFile=MAX_PATH;
    ofn.lpstrFilter=L"All Files\0*.*\0";
    ofn.nFilterIndex=1;
    ofn.lpstrDefExt=L"";
    ofn.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST;
    if(GetSaveFileNameW(&ofn)) return wide_to_utf8(file_buf);
    return NULL;
}

char *file_pick_open(void){
    OPENFILENAMEW ofn; memset(&ofn,0,sizeof(ofn));
    wchar_t file_buf[MAX_PATH]={0};
    ofn.lStructSize=sizeof(ofn);
    ofn.hwndOwner=GetActiveWindow();
    ofn.lpstrFile=file_buf;
    ofn.nMaxFile=MAX_PATH;
    ofn.lpstrFilter=L"All Files\0*.*\0";
    ofn.nFilterIndex=1;
    ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST;
    if(GetOpenFileNameW(&ofn)) return wide_to_utf8(file_buf);
    return NULL;
}

int file_read_chunk(const char *path, uint64_t offset, uint8_t *buf, size_t buf_cap){
    wchar_t *w=utf8_to_wide(path);
    if(!w) return -1;
    HANDLE h=CreateFileW(w,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    free(w);
    if(h==INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER li; li.QuadPart=(LONGLONG)offset;
    if(SetFilePointerEx(h,li,NULL,FILE_BEGIN)==FALSE){ CloseHandle(h); return -1; }
    DWORD rd=0;
    BOOL ok=ReadFile(h,buf,(DWORD)buf_cap,&rd,NULL);
    CloseHandle(h);
    if(!ok) return -1;
    return (int)rd;
}

int file_write_chunk(const char *path, uint64_t offset, const uint8_t *data, size_t len){
    wchar_t *w=utf8_to_wide(path);
    if(!w) return -1;
    HANDLE h=CreateFileW(w,GENERIC_WRITE,0,NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    free(w);
    if(h==INVALID_HANDLE_VALUE) return -1;
    if(offset==0) SetEndOfFile(h); // truncate fresh
    LARGE_INTEGER li; li.QuadPart=(LONGLONG)offset;
    if(SetFilePointerEx(h,li,NULL,FILE_BEGIN)==FALSE){ CloseHandle(h); return -1; }
    DWORD wr=0;
    BOOL ok=WriteFile(h,data,(DWORD)len,&wr,NULL);
    CloseHandle(h);
    if(!ok||wr!=len) return -1;
    return 0;
}