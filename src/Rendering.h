#pragma once
#include <windows.h>
#include "Quota.h"
struct DisplayFrame {
    std::wstring label;
    std::array<std::wstring,2> lines;
    bool doubleLine=false;
    bool agy=false;
    AgyGroup agyGroup=AgyGroup::Gemini;
    Alert alert=Alert::Normal;
    COLORREF normalText=RGB(240,240,240);
};
inline COLORREF AlertBackground(Alert a) { return a==Alert::Critical?RGB(196,43,28):RGB(255,193,7); }
inline COLORREF FrameLabel(const DisplayFrame& f) {
    if(!f.agy || f.agyGroup!=AgyGroup::Gemini)return RGB(255,255,255);
    if(f.alert==Alert::Warning)return RGB(0,60,170);
    if(f.alert==Alert::Critical)return RGB(170,215,255);
    return RGB(64,156,255);
}
inline COLORREF FrameText(const DisplayFrame& f) {
    return f.agy || f.alert!=Alert::Normal ? RGB(255,255,255) : f.normalText;
}
inline void PaintFrame(HDC dc,int x,int y,int w,int h,const DisplayFrame& frame) {
    if(!dc || w<=0 || h<=1)return;
    int saved=SaveDC(dc);if(!saved)return;
    IntersectClipRect(dc,x,y,x+w,y+h);
    if(frame.alert!=Alert::Normal) {
        HBRUSH brush=CreateSolidBrush(AlertBackground(frame.alert));
        auto oldBrush=SelectObject(dc,brush);auto oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
        int radius=std::min(8,std::min(w,h));RoundRect(dc,x,y,x+w,y+h,radius,radius);
        SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(brush);
    }
    SetBkMode(dc,TRANSPARENT);
    LOGFONTW font{};auto current=GetCurrentObject(dc,OBJ_FONT);
    if(!GetObjectW(current,sizeof(font),&font)){wcscpy_s(font.lfFaceName,L"Segoe UI");font.lfHeight=-12;}
    int row=frame.doubleLine?h/2:h;
    int padding=std::max(2,MulDiv(5,GetDeviceCaps(dc,LOGPIXELSX),96));
    font.lfHeight=-std::max(1,std::min(static_cast<int>(std::abs(font.lfHeight)),row-1));font.lfWidth=0;
    HFONT adjusted=CreateFontIndirectW(&font);if(adjusted)SelectObject(dc,adjusted);
    constexpr UINT flags=DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX;
    RECT top{x+padding,y,x+w-padding,y+row};
    auto paintSpan=[&](const wchar_t* text,int count,COLORREF color){
        if(count<=0 || top.left>=top.right)return;
        SIZE extent{};
        GetTextExtentPoint32W(dc,text,count,&extent);
        SetTextColor(dc,color);
        DrawTextW(dc,text,count,&top,flags|DT_END_ELLIPSIS);
        top.left+=extent.cx;
    };
    const auto wordEnd=frame.label.find(L':');
    if(frame.agy && frame.agyGroup==AgyGroup::Gemini && wordEnd!=std::wstring::npos){
        paintSpan(frame.label.data(),static_cast<int>(wordEnd),FrameLabel(frame));
        paintSpan(frame.label.data()+wordEnd,static_cast<int>(frame.label.size()-wordEnd),FrameText(frame));
    }else{
        paintSpan(frame.label.data(),static_cast<int>(frame.label.size()),FrameLabel(frame));
    }
    const auto& value=frame.lines[0];
    if(frame.agy && frame.agyGroup==AgyGroup::ClaudeGpt && frame.alert==Alert::Normal &&
        !value.empty() && value.back()==L'%'){
        paintSpan(value.data(),static_cast<int>(value.size()-1),FrameText(frame));
        paintSpan(L"%",1,RGB(255,152,0));
    }else{
        paintSpan(value.data(),static_cast<int>(value.size()),FrameText(frame));
    }
    if(frame.doubleLine){
        RECT bottom{x+padding,y+row,x+w-padding,y+h};
        SetTextColor(dc,FrameText(frame));
        if(bottom.left<bottom.right)DrawTextW(dc,frame.lines[1].c_str(),-1,&bottom,flags|DT_END_ELLIPSIS);
    }
    RestoreDC(dc,saved);if(adjusted)DeleteObject(adjusted);
}
