// server.c - HTTP static file serving + WebSocket message routing
#include "server.h"
#include "wsock.h"
#include "input.h"
#include "power.h"
#include "clipboard.h"
#include "filexfer.h"
#include "config.h"
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdint.h>
#include <stdarg.h>
#include <time.h>
#include <errno.h>
#include <bcrypt.h>

#ifndef REMOTE_CONTROL_TEST
#define REMOTE_CONTROL_TEST 0
#endif

// Lightweight runtime log (for diagnosing WS connect issues). Overwritten each run.
static void slog(const char *fmt, ...){
    FILE *f=fopen("C:\\Users\\Public\\RemoteControl_debug.log","a");
    if(!f) return;
    time_t now=time(NULL);
    struct tm *t=localtime(&now);
    fprintf(f,"[%02d:%02d:%02d] ",t->tm_hour,t->tm_min,t->tm_sec);
    va_list ap; va_start(ap,fmt); vfprintf(f,fmt,ap); va_end(ap);
    fprintf(f,"\n"); fclose(f);
}

static SOCKET g_listen=INVALID_SOCKET;
static HANDLE g_accept_thread=NULL;
static volatile LONG g_running=0;
static int g_srv_port=8765;
static SOCKET g_ws_client=INVALID_SOCKET;

typedef struct {
    char command[16];
    char token[33];
    ULONGLONG expires;
} PowerPending;

typedef struct {
    HANDLE file;
    wchar_t temp_path[MAX_PATH];
    wchar_t final_path[MAX_PATH];
    uint64_t expected, received;
    int active;
} UploadState;

typedef struct {
    wchar_t path[MAX_PATH];
    char name[MAX_PATH];
    char token[33];
    uint64_t size;
    ULONGLONG expires;
    SOCKET owner;
} DownloadState;
static SRWLOCK g_download_lock=SRWLOCK_INIT;
static DownloadState g_download={0};

static void ws_send_json(SOCKET s,const char *json);
static int send_all(SOCKET s,const char *data,size_t len);
static void send_http(SOCKET s,const char *status,const char *ctype,const char *body,size_t body_len);
void json_escape(const char *src,char *dst,size_t cap);

static int make_token(char token[33]){
    unsigned char bytes[16];
    if(BCryptGenRandom(NULL,bytes,sizeof(bytes),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0) return -1;
    for(size_t i=0;i<sizeof(bytes);i++) snprintf(token+i*2,3,"%02x",bytes[i]);
    token[32]=0;
    return 0;
}

static void close_upload(UploadState *upload,int remove_partial){
    if(upload->file && upload->file!=INVALID_HANDLE_VALUE) CloseHandle(upload->file);
    if(remove_partial && upload->temp_path[0]) DeleteFileW(upload->temp_path);
    memset(upload,0,sizeof(*upload));
}

static void cancel_download(SOCKET owner){
    AcquireSRWLockExclusive(&g_download_lock);
    if(g_download.owner==owner) memset(&g_download,0,sizeof(g_download));
    ReleaseSRWLockExclusive(&g_download_lock);
}

static int file_name_valid(const char *name){
    if(!name || !*name || strlen(name)>240 || !strcmp(name,".") || !strcmp(name,"..")) return 0;
    for(const unsigned char *p=(const unsigned char*)name;*p;p++)
        if(*p<' ' || strchr("\\/:*?\"<>|",*p)) return 0;
    return 1;
}

static int parse_upload_meta(const char *data,char *name,size_t cap,uint64_t *size){
    const char *p=strstr(data,"\"name\"");
    if(!p || !(p=strchr(p,':'))) return -1;
    p++; while(*p==' '||*p=='\t') p++;
    if(*p++!='\"') return -1;
    size_t n=0;
    while(*p && *p!='\"'){
        if(*p=='\\' || n+1>=cap) return -1;
        name[n++]=*p++;
    }
    if(*p!='\"') return -1;
    name[n]=0;
    if(!file_name_valid(name)) return -1;
    p=strstr(data,"\"size\"");
    if(!p || !(p=strchr(p,':'))) return -1;
    p++; while(*p==' '||*p=='\t') p++;
    if(*p=='\"') p++;
    if(*p<'0'||*p>'9') return -1;
    errno=0; char *end=NULL;
    unsigned long long number=strtoull(p,&end,10);
    if(errno==ERANGE || number>(unsigned long long)INT64_MAX || end==p) return -1;
    if(*end!='\"' && *end!=',' && *end!='}' && *end!=' ') return -1;
    *size=(uint64_t)number;
    return 0;
}

static int send_file_to_phone(SOCKET s,const DownloadState *chosen){
    HANDLE h=CreateFileW(chosen->path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(h==INVALID_HANDLE_VALUE){ ws_send_json(s,"{\"file_error\":1,\"err\":\"open failed\"}"); return -1; }
    LARGE_INTEGER sz;
    if(!GetFileSizeEx(h,&sz) || sz.QuadPart<0 || (uint64_t)sz.QuadPart!=chosen->size){
        CloseHandle(h); ws_send_json(s,"{\"file_error\":1,\"err\":\"file changed\"}"); return -1;
    }
    char esc[MAX_PATH*6+16]; json_escape(chosen->name,esc,sizeof(esc));
    char header[sizeof(esc)+128];
    snprintf(header,sizeof(header),"{\"file_header\":1,\"name\":\"%s\",\"size\":%llu}",esc,(unsigned long long)chosen->size);
    if(ws_send_frame(s,1,(const uint8_t*)header,strlen(header))!=0){CloseHandle(h); return -1;}
    uint8_t chunk[32768]; uint64_t sent=0;
    // Each acknowledgement is sent only after the phone has written this chunk.
    // The next chunk is not queued until then, keeping browser memory bounded.
    DWORD ack_timeout=120000;
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(const char*)&ack_timeout,sizeof(ack_timeout));
    while(sent<chosen->size){
        DWORD want=(DWORD)((chosen->size-sent)<sizeof(chunk)?(chosen->size-sent):sizeof(chunk));
        DWORD rd=0;
        if(!ReadFile(h,chunk,want,&rd,NULL)||rd==0||ws_send_frame(s,2,chunk,rd)!=0) break;
        uint8_t ack[256];size_t alen=0;
        int op=0;
        do{
            op=ws_read_frame(s,ack,sizeof(ack)-1,&alen);
            if(op!=1) break;
            ack[alen]=0;
            if(!strcmp((const char*)ack,"{\"action\":\"ping\"}"))
                ws_send_json(s,"{\"ok\":1,\"pong\":1}");
            else break;
        }while(1);
        if(op!=1 || strcmp((const char*)ack,"{\"action\":\"download_ack\"}")) break;
        sent+=rd;
    }
    DWORD usual_timeout=30000;
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(const char*)&usual_timeout,sizeof(usual_timeout));
    CloseHandle(h);
    if(sent!=chosen->size){ws_send_json(s,"{\"file_error\":1,\"err\":\"transfer interrupted\"}");return -1;}
    ws_send_json(s,"{\"file_done\":1}");
    return 0;
}

