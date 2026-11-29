#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cassert>
#include <fstream>
#include <iostream>
#include "Rendering.h"

static bool HasColor(HDC dc,int left,int top,int right,int bottom,COLORREF color){
    for(int y=top;y<bottom;++y)
        for(int x=left;x<right;++x)
            if(GetPixel(dc,x,y)==color)return true;
    return false;
}

int wmain(int argc,wchar_t** argv){
    const int width=595,height=740;
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    HDC dc=CreateCompatibleDC(nullptr);void* pixels=nullptr;HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);auto old=SelectObject(dc,bitmap);
    constexpr COLORREF dark=RGB(30,30,30),theme=RGB(235,210,160),white=RGB(255,255,255);
    auto background=CreateSolidBrush(dark);RECT all{0,0,width,height};FillRect(dc,&all,background);
    LOGFONTW font{};font.lfHeight=-18;font.lfQuality=NONANTIALIASED_QUALITY;wcscpy_s(font.lfFaceName,L"Segoe UI");auto handle=CreateFontIndirectW(&font);auto prev=SelectObject(dc,handle);
    const double used[]={80,90,90.1};
    constexpr COLORREF backgrounds[]={dark,RGB(255,193,7),RGB(196,43,28)};
    constexpr COLORREF agyLabels[]={RGB(64,156,255),RGB(0,60,170),RGB(170,215,255)};
    const int padding=std::max(2,MulDiv(5,GetDeviceCaps(dc,LOGPIXELSX),96));
    for(int state=0;state<3;++state){
        const int x=8+state*195;
        const Window window{true,100-used[state],1900000000};
        for(int provider=0;provider<3;++provider)for(int weekly=0;weekly<2;++weekly)for(int kind=0;kind<3;++kind){
            const bool isAgy=provider!=0;
            const bool claudeGpt=provider==2;
            const bool resetOnly=kind==1,block=kind==2;
            const auto reset=weekly?L"1d 21h":L"4h 59m";
            DisplayFrame frame;
            frame.agy=isAgy;
            frame.agyGroup=claudeGpt?AgyGroup::ClaudeGpt:AgyGroup::Gemini;
            frame.doubleLine=block;
            frame.normalText=theme;
            frame.alert=QuotaAlert(window,true);
            frame.label=resetOnly?L"":weekly?L"week: ":L"5h: ";
            frame.lines={resetOnly?reset:Percent(window,weekly!=0),reset};
            const int y=8+provider*240+weekly*119+kind*29,h=block?60:26,w=180,row=block?h/2:h;
            PaintFrame(dc,x,y,w,h,frame);
            GdiFlush();
            const COLORREF label=isAgy?agyLabels[state]:white,value=(state || isAgy)?white:theme;
            const COLORREF orange=RGB(255,152,0);
            SIZE extent{};
            if(!resetOnly)GetTextExtentPoint32W(dc,frame.label.c_str(),static_cast<int>(frame.label.size()),&extent);
            const int split=x+padding+extent.cx;
            assert(GetPixel(dc,x+w-6,y+h/2)==backgrounds[state]);
            assert(GetPixel(dc,x-1,y+h/2)==dark);
            if(!resetOnly)assert(HasColor(dc,x+padding,y,split,y+row,label));
            assert(HasColor(dc,split,y,x+w-padding,y+row,value));
            if(isAgy && !resetOnly){
                SIZE word{};
                GetTextExtentPoint32W(dc,frame.label.c_str(),weekly?4:2,&word);
                assert(HasColor(dc,x+padding+word.cx,y,split,y+row,white));
                assert(!HasColor(dc,split,y,x+w-padding,y+row,label));
            }
            if(claudeGpt && !resetOnly && state==0){
                SIZE digits{};
                GetTextExtentPoint32W(dc,frame.lines[0].data(),static_cast<int>(frame.lines[0].size()-1),&digits);
                assert(!HasColor(dc,x+padding,y,split+digits.cx,y+row,orange));
                assert(HasColor(dc,split+digits.cx,y,x+w-padding,y+row,orange));
            }else assert(!HasColor(dc,x+padding,y,x+w-padding,y+row,orange));
            if(block){
                assert(!HasColor(dc,x+padding,y+row,x+w-padding,y+h,orange));
                assert(HasColor(dc,x+padding,y+row,x+w-padding,y+h,value));
                if(label!=value)assert(!HasColor(dc,x+padding,y+row,x+w-padding,y+h,label));
            }
        }
    }
    if(argc>1){GdiFlush();BITMAPFILEHEADER head{};head.bfType=0x4d42;head.bfOffBits=sizeof(head)+sizeof(BITMAPINFOHEADER);head.bfSize=head.bfOffBits+width*height*4;std::ofstream out(argv[1],std::ios::binary);out.write(reinterpret_cast<const char*>(&head),sizeof(head));out.write(reinterpret_cast<const char*>(&info.bmiHeader),sizeof(BITMAPINFOHEADER));out.write(static_cast<const char*>(pixels),width*height*4);}
    SelectObject(dc,prev);DeleteObject(handle);SelectObject(dc,old);DeleteObject(bitmap);DeleteObject(background);DeleteDC(dc);
    std::cout<<"PASS: blue Gemini and Claude/GPT window names, Claude/GPT percent sign, white agy digits and countdowns, alert backgrounds, single/double GDI pixels\n";
    return 0;
}
