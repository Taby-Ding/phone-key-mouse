// clipboard.c - clipboard text get/set with UTF-8 <-> UTF-16 conversion
#include "clipboard.h"
#include <windows.h>
#include <string.h>
#include <stdlib.h>

char *clip_get_text(size_t *out_len){
    *out_len=0;
    if(!OpenClipboard(NULL)) return NULL;
    char *result=NULL;
    // Prefer CF_UNICODETEXT
    HANDLE h=GetClipboardData(CF_UNICODETEXT);
    if(h){
        wchar_t *w=(wchar_t*)GlobalLock(h);
        if(w){
            int need=WideCharToMultiByte(CP_UTF8,0,w,-1,NULL,0,NULL,NULL);
            if(need>0){
                result=(char*)malloc((size_t)need);
                if(result){ WideCharToMultiByte(CP_UTF8,0,w,-1,result,need,NULL,NULL); *out_len=(size_t)need-1; }
            }
            GlobalUnlock(h);
        }
    } else {
        h=GetClipboardData(CF_TEXT);
        if(h){
            char *t=(char*)GlobalLock(h);
            if(t){
                // convert ANSI -> UTF-8 (use ACP)
                int wneed=MultiByteToWideChar(CP_ACP,0,t,-1,NULL,0);
                if(wneed>0){
                    wchar_t *wb=(wchar_t*)malloc((size_t)wneed*sizeof(wchar_t));
                    if(wb){
                        MultiByteToWideChar(CP_ACP,0,t,-1,wb,wneed);
                        int need=WideCharToMultiByte(CP_UTF8,0,wb,-1,NULL,0,NULL,NULL);
                        if(need>0){
                            result=(char*)malloc((size_t)need);
                            if(result){ WideCharToMultiByte(CP_UTF8,0,wb,-1,result,need,NULL,NULL); *out_len=(size_t)need-1; }
                        }
                        free(wb);
                    }
                }
                GlobalUnlock(h);
            }
        }
    }
    CloseClipboard();
    return result;
}

int clip_set_text(const char *utf8, size_t len){
    // utf8 may not be null-terminated; copy locally
    char *buf=(char*)malloc(len+1);
    if(!buf) return -1;
    memcpy(buf,utf8,len); buf[len]=0;
    int wlen=MultiByteToWideChar(CP_UTF8,0,buf,-1,NULL,0);
    if(wlen<=0){ free(buf); return -1; }
    wchar_t *w=(wchar_t*)malloc((size_t)wlen*sizeof(wchar_t));
    if(!w){ free(buf); return -1; }
    MultiByteToWideChar(CP_UTF8,0,buf,-1,w,wlen);
    free(buf);

    if(!OpenClipboard(NULL)){ free(w); return -1; }
    EmptyClipboard();
    HGLOBAL g=GlobalAlloc(GMEM_MOVEABLE,(SIZE_T)wlen*sizeof(wchar_t));
    int ok=0;
    if(g){
        wchar_t *dst=(wchar_t*)GlobalLock(g);
        if(dst){ memcpy(dst,w,(size_t)wlen*sizeof(wchar_t)); GlobalUnlock(g);
            if(SetClipboardData(CF_UNICODETEXT,g)) ok=1;
        }
        if(!ok) GlobalFree(g);
    }
    CloseClipboard();
    free(w);
    return ok?0:-1;
}