// ---------- tiny helpers ----------
static int recv_line(SOCKET s,char *buf,size_t cap){
    size_t n=0;
    while(n+1<cap){
        char c;
        int r=recv(s,&c,1,0);
        if(r<=0) return -1;
        if(c=='\n'){ buf[n]=0; return (int)n; }
        if(c!='\r') buf[n++]=c;
    }
    buf[n]=0; return (int)n;
}
static int send_all(SOCKET s,const char *data,size_t len){
    size_t sent=0;
    while(sent<len){
        int r=send(s,data+sent,(int)(len-sent),0);
        if(r<=0) return -1;
        sent+=(size_t)r;
    }
    return 0;
}
static void send_http(SOCKET s,const char *status,const char *ctype,const char *body,size_t body_len){
    char header[512];
    int hlen=snprintf(header,sizeof(header),
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-cache\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: close\r\n\r\n",
        status,ctype,body_len);
    send_all(s,header,(size_t)hlen);
    if(body_len>0) send_all(s,body,body_len);
}

// A resumable HTTP download lets the phone's download manager stream large files
// without retaining the whole payload in JavaScript memory. The random token is
// issued only after the PC file picker returns and stays valid until it expires,
// so a browser probe, retry or Range resume is not rejected as "used".
static void serve_download(SOCKET s,const char *token,const char *range_hdr,int head_only){
    if(strlen(token)!=32){send_http(s,"404 Not Found","text/plain","Not Found",9);return;}
    for(const char *p=token;*p;p++) if(!isxdigit((unsigned char)*p)){
        send_http(s,"404 Not Found","text/plain","Not Found",9);return;
    }
    DownloadState chosen={0};
    AcquireSRWLockExclusive(&g_download_lock);
    if(g_download.token[0] && !strcmp(g_download.token,token) &&
       GetTickCount64()<=g_download.expires){
        chosen=g_download;
    }
    ReleaseSRWLockExclusive(&g_download_lock);
    if(!chosen.path[0]){
        send_http(s,"410 Gone","text/plain","Download offer expired; pick the file again on the PC.",53);
        return;
    }

    HANDLE h=CreateFileW(chosen.path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    LARGE_INTEGER sz;
    if(h==INVALID_HANDLE_VALUE){send_http(s,"404 Not Found","text/plain","Not Found",9);return;}
    if(!GetFileSizeEx(h,&sz)||sz.QuadPart<0||(uint64_t)sz.QuadPart!=chosen.size){
        CloseHandle(h);send_http(s,"409 Conflict","text/plain","File changed",12);return;
    }
    // RFC 5987 filename*=UTF-8''... prevents header injection and preserves Chinese names.
    char encoded[MAX_PATH*3+1]; size_t used=0;
    const char hex[]="0123456789ABCDEF";
    for(const unsigned char *p=(const unsigned char*)chosen.name;*p && used+3<sizeof(encoded);p++){
        unsigned char c=*p;
        if((isalnum(c) && c<128) || c=='-'||c=='_'||c=='.'||c=='~')encoded[used++]=(char)c;
        else{encoded[used++]='%';encoded[used++]=hex[c>>4];encoded[used++]=hex[c&15];}
    }
    encoded[used]=0;
    // Accept a single "bytes=START-END" range so interrupted transfers can resume.
    uint64_t start=0,end=chosen.size?chosen.size-1:0;
    int partial=0;
    if(range_hdr && !_strnicmp(range_hdr,"bytes=",6)){
        const char *p=range_hdr+6;
        while(*p==' ')p++;
        if(*p>='0'&&*p<='9'){
            start=strtoull(p,(char**)&p,10);
            while(*p==' ')p++;
            if(*p=='-'){p++;while(*p==' ')p++;
                if(*p>='0'&&*p<='9')end=strtoull(p,NULL,10);}
            if(end>=chosen.size)end=chosen.size?chosen.size-1:0;
            if(start<chosen.size && end>=start)partial=1;
            else {start=0;end=chosen.size?chosen.size-1:0;}
        }
    }
    uint64_t body_len=partial?(end-start+1):chosen.size;
    char header[2048];
    int n;
    if(partial){
        n=snprintf(header,sizeof(header),
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: application/octet-stream\r\n"
            "Content-Disposition: attachment; filename=\"download.bin\"; filename*=UTF-8''%s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Range: bytes %llu-%llu/%llu\r\n"
            "Content-Length: %llu\r\nCache-Control: no-store\r\n"
            "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
            encoded,(unsigned long long)start,(unsigned long long)end,
            (unsigned long long)chosen.size,(unsigned long long)body_len);
    } else {
        n=snprintf(header,sizeof(header),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/octet-stream\r\n"
            "Content-Disposition: attachment; filename=\"download.bin\"; filename*=UTF-8''%s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Length: %llu\r\nCache-Control: no-store\r\n"
            "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
            encoded,(unsigned long long)chosen.size);
    }
    if(n<=0 || (size_t)n>=sizeof(header)){CloseHandle(h);return;}
    if(head_only){CloseHandle(h);send_all(s,header,(size_t)n);return;}
    if(start>0){
        LARGE_INTEGER off;off.QuadPart=(LONGLONG)start;
        if(!SetFilePointerEx(h,off,NULL,FILE_BEGIN)){CloseHandle(h);return;}
    }
    DWORD timeout=120000;
    setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,(const char*)&timeout,sizeof(timeout));
    if(send_all(s,header,(size_t)n)!=0){CloseHandle(h);return;}
    uint8_t chunk[65536]; uint64_t sent=0;
    while(sent<body_len){
        DWORD want=(DWORD)((body_len-sent)<sizeof(chunk)?(body_len-sent):sizeof(chunk));
        DWORD rd=0;
        if(!ReadFile(h,chunk,want,&rd,NULL) || !rd || send_all(s,(const char*)chunk,rd)!=0) break;
        sent+=rd;
    }
    CloseHandle(h);
    if(sent!=body_len)slog("Download interrupted after %llu of %llu bytes",(unsigned long long)sent,(unsigned long long)body_len);
}
void json_escape(const char *src,char *dst,size_t cap){
    size_t di=0;
    for(size_t i=0;src[i]&&di+6<cap;i++){
        unsigned char c=(unsigned char)src[i];
        switch(c){
            case '"': dst[di++]='\\';dst[di++]='"';break;
            case '\\':dst[di++]='\\';dst[di++]='\\';break;
            case '\n':dst[di++]='\\';dst[di++]='n';break;
            case '\r':dst[di++]='\\';dst[di++]='r';break;
            case '\t':dst[di++]='\\';dst[di++]='t';break;
            default:
                if(c<0x20){ snprintf(dst+di,7,"\\u%04x",c); di+=6; }
                else dst[di++]=(char)c;
        }
    }
    dst[di]=0;
}

