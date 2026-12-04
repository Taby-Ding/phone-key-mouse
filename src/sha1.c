// sha1.c - minimal SHA1 + Base64 encoder
#include "sha1.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t rol(uint32_t v, int c){ return (v<<c)|(v>>(32-c)); }

void sha1(const uint8_t *msg, size_t msg_len, uint8_t out[20]){
    uint32_t h0=0x67452301,h1=0xEFCDAB89,h2=0x98BADCFE,h3=0x10325476,h4=0xC3D2E1F0;
    size_t total_len = msg_len + 1; // +0x80
    size_t new_len = ((total_len + 8)/64 + 1)*64;
    uint8_t *buf = (uint8_t*)calloc(new_len,1);
    if(!buf){ memset(out,0,20); return; }
    memcpy(buf,msg,msg_len);
    buf[msg_len]=0x80;
    uint64_t bits=(uint64_t)msg_len*8;
    for(int i=0;i<8;i++) buf[new_len-1-i]=(bits>>(i*8))&0xff;
    for(size_t off=0; off<new_len; off+=64){
        uint32_t w[80];
        for(int i=0;i<16;i++){
            w[i]=((uint32_t)buf[off+i*4]<<24)|((uint32_t)buf[off+i*4+1]<<16)|((uint32_t)buf[off+i*4+2]<<8)|(uint32_t)buf[off+i*4+3];
        }
        for(int i=16;i<80;i++) w[i]=rol(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
        uint32_t a=h0,b=h1,c=h2,d=h3,e=h4;
        for(int i=0;i<80;i++){
            uint32_t f,k;
            if(i<20){f=(b&c)|((~b)&d);k=0x5A827999;}
            else if(i<40){f=b^c^d;k=0x6ED9EBA1;}
            else if(i<60){f=(b&c)|(b&d)|(c&d);k=0x8F1BBCDC;}
            else {f=b^c^d;k=0xCA62C1D6;}
            uint32_t t=rol(a,5)+f+e+k+w[i];
            e=d;d=c;c=rol(b,30);b=a;a=t;
        }
        h0+=a;h1+=b;h2+=c;h3+=d;h4+=e;
    }
    free(buf);
    uint32_t hs[5]={h0,h1,h2,h3,h4};
    for(int i=0;i<5;i++) for(int j=0;j<4;j++) out[i*4+j]=(hs[i]>>(24-j*8))&0xff;
}

static const char b64tab[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
void base64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap){
    size_t o=0;
    for(size_t i=0;i<in_len;i+=3){
        uint32_t n=(uint32_t)in[i]<<16;
        if(i+1<in_len)n|=(uint32_t)in[i+1]<<8;
        if(i+2<in_len)n|=in[i+2];
        if(o+4<out_cap){
            out[o++]=b64tab[(n>>18)&63]; out[o++]=b64tab[(n>>12)&63];
            out[o++]=(i+1<in_len)?b64tab[(n>>6)&63]:'=';
            out[o++]=(i+2<in_len)?b64tab[n&63]:'=';
        }
    }
    if(o<out_cap) out[o]=0;
}