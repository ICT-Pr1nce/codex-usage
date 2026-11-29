#pragma once
#include <windows.h>
#include <wincred.h>
#include <winhttp.h>
#include <atomic>
#include <ctime>
#include <filesystem>
#include <memory>
#include "Diagnostics.h"

namespace agy {

struct InternetHandle {
    HINTERNET value=nullptr;
    InternetHandle()=default;
    InternetHandle(const InternetHandle&)=delete;
    InternetHandle& operator=(const InternetHandle&)=delete;
    ~InternetHandle(){ if(value)WinHttpCloseHandle(value); }
};
struct Event {
    HANDLE value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    Event()=default;
    Event(const Event&)=delete;
    Event& operator=(const Event&)=delete;
    ~Event(){ if(value)CloseHandle(value); }
};
inline bool Cancelled(HANDLE cancel){ return WaitForSingleObject(cancel,0)==WAIT_OBJECT_0; }

struct HttpCompletion {
    Event ready;
    std::atomic<DWORD> result{0};
    std::atomic<DWORD> bytes{0};

    DWORD Wait(HANDLE cancel,ULONGLONG deadline) {
        const auto now=GetTickCount64();
        const HANDLE events[]={cancel,ready.value};
        auto wait=WaitForMultipleObjects(2,events,FALSE,now<deadline?static_cast<DWORD>(deadline-now):0);
        if(wait==WAIT_OBJECT_0)return ERROR_WINHTTP_OPERATION_CANCELLED;
        if(wait==WAIT_OBJECT_0+1)return result.load();
        return wait==WAIT_TIMEOUT?ERROR_WINHTTP_TIMEOUT:GetLastError();
    }
};

inline void CALLBACK HttpCallback(HINTERNET,DWORD_PTR context,DWORD status,void* info,DWORD length){
    if(!context)return;
    auto& completion=*reinterpret_cast<HttpCompletion*>(context);
    const DWORD result=status==WINHTTP_CALLBACK_STATUS_REQUEST_ERROR
        ? static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError : 0;
    completion.result.store(result);
    if(status==WINHTTP_CALLBACK_STATUS_READ_COMPLETE)completion.bytes.store(length);
    SetEvent(completion.ready.value);
}

// Close child handles first, then drain callbacks before releasing their buffers or DLL code.
struct HttpSession {
    Event drained;
    HINTERNET value=nullptr;
    bool notify=false;

    ~HttpSession(){
        if(value)WinHttpCloseHandle(value);
        if(notify)WaitForSingleObject(drained.value,INFINITE);
    }
};

struct SystemProxy {
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG config{};
    SystemProxy(){ WinHttpGetIEProxyConfigForCurrentUser(&config); }
    ~SystemProxy(){
        GlobalFree(config.lpszAutoConfigUrl);
        GlobalFree(config.lpszProxy);
        GlobalFree(config.lpszProxyBypass);
    }
};

struct Proxy {
    const char* source="direct";
    std::wstring address;
    std::wstring bypass;

    bool Apply(HINTERNET request) {
        WINHTTP_PROXY_INFO info{
            static_cast<DWORD>(address.empty()?WINHTTP_ACCESS_TYPE_NO_PROXY:WINHTTP_ACCESS_TYPE_NAMED_PROXY),
            address.empty()?nullptr:address.data(),address.empty() || bypass.empty()?nullptr:bypass.data()
        };
        return WinHttpSetOption(request,WINHTTP_OPTION_PROXY,&info,sizeof(info));
    }
};

inline std::wstring_view NextProxyEntry(std::wstring_view& list){
    constexpr auto delimiters=L"; \t\r\n";
    const auto start=list.find_first_not_of(delimiters);
    if(start==std::wstring_view::npos){list={};return {};}
    list.remove_prefix(start);
    const auto end=list.find_first_of(delimiters);
    auto entry=list.substr(0,end);
    list.remove_prefix(entry.size());
    return entry;
}

inline bool EqualProxyName(std::wstring_view a,std::wstring_view b){
    return a.size()==b.size() && (a.empty() ||
        CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE)==CSTR_EQUAL);
}

inline bool MatchesBypass(std::wstring_view host,std::wstring_view pattern){
    if(EqualProxyName(pattern,L"<local>"))return host.find(L'.')==std::wstring_view::npos;
    size_t h=0,p=0,star=std::wstring_view::npos,retry=0;
    while(h<host.size()){
        if(p<pattern.size() && pattern[p]==L'*'){star=p++;retry=h;}
        else if(p<pattern.size() && EqualProxyName(host.substr(h,1),pattern.substr(p,1))){++h;++p;}
        else if(star!=std::wstring_view::npos){p=star+1;h=++retry;}
        else return false;
    }
    return pattern.find_first_not_of(L'*',p)==std::wstring_view::npos;
}

