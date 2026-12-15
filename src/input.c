// input.c - keyboard/mouse simulation via SendInput
#include "input.h"
#include <windows.h>
#include <string.h>
#include <stdlib.h>

static void make_kbinput(WORD vk, DWORD flags, KEYBDINPUT *ki){
    memset(ki,0,sizeof(*ki));
    ki->wVk=vk; ki->dwFlags=flags;
    ki->time=0; ki->dwExtraInfo=0;
}
int sim_key_down(uint16_t vk){
    KEYBDINPUT ki; INPUT in;
    make_kbinput((WORD)vk,0,&ki);
    in.type=INPUT_KEYBOARD; in.ki=ki;
    return SendInput(1,&in,sizeof(INPUT))==1?0:-1;
}
int sim_key_up(uint16_t vk){
    KEYBDINPUT ki; INPUT in;
    make_kbinput((WORD)vk,KEYEVENTF_KEYUP,&ki);
    in.type=INPUT_KEYBOARD; in.ki=ki;
    return SendInput(1,&in,sizeof(INPUT))==1?0:-1;
}
int sim_key_tap(uint16_t vk){
    if(sim_key_down(vk)!=0) return -1;
    Sleep(5);
    return sim_key_up(vk);
}

// UTF-8 -> UTF-16 -> send as unicode KEYEVENTF_UNICODE
int sim_text(const char *utf8){
    if(!utf8||!*utf8) return 0;
    int wlen=MultiByteToWideChar(CP_UTF8,0,utf8,-1,NULL,0);
    if(wlen<=0) return -1;
    wchar_t *w=(wchar_t*)malloc((size_t)wlen*sizeof(wchar_t));
    if(!w) return -1;
    MultiByteToWideChar(CP_UTF8,0,utf8,-1,w,wlen);
    for(int i=0;i<wlen-1;i++){ // -1 skip null
        INPUT in; memset(&in,0,sizeof(in));
        in.type=INPUT_KEYBOARD;
        in.ki.wScan=(WORD)w[i];
        in.ki.dwFlags=KEYEVENTF_UNICODE;
        SendInput(1,&in,sizeof(INPUT));
        memset(&in,0,sizeof(in));
        in.type=INPUT_KEYBOARD;
        in.ki.wScan=(WORD)w[i];
        in.ki.dwFlags=KEYEVENTF_UNICODE|KEYEVENTF_KEYUP;
        SendInput(1,&in,sizeof(INPUT));
        Sleep(2);
    }
    free(w);
    return 0;
}

int sim_mouse_move(int dx,int dy,int absolute,int sx,int sy){
    INPUT in; memset(&in,0,sizeof(in));
    in.type=INPUT_MOUSE;
    if(absolute){
        in.mi.dwFlags=MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_MOVE;
        // Map 0..sx,0..sy to 0..65535
        in.mi.dx=(LONG)((sx>0?(dx*65535/sx):0));
        in.mi.dy=(LONG)((sy>0?(dy*65535/sy):0));
        // caller passes absolute coords in dx,dy and screen size in sx,sy
        in.mi.dx=(LONG)(((double)dx/(double)(sx>0?sx:1))*65535.0);
        in.mi.dy=(LONG)(((double)dy/(double)(sy>0?sy:1))*65535.0);
    } else {
        in.mi.dwFlags=MOUSEEVENTF_MOVE;
        in.mi.dx=dx; in.mi.dy=dy;
    }
    return SendInput(1,&in,sizeof(INPUT))==1?0:-1;
}

int sim_mouse_button(int button,int down){
    INPUT in; memset(&in,0,sizeof(in));
    in.type=INPUT_MOUSE;
    DWORD f=0;
    if(button==1) f=down?MOUSEEVENTF_LEFTDOWN:MOUSEEVENTF_LEFTUP;
    else if(button==2) f=down?MOUSEEVENTF_RIGHTDOWN:MOUSEEVENTF_RIGHTUP;
    else if(button==3) f=down?MOUSEEVENTF_MIDDLEDOWN:MOUSEEVENTF_MIDDLEUP;
    else return -1;
    in.mi.dwFlags=f;
    return SendInput(1,&in,sizeof(INPUT))==1?0:-1;
}

