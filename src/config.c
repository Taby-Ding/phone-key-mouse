// config.c - load macros/port from macros.json next to exe
#include "config.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

MacroKey g_macros[MAX_MACROS];
int g_macro_count=0;
int g_port=8765;

// tiny JSON scanner: find "name":"..." and "keys":"..." pairs inside "macros":[ ... ]
static void jstr(const char *s,const char *key,char *out,size_t cap){
    char pat[64]; snprintf(pat,sizeof(pat),"\"%s\"",key);
    const char *p=strstr(s,pat);
    out[0]=0;
    if(!p) return;
    p+=strlen(pat);
    while(*p&&*p!=':')p++;
    if(*p)p++;
    while(*p==' '||*p=='\t')p++;
    if(*p!='"')return;
    p++;
    size_t i=0;
    while(*p&&*p!='"'&&i+1<cap){
        if(*p=='\\'&&p[1]){
            char c=p[1];
            if(c=='n')out[i++]='\n';
            else if(c=='t')out[i++]='\t';
            else if(c=='r')out[i++]='\r';
            else out[i++]=c;
            p+=2;
        } else out[i++]=*p++;
    }
    out[i]=0;
}

void config_load(void){
    g_macro_count=0;
    g_port=8765;
    char path[MAX_PATH],dir[MAX_PATH];
    GetModuleFileNameA(NULL,path,MAX_PATH);
    // dir = up to last slash
    char *sl=strrchr(path,'\\'); if(sl){ *(sl+1)=0; }
    strncpy(dir,path,MAX_PATH);
    strncat(dir,"macros.json",MAX_PATH-strlen(dir)-1);

    FILE *f=fopen(dir,"rb");
    if(!f){ 
        // defaults
        strcpy(g_macros[0].name,"回车"); strcpy(g_macros[0].keys,"[13]");
        strcpy(g_macros[1].name,"全屏"); strcpy(g_macros[1].keys,"[122]");
        strcpy(g_macros[2].name,"复制"); strcpy(g_macros[2].keys,"[17,67]");
        strcpy(g_macros[3].name,"粘贴"); strcpy(g_macros[3].keys,"[17,86]");
        g_macro_count=4;
        return;
    }
    fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
    if(sz<0||sz>65536){ fclose(f); return; }
    char *buf=(char*)malloc((size_t)sz+1);
    fread(buf,1,(size_t)sz,f); buf[sz]=0; fclose(f);

    // port
    const char *pp=strstr(buf,"\"port\"");
    if(pp){
        int v=0; const char*q=pp; while(*q&&*q!=':')q++; q++;
        while(*q>='0'&&*q<='9'){ v=v*10+(*q-'0'); q++; }
        if(v>0&&v<65536) g_port=v;
    }
    // macros: split by "name"
    const char *cur=buf;
    while(g_macro_count<MAX_MACROS){
        const char *n=strstr(cur,"\"name\"");
        if(!n) break;
        const char *kp=strstr(n,"\"keys\"");
        if(!kp){ break; }
        // find end of this object (next "name" or end)
        const char *nextn=strstr(kp,"\"name\"");
        jstr(n,"name",g_macros[g_macro_count].name,32);
        jstr(n,"keys",g_macros[g_macro_count].keys,128);
        if(g_macros[g_macro_count].name[0]&&g_macros[g_macro_count].keys[0]) g_macro_count++;
        cur=kp;
        if(!nextn) break;
    }
    free(buf);
    if(g_macro_count==0){
        strcpy(g_macros[0].name,"回车"); strcpy(g_macros[0].keys,"[13]");
        g_macro_count=1;
    }
}

void config_save(void){
    char path[MAX_PATH];
    GetModuleFileNameA(NULL,path,MAX_PATH);
    char *sl=strrchr(path,'\\'); if(sl){ *(sl+1)=0; }
    strncat(path,"macros.json",MAX_PATH-strlen(path)-1);
    FILE *f=fopen(path,"wb");
    if(!f) return;
    fprintf(f,"{\"macros\":[");
    for(int i=0;i<g_macro_count;i++){
        // escape name minimally (names are user-typed)
        fprintf(f,"%s{\"name\":\"",i?",":"");
        for(const char *p=g_macros[i].name;*p;p++){
            unsigned char c=(unsigned char)*p;
            if(c=='"'||c=='\\') fprintf(f,"\\%c",c);
            else if(c<0x20) fprintf(f,"\\u%04x",c);
            else fputc(c,f);
        }
        fprintf(f,"\",\"keys\":\"%s\"}",g_macros[i].keys);
    }
    fprintf(f,"]}");
    fclose(f);
}