inline Proxy ManualProxy(std::wstring_view host,std::wstring_view servers,std::wstring_view bypass){
    const auto originalBypass=bypass;
    while(!bypass.empty()){
        if(MatchesBypass(host,NextProxyEntry(bypass)))return {"system-manual",{},{}};
    }
    std::wstring_view server;
    while(!servers.empty()){
        auto entry=NextProxyEntry(servers);
        const auto equals=entry.find(L'=');
        if(equals==std::wstring_view::npos){
            if(server.empty())server=entry;
        }else if(EqualProxyName(entry.substr(0,equals),L"https")){
            server=entry.substr(equals+1);
            break;
        }
    }
    return {"system-manual",std::wstring(server),std::wstring(originalBypass)};
}

inline std::optional<Proxy> ResolvePac(HINTERNET session,const wchar_t* url,
    WINHTTP_AUTOPROXY_OPTIONS& options,HttpCompletion& completion,HANDLE cancel) {
    InternetHandle resolver;
    if(WinHttpCreateProxyResolver(session,&resolver.value)!=ERROR_SUCCESS)return {};
    DWORD error=WinHttpGetProxyForUrlEx(resolver.value,url,&options,reinterpret_cast<DWORD_PTR>(&completion));
    if(error!=ERROR_IO_PENDING || completion.Wait(cancel,GetTickCount64()+10000)!=ERROR_SUCCESS)return {};
    struct Result {
        WINHTTP_PROXY_RESULT value{};
        ~Result(){ if(value.pEntries)WinHttpFreeProxyResult(&value); }
    } result;
    if(WinHttpGetProxyResult(resolver.value,&result.value)!=ERROR_SUCCESS || !result.value.cEntries)return {};
    for(DWORD i=0;i<result.value.cEntries;++i){
        const auto& entry=result.value.pEntries[i];
        if(!entry.fProxy)return Proxy{"system-pac",{},{}};
        if(!entry.pwszProxy || !*entry.pwszProxy ||
           (entry.ProxyScheme!=INTERNET_SCHEME_HTTP && entry.ProxyScheme!=INTERNET_SCHEME_HTTPS))continue;
        std::wstring address=entry.pwszProxy;
        if(entry.ProxyPort){
            if(address.find(L':')!=std::wstring::npos && address.front()!=L'[')address=L"["+address+L"]";
            address+=L":"+std::to_wstring(entry.ProxyPort);
        }
        if(entry.ProxyScheme==INTERNET_SCHEME_HTTPS)address=L"https://"+address;
        return Proxy{"system-pac",std::move(address),{}};
    }
    return {};
}

inline Proxy ResolveProxy(HINTERNET session,const wchar_t* url,const wchar_t* host,WINHTTP_AUTOPROXY_OPTIONS& options,
    const WINHTTP_CURRENT_USER_IE_PROXY_CONFIG& config,HttpCompletion& completion,HANDLE cancel) {
    if(config.fAutoDetect){
        options.dwFlags|=WINHTTP_AUTOPROXY_AUTO_DETECT;
        options.dwAutoDetectFlags=WINHTTP_AUTO_DETECT_TYPE_DHCP|WINHTTP_AUTO_DETECT_TYPE_DNS_A;
    }
    if(config.lpszAutoConfigUrl && *config.lpszAutoConfigUrl){
        options.dwFlags|=WINHTTP_AUTOPROXY_CONFIG_URL;
        options.lpszAutoConfigUrl=config.lpszAutoConfigUrl;
    }
    if(options.dwFlags){
        auto pac=ResolvePac(session,url,options,completion,cancel);
        if(pac)return std::move(*pac);
    }
    if(config.lpszProxy && *config.lpszProxy)
        return ManualProxy(host,config.lpszProxy,config.lpszProxyBypass?config.lpszProxyBypass:L"");
    if(options.dwFlags)return {};
    for(auto key:{L"HTTPS_PROXY",L"HTTP_PROXY",L"ALL_PROXY"}){
        wchar_t buffer[32768];
        const DWORD size=GetEnvironmentVariableW(key,buffer,static_cast<DWORD>(std::size(buffer)));
        if(!size || size>=std::size(buffer))continue;
        std::wstring address(buffer,size);
        const auto scheme=address.find(L"://");
        if(scheme!=std::wstring::npos)address.erase(0,scheme+3);
        if(!address.empty() && address.back()==L'/')address.pop_back();
        if(!address.empty())return {"env",std::move(address),{}};
    }
    return {};
}

struct HttpResult {
    DWORD status=0,error=0;
    const char* proxySource="direct";
    bool proxyUsed=false;
    std::string body;