int sim_mouse_scroll(int dx,int dy){
    INPUT in[2]; int n=0;
    if(dy!=0){ memset(&in[n],0,sizeof(INPUT)); in[n].type=INPUT_MOUSE; in[n].mi.dwFlags=MOUSEEVENTF_WHEEL; in[n].mi.mouseData=(DWORD)dy; n++; }
    if(dx!=0){ memset(&in[n],0,sizeof(INPUT)); in[n].type=INPUT_MOUSE; in[n].mi.dwFlags=MOUSEEVENTF_HWHEEL; in[n].mi.mouseData=(DWORD)dx; n++; }
    if(n==0) return 0;
    return SendInput((UINT)n,in,sizeof(INPUT))==n?0:-1;
}

// Media/extended keys. These require KEYEVENTF_EXTENDEDKEY on most keyboards.
int sim_media_key(const char *name){
    if(!name||!*name) return -1;
    WORD vk=0;
    if(!strcmp(name,"vol_up")) vk=VK_VOLUME_UP;
    else if(!strcmp(name,"vol_down")) vk=VK_VOLUME_DOWN;
    else if(!strcmp(name,"mute")) vk=VK_VOLUME_MUTE;
    else if(!strcmp(name,"play_pause")) vk=VK_MEDIA_PLAY_PAUSE;
    else if(!strcmp(name,"prev_track")) vk=VK_MEDIA_PREV_TRACK;
    else if(!strcmp(name,"next_track")) vk=VK_MEDIA_NEXT_TRACK;
    else if(!strcmp(name,"stop")) vk=VK_MEDIA_STOP;
    else if(!strcmp(name,"browser_home")) vk=VK_BROWSER_HOME;
    else if(!strcmp(name,"browser_back")) vk=VK_BROWSER_BACK;
    else if(!strcmp(name,"browser_forward")) vk=VK_BROWSER_FORWARD;
    else if(!strcmp(name,"launch_mail")) vk=VK_LAUNCH_MAIL;
    else if(!strcmp(name,"calculator")) vk=0xB5; /* VK_LAUNCH_CALC */
    else return -1;
    INPUT in[2]; memset(in,0,sizeof(in));
    in[0].type=INPUT_KEYBOARD; in[0].ki.wVk=vk; in[0].ki.dwFlags=KEYEVENTF_EXTENDEDKEY;
    in[1].type=INPUT_KEYBOARD; in[1].ki.wVk=vk; in[1].ki.dwFlags=KEYEVENTF_EXTENDEDKEY|KEYEVENTF_KEYUP;
    SendInput(2,in,sizeof(INPUT));
    return 0;
}

// Combo: hold vks[0..n-2], tap last, keep modifiers held for hold_ms, release.
// The hold matters for Alt+Tab: releasing Alt immediately makes the window
// switcher flash and close before it can commit a selection.
#ifndef REMOTE_CONTROL_TEST
#define REMOTE_CONTROL_TEST 0
#endif
#if !REMOTE_CONTROL_TEST
int sim_combo_hold(const int *vks,int n,int hold_ms){
    if(!vks||n<=0||n>16) return -1;
    if(hold_ms<0) hold_ms=0;
    if(n==1) return sim_key_tap((uint16_t)vks[0]);
    for(int i=0;i<n-1;i++) sim_key_down((uint16_t)vks[i]);
    Sleep(20);
    sim_key_tap((uint16_t)vks[n-1]);
    Sleep((DWORD)hold_ms);
    for(int i=n-2;i>=0;i--) sim_key_up((uint16_t)vks[i]);
    return 0;
}
#else
// Regression tests must never inject real keyboard input into the host machine.
int sim_combo_hold(const int *vks,int n,int hold_ms){
    if(!vks||n<=0||n>16) return -1;
    if(hold_ms<0) return -1;
    return 0;
}
#endif
int sim_combo(const int *vks,int n){
    return sim_combo_hold(vks,n,30);
}