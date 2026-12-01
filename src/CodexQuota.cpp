#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <filesystem>
#include <mutex>
#include <ctime>
#include <vector>
#include "PluginInterface.h"
#include "Quota.h"
#include "Rendering.h"
#include "Diagnostics.h"
#include <memory>
#include <shellapi.h>
namespace fs=std::filesystem;
static HMODULE moduleHandle;
struct Handle {
    HANDLE h=nullptr;
    Handle()=default; Handle(const Handle&)=delete;
    ~Handle(){ close(); }
    void close(){ if(h && h!=INVALID_HANDLE_VALUE) CloseHandle(h); h=nullptr; }
};
static std::wstring Env(const wchar_t* key){ wchar_t b[32768]{}; DWORD n=GetEnvironmentVariableW(key,b,32768);return n && n<32768?std::wstring(b,n):L""; }
static fs::path ModuleDir(){ wchar_t b[32768]{};GetModuleFileNameW(moduleHandle,b,32768);return fs::path(b).parent_path(); }
static bool Cancelled(HANDLE cancel){return WaitForSingleObject(cancel,0)==WAIT_OBJECT_0;}
#include "AgyWeb.h"
#include "PollInterval.h"
static fs::path WebState(){
    return fs::path(Env(L"LOCALAPPDATA"))/L"TrafficMonitor/AgyWeb";
}
static fs::path WebHelper(){return ModuleDir()/L"AgyWebSync.exe";}
static bool StartWebHelper(const wchar_t* mode,PROCESS_INFORMATION& child,DWORD flags){
    auto exe=WebHelper();
    std::wstring command=L"\""+exe.wstring()+L"\" "+mode;
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    return CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,flags,nullptr,
        exe.parent_path().c_str(),&startup,&child)!=FALSE;
}
// Each query owns a fresh process tree. Closing the job on timeout or cancellation
// also releases Firefox's profile lock without affecting the daily browser.
static QueryResult QueryWeb(HANDLE cancel,unsigned seconds){
    if(Cancelled(cancel))return {};
    std::error_code ec;
    if(!fs::is_regular_file(WebHelper(),ec))return WebFailure(L"HELPER");
    if(!fs::is_regular_file(WebState()/L"background-enabled",ec))return WebFailure(L"LOGIN");
    Handle job,process,thread;
    job.h=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!job.h || !SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))
        return WebFailure(L"CHECK");
    PROCESS_INFORMATION child{};
    if(!StartWebHelper(L"sync",child,CREATE_NO_WINDOW|CREATE_SUSPENDED))return WebFailure(L"HELPER");
    process.h=child.hProcess;thread.h=child.hThread;
    if(!AssignProcessToJobObject(job.h,process.h) || ResumeThread(thread.h)==static_cast<DWORD>(-1)){
        TerminateProcess(process.h,1);return WebFailure(L"CHECK");
    }
    HANDLE events[]={cancel,process.h};
    const auto wait=WaitForMultipleObjects(2,events,FALSE,75000);
    if(wait==WAIT_OBJECT_0)return {};
    if(wait!=WAIT_OBJECT_0+1)return WebFailure(L"CHECK");
    DWORD code=0;
    if(!GetExitCodeProcess(process.h,&code))return WebFailure(L"CHECK");
    Diagnostic("agy_background_sync",{{"exit_code",code}});
    switch(code){
    case 0:return ReadWebSnapshot(WebState()/L"usage.json",_time64(nullptr),seconds);
    case 2:case 3:return WebFailure(L"LOGIN");
    case 4:return WebFailure(L"PAGE");
    case 7:return WebFailure(L"FIREFOX");
    default:return WebFailure(L"CHECK");
    }
}
static fs::path UserConfig(){ return fs::path(Env(L"APPDATA"))/L"TrafficMonitor/CodexQuota.ini"; }
static fs::path ActiveConfig(){ std::error_code ec;auto p=UserConfig();return fs::is_regular_file(p,ec)?p:ModuleDir()/L"CodexQuota.ini"; }
static unsigned Refresh(){ return std::clamp(GetPrivateProfileIntW(L"CodexQuota",L"RefreshSeconds",60,ActiveConfig().c_str()),MinPollSeconds,MaxPollSeconds); }
static unsigned AgyRefresh(){
    const auto seconds=static_cast<int>(GetPrivateProfileIntW(L"CodexQuota",L"AgyRefreshSeconds",300,ActiveConfig().c_str()));
    return std::clamp(seconds,int(MinPollSeconds),int(MaxPollSeconds));
}
static std::wstring ConfigPath(){ wchar_t p[32768]{};GetPrivateProfileStringW(L"CodexQuota",L"CodexPath",L"",p,32768,ActiveConfig().c_str());return p; }
static bool ShowUsed(){return GetPrivateProfileIntW(L"CodexQuota",L"ShowUsed",0,ActiveConfig().c_str())!=0;}
static bool AgyEnabled(){return GetPrivateProfileIntW(L"CodexQuota",L"AgyEnabled",0,ActiveConfig().c_str())!=0;}
static bool AgyJitter(){return GetPrivateProfileIntW(L"CodexQuota",L"AgyJitter",0,ActiveConfig().c_str())!=0;}
struct Options {
    unsigned seconds=Refresh(),agySeconds=AgyRefresh();
    std::wstring path=ConfigPath();
    bool saved=false,showUsed=ShowUsed(),agyEnabled=AgyEnabled(),agyJitter=AgyJitter();
};
static bool ReadInterval(HWND dialog,int editId,int unitId,const wchar_t* error,unsigned& seconds){
    BOOL valid=FALSE;
    const UINT amount=GetDlgItemInt(dialog,editId,&valid,FALSE);
    const bool minutes=SendDlgItemMessageW(dialog,unitId,CB_GETCURSEL,0,0)==1;
    const auto value=static_cast<unsigned long long>(amount)*(minutes?60:1);
    if(!valid || value<MinPollSeconds || value>MaxPollSeconds){
        MessageBoxW(dialog,error,L"查询间隔",MB_OK|MB_ICONWARNING);
        SetFocus(GetDlgItem(dialog,editId));
        return false;
    }
    seconds=static_cast<unsigned>(value);
    return true;
}
static INT_PTR CALLBACK OptionsProc(HWND dialog,UINT message,WPARAM wp,LPARAM lp){
    auto o=reinterpret_cast<Options*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if(message==WM_INITDIALOG){
        o=reinterpret_cast<Options*>(lp);SetWindowLongPtrW(dialog,DWLP_USER,lp);
        int dpi=static_cast<int>(GetDpiForWindow(dialog));
        SetWindowPos(dialog,nullptr,0,0,MulDiv(490,dpi,96),MulDiv(461,dpi,96),SWP_NOMOVE|SWP_NOZORDER);
        auto add=[&](const wchar_t* cls,const wchar_t* text,DWORD style,int x,int y,int w,int h,int id){
            auto c=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,MulDiv(x,dpi,96),MulDiv(y,dpi,96),MulDiv(w,dpi,96),MulDiv(h,dpi,96),dialog,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),moduleHandle,nullptr);
            SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);return c;
        };
        auto addInterval=[&](const wchar_t* label,unsigned seconds,int y,int editId,int unitId){
            add(L"STATIC",label,0,16,y,440,23,0);
            const bool mins=seconds%60==0;
            const auto value=std::to_wstring(mins?seconds/60:seconds);
            add(L"EDIT",value.c_str(),WS_BORDER|WS_TABSTOP|ES_NUMBER,16,y+27,145,27,editId);
            auto unit=add(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST,176,y+27,170,100,unitId);
            SendMessageW(unit,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"秒"));
            SendMessageW(unit,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"分钟"));
            SendMessageW(unit,CB_SETCURSEL,mins?1:0,0);
        };
        addInterval(L"Codex 查询间隔（5 秒至 30 分钟）",o->seconds,14,100,101);
        add(L"STATIC",L"Codex 程序路径（留空自动检测）",0,16,87,430,24,0);
        add(L"EDIT",o->path.c_str(),WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL,16,116,440,27,102);
        add(L"STATIC",L"显示内容",0,16,160,110,24,0);
        auto mode=add(L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST,136,157,260,100,104);
        SendMessageW(mode,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"剩余量"));
        SendMessageW(mode,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"使用量"));
        SendMessageW(mode,CB_SETCURSEL,o->showUsed?1:0,0);
        add(L"BUTTON",L"启用 agy 网页主动同步（Firefox）",WS_TABSTOP|BS_AUTOCHECKBOX,16,205,440,27,105);
        CheckDlgButton(dialog,105,o->agyEnabled?BST_CHECKED:BST_UNCHECKED);
        addInterval(L"agy 查询间隔（5 秒至 30 分钟）",o->agySeconds,237,106,107);
        add(L"BUTTON",L"agy 查询间隔随机波动（±10%）",WS_TABSTOP|BS_AUTOCHECKBOX,16,299,440,24,108);
        CheckDlgButton(dialog,108,o->agyJitter?BST_CHECKED:BST_UNCHECKED);
        add(L"STATIC",L"保存后查询开关立即生效；重启 TrafficMonitor 后更新显示列表。",0,16,330,445,22,0);
        add(L"STATIC",L"首次请在插件菜单登录 agy；以后自动在后台读取。",0,16,352,445,22,0);
        add(L"BUTTON",L"保存",WS_TABSTOP|BS_DEFPUSHBUTTON,256,379,90,30,IDOK);
        add(L"BUTTON",L"取消",WS_TABSTOP,360,379,90,30,IDCANCEL);
        SetFocus(GetDlgItem(dialog,100));return FALSE;
    }
    if(message==WM_COMMAND && LOWORD(wp)==IDOK && o){
        unsigned seconds,agySeconds;
        if(!ReadInterval(dialog,100,101,L"Codex 请输入 5–1800 秒，或 1–30 分钟。",seconds) ||
           !ReadInterval(dialog,106,107,L"agy 请输入 5–1800 秒，或 1–30 分钟。",agySeconds))return TRUE;
        wchar_t path[32768]{};GetDlgItemTextW(dialog,102,path,32768);
        if(*path){std::error_code ec;fs::path p(path);if(!p.is_absolute() || p.extension()!=L".exe" || !fs::is_regular_file(p,ec)){MessageBoxW(dialog,L"请输入实际 codex.exe 的绝对路径，或留空。",L"程序路径",MB_OK|MB_ICONWARNING);return TRUE;}}
        bool showUsed=SendDlgItemMessageW(dialog,104,CB_GETCURSEL,0,0)==1;
        bool agyEnabled=IsDlgButtonChecked(dialog,105)==BST_CHECKED;
        const bool jitter=IsDlgButtonChecked(dialog,108)==BST_CHECKED;
        const auto agyValue=std::to_wstring(agySeconds);
        auto config=UserConfig();std::error_code ec;fs::create_directories(config.parent_path(),ec);
        auto value=std::to_wstring(seconds);
        if(ec || !WritePrivateProfileStringW(L"CodexQuota",L"CodexPath",path,config.c_str()) ||
           !WritePrivateProfileStringW(L"CodexQuota",L"RefreshSeconds",value.c_str(),config.c_str()) ||
           !WritePrivateProfileStringW(L"CodexQuota",L"AgyRefreshSeconds",agyValue.c_str(),config.c_str()) ||
           !WritePrivateProfileStringW(L"CodexQuota",L"AgyJitter",jitter?L"1":L"0",config.c_str()) ||
           !WritePrivateProfileStringW(L"CodexQuota",L"ShowUsed",showUsed?L"1":L"0",config.c_str()) ||
           !WritePrivateProfileStringW(L"CodexQuota",L"AgyEnabled",agyEnabled?L"1":L"0",config.c_str())){
            MessageBoxW(dialog,L"配置保存失败，请检查配置目录权限。",L"Codex Quota",MB_OK|MB_ICONERROR);return TRUE;
        }
        o->seconds=seconds;o->agySeconds=agySeconds;o->agyJitter=jitter;o->showUsed=showUsed;o->agyEnabled=agyEnabled;
        o->saved=true;EndDialog(dialog,IDOK);return TRUE;
    }
    if(message==WM_CLOSE || (message==WM_COMMAND && LOWORD(wp)==IDCANCEL)){EndDialog(dialog,IDCANCEL);return TRUE;}
    return FALSE;
}
class Plugin;
class Item:public IPluginItem {
    Plugin& owner;int index;
    int Kind()const{return index%ItemsPerView;}
public:
    Item(Plugin& p,int n):owner(p),index(n){}
    const wchar_t* GetItemName()const override{return ItemName(index);}
    const wchar_t* GetItemId()const override{return ItemId(index);}
    const wchar_t* GetItemLableText()const override{
        static const wchar_t* labels[]={L"5h: ",L"week: ",L"",L"",L"",L""};
        return labels[Kind()];
    }
    const wchar_t* GetItemValueText()const override;
    const wchar_t* GetItemValueSampleText()const override{
        static const wchar_t* samples[]={L"100%",L"100%",L"4h 59m",L"99d 23h",L"week: 100%",L"week: 100%"};
        return samples[Kind()];
    }
    bool IsCustomDraw()const override{return true;}
    int IsDoubleLineExclusive()const override{return Kind()>=4?1:0;}
    int GetItemWidth()const override{return Kind()==2?74:Kind()==3?78:106;}
    int GetItemWidthEx(void* dc)const override;
    void DrawItem(void* dc,int x,int y,int w,int h,bool dark)override;
};
class CodexQuery {
    Handle input,output,process,job;
    int stage=0;
    ULONGLONG deadline=0,queryStarted=0;
    QueryResult Fail(const wchar_t* why){
        Diagnostic("query_failed",{{"phase",stage},{"reason",Utf8(why)},{"last_win32",GetLastError()},{"elapsed_ms",GetTickCount64()-queryStarted}});
        return {{},QueryState::Error,why};
    }
    static fs::path FindCodex(){
        auto configured=ConfigPath();std::error_code ec;
        if(!configured.empty()){fs::path p(configured);return p.is_absolute() && p.extension()==L".exe" && fs::is_regular_file(p,ec)?p:fs::path{};}
        fs::path desktop=fs::path(Env(L"LOCALAPPDATA"))/L"Programs/OpenAI/Codex/bin/codex.exe";
        if(desktop.is_absolute() && fs::is_regular_file(desktop,ec))return desktop;
        auto paths=Env(L"PATH");
        for(size_t start=0;start<paths.size();){auto end=paths.find(L';',start);auto part=paths.substr(start,end==std::wstring::npos?end:end-start);if(part.size()>1 && part.front()==L'"' && part.back()==L'"')part=part.substr(1,part.size()-2);auto p=fs::path(part)/L"codex.exe";if(p.is_absolute() && fs::is_regular_file(p,ec))return p;if(end==std::wstring::npos)break;start=end+1;}
        auto npm=fs::path(Env(L"APPDATA"))/L"npm/node_modules/@openai";
        if(fs::is_directory(npm,ec)){size_t visited=0;for(fs::recursive_directory_iterator it(npm,fs::directory_options::skip_permission_denied,ec),end;it!=end && !ec && visited++<3000;it.increment(ec)){if(it.depth()>8){it.disable_recursion_pending();continue;}if(it->path().filename()==L"codex.exe" && it->is_regular_file(ec))return it->path();}}
        return {};
    }
    bool Send(const std::string& line){DWORD count=0;return WriteFile(input.h,line.data(),static_cast<DWORD>(line.size()),&count,nullptr) && count==line.size();}
    const wchar_t* Start(HANDLE cancel){
        queryStarted=GetTickCount64();
        Diagnostic("query_start",{{"http_proxy_present",!Env(L"HTTP_PROXY").empty()},{"https_proxy_present",!Env(L"HTTPS_PROXY").empty()},{"all_proxy_present",!Env(L"ALL_PROXY").empty()},{"custom_codex_home",!Env(L"CODEX_HOME").empty()}});
        auto exe=FindCodex();if(exe.empty())return L"找不到 codex.exe；请在插件选项中设置程序路径";
        if(Cancelled(cancel))return L"查询已取消";
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};Handle childInput,childOutput,childError;
        if(!CreatePipe(&childInput.h,&input.h,&sa,0) || !CreatePipe(&output.h,&childOutput.h,&sa,0))return L"无法创建通信管道";
        SetHandleInformation(input.h,HANDLE_FLAG_INHERIT,0);SetHandleInformation(output.h,HANDLE_FLAG_INHERIT,0);
        childError.h=CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr);
        if(childError.h==INVALID_HANDLE_VALUE)return L"无法初始化进程输出";
        STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.StartupInfo.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;si.StartupInfo.wShowWindow=SW_HIDE;
        si.StartupInfo.hStdInput=childInput.h;si.StartupInfo.hStdOutput=childOutput.h;si.StartupInfo.hStdError=childError.h;
        SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);std::vector<unsigned char> storage(bytes);si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if(!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&bytes))return L"无法初始化进程属性";
        HANDLE inherited[]={childInput.h,childOutput.h,childError.h};
        if(!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited,sizeof(inherited),nullptr,nullptr)){
            DeleteProcThreadAttributeList(si.lpAttributeList);return L"无法设置通信句柄";
        }
        job.h=CreateJobObjectW(nullptr,nullptr);JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if(!job.h || !SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits))){
            DeleteProcThreadAttributeList(si.lpAttributeList);return L"无法管理查询进程";
        }
        std::wstring command=L"\""+exe.wstring()+L"\" app-server";PROCESS_INFORMATION pi{};
        BOOL ok=CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED|EXTENDED_STARTUPINFO_PRESENT,nullptr,exe.parent_path().c_str(),&si.StartupInfo,&pi);
        DeleteProcThreadAttributeList(si.lpAttributeList);
        if(!ok)return L"无法启动 codex.exe";
        process.h=pi.hProcess;Handle thread;thread.h=pi.hThread;
        if(!AssignProcessToJobObject(job.h,process.h) || ResumeThread(thread.h)==static_cast<DWORD>(-1))return L"无法运行查询进程";
        stage=1;deadline=GetTickCount64()+45000;
        if(!Send("{\"id\":1,\"method\":\"initialize\",\"params\":{\"clientInfo\":{\"name\":\"trafficmonitor_codex_quota\",\"version\":\"1.7.1\"}}}\n"))return L"初始化通信失败";
        return nullptr;
    }
    std::optional<QueryResult> Receive(const Json& message){
        auto id=message.find("id");
        if(id==message.end() || !id->is_number_integer() || *id!=stage)return {};
        if(message.contains("error")){
            auto details=RpcErrorSummary(message["error"]);details["phase"]=stage;Diagnostic("rpc_error",details);
            return Fail(L"查询失败；请检查 ChatGPT 登录、网络及账号权限（API Key 不支持）");
        }
        auto result=message.find("result");
        if(result==message.end())return Fail(L"账号接口响应无效");
        if(stage==1){
            Diagnostic("initialized",{{"elapsed_ms",GetTickCount64()-queryStarted}});stage=2;
            if(!Send("{\"method\":\"initialized\",\"params\":{}}\n{\"id\":2,\"method\":\"account/rateLimits/read\"}\n"))
                return Fail(L"查询通信失败");
            return {};
        }
        auto quota=ParseQuota(*result);
        Diagnostic("query_success",{{"elapsed_ms",GetTickCount64()-queryStarted},
            {"five_hour_available",quota.windows[0].available},{"weekly_available",quota.windows[1].available}});
        return QueryResult{quota,QueryState::Ready};
    }