    Json Fields(ULONGLONG started) const {
        return {{"http_status",status},{"winhttp_error",error},{"proxy_used",proxyUsed},
            {"proxy_source",proxySource},{"elapsed_ms",GetTickCount64()-started}};
    }
};

inline HttpResult Post(HANDLE cancel,const wchar_t* host,const wchar_t* endpoint,
    const std::wstring& headers,std::string body) {
    constexpr DWORD timeout=15000;
    constexpr size_t maxResponse=1024*1024;
    HttpResult result;
    if(Cancelled(cancel)){result.error=ERROR_WINHTTP_OPERATION_CANCELLED;return result;}
    const std::wstring url=std::wstring(L"https://")+host+endpoint;
    SystemProxy systemProxy;
    WINHTTP_AUTOPROXY_OPTIONS proxyOptions{};
    HttpCompletion pac,requestCompletion;
    std::array<char,8192> buffer;
    HttpSession session;
    InternetHandle connection,request;
    // Capture the failure before RAII closes the handles.
    auto fail=[&](DWORD error){result.error=error;return std::move(result);};
    if(!session.drained.value || !pac.ready.value || !requestCompletion.ready.value)return fail(ERROR_NOT_ENOUGH_MEMORY);
    session.value=WinHttpOpen(L"antigravity/1.5.19 windows/amd64",WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,WINHTTP_FLAG_ASYNC);
    if(!session.value)return fail(GetLastError());
    session.notify=WinHttpSetOption(session.value,WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT,
        &session.drained.value,sizeof(session.drained.value))!=FALSE;
    if(!session.notify || !WinHttpSetTimeouts(session.value,timeout,timeout,timeout,timeout) ||
       WinHttpSetStatusCallback(session.value,HttpCallback,WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS,0)==WINHTTP_INVALID_STATUS_CALLBACK)
        return fail(GetLastError());
    auto proxy=ResolveProxy(session.value,url.c_str(),host,proxyOptions,systemProxy.config,pac,cancel);
    result.proxySource=proxy.source;
    result.proxyUsed=!proxy.address.empty();
    if(Cancelled(cancel))return fail(ERROR_WINHTTP_OPERATION_CANCELLED);
    connection.value=WinHttpConnect(session.value,host,INTERNET_DEFAULT_HTTPS_PORT,0);
    if(!connection.value)return fail(GetLastError());
    request.value=WinHttpOpenRequest(connection.value,L"POST",endpoint,nullptr,WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE);
    if(!request.value)return fail(GetLastError());
    DWORD redirect=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if(!proxy.Apply(request.value) ||
       !WinHttpSetOption(request.value,WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof(redirect)))return fail(GetLastError());
    if(Cancelled(cancel))return fail(ERROR_WINHTTP_OPERATION_CANCELLED);
    const ULONGLONG deadline=GetTickCount64()+timeout;
    const auto size=static_cast<DWORD>(body.size());
    if(!WinHttpSendRequest(request.value,headers.c_str(),static_cast<DWORD>(headers.size()),
        body.data(),size,size,reinterpret_cast<DWORD_PTR>(&requestCompletion)))return fail(GetLastError());
    DWORD error=requestCompletion.Wait(cancel,deadline);
    if(error)return fail(error);
    if(!WinHttpReceiveResponse(request.value,nullptr))return fail(GetLastError());
    error=requestCompletion.Wait(cancel,deadline);
    if(error)return fail(error);
    DWORD length=sizeof(result.status);
    if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,&result.status,&length,WINHTTP_NO_HEADER_INDEX))return fail(GetLastError());
    for(;;){
        if(GetTickCount64()>=deadline)return fail(ERROR_WINHTTP_TIMEOUT);
        if(!WinHttpReadData(request.value,buffer.data(),static_cast<DWORD>(buffer.size()),nullptr))return fail(GetLastError());
        error=requestCompletion.Wait(cancel,deadline);
        if(error)return fail(error);
        const DWORD bytes=requestCompletion.bytes.load();
        if(!bytes)break;
        if(result.body.size()+bytes>maxResponse)return fail(ERROR_WINHTTP_INVALID_SERVER_RESPONSE);
        result.body.append(buffer.data(),bytes);
    }
    return result;
}

struct Token {
    std::string access;
    long long expiry=0;
    bool Fresh() const { return !access.empty() && expiry>_time64(nullptr); }
};

inline std::string StringField(const Json& json,const char* field){
    auto value=json.find(field);
    return value!=json.end() && value->is_string()?value->get<std::string>():std::string{};
}

inline bool ValidBearer(const std::string& token) {
    return !token.empty() && token.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~+/=")==std::string::npos;
}