// ---------- WebSocket actions ----------
static void ws_send_json(SOCKET s,const char *json){
    ws_send_frame(s,1,(const uint8_t*)json,strlen(json));
}

// Windows blocks synthetic Ctrl+Alt+Del (the Secure Attention Sequence) for
// every non-SYSTEM process, and Win+PrintScreen saves a file with no visible
// feedback. So the phone's system buttons open the real target program.
#if !REMOTE_CONTROL_TEST
static int sys_open_snip(void){
    // Win10 1809+ / Win11: opens the Snipping Tool snip overlay.
    HINSTANCE r=ShellExecuteW(NULL,L"open",L"ms-screenclip:",NULL,NULL,SW_SHOWNORMAL);
    if((INT_PTR)r>32) return 0;
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    ZeroMemory(&si,sizeof(si)); si.cb=sizeof(si);
    wchar_t cmd[]=L"SnippingTool.exe /clip";
    if(CreateProcessW(NULL,cmd,NULL,NULL,FALSE,0,NULL,NULL,&si,&pi)){
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread); return 0;
    }
    return -1;
}
static int sys_open_taskmgr(void){
    HINSTANCE r=ShellExecuteW(NULL,L"open",L"taskmgr.exe",NULL,NULL,SW_SHOWNORMAL);
    return (INT_PTR)r>32?0:-1;
}
#endif