public:
    ~CodexQuery(){job.close();if(process.h)TerminateProcess(process.h,0);}
    QueryResult Run(HANDLE cancel){
        try{
            if(Cancelled(cancel))return {};
            if(auto error=Start(cancel))return Fail(error);
            std::string pending;
            while(!Cancelled(cancel)){
                if(GetTickCount64()>=deadline)return Fail(L"查询超时；请检查网络或 Codex 登录");
                DWORD available=0;
                if(!PeekNamedPipe(output.h,nullptr,0,nullptr,&available,nullptr))return Fail(L"Codex 查询进程断开");
                if(!available){
                    if(WaitForSingleObject(process.h,0)==WAIT_OBJECT_0)return Fail(L"Codex 查询进程退出");
                    WaitForSingleObject(cancel,25);
                    continue;
                }
                char buffer[8192];DWORD count=0;
                if(!ReadFile(output.h,buffer,std::min<DWORD>(available,sizeof(buffer)),&count,nullptr) || !count)
                    return Fail(L"读取响应失败");
                pending.append(buffer,count);
                if(pending.size()>1024*1024)return Fail(L"响应超出大小限制");
                size_t end;
                while((end=pending.find('\n'))!=std::string::npos){
                    auto line=pending.substr(0,end);pending.erase(0,end+1);
                    if(line.empty())continue;
                    if(auto received=Receive(Json::parse(line)))return *received;
                }
            }
            return {};
        }catch(...){return Fail(L"额度响应格式不受支持，请检查或更新 Codex");}
    }
};
class Plugin:public ITMPlugin {
    struct Poll {
        Handle cancel;
        QueryResult result;
        ULONGLONG next=0,fetched=0;
        unsigned interval,delayMs;

