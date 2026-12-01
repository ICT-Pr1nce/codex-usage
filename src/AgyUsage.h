#pragma once
#include <windows.h>
#include "Quota.h"

// agy uses UTC RFC 3339 timestamps. The Unix epoch means no scheduled reset.
inline long long AgyReset(const Json& bucket){
    auto it=bucket.find("reset_time");
    if(it==bucket.end() || !it->is_string())return 0;
    const auto& s=it->get_ref<const std::string&>();
    if(s.size()<20 || s.back()!='Z' || s[4]!='-' || s[7]!='-' || s[10]!='T' ||
        s[13]!=':' || s[16]!=':')return 0;
    if(s.size()>20 && (s.size()<22 || s[19]!='.' ||
        s.find_first_not_of("0123456789",20)!=s.size()-1))return 0;
    auto number=[&](size_t start,size_t count)->WORD{
        WORD value=0;
        for(char c:std::string_view(s).substr(start,count)){
            if(c<'0' || c>'9')return 0xffff;
            value=static_cast<WORD>(value*10+c-'0');
        }
        return value;
    };
    SYSTEMTIME utc{};
    utc.wYear=number(0,4);utc.wMonth=number(5,2);utc.wDay=number(8,2);
    utc.wHour=number(11,2);utc.wMinute=number(14,2);utc.wSecond=number(17,2);
    FILETIME ft{};
    if(!SystemTimeToFileTime(&utc,&ft))return 0;
    ULARGE_INTEGER ticks{};
    ticks.HighPart=ft.dwHighDateTime;ticks.LowPart=ft.dwLowDateTime;
    return std::max(0LL,static_cast<long long>(ticks.QuadPart/10000000)-11644473600LL);
}

inline QueryResult ParseAgyUsage(const std::string& output){
    QueryResult invalid{{},QueryState::Unavailable,L"DATA"};
    auto doc=Json::parse(output,nullptr,false);
    if(!doc.is_object() || !doc.contains("status") || doc["status"]!="SUCCESS")return invalid;
    auto command=doc.find("command");
    if(command==doc.end() || !command->is_object() || !command->contains("name") || (*command)["name"]!="usage")return invalid;
    const Json::json_pointer groups("/data/groups");
    if(!command->contains(groups) || !command->at(groups).is_array())return invalid;
    QueryResult result{{},QueryState::Ready};
    bool found=false;
    for(const auto& group:command->at(groups)){
        if(!group.contains("buckets") || !group["buckets"].is_array())continue;
        for(const auto& bucket:group["buckets"]){
            if(!bucket.contains("id") || !bucket.contains("window") || !bucket.contains("remaining_fraction"))continue;
            const auto& id=bucket["id"];
            Quota* quota=nullptr;
            if(id=="gemini-5h" || id=="gemini-weekly")quota=&result.agy.gemini;
            else if(id=="3p-5h" || id=="3p-weekly")quota=&result.agy.claudeGpt;
            else continue;
            int index=(id=="gemini-weekly" || id=="3p-weekly")?1:0;
            if(bucket["window"]!=(index?"weekly":"5h"))return invalid;
            const auto& amount=bucket["remaining_fraction"];
            if(!amount.is_number())return invalid;
            double fraction=amount.get<double>();
            if(!std::isfinite(fraction) || fraction<0 || fraction>1 || quota->windows[index].available)return invalid;
            quota->windows[index]={true,100*fraction,AgyReset(bucket)};
            found=true;
        }
    }
    return found?result:invalid;
}
