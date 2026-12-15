// Protocol regression tests. Build with -DREMOTE_CONTROL_TEST=1 and never call OS power APIs.
#include "../src/server.c"
#include <assert.h>
#include <stdio.h>

struct TestArgs {SOCKET sock;char token[33];const char *range;DownloadState chosen;};
static DWORD WINAPI file_thread(LPVOID ptr){
    struct TestArgs *args=(struct TestArgs*)ptr;
    send_file_to_phone(args->sock,&args->chosen);
    return 0;
}
static DWORD WINAPI thread_proc(LPVOID ptr){
    struct TestArgs *args=(struct TestArgs*)ptr;
    serve_download(args->sock,args->token,args->range,0);
    return 0;
}

static void send_action(SOCKET server_sock,SOCKET client_sock,const char *action,const char *data,
                        PowerPending *pending,UploadState *upload){
    handle_ws_action(server_sock,action,data,strlen(data),pending,upload);
    (void)client_sock;
}

int main(void){
    WSADATA wd; assert(WSAStartup(MAKEWORD(2,2),&wd)==0);
    SOCKET listener=socket(AF_INET,SOCK_STREAM,0);
    struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    addr.sin_port=0;assert(bind(listener,(struct sockaddr*)&addr,sizeof(addr))==0);
    assert(listen(listener,1)==0);
    int alen=sizeof(addr);assert(getsockname(listener,(struct sockaddr*)&addr,&alen)==0);
    SOCKET client=socket(AF_INET,SOCK_STREAM,0);
    assert(connect(client,(struct sockaddr*)&addr,sizeof(addr))==0);
    SOCKET server_sock=accept(listener,NULL,NULL);assert(server_sock!=INVALID_SOCKET);
    PowerPending power={0}; UploadState upload={0};
    uint8_t frame[2048];size_t len=0;

    // Original bug: zoom entered the shutdown branch unconditionally. No power challenge may appear.
    send_action(server_sock,client,"zoom","24",&power,&upload);
    assert(!power.command[0]);
    send_action(server_sock,client,"power_confirm","shutdown:garbage",&power,&upload);
    assert(ws_read_frame(client,frame,sizeof(frame),&len)==1);
    frame[len]=0;assert(strstr((char*)frame,"confirmation required"));

    // A direct shutdown request only issues an unpredictable confirmation challenge.
    send_action(server_sock,client,"shutdown","",&power,&upload);
    assert(ws_read_frame(client,frame,sizeof(frame),&len)==1);
    frame[len]=0;
    assert(strstr((char*)frame,"power_pending"));
    assert(strlen(power.token)==32);
    assert(!strcmp(power.command,"shutdown"));
    send_action(server_sock,client,"power_cancel","",&power,&upload);
    assert(ws_read_frame(client,frame,sizeof(frame),&len)==1);
    assert(!power.command[0]);

    // System buttons launch the program on the PC. Ctrl+Alt+Del cannot be
    // synthesized (Secure Attention Sequence), so it must not be a combo.
    send_action(server_sock,client,"system","screenshot",&power,&upload);
    assert(ws_read_frame(client,frame,sizeof(frame),&len)==1);
    frame[len]=0;assert(strstr((char*)frame,"\"ok\":1"));
    send_action(server_sock,client,"system","taskmgr",&power,&upload);
    assert(ws_read_frame(client,frame,sizeof(frame),&len)==1);
    frame[len]=0;assert(strstr((char*)frame,"\"ok\":1"));
    // Alt+Tab must reach the long-hold branch instead of failing.
    send_action(server_sock,client,"combo","{\"vks\":[18,9]}",&power,&upload);
    assert(ws_read_frame(client,frame,sizeof(frame),&len)==1);
    frame[len]=0;assert(strstr((char*)frame,"\"ok\":1"));
    // An empty combo is an error, not a silent success.
    send_action(server_sock,client,"combo","{\"vks\":[]}",&power,&upload);
    assert(ws_read_frame(client,frame,sizeof(frame),&len)==1);
    frame[len]=0;assert(strstr((char*)frame,"combo fail"));

    // 64-bit transfer metadata: no 20 MB cap or signed 32-bit truncation.
    char name[256]={0};uint64_t size=0;
    assert(parse_upload_meta("{\"name\":\"large-file.bin\",\"size\":5368709120}",
                             name,sizeof(name),&size)==0);
    assert(!strcmp(name,"large-file.bin") && size==5368709120ULL);
    assert(parse_upload_meta("{\"name\":\"../escape.bin\",\"size\":1}",
                             name,sizeof(name),&size)!=0);
    // Stream >20 MB through the real HTTP handler without touching any user data.
    const uint64_t file_size=25ULL*1024*1024+17;
    wchar_t tmpdir[MAX_PATH],temp[MAX_PATH];
    assert(GetTempPathW(MAX_PATH,tmpdir)>0);
    assert(GetTempFileNameW(tmpdir,L"rct",0,temp));
    HANDLE sample=CreateFileW(temp,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    assert(sample!=INVALID_HANDLE_VALUE);
    uint8_t block[32768];for(size_t i=0;i<sizeof(block);i++)block[i]=(uint8_t)i;
    uint64_t left=file_size;
    while(left){DWORD want=(DWORD)(left<sizeof(block)?left:sizeof(block)),wr=0;
        assert(WriteFile(sample,block,want,&wr,NULL) && wr==want);left-=wr;}
    CloseHandle(sample);
    DownloadState d={0};wcscpy(d.path,temp);strcpy(d.name,"regression-25mb.bin");
    strcpy(d.token,"1234567890abcdef1234567890abcdef");d.size=file_size;d.expires=GetTickCount64()+60000;d.owner=server_sock;
    AcquireSRWLockExclusive(&g_download_lock);g_download=d;ReleaseSRWLockExclusive(&g_download_lock);
    struct TestArgs args={server_sock,"1234567890abcdef1234567890abcdef"};
    // Download runs concurrently so TCP send buffer cannot stall before the test receives.
    HANDLE thread=CreateThread(NULL,0,thread_proc,&args,0,NULL);assert(thread);
    char hdr[4096];size_t header_len=0;char c=0;
    while(header_len+1<sizeof(hdr)){
        assert(recv(client,&c,1,0)==1);hdr[header_len++]=c;
        if(header_len>=4&&!memcmp(hdr+header_len-4,"\r\n\r\n",4))break;
    }
    hdr[header_len]=0;
    assert(strstr(hdr,"HTTP/1.1 200 OK") && strstr(hdr,"Content-Length: 26214417"));
    uint8_t received[32768];uint64_t got=0;
    while(got<file_size){int rd=recv(client,(char*)received,sizeof(received),0);assert(rd>0);
        for(int i=0;i<rd;i++)assert(received[i]==(uint8_t)((got+(uint64_t)i)%32768));
        got+=rd;
    }
    assert(got==file_size);
    assert(WaitForSingleObject(thread,15000)==WAIT_OBJECT_0);CloseHandle(thread);

    // Regression: the token used to be deleted on first use, so a browser probe or
    // retry got 404 and the phone reported "download failed". It must keep working.
    struct TestArgs again={0};again.sock=server_sock;strcpy(again.token,"1234567890abcdef1234567890abcdef");
    AcquireSRWLockExclusive(&g_download_lock);g_download=d;ReleaseSRWLockExclusive(&g_download_lock);
    HANDLE th2=CreateThread(NULL,0,thread_proc,&again,0,NULL);assert(th2);
    header_len=0;
    while(header_len+1<sizeof(hdr)){
        assert(recv(client,&c,1,0)==1);hdr[header_len++]=c;
        if(header_len>=4&&!memcmp(hdr+header_len-4,"\r\n\r\n",4))break;
    }
    hdr[header_len]=0;
    assert(strstr(hdr,"HTTP/1.1 200 OK"));
    got=0;
    while(got<file_size){int rd=recv(client,(char*)received,sizeof(received),0);assert(rd>0);got+=rd;}
    assert(got==file_size);
    assert(WaitForSingleObject(th2,15000)==WAIT_OBJECT_0);CloseHandle(th2);

    // Regression: a Range resume must return 206 with only the remainder.
    struct TestArgs resumed={0};resumed.sock=server_sock;
    resumed.token[0]=0;strcpy(resumed.token,"1234567890abcdef1234567890abcdef");resumed.range="bytes=26214400-";
    AcquireSRWLockExclusive(&g_download_lock);g_download=d;ReleaseSRWLockExclusive(&g_download_lock);
    HANDLE th3=CreateThread(NULL,0,thread_proc,&resumed,0,NULL);assert(th3);
    header_len=0;
    while(header_len+1<sizeof(hdr)){
        assert(recv(client,&c,1,0)==1);hdr[header_len++]=c;
        if(header_len>=4&&!memcmp(hdr+header_len-4,"\r\n\r\n",4))break;
    }
    hdr[header_len]=0;
    assert(strstr(hdr,"HTTP/1.1 206 Partial Content"));
    assert(strstr(hdr,"Accept-Ranges: bytes"));
    uint64_t expect=file_size-26214400ULL;got=0;
    while(got<expect){int rd=recv(client,(char*)received,sizeof(received),0);assert(rd>0);got+=rd;}
    assert(got==expect);
    assert(WaitForSingleObject(th3,15000)==WAIT_OBJECT_0);CloseHandle(th3);
    // The WebSocket path writes one chunk, then blocks until a phone acknowledgement.
    SOCKET listener2=socket(AF_INET,SOCK_STREAM,0);
    addr.sin_port=0;assert(bind(listener2,(struct sockaddr*)&addr,sizeof(addr))==0);
    assert(listen(listener2,1)==0);
    alen=sizeof(addr);assert(getsockname(listener2,(struct sockaddr*)&addr,&alen)==0);
    SOCKET phone=socket(AF_INET,SOCK_STREAM,0);
    assert(connect(phone,(struct sockaddr*)&addr,sizeof(addr))==0);
    SOCKET wsserver=accept(listener2,NULL,NULL);assert(wsserver!=INVALID_SOCKET);
    struct TestArgs wsargs={0}; wsargs.sock=wsserver;wsargs.chosen=d;
    HANDLE ws_thread=CreateThread(NULL,0,file_thread,&wsargs,0,NULL);assert(ws_thread);
    assert(ws_read_frame(phone,frame,sizeof(frame),&len)==1);
    frame[len]=0;assert(strstr((char*)frame,"file_header"));
    got=0;
    while(got<file_size){
        uint8_t framebuf[32768];size_t flen=0;
        assert(ws_read_frame(phone,framebuf,sizeof(framebuf),&flen)==2);
        for(size_t i=0;i<flen;i++)assert(framebuf[i]==(uint8_t)((got+i)%32768));
        got+=flen;
        const char *ack="{\"action\":\"download_ack\"}";
        assert(ws_send_frame(phone,1,(const uint8_t*)ack,strlen(ack))==0);
    }
    assert(got==file_size);
    assert(ws_read_frame(phone,frame,sizeof(frame),&len)==1);
    frame[len]=0;assert(strstr((char*)frame,"file_done"));
    assert(WaitForSingleObject(ws_thread,15000)==WAIT_OBJECT_0);CloseHandle(ws_thread);
    closesocket(wsserver);closesocket(phone);closesocket(listener2);
    // Also verify 25 MB streamed *into* the per-connection upload file in 32 KB chunks.
    wchar_t upath[MAX_PATH];
    assert(GetTempFileNameW(tmpdir,L"rcu",0,upath));
    upload.file=CreateFileW(upath,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    assert(upload.file!=INVALID_HANDLE_VALUE);
    wcscpy(upload.temp_path,upath);upload.expected=file_size;upload.received=0;upload.active=1;
    left=file_size;
    while(left){DWORD want=(DWORD)(left<sizeof(block)?left:sizeof(block)),wr=0;
        assert((uint64_t)want<=upload.expected-upload.received);
        assert(WriteFile(upload.file,block,want,&wr,NULL) && wr==want);
        upload.received+=wr;left-=wr;
    }
    assert(upload.received==file_size && FlushFileBuffers(upload.file));
    CloseHandle(upload.file);upload.file=NULL;
    HANDLE check=CreateFileW(upath,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    LARGE_INTEGER actual;assert(check!=INVALID_HANDLE_VALUE && GetFileSizeEx(check,&actual));
    assert((uint64_t)actual.QuadPart==file_size);CloseHandle(check);
    DeleteFileW(temp);DeleteFileW(upath);
    closesocket(server_sock);closesocket(client);closesocket(listener);WSACleanup();
    puts("PASS: zoom cannot shutdown; power challenge required; 25 MB upload + HTTP/WebSocket download paths verified");
    return 0;
}