        explicit Poll(unsigned seconds):interval(seconds),delayMs(seconds*1000){}
    };
    std::mutex lock;
    Item items[ItemCount]={
        {*this,0},{*this,1},{*this,2},{*this,3},{*this,4},{*this,5},
        {*this,6},{*this,7},{*this,8},{*this,9},{*this,10},{*this,11},
        {*this,12},{*this,13},{*this,14},{*this,15},{*this,16},{*this,17},
        {*this,18},{*this,19},{*this,20},{*this,21},{*this,22},{*this,23}
    };
    Poll codexPoll{Refresh()},agyPoll{AgyRefresh()};
    Handle webLogin;
    bool agyJitter=AgyJitter();
    std::mt19937 random{GetTickCount()^GetCurrentProcessId()};
    bool showUsed=ShowUsed(),agyEnabled=AgyEnabled();
    // TrafficMonitor caches the item pointers once per plugin load.
    const int registeredItemCount=agyEnabled?ItemCount:ItemsPerView;
    COLORREF textColor=RGB(0,0,0);bool hasColor=false;

    static void CALLBACK QueryCodex(PTP_CALLBACK_INSTANCE instance,void* context){
        static_cast<Plugin*>(context)->RunQuery(instance,false);
    }
    static void CALLBACK QueryAgy(PTP_CALLBACK_INSTANCE instance,void* context){
        static_cast<Plugin*>(context)->RunQuery(instance,true);
    }
    void ScheduleNext(Poll& poll){
        poll.delayMs=PollDelayMs(poll.interval,&poll==&agyPoll && agyJitter,random);
        poll.next=poll.fetched+poll.delayMs;
    }
    void StartPoll(Poll& poll,PTP_SIMPLE_CALLBACK query,ULONGLONG now){
        if(poll.cancel.h || now<poll.next)return;
        poll.next=now+static_cast<ULONGLONG>(poll.interval)*1000;
        poll.cancel.h=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        HMODULE reference=nullptr;
        if(poll.cancel.h && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
           reinterpret_cast<LPCWSTR>(&moduleHandle),&reference) && TrySubmitThreadpoolCallback(query,this,nullptr))return;
        if(reference)FreeLibrary(reference);
        poll.cancel.close();
        poll.result={{},QueryState::Error};
    }
    void RunQuery(PTP_CALLBACK_INSTANCE instance,bool isAgy){
        // TrafficMonitor has no shutdown hook. The pool releases this poll's
        // DLL reference after the callback returns, outside the loader lock.
        FreeLibraryWhenCallbackReturns(instance,moduleHandle);
        CallbackMayRunLong(instance);
        auto& poll=isAgy?agyPoll:codexPoll;
        const HANDLE cancel=poll.cancel.h;
        const auto started=GetTickCount64();
        QueryResult result{{},QueryState::Error};
        try{
            if(isAgy){
                unsigned seconds;
                {
                    std::lock_guard<std::mutex> g(lock);
                    seconds=AgyRefresh();
                    if(!Cancelled(cancel)){poll.interval=seconds;agyJitter=AgyJitter();}
                }
                result=QueryWeb(cancel,seconds);
            }
            else {
                auto seconds=Refresh();
                bool used=ShowUsed();
                {
                    std::lock_guard<std::mutex> g(lock);
                    if(!Cancelled(cancel)){poll.interval=seconds;showUsed=used;}
                }
                result=CodexQuery().Run(cancel);
            }
        }catch(...){
            Diagnostic(isAgy?"agy_query_failed":"query_failed",
                {{"reason","internal"},{"http_status",0},{"proxy_used",false},{"proxy_source","direct"},
                    {"elapsed_ms",GetTickCount64()-started}});
        }
        std::lock_guard<std::mutex> g(lock);
        if(!Cancelled(cancel)){
            poll.result=result;
            poll.fetched=GetTickCount64();
            if(poll.next)ScheduleNext(poll);
        }
        poll.cancel.close();
    }
    bool Fresh(const Poll& poll)const{
        return poll.result.state==QueryState::Ready &&
            GetTickCount64()-poll.fetched<=poll.delayMs+45000;
    }
    const Window& SelectedWindow(const Poll& poll,QuotaView view,int window,AgyGroup& group)const{
        if(view==QuotaView::Codex)return poll.result.quota.windows[window];
        group=GroupForView(view,poll.result.agy,window);
        return poll.result.agy.For(group).windows[window];
    }
    std::wstring ValueLocked(const Poll& poll,const Window& w,int index,bool reset,long long now)const{
        if(&poll==&agyPoll && !agyEnabled)return L"N/A";
        switch(poll.result.state){
        case QueryState::Pending:return L"...";
        case QueryState::Unavailable:return &poll==&agyPoll && *poll.result.message?poll.result.message:L"N/A";
        case QueryState::Error:return poll.cancel.h || !poll.next?L"...":L"ERR";
        case QueryState::Ready:break;
        }
        if(!Fresh(poll))return L"STALE";
        if(!w.available)return L"N/A";
        if(reset)return Countdown(w.reset,now,index==1);
        if(w.reset>0 && now>=w.reset)return L"...";
        return Percent(w,showUsed);
    }
