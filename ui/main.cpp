#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <windowsx.h>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <filesystem>
#include <functional>
#include <algorithm>
#include "vm.hpp"
using namespace lab;
using namespace std;
#include "app.hpp"
#include "views.hpp"

LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_CREATE:{
        win=w;
        edit=CreateWindowW(L"EDIT",L"C 144 W 5 77 R 16 R 32 R 48 R 64 R 80 R 96 R 112 R 128 R 5",
            WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,0,0,1,1,w,nullptr,nullptr,nullptr);
        SendMessage(edit,EM_SETLIMITTEXT,120000,0);
        return 0;
    }
    case WM_SIZE:{
        if(wp==SIZE_MINIMIZED)return 0;
        width=LOWORD(lp);height=HIWORD(lp);
        MoveWindow(edit,30*width/W,136*height/H,816*width/W,24*height/H,TRUE);
        static HFONT input;
        if(input)DeleteObject(input);
        input=CreateFontW(-18*height/H,0,0,0,400,0,0,0,DEFAULT_CHARSET,0,0,0,0,L"Consolas");
        SendMessage(edit,WM_SETFONT,(WPARAM)input,TRUE);
        return 0;
    }
    case WM_GETMINMAXINFO:
        ((MINMAXINFO*)lp)->ptMinTrackSize={865,590};return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{
        PAINTSTRUCT ps;auto dc=BeginPaint(w,&ps);
        draw(dc);EndPaint(w,&ps);return 0;
    }
    case WM_MOUSEWHEEL:
        scroll=max(0,scroll+(GET_WHEEL_DELTA_WPARAM(wp)>0?-1:1));refresh();return 0;
    case WM_LBUTTONDOWN:{
        POINT p={GET_X_LPARAM(lp)*W/width,GET_Y_LPARAM(lp)*H/height};
        SetFocus(w);
        for(auto button:buttons)if(PtInRect(&button.box,p)){invokeAction(button.fn);break;}
        return 0;
    }
    case WM_TIMER:if(running)invokeAction(stepOnce);return 0;
    case WM_DESTROY:pauseRun();PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
int WINAPI WinMain(HINSTANCE h,HINSTANCE,LPSTR args,int){
    SetProcessDPIAware();
    WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=h;wc.lpszClassName=L"PagingLab";
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW);wc.style=CS_HREDRAW|CS_VREDRAW;
    RegisterClassW(&wc);
    RECT work{};SystemParametersInfo(SPI_GETWORKAREA,0,&work,0);
    int x=min(1320L,work.right-work.left-30),y=min(925L,work.bottom-work.top-35);
    auto hwnd=CreateWindowW(wc.lpszClassName,L"页式虚拟存储管理系统   /   27",
        WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,(work.right-x)/2,(work.bottom-y)/2,x,y,nullptr,nullptr,h,nullptr);
    if(!hwnd)return 1;
    if(string(args)=="--preview")return preview();
    ShowWindow(hwnd,SW_SHOW);UpdateWindow(hwnd);
    MSG msg;
    while(GetMessageW(&msg,nullptr,0,0)>0){
        if(msg.message==WM_KEYDOWN){
            if(msg.wParam==VK_F6){pauseRun();invokeAction(stepOnce);continue;}
            if(msg.wParam==VK_F5){invokeAction(toggle);continue;}
            if(msg.wParam==VK_RETURN && msg.hwnd==edit){invokeAction(submit);continue;}
        }
        TranslateMessage(&msg);DispatchMessageW(&msg);
    }
    return 0;
}

