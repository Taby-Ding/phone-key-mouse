// wsock.c - WebSocket handshake + frame IO + LAN-IP discovery
#include "wsock.h"
#include "sha1.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

static int ip_is_private(unsigned a){
    unsigned o1=(a>>24)&0xFF, o2=(a>>16)&0xFF;
    if(o1==10) return 1;
    if(o1==192&&o2==168) return 1;
    if(o1==172&&o2>=16&&o2<=31) return 1;
    return 0;
}

int get_lan_ip(char *out, size_t out_cap){
    // Enumerate local adapters and prefer a private IPv4 (192.168/10/172.16-31).
    // The old approach probed an external address (8.8.8.8); on a PC with no
    // default route / behind a virtual adapter it returned 127.0.0.1 or a
    // 169.254.x.x link-local, making the QR URL unreachable from the phone.
    ULONG bufsize=16384;
    PIP_ADAPTER_ADDRESSES paa=NULL;
    for(int tries=0;tries<3;tries++){
        paa=(PIP_ADAPTER_ADDRESSES)malloc(bufsize);
        if(!paa){ strncpy(out,"127.0.0.1",out_cap); return -1; }
        ULONG r=GetAdaptersAddresses(AF_INET,GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST|GAA_FLAG_SKIP_DNS_SERVER,NULL,paa,&bufsize);
        if(r==NO_ERROR) break;
        free(paa); paa=NULL;
        if(r!=ERROR_BUFFER_OVERFLOW){ strncpy(out,"127.0.0.1",out_cap); return -1; }
    }
    if(!paa){ strncpy(out,"127.0.0.1",out_cap); return -1; }
    char best[64]="127.0.0.1"; int best_score=-1;
    for(PIP_ADAPTER_ADDRESSES a=paa;a;a=a->Next){
        if(a->OperStatus!=IfOperStatusUp) continue;
        for(IP_ADAPTER_UNICAST_ADDRESS *u=a->FirstUnicastAddress;u;u=u->Next){
            if(u->Address.lpSockaddr->sa_family!=AF_INET) continue;
            struct sockaddr_in *sin=(struct sockaddr_in*)u->Address.lpSockaddr;
            unsigned ip=ntohl(sin->sin_addr.s_addr);
            if((ip>>24)==127) continue;
            if((ip>>16)==0xA9FE) continue;
            char buf[64]; inet_ntop(AF_INET,&sin->sin_addr,buf,sizeof(buf));
            int score=ip_is_private(ip)?2:0;
            if(score>best_score){ best_score=score; strncpy(best,buf,sizeof(best)); best[sizeof(best)-1]=0; }
        }
    }
    free(paa);
    strncpy(out,best,out_cap); out[out_cap-1]=0;
    return best_score>=0?0:-1;
}

static int recv_all(SOCKET s, void *buf, size_t len){
    uint8_t *p=(uint8_t*)buf; size_t got=0;
    while(got<len){
        int r=recv(s,(char*)(p+got),(int)(len-got),0);
        if(r<=0) return -1;
        got+=r;
    }
    return 0;
}
static int send_all(SOCKET s, const void *buf, size_t len){
    const uint8_t *p=(const uint8_t*)buf; size_t sent=0;
    while(sent<len){
        int r=send(s,(const char*)(p+sent),(int)(len-sent),0);
        if(r<=0) return -1;
        sent+=r;
    }
    return 0;
}

int ws_handshake(SOCKET s, const char *req){
    // req uses '\n' as line separator (built by handle_client).
    const char *key_hdr="Sec-WebSocket-Key:";
    const char *p=strstr(req,key_hdr);
    if(!p) return -1;
    p+=strlen(key_hdr);
    while(*p==' '||*p=='\t') p++;
    const char *e=strchr(p,'\n');
    if(!e) e=p+strlen(p);
    char key[128];
    size_t kl=(size_t)(e-p); if(kl>=sizeof(key)) kl=sizeof(key)-1;
    memcpy(key,p,kl); key[kl]=0;
    // strip trailing spaces
    while(kl>0&&(key[kl-1]==' '||key[kl-1]=='\t')) key[--kl]=0;

    char accept_src[256];
    snprintf(accept_src,sizeof(accept_src),"%s%s",key,WS_MAGIC);
    uint8_t digest[20]; sha1((uint8_t*)accept_src,strlen(accept_src),digest);
    char accept[64]; base64_encode(digest,20,accept,sizeof(accept));

    char resp[256];
    int rl=snprintf(resp,sizeof(resp),
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n"
        "\r\n",accept);
    return send_all(s,resp,(size_t)rl);
}

int http_send_response(SOCKET s, int code, const char *ctype, const uint8_t *body, size_t body_len){
    const char *status="OK";
    switch(code){case 200:status="OK";break;case 400:status="Bad Request";break;case 404:status="Not Found";break;case 500:status="Internal Server Error";break;}
    char hdr[512];
    int hl=snprintf(hdr,sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store\r\n"
        "\r\n",code,status,ctype,body_len);
    if(send_all(s,hdr,(size_t)hl)!=0) return -1;
    if(body_len>0) return send_all(s,body,body_len);
    return 0;
}

int ws_send_frame(SOCKET s, int opcode, const uint8_t *data, size_t len){
    uint8_t hdr[10]; int hl=0;
    hdr[hl++]=0x80|opcode; // FIN + opcode
    if(len<126){ hdr[hl++]=(uint8_t)len; }
    else if(len<65536){ hdr[hl++]=126; hdr[hl++]=(len>>8)&0xff; hdr[hl++]=(len)&0xff; }
    else { hdr[hl++]=127; for(int i=7;i>=0;i--) hdr[hl++]=(len>>(i*8))&0xff; }
    if(send_all(s,hdr,(size_t)hl)!=0) return -1;
    if(len>0) return send_all(s,data,len);
    return 0;
}

int ws_read_frame(SOCKET s, uint8_t *buf, size_t buf_cap, size_t *out_len){
    uint8_t h2[2];
    if(recv_all(s,h2,2)!=0) return -1;
    int fin=(h2[0]&0x80)?1:0;
    int opcode=h2[0]&0x0f;
    int masked=(h2[1]&0x80)?1:0;
    size_t plen=h2[1]&0x7f;
    if(plen==126){ uint8_t b[2]; if(recv_all(s,b,2)!=0)return -1; plen=(b[0]<<8)|b[1]; }
    else if(plen==127){ uint8_t b[8]; if(recv_all(s,b,8)!=0)return -1; plen=0; for(int i=0;i<8;i++) plen=(plen<<8)|b[i]; }
    if(plen>WS_MAX_FRAME) return -2;
    uint8_t mask[4]={0,0,0,0};
    if(masked){ if(recv_all(s,mask,4)!=0) return -1; }
    if(plen>buf_cap) return -2;
    if(recv_all(s,buf,plen)!=0) return -1;
    if(masked){ for(size_t i=0;i<plen;i++) buf[i]^=mask[i&3]; }

    // Handle control frames inline
    if(opcode==0x8){ // close
        return -1;
    }
    if(opcode==0x9){ // ping -> pong
        ws_send_frame(s,0xA,buf,plen);
        return ws_read_frame(s,buf,buf_cap,out_len); // read next
    }
    if(opcode==0xA){ // pong, ignore
        return ws_read_frame(s,buf,buf_cap,out_len);
    }
    if(opcode==0x0){ // continuation not expected here (we don't fragment inbound)
        return -2;
    }
    (void)fin;
    *out_len=plen;
    return opcode;
}