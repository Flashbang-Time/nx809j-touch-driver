/* SPDX-License-Identifier: GPL-2.0-only
 * ARM64 WinPE test window. Only messages delivered to this window draw ink.
 * No global hooks, raw HID reads or simulated input here. */
#define WIN32_LEAN_AND_MEAN
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winerror.h>
#include <wingdi.h>
#include <winuser.h>

/* This freestanding app has no CRT startup object. ARM64 PE build 28000
 * rejects the image before entry without a load configuration directory. */
static ULONG_PTR cookie=0x00002b992ddfa232ULL;
/* Keep the 328-byte layout used by the tested PE image even with the
 * 22621 SDK, whose definition ends at GuardMemcpyFunctionPointer. */
typedef union {
    IMAGE_LOAD_CONFIG_DIRECTORY64 fields;
    ULONGLONG storage[41];
} NxLoadConfig;
const NxLoadConfig _load_config_used={
    .fields={.Size=sizeof(NxLoadConfig), .SecurityCookie=(ULONGLONG)&cookie}
};

#define INK RGB(61,230,188)
#define FG RGB(244,249,255)
#define DIM RGB(165,188,216)
#define ACCENT RGB(255,196,97)
#define BG RGB(10,21,36)
#define PANEL RGB(19,38,61)
#define LOGPATH L"X:\\TouchLogs\\events.txt"
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
static int w,h,u;
static HDC back,canvas;
static HBITMAP image,strokes;
static HFONT small,big;
static unsigned down,moveCount,up,cancelled,mouseDown,mouseMove,mouseUp,other;
static int x,y,held,hits,nativeHeld,nativePeak;
static DWORD driverPeak;
static const COLORREF colors[] = {
    INK,ACCENT,RGB(244,114,182),RGB(96,165,250),RGB(196,181,253),
    RGB(190,242,100),RGB(251,146,60),RGB(103,232,249),RGB(252,165,165),FG
};
static DWORD stage,frames,fingers,raw,scaled,range,hid,errors,releases,features,active,dev,mouseMode;
static RECT keys[2];
static WCHAR buf[256];
static DWORD startTick;
typedef struct { UINT id; int x,y; BOOL live,mouse; POINT origin; } Track;
static Track tracks[12];
static void checkpoint(const char *text) {
    DWORD wrote;
    HANDLE f=CreateFileW(L"X:\\TouchLogs\\window.txt",GENERIC_WRITE,FILE_SHARE_READ,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if(f!=INVALID_HANDLE_VALUE){WriteFile(f,text,lstrlenA(text),&wrote,NULL);CloseHandle(f);}
}

static void fill(HDC dc,int a,int b,int c,int d,COLORREF color) {
    RECT r;
    r.left=a; r.top=b; r.right=c; r.bottom=d;
    SetDCBrushColor(dc,color);
    FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
}
static void label(int a,int b,int c,int d,HFONT font,COLORREF color,const WCHAR *s,UINT align) {
    RECT r;
    r.left=a; r.top=b; r.right=c; r.bottom=d;
    SelectObject(back,font);
    SetTextColor(back,color);
    DrawTextW(back,s,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|align);
}
static void row(int n,COLORREF color,const WCHAR *s) {
    label(u, (n+3)*u,w-u,(n+4)*u,small,color,s,DT_LEFT);
}
static DWORD value(HKEY k,const WCHAR *s) {
    DWORD v=0,t=0,sz=sizeof(v);
    if(RegQueryValueExW(k,s,NULL,&t,(BYTE*)&v,&sz)!=ERROR_SUCCESS || t!=REG_DWORD || sz!=4) return 0;
    return v;
}
static void sample(void) {
    HKEY k;
    dev=GetSystemMetrics(SM_DIGITIZER);
    if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Services\\NxSynaTouch\\Parameters",0,KEY_QUERY_VALUE,&k)==ERROR_SUCCESS) {
        stage=value(k,L"NXStage"); frames=value(k,L"NXFrames"); fingers=value(k,L"NXContacts");
        scaled=value(k,L"NXHidXY"); raw=value(k,L"NXLastXY"); range=value(k,L"NXRawMax");
        errors=value(k,L"NXBusErrors"); hid=value(k,L"NXHid"); releases=value(k,L"NXReleases");
        features=value(k,L"NXFeatures"); active=value(k,L"NXActive");
        driverPeak=value(k,L"NXPeakTips");
        mouseMode=value(k,L"NXMouseMode");
        RegCloseKey(k);
    }
}
static void save(void) {
    char text[1024];
    DWORD wrote;
    int len=wsprintfA(text,"TouchCheck 0.5.8 %dx%d digitizer %x stage %lu mouse mode %lu\r\n"
       "Touch down %u move %u up %u cancel %u other %u\r\nMouse down %u move %u up %u\r\n"
       "Last screen %d %d buttons %d held %d live %d peak %d driverPeak %lu\r\n"
       "Raw %lu %lu range %lu %lu HID %lu %lu status %08lX active %lu releases %lu features %lu errors %lu\r\n",
       w,h,dev,stage,mouseMode,down,moveCount,up,cancelled,other,mouseDown,mouseMove,mouseUp,x,y,hits,held,nativeHeld,nativePeak,driverPeak,
       raw>>16,raw&65535,range>>16,range&65535,scaled>>16,scaled&65535,hid,active,releases,features,errors);
    HANDLE f=CreateFileW(LOGPATH,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if(f!=INVALID_HANDLE_VALUE){WriteFile(f,text,(DWORD)len,&wrote,NULL);CloseHandle(f);}
}
static void paint(HWND window) {
    PAINTSTRUCT ps;
    HDC dc=BeginPaint(window,&ps);
    int i;
    const WCHAR *state = stage!=100 ? L"Starting the touchscreen" :
                         down ? (up ? L"Windows received touch" : L"Touch down in Windows") :
                         mouseDown ? (mouseUp?L"Windows received clicks":L"Pointer down in Windows") :
                         fingers ? L"Driver sees a finger" : L"Draw a line, then lift";
    BitBlt(back,0,0,w,h,canvas,0,0,SRCCOPY);
    fill(back,0,0,w,9*u+u/2,PANEL);
    label(u,u/4,w-u,u+u/4,small,DIM,stage!=100 ? L"NX809J   /   TOUCH CHECK   0.5.8" :
          mouseMode ? L"NX809J   /   0.5.8   /   ONE FINGER AS MOUSE" :
          L"NX809J   /   0.5.8   /   NATIVE TOUCH",DT_LEFT);
    label(u,u,w-u,3*u,big,down?INK:mouseDown?ACCENT:FG,state,DT_LEFT);
    wsprintfW(buf,L"Touch     %u down   %u move   %u up",down,moveCount,up);
    row(mouseMode?1:0,mouseMode?DIM:INK,buf);
    wsprintfW(buf,L"Mouse     %u down   %u move   %u up",mouseDown,mouseMove,mouseUp);
    if(!mouseMode)
        wsprintfW(buf,L"Live %d   Peak %d/10   Driver %lu/10",nativeHeld,nativePeak,driverPeak);
    row(mouseMode?0:1,ACCENT,buf);
    wsprintfW(buf,L"Screen    %d, %d    /    %d x %d   d%02X",x,y,w,h,dev);
    row(2,FG,buf);
    wsprintfW(buf,L"Raw       %lu, %lu    /    %lu x %lu",raw>>16,raw&65535,range>>16,range&65535);
    row(3,DIM,buf);
    wsprintfW(buf,L"HID       %lu, %lu    tips %lu   lifts %lu",scaled>>16,scaled&65535,active,releases);
    row(4,DIM,buf);
    wsprintfW(buf,L"Stage %lu   frames %lu   bus %lu   feat %lu",stage,frames,errors,features);
    row(5,DIM,buf);
    for(i=0;i<2;++i){
        RECT *r=&keys[i];
        BOOL lit=!!(hits&(1<<i));
        fill(back,r->left,r->top,r->right,r->bottom,lit?INK:RGB(37,71,109));
        label(r->left,r->top,r->right,r->bottom,big,lit?BG:FG,
            i?(lit?L"B   OK":L"Tap B"):(lit?L"A   OK":L"Tap A"),DT_CENTER);
    }
    wsprintfW(buf,L"Drag across the grid    /    %lu s",(GetTickCount()-startTick)/1000);
    label(u,h-2*u,w-6*u,h-u/3,small,DIM,buf,DT_LEFT);
    label(w-6*u,h-2*u,w-u,h-u/3,small,FG,L"Console",DT_RIGHT);
    if(mouseMode && mouseDown) {
        HGDIOBJ old=SelectObject(back,GetStockObject(DC_BRUSH));
        SelectObject(back,GetStockObject(NULL_PEN));
        SetDCBrushColor(back,held?FG:INK);
        Ellipse(back,x-u/3,y-u/3,x+u/3+1,y+u/3+1);
        SelectObject(back,old);
    }
    for(i=0;i<(int)COUNT(tracks);++i){
        Track *t=&tracks[i];
        if(!t->live || t->mouse)continue;
        fill(back,t->x-u/3,t->y-u/3,t->x+u/3,t->y+u/3,colors[i%COUNT(colors)]);
    }
    BitBlt(dc,ps.rcPaint.left,ps.rcPaint.top,ps.rcPaint.right-ps.rcPaint.left,
           ps.rcPaint.bottom-ps.rcPaint.top,back,ps.rcPaint.left,ps.rcPaint.top,SRCCOPY);
    EndPaint(window,&ps);
}
static void point(HWND win,UINT id,POINT p,int action,BOOL mouse) {
    int i;
    Track *t=NULL,*freeSlot=NULL;
    COLORREF color=mouse?ACCENT:INK;
    for(i=0;i<(int)COUNT(tracks);++i){
        if(tracks[i].live && tracks[i].mouse==mouse && tracks[i].id==id)t=&tracks[i];
        if(!tracks[i].live)freeSlot=&tracks[i];
    }
    if(!t && action==1)t=freeSlot;
    if(!t)return;
    if(!mouse)color=colors[(t-tracks)%COUNT(colors)];
    x=p.x; y=p.y;
    if(action==1){
        if(!t->live){
            ++held;
            if(!mouse && ++nativeHeld>nativePeak)nativePeak=nativeHeld;
        }
        t->mouse=mouse;
        t->live=TRUE; t->id=id; t->origin=p;
        t->x=x;t->y=y;
    }
    if(action==3){
        for(i=0;i<2;++i)
            if(PtInRect(&keys[i],p) && PtInRect(&keys[i],t->origin)) hits|=1<<i;
        if(t->origin.y>=h-2*u && y>=h-2*u && x>=w-5*u && t->origin.x>=w-5*u)
            PostMessageW(win,WM_CLOSE,0,0);
    }
    if(action==3 || action==4){ t->live=FALSE; --held; if(!mouse)--nativeHeld; }
    if(action!=4){
        HPEN pen=CreatePen(PS_SOLID,max(3,u/7),color);
        HGDIOBJ old=SelectObject(canvas,pen);
        MoveToEx(canvas,t->x,t->y,NULL);
        LineTo(canvas,x,y);
        SelectObject(canvas,old); DeleteObject(pen);
        fill(canvas,x-u/14,y-u/14,x+u/14+1,y+u/14+1,color);
    }
    t->x=x;t->y=y;
    InvalidateRect(win,NULL,FALSE);
}
static LRESULT CALLBACK proc(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
    POINT p;
    UINT id;
    POINTER_INPUT_TYPE kind;
    p.x=(short)LOWORD(lp); p.y=(short)HIWORD(lp);
    switch(msg) {
    case WM_POINTERDOWN: case WM_POINTERUPDATE: case WM_POINTERUP:
        id=GET_POINTERID_WPARAM(wp);
        if(!GetPointerType(id,&kind) || kind!=PT_TOUCH){ ++other; return 0; }
        ScreenToClient(window,&p);
        if(IS_POINTER_CANCELED_WPARAM(wp)){++cancelled;point(window,id,p,4,FALSE);}
        else if(msg==WM_POINTERDOWN){++down;point(window,id,p,1,FALSE);}
        else if(msg==WM_POINTERUP){++up;point(window,id,p,3,FALSE);}
        else if(IS_POINTER_INCONTACT_WPARAM(wp)){++moveCount;point(window,id,p,2,FALSE);}
        return 0;
    case WM_POINTERCAPTURECHANGED:
        point(window,GET_POINTERID_WPARAM(wp),p,4,FALSE);return 0;
    case WM_CAPTURECHANGED: point(window,0,p,4,TRUE); return 0;
    case WM_LBUTTONDOWN: ++mouseDown; SetCapture(window);point(window,0,p,1,TRUE); return 0;
    case WM_LBUTTONUP: ++mouseUp;point(window,0,p,3,TRUE);ReleaseCapture();return 0;
    case WM_MOUSEMOVE: if(wp&MK_LBUTTON){++mouseMove;point(window,0,p,2,TRUE);}return 0;
    case WM_KEYDOWN: if(wp==VK_ESCAPE)DestroyWindow(window);return 0;
    case WM_TIMER:
        sample(); save();
        if(stage!=100 && (GetTickCount()-startTick)>10000u &&
           GetFileAttributesW(L"X:\\TouchLogs\\status.txt")!=INVALID_FILE_ATTRIBUTES) {
            DestroyWindow(window);
            return 0;
        }
        InvalidateRect(window,NULL,FALSE);return 0;
    case WM_PAINT: if(back){paint(window);return 0;}break;
    case WM_ERASEBKGND:return 1;
    case WM_DESTROY: PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(window,msg,wp,lp);
}
void mainCRTStartup(void) {
    static WNDCLASSW cls = {0,proc,0,0,NULL,NULL,NULL,NULL,NULL,L"NxTouchCheck"};
    MSG msg;
    HWND win;
    HDC dc;
    int i;
    checkpoint("Process started");
    SetProcessDPIAware();
    w=GetSystemMetrics(SM_CXSCREEN); h=GetSystemMetrics(SM_CYSCREEN);
    u=max(12,min(w/22,h/20));
    startTick=GetTickCount();
    cls.hInstance=GetModuleHandleW(NULL);
    cls.hCursor=LoadCursorW(NULL,MAKEINTRESOURCEW(32512));
    if(!RegisterClassW(&cls))ExitProcess(10);
    checkpoint("Registered");
    win=CreateWindowExW(WS_EX_TOPMOST,cls.lpszClassName,L"NX809J Touch Check",WS_POPUP,
                        0,0,w,h,NULL,NULL,cls.hInstance,NULL);
    if(!win)ExitProcess(11);
    checkpoint("Window created");
    dc=GetDC(win);
    back=CreateCompatibleDC(dc);canvas=CreateCompatibleDC(dc);
    image=CreateCompatibleBitmap(dc,w,h); strokes=CreateCompatibleBitmap(dc,w,h);
    ReleaseDC(win,dc);
    if(!back||!canvas||!image||!strokes)ExitProcess(12);
    SelectObject(back,image); SelectObject(canvas,strokes);
    SetBkMode(back,TRANSPARENT);
    small=CreateFontW(-u*2/3,0,0,0,400,0,0,0,1,0,0,4,0,L"Consolas");
    big=CreateFontW(-u*6/5,0,0,0,700,0,0,0,1,0,0,4,0,L"Consolas");
    fill(canvas,0,0,w,h,BG);
    for(i=1;i<8;i++)fill(canvas,w*i/8,9*u,w*i/8+2,h-6*u,PANEL);
    for(i=0;i<7;i++)fill(canvas,0,10*u+(h-16*u)*i/6,w,10*u+(h-16*u)*i/6+2,PANEL);
    for(i=0;i<2;++i){
        keys[i].left=i?w/2+u/3:u; keys[i].right=i?w-u:w/2-u/3;
        keys[i].top=h-5*u; keys[i].bottom=h-2*u;
    }
    checkpoint("Canvas created");
    sample();
    checkpoint("Driver check complete");
    save();
    checkpoint("Showing window");
    ShowWindow(win,SW_SHOW);SetForegroundWindow(win);UpdateWindow(win);
    checkpoint("Ready");
    SetTimer(win,1,1000,NULL);
    while(GetMessageW(&msg,NULL,0,0)>0) {TranslateMessage(&msg);DispatchMessageW(&msg);}
    ExitProcess(0);
}