public:
    Plugin(){Diagnostic("plugin_loaded");}
    IPluginItem* GetItem(int n)override{return n>=0 && n<registeredItemCount?&items[n]:nullptr;}
    void DataRequired()override{
        std::lock_guard<std::mutex> g(lock);
        const auto now=GetTickCount64();
        StartPoll(codexPoll,QueryCodex,now);
        if(webLogin.h && WaitForSingleObject(webLogin.h,0)==WAIT_OBJECT_0){
            webLogin.close();agyPoll.next=0;
        }
        if(agyEnabled && !webLogin.h)StartPoll(agyPoll,QueryAgy,now);
    }
    std::wstring Value(int n){
        std::lock_guard<std::mutex> g(lock);
        const auto& poll=n>=ItemsPerView?agyPoll:codexPoll;
        int kind=n%ItemsPerView,window=kind%2;
        AgyGroup group{};
        const auto& selected=SelectedWindow(poll,ViewForItem(n),window,group);
        const auto now=_time64(nullptr);
        if(kind<4)return ValueLocked(poll,selected,window,kind>=2,now);
        return std::wstring(WindowLabel(window))+ValueLocked(poll,selected,window,false,now)+
            L"\n"+ValueLocked(poll,selected,window,true,now);
    }
    void OnExtenedInfo(ExtendedInfoIndex index,const wchar_t* data)override{if(index==EI_VALUE_TEXT_COLOR && data){std::lock_guard<std::mutex> g(lock);textColor=wcstoul(data,nullptr,10);hasColor=true;}}
    const wchar_t* GetInfo(PluginInfoIndex n)override{switch(n){case TMI_NAME:return L"Codex Quota";case TMI_DESCRIPTION:return L"Codex 和 Antigravity 账号额度与重置倒计时";case TMI_AUTHOR:return L"CodexQuota contributors";case TMI_COPYRIGHT:return L"MIT (original code)";case TMI_VERSION:return L"1.7.1";case TMI_URL:return L"https://learn.chatgpt.com/docs/app-server";default:return L"";}}
    const wchar_t* GetTooltipInfo()override{
        thread_local std::wstring text;std::lock_guard<std::mutex> g(lock);text.clear();
        const auto now=_time64(nullptr);
        auto append=[&](const Poll& poll,const Quota& quota,const wchar_t* label){
            for(int i=0;i<2;++i){
                const auto& window=quota.windows[i];
                AppendQuotaTooltip(text,label,i,ValueLocked(poll,window,i,false,now),window,now,Fresh(poll));
            }
        };
        append(codexPoll,codexPoll.result.quota,L"codex ");
        if(agyEnabled){
            append(agyPoll,agyPoll.result.agy.gemini,L"agy Gemini ");
            append(agyPoll,agyPoll.result.agy.claudeGpt,L"agy Claude/GPT ");
            if(agyPoll.result.state==QueryState::Unavailable)
                text+=L"\n需要登录时，从插件菜单打开“登录 agy 后台 Firefox”。";
        }
        return text.c_str();
    }
    DisplayFrame Frame(int n,bool dark){
        std::lock_guard<std::mutex> g(lock);DisplayFrame frame;
        const int kind=n%ItemsPerView,window=kind%2;
        frame.agy=n>=ItemsPerView;frame.doubleLine=kind>=4;
        const auto& poll=frame.agy?agyPoll:codexPoll;
        frame.label=frame.doubleLine?WindowLabel(window):items[n].GetItemLableText();
        const auto& w=SelectedWindow(poll,ViewForItem(n),window,frame.agyGroup);
        const auto now=_time64(nullptr);
        frame.lines[0]=ValueLocked(poll,w,window,kind==2 || kind==3,now);
        if(frame.doubleLine)frame.lines[1]=ValueLocked(poll,w,window,true,now);
        const bool fresh=Fresh(poll) && (!frame.agy || agyEnabled) && (w.reset<=0 || now<w.reset);
        frame.alert=QuotaAlert(w,fresh);
        frame.normalText=hasColor?textColor:dark?RGB(240,240,240):RGB(20,20,20);
        return frame;
    }
    int GetCommandCount()override{return 3;}
    const wchar_t* GetCommandName(int n)override{return n==0?L"立即刷新额度":n==1?L"打开诊断日志":n==2?L"登录 agy 后台 Firefox":nullptr;}
    void OnPluginCommand(int n,void*,void*)override{
        if(n==0){
            {
                std::lock_guard<std::mutex> g(lock);
                codexPoll.next=agyPoll.next=0;

            }
            DataRequired();
        }else if(n==2){
            std::lock_guard<std::mutex> g(lock);
            if(!agyEnabled){
                MessageBoxW(nullptr,L"请先在插件设置中启用 agy 网页主动同步。",L"agy 网页同步",MB_OK);return;
            }
            PROCESS_INFORMATION child{};
            if(webLogin.h && WaitForSingleObject(webLogin.h,0)==WAIT_TIMEOUT)return;
            webLogin.close();
            if(agyPoll.cancel.h)SetEvent(agyPoll.cancel.h);
            if(StartWebHelper(L"open",child,CREATE_NO_WINDOW)){
                webLogin.h=child.hProcess;CloseHandle(child.hThread);
            }else MessageBoxW(nullptr,L"请检查 plugins 目录中的 AgyWebSync.exe 和 Firefox 安装。",L"agy 网页同步",MB_OK|MB_ICONERROR);
        }else if(n==1){Diagnostic("log_opened");auto path=DiagnosticPath();if(!path.empty())ShellExecuteW(nullptr,L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL);}
    }
    OptionReturn ShowOptionsDialog(void* parent)override{
        Options options;
        alignas(DWORD) unsigned char memory[512]{};auto dialog=reinterpret_cast<DLGTEMPLATE*>(memory);
        dialog->style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_CENTER;dialog->cx=260;dialog->cy=170;
        auto tail=reinterpret_cast<WORD*>(memory+sizeof(DLGTEMPLATE));*tail++=0;*tail++=0;const wchar_t title[]=L"Codex Quota 设置";memcpy(tail,title,sizeof(title));
        DialogBoxIndirectParamW(moduleHandle,dialog,static_cast<HWND>(parent),OptionsProc,reinterpret_cast<LPARAM>(&options));
        if(!options.saved)return OR_OPTION_UNCHANGED;
        std::lock_guard<std::mutex> g(lock);
        const bool agyTimingChanged=agyPoll.interval!=options.agySeconds || agyJitter!=options.agyJitter;
        codexPoll.interval=options.seconds;showUsed=options.showUsed;
        agyPoll.interval=options.agySeconds;agyJitter=options.agyJitter;
        if(!agyEnabled || !options.agyEnabled)agyPoll.next=0;
        else if(agyTimingChanged && agyPoll.fetched && agyPoll.next && !agyPoll.cancel.h)ScheduleNext(agyPoll);
        agyEnabled=options.agyEnabled;
        codexPoll.next=0;
        if(codexPoll.cancel.h)SetEvent(codexPoll.cancel.h);
        if(!agyEnabled){
            agyPoll.result={};
            if(agyPoll.cancel.h)SetEvent(agyPoll.cancel.h);
        }
        return OR_OPTION_CHANGED;
    }
};
const wchar_t* Item::GetItemValueText()const{
    thread_local std::wstring values[ItemCount];
    values[index]=owner.Value(index);
    return values[index].c_str();
}
int Item::GetItemWidthEx(void* context)const{
    if(!context)return 0;auto dc=static_cast<HDC>(context);SIZE size{};
    std::wstring sample=std::wstring(GetItemLableText())+GetItemValueSampleText();
    GetTextExtentPoint32W(dc,sample.c_str(),static_cast<int>(sample.size()),&size);
    if(Kind()==2 || Kind()==3){
        SIZE status{};
        GetTextExtentPoint32W(dc,L"STALE",5,&status);
        size.cx=std::max(size.cx,status.cx);
    }
    return size.cx+MulDiv(14,GetDeviceCaps(dc,LOGPIXELSX),96);
}
void Item::DrawItem(void* context,int x,int y,int w,int h,bool dark){
    PaintFrame(static_cast<HDC>(context),x,y,w,h,owner.Frame(index,dark));
}
extern "C" __declspec(dllexport) ITMPlugin* TMPluginGetInstance(){static Plugin instance;return &instance;}
BOOL APIENTRY DllMain(HMODULE h,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH)moduleHandle=h;return TRUE;}