static void handle_ws_action(SOCKET s,const char *action,const char *data, size_t data_len,
                             PowerPending *pending,UploadState *upload){
    // State is per WebSocket connection; a gesture can never confirm a power request.
    slog("ACT [%s]",action);
    if(strcmp(action,"shutdown") && strcmp(action,"restart") &&
       strcmp(action,"power_confirm") && strcmp(action,"power_cancel") &&
       strcmp(action,"ping")){
        memset(pending,0,sizeof(*pending));
    }
    if(!strcmp(action,"ping")){
        ws_send_json(s,"{\"ok\":1,\"pong\":1}");
    } else if(!strcmp(action,"keydown")||!strcmp(action,"keyup")||!strcmp(action,"keytap")){
        int vk=atoi(data);
        if(!strcmp(action,"keydown")) sim_key_down((uint16_t)vk);
        else if(!strcmp(action,"keyup")) sim_key_up((uint16_t)vk);
        else sim_key_tap((uint16_t)vk);
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"text")){
        sim_text(data);
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"macro")){
        int idx=atoi(data);
        if(idx>=0&&idx<g_macro_count){
            // keys format: [v1,v2,...,vN] = hold v1..v(N-1), tap vN, release all.
            // e.g. [17,67] = Ctrl held + S tapped = Ctrl+S
            int vks[16]; int n=0;
            const char *p=g_macros[idx].keys;
            while(*p&&n<16){ while(*p&&!isdigit((unsigned char)*p))p++; if(!*p)break;
                vks[n++]=atoi(p); while(*p&&isdigit((unsigned char)*p))p++; }
            if(n==1){
                sim_key_tap((uint16_t)vks[0]);
            } else if(n>1){
                for(int i=0;i<n-1;i++) sim_key_down((uint16_t)vks[i]);
                Sleep(30);
                sim_key_tap((uint16_t)vks[n-1]);
                Sleep(30);
                for(int i=n-2;i>=0;i--) sim_key_up((uint16_t)vks[i]);
            }
            ws_send_json(s,"{\"ok\":1}");
        } else {
            ws_send_json(s,"{\"ok\":0,\"err\":\"bad macro index\"}");
        }
    } else if(!strcmp(action,"add_macro")){
        // data is unescaped by the frame loop: {"name":"...","keys":[17,67]}
        char name[32]={0};
        int keys[16]; int nkeys=0;
        const char *np=strstr(data,"\"name\"");
        if(np){ np=strchr(np,':'); if(np){ np++; while(*np==' '||*np=='"')np++;
            size_t i=0; while(*np&&*np!='"'&&i+1<sizeof(name)) name[i++]=*np++; name[i]=0; } }
        const char *kp=strstr(data,"\"keys\"");
        if(kp){ kp=strchr(kp,'['); if(kp){ kp++;
            while(*kp&&*kp!=']'&&nkeys<16){ while(*kp&&!isdigit((unsigned char)*kp)&&*kp!=']')kp++;
                if(*kp==']') break; keys[nkeys++]=atoi(kp); while(*kp&&isdigit((unsigned char)*kp))kp++; } } }
        if(name[0]&&nkeys>0&&g_macro_count<MAX_MACROS){
            strncpy(g_macros[g_macro_count].name,name,sizeof(g_macros[g_macro_count].name)-1);
            char kb[128]; int off=0; kb[0]=0;
            off+=snprintf(kb+off,sizeof(kb)-off,"[");
            for(int i=0;i<nkeys;i++) off+=snprintf(kb+off,sizeof(kb)-off,"%s%d",i?",":"",keys[i]);
            snprintf(kb+off,sizeof(kb)-off,"]");
            strncpy(g_macros[g_macro_count].keys,kb,sizeof(g_macros[g_macro_count].keys)-1);
            g_macro_count++;
            config_save();
            ws_send_json(s,"{\"ok\":1}");
        } else {
            ws_send_json(s,g_macro_count>=MAX_MACROS?"{\"ok\":0,\"err\":\"full\"}":"{\"ok\":0,\"err\":\"bad\"}");
        }
    } else if(!strcmp(action,"del_macro")){
        int idx=atoi(data);
        if(idx>=0&&idx<g_macro_count){
            for(int i=idx;i<g_macro_count-1;i++) g_macros[i]=g_macros[i+1];
            g_macro_count--;
            config_save();
            ws_send_json(s,"{\"ok\":1}");
        } else ws_send_json(s,"{\"ok\":0}");
    } else if(!strcmp(action,"clear_macros")){
        g_macro_count=0;
        config_save();
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"mousemove")){
        // data: "dx,dy,absolute,sx,sy" — high frequency, no reply for smoothness
        int dx=0,dy=0,ab=0,sx=0,sy=0;
        sscanf(data,"%d,%d,%d,%d,%d",&dx,&dy,&ab,&sx,&sy);
        sim_mouse_move(dx,dy,ab,sx,sy);
        // no ws_send_json — avoids round-trip latency on move
    } else if(!strcmp(action,"mousedown")||!strcmp(action,"mouseup")||!strcmp(action,"click")){
        int btn=atoi(data);
        if(!strcmp(action,"mousedown")) sim_mouse_button(btn,1);
        else if(!strcmp(action,"mouseup")) sim_mouse_button(btn,0);
        else { sim_mouse_button(btn,1); sim_mouse_button(btn,0); }
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"scroll")){
        int dx=0,dy=0;
        sscanf(data,"%d,%d",&dx,&dy);
        sim_mouse_scroll(dx,dy);
        // no reply — high frequency
    } else if(!strcmp(action,"zoom")){
        // pinch zoom: use ctrl+wheel. delta = units of pinch movement
        int dz=atoi(data);
        if(dz!=0){
            INPUT in[4]; int n=0;
            memset(in,0,sizeof(in));
            // Ctrl down
            in[n].type=INPUT_KEYBOARD; in[n].ki.wVk=VK_CONTROL; n++;
            // wheel
            in[n].type=INPUT_MOUSE;
            in[n].mi.dwFlags=MOUSEEVENTF_WHEEL;
            in[n].mi.mouseData=(DWORD)(dz*WHEEL_DELTA);
            n++;
            // Ctrl up
            in[n].type=INPUT_KEYBOARD; in[n].ki.wVk=VK_CONTROL;
            in[n].ki.dwFlags=KEYEVENTF_KEYUP; n++;
#if !REMOTE_CONTROL_TEST
            SendInput((UINT)n,in,sizeof(INPUT));
#else
            (void)n;
#endif
        }
        // No reply for zoom. Keep the action boundary explicit: never fall through to power operations.
    } else if(!strcmp(action,"shutdown") || !strcmp(action,"restart")){
        // A first request only prepares a short-lived challenge. It cannot execute power actions.
        if(make_token(pending->token)!=0){ ws_send_json(s,"{\"ok\":0,\"err\":\"token failed\"}"); return; }
        strncpy(pending->command,action,sizeof(pending->command)-1);
        pending->expires=GetTickCount64()+30000;
        char resp[128];
        snprintf(resp,sizeof(resp),"{\"power_pending\":\"%s\",\"token\":\"%s\"}",pending->command,pending->token);
        ws_send_json(s,resp);
    } else if(!strcmp(action,"power_confirm")){
        char expected[64];
        snprintf(expected,sizeof(expected),"%s:%s",pending->command,pending->token);
        if(!pending->command[0] || GetTickCount64()>pending->expires ||
           data_len!=strlen(expected) || strcmp(data,expected)){
            memset(pending,0,sizeof(*pending));
            ws_send_json(s,"{\"ok\":0,\"err\":\"confirmation required\"}"); return;
        }
        int restart=!strcmp(pending->command,"restart");
        memset(pending,0,sizeof(*pending));
        ws_send_json(s,"{\"ok\":1}");
#if !REMOTE_CONTROL_TEST
        if(restart) power_restart(0); else power_shutdown(0);
#else
        (void)restart;
#endif
    } else if(!strcmp(action,"power_cancel")){
        memset(pending,0,sizeof(*pending));
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"logoff")){
        power_logoff();
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"lock")){
        power_lock();
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"sleep")){
        power_sleep();
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"hibernate")){
        power_hibernate();
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"media")){
        // data is a plain string like "vol_up" or "play_pause"
        if(sim_media_key(data)==0) ws_send_json(s,"{\"ok\":1}");
        else ws_send_json(s,"{\"ok\":0,\"err\":\"unknown media key\"}");
    } else if(!strcmp(action,"combo")){
        // data is JSON like {"vks":[17,83]}
        int vks[16]; int n=0;
        const char *kp=strstr(data,"[");
        if(kp){ kp++;
            while(*kp&&*kp!=']'&&n<16){
                while(*kp&&!isdigit((unsigned char)*kp)&&*kp!=']')kp++;
                if(*kp==']') break;
                vks[n++]=atoi(kp);
                while(*kp&&isdigit((unsigned char)*kp))kp++;
            }
        }
        // Alt+Tab needs the modifier held after Tab is released, otherwise the
        // window switcher appears and closes again in the same instant.
        int hold=30;
        if(n>=2&&vks[n-1]==VK_TAB){
            for(int i=0;i<n-1;i++){
                if(vks[i]==VK_MENU||vks[i]==VK_LMENU||vks[i]==VK_RMENU){ hold=450; break; }
            }
        }
        if(n>0&&sim_combo_hold(vks,n,hold)==0) ws_send_json(s,"{\"ok\":1}");
        else ws_send_json(s,"{\"ok\":0,\"err\":\"combo fail\"}");
    } else if(!strcmp(action,"system")){
        // data: "screenshot" or "taskmgr"
#if !REMOTE_CONTROL_TEST
        int ok=-1;
        if(!strcmp(data,"screenshot")) ok=sys_open_snip();
        else if(!strcmp(data,"taskmgr")) ok=sys_open_taskmgr();
        ws_send_json(s,ok==0?"{\"ok\":1}":"{\"ok\":0,\"err\":\"system fail\"}");
#else
        ws_send_json(s,"{\"ok\":1}");
#endif
    } else if(!strcmp(action,"cancel_shutdown")){
        power_cancel();
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"get_clipboard")){
        size_t len=0;
        char *txt=clip_get_text(&len);
        char *esc=(char*)malloc(len*6+32);
        if(!esc){ ws_send_json(s,"{\"ok\":0,\"err\":\"mem\"}"); free(txt); return; }
        char *p=esc;
        *p++='{'; *p++='"'; *p++='o'; *p++='k'; *p++='"'; *p++=':'; *p++='1'; *p++=','; *p++='"'; *p++='t'; *p++='e'; *p++='x'; *p++='t'; *p++='"'; *p++=':'; *p++='"';
        // escape text
        const char *src=txt?txt:"";
        for(size_t i=0;src[i];i++){
            unsigned char c=(unsigned char)src[i];
            if(c=='"'){*p++='\\';*p++='"';}
            else if(c=='\\'){*p++='\\';*p++='\\';}
            else if(c=='\n'){*p++='\\';*p++='n';}
            else if(c=='\r'){*p++='\\';*p++='r';}
            else if(c=='\t'){*p++='\\';*p++='t';}
            else if(c<0x20){p+=snprintf(p,8,"\\u%04x",c);}
            else *p++=(char)c;
        }
        *p++='"'; *p++='}';
        *p=0;
        ws_send_frame(s,1,(const uint8_t*)esc,(size_t)(p-esc));
        free(esc); free(txt);
    } else if(!strcmp(action,"set_clipboard")){
        clip_set_text(data,data_len);
        ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"get_macros")){
        char buf[2048]; int off=snprintf(buf,sizeof(buf),"{\"ok\":1,\"macros\":[");
        for(int i=0;i<g_macro_count;i++){
            char nm[128],ks[512];
            json_escape(g_macros[i].name,nm,sizeof(nm));
            json_escape(g_macros[i].keys,ks,sizeof(ks));
            off+=snprintf(buf+off,sizeof(buf)-(size_t)off,"{\"name\":\"%s\",\"keys\":\"%s\"}%s",
                nm,ks,i+1<g_macro_count?",":"");
        }
        off+=snprintf(buf+off,sizeof(buf)-(size_t)off,"]}");
        ws_send_json(s,buf);
    } else if(!strcmp(action,"download_file")){
        // PC selects a file, then the phone confirms before bytes are sent.
        char *path=file_pick_open();
        if(!path){ws_send_json(s,"{\"ok\":0,\"err\":\"cancelled\"}");return;}
        DownloadState next={0};
        int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,next.path,MAX_PATH);
        free(path);
        if(n<=0){ws_send_json(s,"{\"ok\":0,\"err\":\"bad path\"}");return;}
        const wchar_t *bn=wcsrchr(next.path,L'\\'); bn=bn?bn+1:next.path;
        if(!WideCharToMultiByte(CP_UTF8,0,bn,-1,next.name,sizeof(next.name),NULL,NULL)){
            ws_send_json(s,"{\"ok\":0,\"err\":\"bad filename\"}");return;
        }
        HANDLE h=CreateFileW(next.path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
        LARGE_INTEGER sz;
        if(h==INVALID_HANDLE_VALUE){ws_send_json(s,"{\"ok\":0,\"err\":\"open failed\"}");return;}
        int valid=GetFileSizeEx(h,&sz)&&sz.QuadPart>=0;
        CloseHandle(h);
        if(!valid || make_token(next.token)!=0){
            ws_send_json(s,"{\"ok\":0,\"err\":\"cannot prepare file\"}");return;
        }
        // The offer must outlive large transfers: at slow Wi-Fi (about 1 MB/s)
        // an 80 MB file needs well over two minutes, plus the user's thinking time.
        next.size=(uint64_t)sz.QuadPart; next.expires=GetTickCount64()+3600000ULL; next.owner=s;
        AcquireSRWLockExclusive(&g_download_lock);
        g_download=next;
        ReleaseSRWLockExclusive(&g_download_lock);
        char esc[MAX_PATH*6+16]; json_escape(next.name,esc,sizeof(esc));
        char resp[sizeof(esc)+128];
        snprintf(resp,sizeof(resp),"{\"download_offer\":1,\"name\":\"%s\",\"size\":%llu,\"token\":\"%s\"}",
            esc,(unsigned long long)next.size,next.token);
        ws_send_json(s,resp);
    } else if(!strcmp(action,"download_accept")){
        DownloadState chosen={0};
        AcquireSRWLockExclusive(&g_download_lock);
        if(g_download.owner==s && g_download.token[0] && !strcmp(g_download.token,data) && GetTickCount64()<=g_download.expires){
            chosen=g_download; memset(&g_download,0,sizeof(g_download));
        }
        ReleaseSRWLockExclusive(&g_download_lock);
        if(!chosen.path[0]){ws_send_json(s,"{\"ok\":0,\"err\":\"offer expired\"}");return;}
        send_file_to_phone(s,&chosen);
    } else if(!strcmp(action,"download_cancel")){
        cancel_download(s); ws_send_json(s,"{\"ok\":1}");
    } else if(!strcmp(action,"upload_begin")){
        // Per-connection upload: save into a temporary sibling and publish only after size matches.
        close_upload(upload,1);
        char name[256]={0}; uint64_t size=0;
        if(parse_upload_meta(data,name,sizeof(name),&size)!=0){
            ws_send_json(s,"{\"upload_error\":\"bad metadata\"}");return;
        }
        char *savepath=file_pick_save(name);
        if(!savepath){ws_send_json(s,"{\"upload_error\":\"cancelled\"}");return;}
        int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,savepath,-1,upload->final_path,MAX_PATH);
        free(savepath);
        if(n<=0 || (size_t)n+7>=MAX_PATH ||
           swprintf(upload->temp_path,MAX_PATH,L"%ls.upload",upload->final_path)<0){
            memset(upload,0,sizeof(*upload)); ws_send_json(s,"{\"upload_error\":\"bad path\"}"); return;
        }
        upload->file=CreateFileW(upload->temp_path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
        if(upload->file==INVALID_HANDLE_VALUE){
            memset(upload,0,sizeof(*upload)); ws_send_json(s,"{\"upload_error\":\"cannot open destination\"}");return;
        }
        upload->expected=size; upload->received=0; upload->active=1;
        ws_send_json(s,"{\"upload_ready\":1}");
    } else if(!strcmp(action,"upload_end")){
        if(!upload->active || upload->received!=upload->expected){
            close_upload(upload,1); ws_send_json(s,"{\"upload_error\":\"size mismatch\"}");return;
        }
        if(!FlushFileBuffers(upload->file)){
            close_upload(upload,1);ws_send_json(s,"{\"upload_error\":\"flush failed\"}");return;
        }
        CloseHandle(upload->file); upload->file=NULL;
        // Do not replace an existing file during a transfer; a new confirmation is required on retry.
        if(!MoveFileW(upload->temp_path,upload->final_path)){
            close_upload(upload,1);ws_send_json(s,"{\"upload_error\":\"cannot finalize\"}");return;
        }
        memset(upload,0,sizeof(*upload));
        ws_send_json(s,"{\"upload_done\":1}");
    } else {
        ws_send_json(s,"{\"ok\":0,\"err\":\"unknown action\"}");
    }
}

