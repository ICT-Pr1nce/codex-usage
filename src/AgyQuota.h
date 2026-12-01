#pragma once
#include <windows.h>
#include <wincred.h>
#include <winhttp.h>
#include <atomic>
#include <ctime>
#include <filesystem>
#include <memory>
#include <type_traits>
#include <vector>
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

    bool Open(const wchar_t* agent){
        if(!drained.value)return false;
        value=WinHttpOpen(agent,WINHTTP_ACCESS_TYPE_NO_PROXY,WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,WINHTTP_FLAG_ASYNC);
        if(!value)return false;
        notify=WinHttpSetOption(value,WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT,&drained.value,sizeof(drained.value))!=FALSE;
        return notify && WinHttpSetStatusCallback(value,HttpCallback,WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS,0)!=WINHTTP_INVALID_STATUS_CALLBACK;
    }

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

inline bool IsArm64() {
    USHORT process=0,native=0;
    return IsWow64Process2(GetCurrentProcess(),&process,&native) && native==IMAGE_FILE_MACHINE_ARM64;
}

inline std::vector<wchar_t> BackgroundCliEnvironment(const Proxy* proxy=nullptr);

inline std::wstring InstalledVersion(HANDLE cancel) {
    constexpr auto fallback=L"1.5.20";
    wchar_t local[32768];
    const auto length=GetEnvironmentVariableW(L"LOCALAPPDATA",local,static_cast<DWORD>(std::size(local)));
    if(!length || length>=std::size(local))return fallback;
    const auto exe=std::filesystem::path(local)/L"agy/bin/agy.exe";
    if(!exe.is_absolute())return fallback;

    struct Handle {
        HANDLE value=nullptr;
        ~Handle(){if(value && value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    } read,write,input,process,thread;
    SECURITY_ATTRIBUTES inherit{sizeof(inherit),nullptr,TRUE};
    if(!CreatePipe(&read.value,&write.value,&inherit,0) ||
       !SetHandleInformation(read.value,HANDLE_FLAG_INHERIT,0))return fallback;
    input.value=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,nullptr);
    if(input.value==INVALID_HANDLE_VALUE)return fallback;

    SIZE_T size=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&size);
    if(!size)return fallback;
    std::vector<unsigned char> storage(size);
    auto attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if(!InitializeProcThreadAttributeList(attributes,1,0,&size))return fallback;
    const auto cleanup=std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,decltype(&DeleteProcThreadAttributeList)>(
        attributes,DeleteProcThreadAttributeList);
    HANDLE inherited[]={input.value,write.value};
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited,sizeof(inherited),nullptr,nullptr))return fallback;

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput=input.value;
    startup.StartupInfo.hStdOutput=startup.StartupInfo.hStdError=write.value;
    startup.lpAttributeList=attributes;
    PROCESS_INFORMATION child{};
    auto command=L"\""+exe.wstring()+L"\" --version";
    auto environment=BackgroundCliEnvironment();
    if(environment.empty() || Cancelled(cancel) || !CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,
        CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|EXTENDED_STARTUPINFO_PRESENT,environment.data(),nullptr,&startup.StartupInfo,&child))return fallback;
    process.value=child.hProcess;
    thread.value=child.hThread;
    const HANDLE events[]={cancel,process.value};
    if(WaitForMultipleObjects(2,events,FALSE,10000)!=WAIT_OBJECT_0+1){
        TerminateProcess(process.value,1);
        return fallback;
    }
    DWORD exitCode=0;
    if(!GetExitCodeProcess(process.value,&exitCode) || exitCode)return fallback;
    char version[64];
    DWORD available=0,count=0;
    if(!PeekNamedPipe(read.value,nullptr,0,nullptr,&available,nullptr) || !available || available>=sizeof(version) ||
       !ReadFile(read.value,version,available,&count,nullptr))return fallback;
    std::string_view value(version,count);
    const auto last=value.find_last_not_of(" \t\r\n");
    if(last==std::string_view::npos)return fallback;
    value=value.substr(0,last+1);
    if(value.find_first_not_of("0123456789.")!=std::string_view::npos ||
       std::count(value.begin(),value.end(),'.')!=2 || value.front()=='.' ||
       value.back()=='.' || value.find("..")!=std::string_view::npos)return fallback;
    return std::wstring(value.begin(),value.end());
}

inline const std::wstring& UserAgent(HANDLE cancel) {
    // The quota summary uses the CLI client profile to select supported windows.
    static const auto userAgent=L"antigravity/cli/"+InstalledVersion(cancel)+
        L" (aidev_client; os_type=windows; arch="+(IsArm64()?L"arm64":L"amd64")+
        L"; auth_method=consumer)";
    return userAgent;
}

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
    if(!session.Open(UserAgent(cancel).c_str()) || !WinHttpSetTimeouts(session.value,timeout,timeout,timeout,timeout))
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

// CreateProcess needs a sorted, double-NUL-terminated Unicode environment.
// Copy from a snapshot so simultaneous Codex queries keep the host environment.
inline std::vector<wchar_t> CliEnvironment(const wchar_t* inherited,const Proxy* proxy){
    std::vector<std::wstring> entries{L"AGY_CLI_DISABLE_AUTO_UPDATE=true"};
    for(auto p=inherited;*p;p+=wcslen(p)+1){
        std::wstring_view entry(p);
        auto name=entry.substr(0,entry.find(L'='));
        if(EqualProxyName(name,L"AGY_CLI_DISABLE_AUTO_UPDATE"))continue;
        if(proxy && (EqualProxyName(name,L"HTTPS_PROXY") || EqualProxyName(name,L"HTTP_PROXY") ||
                     EqualProxyName(name,L"ALL_PROXY") || EqualProxyName(name,L"NO_PROXY")))continue;
        entries.emplace_back(entry);
    }
    if(proxy && !proxy->address.empty()){
        auto address=proxy->address;
        if(address.find(L"://")==address.npos)address.insert(0,L"http://");
        entries.push_back(L"HTTPS_PROXY="+address);
    }
    if(proxy && !proxy->bypass.empty())entries.push_back(L"NO_PROXY="+proxy->bypass);
    std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){
        const auto nameLength=[](const std::wstring& entry){return static_cast<int>(entry.find(L'=',1));};
        return CompareStringOrdinal(a.data(),nameLength(a),b.data(),nameLength(b),TRUE)==CSTR_LESS_THAN;
    });
    std::vector<wchar_t> block;
    for(const auto& entry:entries)block.insert(block.end(),entry.c_str(),entry.c_str()+entry.size()+1);
    block.push_back(0);
    return block;
}

