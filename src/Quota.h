#pragma once
#include "json.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <string>
#include <limits>
#include <optional>
#include <string_view>
using Json = nlohmann::json;
struct Window { bool available=false; double remaining=0; long long reset=0; };
struct Quota { std::array<Window,2> windows{}; };
enum class QueryState { Pending, Ready, Unavailable, Error };
struct QueryResult {
    Quota quota;
    QueryState state=QueryState::Pending;
    const wchar_t* message=L"";
};
inline Quota ParseQuota(const Json& result) {
    const Json* bucket=nullptr;
    if(!result.is_object()) throw std::runtime_error("Invalid result");
    auto map=result.find("rateLimitsByLimitId");
    if(map!=result.end() && map->is_object() && !map->empty()) {
        auto b=map->find("codex"); if(b!=map->end() && b->is_object()) bucket=&*b;
    } else {
        auto b=result.find("rateLimits");
        if(b!=result.end() && b->is_object()) {
            auto id=b->find("limitId");
            if(id==b->end() || id->is_null() || *id=="codex") bucket=&*b;
        }
    }
    if(!bucket) throw std::runtime_error("No Codex quota");
    Quota q;
    for(auto key:{"primary","secondary"}) {
        auto w=bucket->find(key); if(w==bucket->end() || !w->is_object()) continue;
        auto duration=w->find("windowDurationMins"),used=w->find("usedPercent");
        if(duration==w->end() || !duration->is_number_integer() || used==w->end() || !used->is_number()) continue;
        auto mins=duration->get<long long>(); int i=mins==300?0:mins==10080?1:-1;
        double percent=used->get<double>(); if(i<0 || !std::isfinite(percent)) continue;
        q.windows[i].available=true; q.windows[i].remaining=std::clamp(100-percent,0.0,100.0);
        auto reset=w->find("resetsAt");
        if(reset!=w->end() && reset->is_number_integer()) q.windows[i].reset=reset->get<long long>();
    }
    return q;
}

inline std::optional<long long> ParseRfc3339(std::string_view text) {
    if(text.size()<20 || text[4]!='-' || text[7]!='-' ||
       (text[10]!='T' && text[10]!='t') || text[13]!=':' || text[16]!=':')return {};
    auto digits=[&](size_t at,size_t count){
        int value=0;
        for(char c:text.substr(at,count)){
            if(c<'0' || c>'9')return -1;
            value=value*10+c-'0';
        }
        return value;
    };
    const int year=digits(0,4),month=digits(5,2),day=digits(8,2);
    const int hour=digits(11,2),minute=digits(14,2),second=digits(17,2);
    if(year<1 || month<1 || month>12 || day<1 ||
       hour<0 || hour>23 || minute<0 || minute>59 || second<0 || second>60)return {};
    const bool leap=year%4==0 && (year%100!=0 || year%400==0);
    const int monthDays[]={31,leap?29:28,31,30,31,30,31,31,30,31,30,31};
    if(day>monthDays[month-1])return {};
    size_t zone=19;
    if(text[zone]=='.'){
        const size_t start=++zone;
        while(zone<text.size() && text[zone]>='0' && text[zone]<='9')++zone;
        if(zone==start || zone==text.size())return {};
    }
    int offset=0;
    if(text[zone]=='Z' || text[zone]=='z'){
        if(zone+1!=text.size())return {};
    }else{
        if((text[zone]!='+' && text[zone]!='-') || text.size()-zone!=6 || text[zone+3]!=':')return {};
        const int hours=digits(zone+1,2),minutes=digits(zone+4,2);
        if(hours<0 || hours>23 || minutes<0 || minutes>59)return {};
        offset=(hours*3600+minutes*60)*(text[zone]=='+'?1:-1);
    }
    auto daysBeforeYear=[](int y){--y;return 365*y+y/4-y/100+y/400;};
    long long days=daysBeforeYear(year)-daysBeforeYear(1970)+day-1;
    for(int i=0;i<month-1;++i)days+=monthDays[i];
    return days*86400+hour*3600+minute*60+second-offset;
}

inline Quota ParseAgyQuota(const Json& result) {
    Quota quota;
    auto groups=result.find("groups");
    if(groups==result.end() || !groups->is_array())return quota;
    for(const auto& group:*groups){
        auto buckets=group.find("buckets");
        if(buckets==group.end() || !buckets->is_array())continue;
        for(const auto& bucket:*buckets){
            auto window=bucket.find("window"),fraction=bucket.find("remainingFraction");
            if(window==bucket.end() || fraction==bucket.end() || !fraction->is_number())continue;
            int index=*window=="5h"?0:*window=="weekly"?1:-1;
            const double value=fraction->get<double>();
            if(index<0 || !std::isfinite(value))continue;
            const double remaining=std::clamp(value,0.0,1.0)*100;
            auto& selected=quota.windows[index];
            if(selected.available && selected.remaining<=remaining)continue;
            auto reset=bucket.find("resetTime");
            const auto timestamp=reset!=bucket.end() && reset->is_string()
                ? ParseRfc3339(reset->get_ref<const std::string&>()).value_or(0):0;
            selected={true,remaining,timestamp};
        }
    }
    return quota;
}

// Round down to whole hours; split weekly countdowns into days and hours.
inline std::wstring Countdown(long long reset,long long now,bool weekly) {
    if(reset<=0) return L"N/A";
    auto hours=reset>now?(reset-now)/3600:0;
    if(!weekly)return std::to_wstring(hours)+L"h";
    return std::to_wstring(hours/24)+L"d "+std::to_wstring(hours%24)+L"h";
}
constexpr int ItemsPerProvider=6;
constexpr int ItemCount=2*ItemsPerProvider;
inline const wchar_t* ItemName(int n) {
    static const wchar_t* names[ItemCount]={
        L"5h额度",L"周额度",L"5h刷新时间",L"周额度刷新时间",L"5h两行块",L"周额度两行块",
        L"agy 5h额度",L"agy 周额度",L"agy 5h刷新时间",L"agy 周额度刷新时间",L"agy 5h两行块",L"agy 周额度两行块"
    };
    return n>=0 && n<ItemCount?names[n]:L"";
}
inline const wchar_t* ItemId(int n) {
    static const wchar_t* ids[ItemCount]={
        L"codex_quota_5h_remaining",L"codex_quota_week_remaining",L"codex_quota_5h_reset",
        L"codex_quota_week_reset",L"codex_quota_5h_block",L"codex_quota_week_block",
        L"agy_quota_5h_remaining",L"agy_quota_week_remaining",L"agy_quota_5h_reset",
        L"agy_quota_week_reset",L"agy_quota_5h_block",L"agy_quota_week_block"
    };
    return n>=0 && n<ItemCount?ids[n]:L"";
}

// Display mode never changes the alert threshold, which uses server usage.
enum class Alert { Normal, Warning, Critical };
inline Alert QuotaAlert(const Window& w,bool fresh) {
    if(!fresh || !w.available) return Alert::Normal;
    double used=100.0-w.remaining;
    return used>90.0?Alert::Critical:used>80.0?Alert::Warning:Alert::Normal;
}
inline std::wstring Percent(const Window& w,bool showUsed) {
    double value=std::clamp(showUsed?100.0-w.remaining:w.remaining,0.0,100.0);
    return std::to_wstring(static_cast<int>(value))+L"%";
}