// Serve static index.html (embedded as C string in app_res.c)
extern const char *get_index_html(void);

// Extract first line (request line) of the request for logging.
static const char *method_line(const char *req){
    static char buf[64];
    size_t i=0;
    for(;req[i]&&req[i]!='\n'&&i+1<sizeof(buf);i++) buf[i]=req[i];
    buf[i]=0;
    return buf;
}

static void handle_client(SOCKET s){
    PowerPending pending={0};
    UploadState upload={0};
    // Set receive timeout so a stalled/dead connection cannot block the single
    // accept thread forever (otherwise one hung client freezes all new ones).
    DWORD rcvto=30000; // 30s
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(const char*)&rcvto,sizeof(rcvto));
    DWORD sndto=30000;
    setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,(const char*)&sndto,sizeof(sndto));
    // Read request headers into ONE continuous C-string (lines joined by \n)
    // so strstr() can search across all header lines for WS upgrade detection.
    char req[8192]; size_t rq=0;
    int headers_done=0;
    while(rq+1<sizeof(req)){
        char line[2048];
        int n=recv_line(s,line,sizeof(line));
        if(n<0) break;
        if(n==0){headers_done=1;break;} // blank line = end of headers
        size_t need=(size_t)n+1;
        if(rq+need+1>=sizeof(req)) break;
        memcpy(req+rq,line,(size_t)n);
        rq+=(size_t)n;
        req[rq++]='\n';
    }
    req[rq]=0;
    if(!headers_done) return;
    slog("REQ: %s", method_line(req));
    // Parse request line
    char method[8],path[256];
    if(sscanf(req,"%7s %255s",method,path)!=2) return;
    // Case-insensitive check for WebSocket upgrade header
    {
        char lower_req[8192];
        size_t i;
        for(i=0;i<rq&&i<sizeof(lower_req)-1;i++) lower_req[i]=(char)tolower((unsigned char)req[i]);
        lower_req[i]=0;
        if(strstr(lower_req,"upgrade: websocket")||strstr(lower_req,"sec-websocket-key")){
            slog("WS upgrade detected");
            // A LAN-only remote must not accept browser WebSocket connections from foreign origins.
            const char *origin=strstr(lower_req,"origin:");
            if(origin){
                origin+=7; while(*origin==' '||*origin=='\t')origin++;
                char host[256]={0};
                const char *hp=strstr(lower_req,"host:");
                if(hp){hp+=5;while(*hp==' '||*hp=='\t')hp++;
                    size_t n=0;while(hp[n]&&hp[n]!='\n'&&n+1<sizeof(host)){host[n]=hp[n];n++;}}
                char expected[300];snprintf(expected,sizeof(expected),"http://%s",host);
                size_t n=strcspn(origin,"\n");
                if(!host[0]||strlen(expected)!=n||strncmp(origin,expected,n)){
                    send_http(s,"403 Forbidden","text/plain","Forbidden",9);
                    closesocket(s);return;
                }
            }
            if(ws_handshake(s,req)==0){
                slog("WS handshake OK");
            // WebSocket message loop
            uint8_t buf[65537]; // room for NUL on the largest text frame
            while(1){
                size_t len=0;
                int op=ws_read_frame(s,buf,sizeof(buf)-1,&len);
                if(op<0) break;
                if(op==1){ // text: JSON action
                    if(len>=sizeof(buf)) break;
                    buf[len]=0;
                    // Parse {"action":"...","data":"..."} (data optional)
                    // File-transfer and power actions are parsed as a single strict envelope.
                    char action[64]={0};
                    const char *ap=strstr((char*)buf,"\"action\"");
                    if(ap){
                        ap=strchr(ap,':'); if(ap){ ap++; while(*ap==' '||*ap=='\"')ap++;
                            size_t ai=0;
                            while(*ap&&*ap!='\"'&&ai+1<sizeof(action)) action[ai++]=*ap++;
                            action[ai]=0;
                        }
                    }
                    // Data: after "data":"
                    const char *dp=strstr((char*)buf,"\"data\"");
                    char clean[60000]; size_t clean_len=0;
                    clean[0]=0;
                    if(dp){
                        dp=strchr(dp,':'); if(dp){ dp++; while(*dp==' '||*dp=='\"')dp++;
                            // find last unescaped '"} '
                            const char *end=NULL;
                            for(const char *q=buf+len-1;q>dp;--q){ if(*q=='"'&&q[-1]!='\\'){ end=q; break; } }
                            const char *src=dp;
                            const char *stop=end?end:((const char*)buf+len);
                            // unescape JSON string escapes into clean buffer
                            while(src<stop&&clean_len+1<sizeof(clean)){
                                char c=*src;
                                if(c=='\\'&&src+1<stop){
                                    char n=*(src+1);
                                    if(n=='"'){clean[clean_len++]='"';src+=2;continue;}
                                    if(n=='\\'){clean[clean_len++]='\\';src+=2;continue;}
                                    if(n=='n'){clean[clean_len++]='\n';src+=2;continue;}
                                    if(n=='r'){clean[clean_len++]='\r';src+=2;continue;}
                                    if(n=='t'){clean[clean_len++]='\t';src+=2;continue;}
                                    if(n=='/'){clean[clean_len++]='/';src+=2;continue;}
                                }
                                clean[clean_len++]=c; src++;
                            }
                        }
                    }
                    clean[clean_len]=0;
                    if(strstr((char*)buf,"\"action\"")==NULL ||
                       (!dp && (!strcmp(action,"power_confirm")||!strcmp(action,"download_accept")||
                                !strcmp(action,"upload_begin")))){
                        ws_send_json(s,"{\"ok\":0,\"err\":\"bad envelope\"}");
                        continue;
                    }
                    handle_ws_action(s,action,clean,clean_len,&pending,&upload);
                } else if(op==2){ // bounded binary chunk, explicitly announced by upload_begin
                    if(!upload.active) {ws_send_json(s,"{\"upload_error\":\"upload not ready\"}");continue;}
                    if((uint64_t)len>upload.expected-upload.received){
                        close_upload(&upload,1);ws_send_json(s,"{\"upload_error\":\"size exceeded\"}");continue;
                    }
                    DWORD wr=0;
                    if(!WriteFile(upload.file,buf,(DWORD)len,&wr,NULL) || wr!=len){
                        close_upload(&upload,1);ws_send_json(s,"{\"upload_error\":\"write failed\"}");continue;
                    }
                    upload.received+=len;
                }
            }
            close_upload(&upload,1);
            memset(&pending,0,sizeof(pending));
            // A previously approved browser download may still be pending on another HTTP connection.
            // Its random one-use token expires shortly even after the WebSocket closes.
            g_ws_client=INVALID_SOCKET;
        } else {
            slog("WS handshake FAILED");
        }
        closesocket(s);
        return;
    }
    }
    // HTTP: serve UI or a resumable streaming download.
    if(!strcmp(method,"GET")||!strcmp(method,"HEAD")){
        if(!strncmp(path,"/download/",10)){
            const char *rh=strstr(req,"Range:");
            if(!rh) rh=strstr(req,"range:");
            char range_val[128]={0};
            if(rh){
                rh+=6;while(*rh==' '||*rh=='\t')rh++;
                size_t rn=strcspn(rh,"\r\n");
                if(rn>=sizeof(range_val))rn=sizeof(range_val)-1;
                memcpy(range_val,rh,rn);range_val[rn]=0;
            }
            serve_download(s,path+10,range_val[0]?range_val:NULL,!strcmp(method,"HEAD"));
        } else if(!strcmp(path,"/")||!strcmp(path,"/index.html")){
            const char *html=get_index_html();
            send_http(s,"200 OK","text/html",html,strlen(html));
        } else {
            send_http(s,"404 Not Found","text/plain","404",3);
        }
    } else {
        send_http(s,"405 Method Not Allowed","text/plain","405",3);
    }
    // Send EOF so the client sees a complete response and releases promptly
    // (otherwise single-threaded accept can be starved by lingering connections).
    shutdown(s,SD_SEND);
    closesocket(s);
}