inline std::vector<wchar_t> BackgroundCliEnvironment(const Proxy* proxy){
    const std::unique_ptr<wchar_t,decltype(&FreeEnvironmentStringsW)> inherited(GetEnvironmentStringsW(),FreeEnvironmentStringsW);
    if(!inherited)return {};
    return CliEnvironment(inherited.get(),proxy);
}

inline bool ResolveCliProxy(HANDLE cancel,std::optional<Proxy>& selected){
    SystemProxy proxy;
    const auto& config=proxy.config;
    if(!config.fAutoDetect && !config.lpszAutoConfigUrl && !config.lpszProxy)return true;
    constexpr const wchar_t* hosts[]={L"oauth2.googleapis.com",L"daily-cloudcode-pa.googleapis.com"};
    constexpr const wchar_t* urls[]={L"https://oauth2.googleapis.com/token",
        L"https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels"};
    HttpCompletion completions[2];
    HttpSession session;
    if(!session.Open(L"CodexQuota"))return false;
    std::wstring address,bypass;
    bool systemRoute=false;
    for(size_t i=0;i<std::size(hosts);++i){
        if(!completions[i].ready.value || Cancelled(cancel))return false;
        WINHTTP_AUTOPROXY_OPTIONS options{};
        auto route=ResolveProxy(session.value,urls[i],hosts[i],options,config,completions[i],cancel);
        if(std::string_view(route.source)!="system-manual" && std::string_view(route.source)!="system-pac")continue;
        systemRoute=true;
        if(route.address.empty()){
            if(!bypass.empty())bypass+=L",";
            bypass+=hosts[i];
        }else if(address.empty())address=std::move(route.address);
    }
    if(systemRoute)selected=Proxy{"system",std::move(address),std::move(bypass)};
    return true;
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
    std::optional<Proxy> proxy;
    if(!ResolveCliProxy(cancel,proxy) || Cancelled(cancel))return false;
    auto environment=BackgroundCliEnvironment(proxy?&*proxy:nullptr);
    if(environment.empty())return false;
    Diagnostic("agy_cli_refresh",{{"proxy_environment",proxy?"system":"inherited"}});
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,
        environment.data(),nullptr,&startup,&child))return false;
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

inline QueryResult Query(std::string& project,HANDLE cancel) {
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
    std::optional<QueryResult> refreshError;
    auto quotaRequest=[&](const wchar_t* endpoint,const Json& body){
        auto request=[&]{
            const std::wstring bearer(token.access.begin(),token.access.end());
            return Post(cancel,L"daily-cloudcode-pa.googleapis.com",endpoint,
                L"Authorization: Bearer "+bearer+L"\r\nContent-Type: application/json\r\n",body.dump());
        };
        auto response=request();
        if(!response.error && response.status==401){
            refreshError=refresh();
            if(!refreshError)response=request();
        }
        return response;
    };
    auto parseResponse=[&](const HttpResult& response,const char* event){
        Diagnostic(event,response.Fields(started));
        if(response.error || response.status!=200)return Json{};
        return Json::parse(response.body,nullptr,false);
    };

    if(project.empty()){
        auto response=quotaRequest(L"/v1internal:loadCodeAssist",{{"metadata",{
            {"ideType","ANTIGRAVITY"},{"platform",IsArm64()?"WINDOWS_ARM64":"WINDOWS_AMD64"},
            {"pluginType","GEMINI"}}}});
        if(refreshError)return *refreshError;
        const auto json=parseResponse(response,"agy_load_code_assist");
        project=ParseAgyProject(json);
        if(project.empty())project="aicode-consumers";
    }
    const Json body={{"project",project}};
    auto response=quotaRequest(L"/v1internal:retrieveUserQuotaSummary",body);
    if(refreshError)return *refreshError;
    const auto summary=parseResponse(response,"agy_quota_summary");
    auto modelsResponse=quotaRequest(L"/v1internal:retrieveUserQuota",body);
    if(refreshError)return *refreshError;
    const auto models=parseResponse(modelsResponse,"agy_quota_models");
    if(!summary.is_object() && !models.is_object()){
        if(response.error || response.status!=200)return Failure(started,HttpFailure(response),response);
        return Failure(started,"quota_response",response);
    }

    auto quotas=ParseAgySummary(summary);
    if(!quotas.gemini.windows[0].available)
        quotas.gemini.windows[0]=ParseAgyGeminiFiveHour(models);
    auto fields=response.Fields(started);
    fields["gemini_five_hour_available"]=quotas.gemini.windows[0].available;
    fields["gemini_weekly_available"]=quotas.gemini.windows[1].available;
    fields["claude_gpt_five_hour_available"]=quotas.claudeGpt.windows[0].available;
    fields["claude_gpt_weekly_available"]=quotas.claudeGpt.windows[1].available;
    Diagnostic("agy_query_success",std::move(fields));
    return {{},QueryState::Ready,L"",quotas};
}

} // namespace agy
