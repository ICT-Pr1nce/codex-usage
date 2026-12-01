#pragma once
#include <filesystem>
#include <fstream>
#include "Quota.h"

// Firefox owns the login session. The helper returns only the four rendered
// percentages, their displayed reset durations, and the capture time.
static QueryResult WebFailure(const wchar_t* status){
    return {{},QueryState::Unavailable,status};
}
static QueryResult ReadWebSnapshot(const std::filesystem::path& file,long long now,unsigned interval){
    std::error_code ec;
    if(std::filesystem::file_size(file,ec)>8192 || ec)return WebFailure(L"PAGE");
    try{
        std::ifstream input(file,std::ios::binary);
        Json data=Json::parse(input);
        const auto state=data.at("state").get<std::string>();
        if(state=="TAB")return WebFailure(L"TAB");
        if(state=="LOGIN")return WebFailure(L"LOGIN");
        if(state=="CHECK")return WebFailure(L"CHECK");
        if(state=="PAGE")return WebFailure(L"PAGE");
        const auto captured=data.at("captured").get<long long>();
        if(captured<=0 || captured>now+2 || now-captured>interval+65 || data.at("state")!="ready")
            return WebFailure(L"STALE");
        QueryResult result{{},QueryState::Ready};
        for(bool gemini:{true,false}){
            auto& group=gemini?result.agy.gemini:result.agy.claudeGpt;
            for(int i=0;i<2;++i){
                const auto& row=data.at(gemini?"gemini":"claude").at(i?"week":"five");
                const auto remaining=row.at("remaining").get<double>();
                const auto& duration=row.at("seconds");
                if(!std::isfinite(remaining) || remaining<0 || remaining>100)return WebFailure(L"PAGE");
                long long reset=0;
                if(!duration.is_null()){
                    if(!duration.is_number_integer())return WebFailure(L"PAGE");
                    auto seconds=duration.get<long long>();
                    if(seconds<0 || seconds>8*86400)return WebFailure(L"PAGE");
                    reset=captured+seconds;
                }
                group.windows[i]={true,remaining,reset};
            }
        }
        return result;
    }catch(const std::exception&){return WebFailure(L"PAGE");}
}
