#pragma once
#include "json.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <string>
#include <limits>
#include <optional>
#include <string_view>
using Json = nlohmann::json;
struct Window { bool available=false; double remaining=0; long long reset=0; };
struct Quota { std::array<Window,2> windows{}; };
enum class AgyGroup { Gemini, ClaudeGpt };
struct AgyQuotas {
    Quota gemini,claudeGpt;

    const Quota& For(AgyGroup group) const {
        return group==AgyGroup::ClaudeGpt?claudeGpt:gemini;
    }
};
inline AgyGroup SelectAgyGroup(const AgyQuotas& quotas,int index) {
    const auto& gemini=quotas.gemini.windows[index];
    const auto& claudeGpt=quotas.claudeGpt.windows[index];
    return claudeGpt.available && (!gemini.available || claudeGpt.remaining<gemini.remaining)
        ? AgyGroup::ClaudeGpt : AgyGroup::Gemini;
}
enum class QueryState { Pending, Ready, Unavailable, Error };
struct QueryResult {
    Quota quota;
    QueryState state=QueryState::Pending;
    const wchar_t* message=L"";
    AgyQuotas agy;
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

inline std::string StringField(const Json& json,const char* field) {
    auto value=json.find(field);
    return value!=json.end() && value->is_string()?value->get<std::string>():std::string{};
}

inline Window ParseAgyBucket(const Json& bucket) {
    auto reset=bucket.find("resetTime"),fraction=bucket.find("remainingFraction");
    const bool hasReset=reset!=bucket.end() && !reset->is_null();
    if(fraction==bucket.end() && !hasReset)return {true,100,0};
    if(fraction==bucket.end() || !fraction->is_number())return {};
    const double value=fraction->get<double>();
    if(!std::isfinite(value))return {};
    const auto timestamp=hasReset && reset->is_string()
        ? ParseRfc3339(reset->get_ref<const std::string&>()).value_or(0):0;
    return {true,std::clamp(value,0.0,1.0)*100,timestamp};
}

inline void KeepLowerRemaining(Window& current,const Window& candidate) {
    if(candidate.available && (!current.available || candidate.remaining<current.remaining))
        current=candidate;
}

inline AgyQuotas ParseAgySummary(const Json& result) {
    AgyQuotas quotas;
    auto groups=result.find("groups");
    if(groups==result.end() || !groups->is_array())return quotas;
    for(const auto& group:*groups){
        auto name=StringField(group,"displayName");
        for(char& c:name)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        Quota* quota=nullptr;
        if(name.find("gemini")!=std::string::npos && name.find("argon")==std::string::npos)
            quota=&quotas.gemini;
        else if(name.find("claude")!=std::string::npos || name.find("gpt")!=std::string::npos)
            quota=&quotas.claudeGpt;
        if(!quota)continue;
        auto buckets=group.find("buckets");
        if(buckets==group.end() || !buckets->is_array())continue;
        for(const auto& bucket:*buckets){
            const auto window=StringField(bucket,"window");
            const int index=window=="5h"?0:window=="weekly"?1:-1;
            if(index<0)continue;
            if(quota==&quotas.gemini){
                const auto id=StringField(bucket,"bucketId");
                if(!id.empty() && id!=(index==0?"gemini-5h":"gemini-weekly"))continue;
            }
            KeepLowerRemaining(quota->windows[index],ParseAgyBucket(bucket));
        }
    }
    return quotas;
}

inline Window ParseAgyGeminiFiveHour(const Json& result) {
    Window selected;
    auto buckets=result.find("buckets");
    if(buckets==result.end() || !buckets->is_array())return selected;
    for(const auto& bucket:*buckets){
        if(StringField(bucket,"modelId").compare(0,7,"gemini-")!=0)continue;
        const auto candidate=ParseAgyBucket(bucket);
        if(candidate.reset>0)KeepLowerRemaining(selected,candidate);
    }
    return selected;
}

inline std::string ParseAgyProject(const Json& result) {
    auto project=result.find("cloudaicompanionProject");
    if(project==result.end())return {};
    return project->is_string()?project->get<std::string>():StringField(*project,"id");
}

inline std::wstring Countdown(long long reset,long long now,bool weekly) {
    if(reset<=0)return L"N/A";
    const auto minutes=reset>now?(reset-now)/60:0;
    const auto hours=minutes/60;
    if(weekly)return std::to_wstring(hours/24)+L"d "+std::to_wstring(hours%24)+L"h";
    const auto remainder=minutes%60;
    return std::to_wstring(hours)+L"h "+(remainder<10?L"0":L"")+std::to_wstring(remainder)+L"m";
}
inline const wchar_t* WindowLabel(int index){return index?L"week: ":L"5h: ";}
inline void AppendQuotaTooltip(std::wstring& text,const wchar_t* provider,int index,
    const std::wstring& value,const Window& window,long long now,bool fresh) {
    if(!text.empty())text+=L"\n";
    text+=provider;
    text+=WindowLabel(index);
    text+=value;
    if(fresh && window.available && window.reset>0)
        text+=L" (resets in "+Countdown(window.reset,now,index==1)+L")";
}
constexpr int ItemsPerView=6;
enum class QuotaView { Codex, AgyMostUsed, AgyGemini, AgyClaudeGpt };
constexpr int ItemCount=4*ItemsPerView;
inline QuotaView ViewForItem(int item) {
    return static_cast<QuotaView>(item/ItemsPerView);
}
inline AgyGroup GroupForView(QuotaView view,const AgyQuotas& quotas,int window) {
    if(view==QuotaView::AgyGemini)return AgyGroup::Gemini;
    if(view==QuotaView::AgyClaudeGpt)return AgyGroup::ClaudeGpt;
    return SelectAgyGroup(quotas,window);
}
inline const wchar_t* ItemName(int n) {
    static const wchar_t* names[ItemCount]={
        L"5h额度",L"周额度",L"5h刷新时间",L"周额度刷新时间",L"5h两行块",L"周额度两行块",
        L"agy 使用较多 5h额度",L"agy 使用较多 周额度",L"agy 使用较多 5h刷新时间",L"agy 使用较多 周额度刷新时间",L"agy 使用较多 5h两行块",L"agy 使用较多 周额度两行块",
        L"agy Gemini 5h额度",L"agy Gemini 周额度",L"agy Gemini 5h刷新时间",L"agy Gemini 周额度刷新时间",L"agy Gemini 5h两行块",L"agy Gemini 周额度两行块",
        L"agy Claude/GPT 5h额度",L"agy Claude/GPT 周额度",L"agy Claude/GPT 5h刷新时间",L"agy Claude/GPT 周额度刷新时间",L"agy Claude/GPT 5h两行块",L"agy Claude/GPT 周额度两行块"
    };
    return n>=0 && n<ItemCount?names[n]:L"";
}
inline const wchar_t* ItemId(int n) {
    static const wchar_t* ids[ItemCount]={
        L"codex_quota_5h_remaining",L"codex_quota_week_remaining",L"codex_quota_5h_reset",
        L"codex_quota_week_reset",L"codex_quota_5h_block",L"codex_quota_week_block",
        L"agy_quota_5h_remaining",L"agy_quota_week_remaining",L"agy_quota_5h_reset",
        L"agy_quota_week_reset",L"agy_quota_5h_block",L"agy_quota_week_block",
        L"agy_gemini_quota_5h_remaining",L"agy_gemini_quota_week_remaining",L"agy_gemini_quota_5h_reset",
        L"agy_gemini_quota_week_reset",L"agy_gemini_quota_5h_block",L"agy_gemini_quota_week_block",
        L"agy_claude_gpt_quota_5h_remaining",L"agy_claude_gpt_quota_week_remaining",L"agy_claude_gpt_quota_5h_reset",
        L"agy_claude_gpt_quota_week_reset",L"agy_claude_gpt_quota_5h_block",L"agy_claude_gpt_quota_week_block"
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