static DWORD WINAPI client_thread(LPVOID param){
    SOCKET cs=(SOCKET)(uintptr_t)param;
    handle_client(cs);
    return 0;
}
static DWORD WINAPI accept_thread(LPVOID){
    while(g_running){
        SOCKET cs=accept(g_listen,NULL,NULL);
        if(cs==INVALID_SOCKET) continue;
        // One thread per connection: a long-lived WebSocket client must not
        // block the accept loop (otherwise a second client can never connect).
        HANDLE h=CreateThread(NULL,0,client_thread,(LPVOID)(uintptr_t)cs,0,NULL);
        if(h) CloseHandle(h);
        else closesocket(cs);
    }
    return 0;
}

int server_start(int port){
    g_srv_port=port;
    WSADATA wd;
    if(WSAStartup(MAKEWORD(2,2),&wd)!=0) return -1;
    g_listen=socket(AF_INET,SOCK_STREAM,0);
    if(g_listen==INVALID_SOCKET) return -1;
    int opt=1; setsockopt(g_listen,SOL_SOCKET,SO_REUSEADDR,(char*)&opt,sizeof(opt));
    struct sockaddr_in addr; memset(&addr,0,sizeof(addr));
    addr.sin_family=AF_INET;
    addr.sin_port=htons((u_short)port);
    addr.sin_addr.s_addr=INADDR_ANY;
    if(bind(g_listen,(struct sockaddr*)&addr,sizeof(addr))!=0) return -1;
    if(listen(g_listen,4)!=0) return -1;
    g_running=1;
    g_accept_thread=CreateThread(NULL,0,accept_thread,NULL,0,NULL);
    if(!g_accept_thread) return -1;
    return 0;
}
void server_stop(void){
    g_running=0;
    if(g_listen!=INVALID_SOCKET){ closesocket(g_listen); g_listen=INVALID_SOCKET; }
    if(g_ws_client!=INVALID_SOCKET){ closesocket(g_ws_client); g_ws_client=INVALID_SOCKET; }
    if(g_accept_thread){ WaitForSingleObject(g_accept_thread,1000); CloseHandle(g_accept_thread); g_accept_thread=NULL; }
    WSACleanup();
}
int get_lan_port(void){ return g_srv_port; }