inline const char* HttpFailure(const HttpResult& response){
    if(response.error==ERROR_WINHTTP_TIMEOUT)return "timeout";
    if(response.error==ERROR_WINHTTP_OPERATION_CANCELLED)return "cancelled";
    if(response.error)return "transport";
    return "http_status";
}

inline QueryResult Failure(ULONGLONG started,const char* reason,const HttpResult& http={},
    const wchar_t* message=L"",QueryState state=QueryState::Error){
    auto fields=http.Fields(started);
    fields["reason"]=reason;
    Diagnostic("agy_query_failed",std::move(fields));
    return {{},state,message};
}

// Let the installed CLI manage its own OAuth session. Its models command
// performs an authenticated metadata lookup without starting a conversation.
inline bool SyncCliLogin(HANDLE cancel) {
    wchar_t local[32768];
    const DWORD length=GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768);
    if(!length || length>=32768 || Cancelled(cancel))return false;
    const auto exe=std::filesystem::path(local)/L"agy/bin/agy.exe";
    if(!exe.is_absolute())return false;
    auto command=L"\""+exe.wstring()+L"\" models";
    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION child{};
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
        nullptr,nullptr,&startup,&child))return false;
    CloseHandle(child.hThread);
    const HANDLE events[]={cancel,child.hProcess};
    const DWORD wait=WaitForMultipleObjects(2,events,FALSE,20000);
    DWORD code=1;
    if(wait==WAIT_OBJECT_0+1)GetExitCodeProcess(child.hProcess,&code);
    else TerminateProcess(child.hProcess,1);
    CloseHandle(child.hProcess);
    return wait==WAIT_OBJECT_0+1 && code==0;
}

inline std::optional<QueryResult> ReadSession(Token& token,ULONGLONG started) {
    token={};
    {
        PCREDENTIALW raw=nullptr;
        if(!CredReadW(L"gemini:antigravity",CRED_TYPE_GENERIC,0,&raw)){
            const DWORD error=GetLastError();
            if(error==ERROR_NOT_FOUND)
                return Failure(started,"credential_missing",{},L"未检测到 agy 登录",QueryState::Unavailable);
            return Failure(started,"credential_read");
        }
        const std::unique_ptr<CREDENTIALW,decltype(&CredFree)> credential(raw,CredFree);
        if(raw->CredentialBlob && raw->CredentialBlobSize){
            std::string_view bytes(reinterpret_cast<const char*>(raw->CredentialBlob),raw->CredentialBlobSize);
            while(!bytes.empty() && bytes.back()=='\0')bytes.remove_suffix(1);
            auto json=Json::parse(bytes,nullptr,false);
            auto entry=json.find("token");
            if(entry!=json.end()){
                token.access=StringField(*entry,"access_token");
                token.expiry=ParseRfc3339(StringField(*entry,"expiry")).value_or(0);
                if(!ValidBearer(token.access))token.access.clear();
            }
        }
    }
    return {};
}

inline QueryResult Query(HANDLE cancel) {
    const auto started=GetTickCount64();
    Diagnostic("agy_query_start");
    if(Cancelled(cancel))return Failure(started,"cancelled");
    Token token;
    if(auto error=ReadSession(token,started))return *error;
    auto refresh=[&]() -> std::optional<QueryResult> {
        if(!SyncCliLogin(cancel))return Failure(started,"agy_cli_session");
        if(auto error=ReadSession(token,started))return error;
        if(!token.Fresh())return Failure(started,"agy_session_expired",{},L"请在 agy 中更新登录");
        return {};
    };

    if(!token.Fresh()){
        auto error=refresh();
        if(error)return *error;
    }
    auto quotaRequest=[&]{
        const std::wstring bearer(token.access.begin(),token.access.end());
        return Post(cancel,L"cloudcode-pa.googleapis.com",L"/v1internal:retrieveUserQuotaSummary",
            L"Authorization: Bearer "+bearer+L"\r\nContent-Type: application/json\r\n","{}");
    };
    auto response=quotaRequest();
    if(!response.error && response.status==401){
        auto error=refresh();
        if(error)return *error;
        response=quotaRequest();
    }
    if(response.error || response.status!=200)return Failure(started,HttpFailure(response),response);
    const auto json=Json::parse(response.body,nullptr,false);
    if(!json.is_object())return Failure(started,"quota_response",response);
    auto quota=ParseAgyQuota(json);
    auto fields=response.Fields(started);
    fields["five_hour_available"]=quota.windows[0].available;
    fields["weekly_available"]=quota.windows[1].available;
    Diagnostic("agy_query_success",std::move(fields));
    return {quota,QueryState::Ready};
}

} // namespace agy
