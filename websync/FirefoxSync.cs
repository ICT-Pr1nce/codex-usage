using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net.WebSockets;
using System.Reflection;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using Microsoft.Win32;
using Map = System.Collections.Generic.Dictionary<string,object>;

internal static class FirefoxSync {
    const string Origin = "https://antigravity.google.com";
    const string Page = Origin + "/u/0/remote";
    static readonly string Root = Path.Combine(Environment.GetEnvironmentVariable("LOCALAPPDATA"),"TrafficMonitor","AgyWeb");
    static readonly string Profile = Path.Combine(Root,"FirefoxProfile");
    static readonly string Ready = Path.Combine(Root,"background-enabled");
    static readonly JavaScriptSerializer Json = new JavaScriptSerializer();
    static int sequence;

    static string Firefox() {
        foreach (var hive in new[]{RegistryHive.LocalMachine, RegistryHive.CurrentUser})
            foreach (var view in new[]{RegistryView.Registry64, RegistryView.Registry32})
                using(var baseKey=RegistryKey.OpenBaseKey(hive,view))
                using(var key=baseKey.OpenSubKey(@"SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\firefox.exe")) {
                    string path=key==null?null:key.GetValue(null) as string;
                    if(File.Exists(path))return path;
                }
        foreach(var key in new[]{"ProgramW6432","ProgramFiles","ProgramFiles(x86)","LOCALAPPDATA"}) {
            var baseDir=Environment.GetEnvironmentVariable(key);
            if(baseDir==null)continue;
            var path=Path.Combine(baseDir,"Mozilla Firefox","firefox.exe");
            if(File.Exists(path))return path;
        }
        throw new FileNotFoundException("Firefox");
    }

    static void Save(object value) {
        string path=Path.Combine(Root,"usage.json"), tmp=path+".tmp";
        File.WriteAllText(tmp,Json.Serialize(value),new UTF8Encoding(false));
        for(int attempt=0;;attempt++){
            try{if(File.Exists(path))File.Replace(tmp,path,null);else File.Move(tmp,path);return;}
            catch(IOException){if(attempt>=4)throw;Thread.Sleep(25);}
        }
    }
    // One outstanding command. Events and other replies never reach the parser.
    static Map Call(ClientWebSocket ws,string method,object args,CancellationToken token) {
        int id=++sequence;
        byte[] cmd=Encoding.UTF8.GetBytes(Json.Serialize(new {id=id,method=method,@params=args}));
        ws.SendAsync(new ArraySegment<byte>(cmd),WebSocketMessageType.Text,true,token).GetAwaiter().GetResult();
        byte[] buf=new byte[8192];
        for(;;)using(var stream=new MemoryStream()){
            WebSocketReceiveResult packet;
            do {
                packet=ws.ReceiveAsync(new ArraySegment<byte>(buf),token).GetAwaiter().GetResult();
                if(packet.MessageType!=WebSocketMessageType.Text || stream.Length+packet.Count>262144)throw new InvalidDataException();
                stream.Write(buf,0,packet.Count);
            }while(!packet.EndOfMessage);
            var reply=Json.Deserialize<Map>(Encoding.UTF8.GetString(stream.ToArray()));
            if(!reply.ContainsKey("id") || !Equals(reply["id"],id))continue;
            if(!Equals(reply["type"],"success"))throw new InvalidOperationException(method);
            return (Map)reply["result"];
        }
    }

    static string Evaluate(ClientWebSocket ws, string context,string expression,CancellationToken token) {
        var result=Call(ws,"script.evaluate",new {expression=expression,target=new {context=context},awaitPromise=false},token);
        if(!Equals(result["type"],"success"))return null;
        var value=(Map)result["result"];
        return Equals(value["type"],"string")?(string)value["value"]:null;
    }

    static void Pointer(ClientWebSocket ws,string context,Map ui,bool click,CancellationToken token) {
        var steps=new List<object>{new {type="pointerMove",x=ui["x"],y=ui["y"],duration=40}};
        if(click){steps.Add(new {type="pointerDown",button=0});steps.Add(new {type="pointerUp",button=0});}
        Call(ws,"input.performActions",new {context=context,actions=new[]{new {type="pointer",id="mouse",parameters=new {pointerType="mouse"},actions=steps}}},token);
    }

    static int ReadPage(ClientWebSocket ws,string context,string page,string origin,CancellationToken token) {
        string panel;
        using(var reader=new StreamReader(Assembly.GetExecutingAssembly().GetManifestResourceStream("panel.js")))panel=reader.ReadToEnd();
        Call(ws,"browsingContext.navigate",new {context=context,url=page,wait="interactive"},token);
        // Check origin in the same evaluation as DOM access; sign-in pages are never inspected.
        var expression="JSON.stringify(location.origin === "+Json.Serialize(origin)+" ? ("+panel.Trim()+") : {state: location.hostname === 'accounts.google.com' ? 'login' : 'wait'})";
        bool opened=false, hovered=false, clickedUsage=false;
        var start=Stopwatch.StartNew();
        while(start.Elapsed.TotalSeconds<27){
            Thread.Sleep(350);
            string raw=Evaluate(ws,context,expression,token);
            if(raw==null)continue;
            var ui=Json.Deserialize<Map>(raw);
            switch((string)ui["state"]){
            case "ready":
                ui["captured"]=DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                Save(ui);
                return 0;
            case "login":return 2;
            case "picker":if(!opened){Pointer(ws,context,ui,true,token);opened=true;}break;
            case "usage":
                if(!hovered){Pointer(ws,context,ui,false,token);hovered=true;}
                else if(!clickedUsage){Pointer(ws,context,ui,true,token);clickedUsage=true;}
                break;
            }
        }
        return 4;
    }

    static int Sync(string page,string origin) {
        if(!File.Exists(Ready))return 2;
        var info=new ProcessStartInfo(Firefox(),"-no-remote -wait-for-browser -headless -width 1440 -height 960 -profile \""+Profile+"\" --remote-debugging-port 0 about:blank");
        info.UseShellExecute=false;info.CreateNoWindow=true;info.RedirectStandardError=true;info.RedirectStandardOutput=true;
        using(var browser=new Process{StartInfo=info})
        using(var listening=new ManualResetEvent(false))
        using(var ws=new ClientWebSocket())
        using(var deadline=new CancellationTokenSource(TimeSpan.FromSeconds(55))){
            Uri endpoint=null;
            DataReceivedEventHandler inspect=(o,e)=>{
                const string prefix="WebDriver BiDi listening on ";
                if(e.Data==null || !e.Data.StartsWith(prefix,StringComparison.Ordinal))return;
                Uri url;
                if(Uri.TryCreate(e.Data.Substring(prefix.Length),UriKind.Absolute,out url) && url.Scheme=="ws" && url.Host=="127.0.0.1"){
                    endpoint=new Uri(url,"/session");listening.Set();
                }
            };
            browser.OutputDataReceived+=inspect;browser.ErrorDataReceived+=inspect;
            browser.Start();browser.BeginOutputReadLine();browser.BeginErrorReadLine();
            try{
                if(!listening.WaitOne(12000))return 5;
                ws.Options.Proxy=null;
                ws.ConnectAsync(endpoint,deadline.Token).GetAwaiter().GetResult();
                Call(ws,"session.new",new {capabilities=new {}},deadline.Token);
                var tree=Call(ws,"browsingContext.getTree",new {maxDepth=0},deadline.Token);
                var first=(Map)((System.Collections.IList)tree["contexts"])[0];
                return ReadPage(ws,(string)first["context"],page,origin,deadline.Token);
            }finally{
                if(ws.State==WebSocketState.Open)try{
                    using(var quit=new CancellationTokenSource(2000))Call(ws,"browser.close",new {},quit.Token);
                }catch(Exception){}
                if(!browser.WaitForExit(3000)){browser.Kill();browser.WaitForExit();}
                browser.WaitForExit();
            }
        }
    }


    const string GateName=@"Local\TrafficMonitor.AgyWeb.Firefox";
    static bool Acquire(Mutex gate,int ms) {
        try{return gate.WaitOne(ms);}catch(AbandonedMutexException){return true;}
    }
    static bool ProfileBusy() {
        try {
            using(var stream=new FileStream(Path.Combine(Profile,"parent.lock"),FileMode.Open,FileAccess.Read,FileShare.None)){}
            return false;
        }catch(FileNotFoundException){return false;}catch(DirectoryNotFoundException){return false;}catch(IOException){return true;}
    }
    static int Login() {
        using(var login=new Mutex(false,GateName+".Setup"))
        using(var gate=new Mutex(false,GateName)){
            if(!Acquire(login,0))return 3;
            try{
                if(!Acquire(gate,70000))return 3;
                try {
                    Directory.CreateDirectory(Profile);
                    if(ProfileBusy())return 3;
                    bool firstSetup=!File.Exists(Ready);
                    string args="-no-remote -wait-for-browser -profile \""+Profile+"\" \""+Page+"\"";
                    if(firstSetup)args+=" -new-tab about:preferences#sync";
                    using(var browser=Process.Start(new ProcessStartInfo(Firefox(),args){UseShellExecute=false})){
                        browser.WaitForExit();
                        if(browser.ExitCode!=0)return 5;
                    }
                    // A launcher can hand off to the browser process. Leave its profile alone until it closes.
                    while(ProfileBusy())Thread.Sleep(500);
                    File.WriteAllText(Ready,"1");
                }finally{gate.ReleaseMutex();}
            }finally{
                login.ReleaseMutex();
            }
        }
        return 0;
    }

    static int Query(string page,string origin) {
        using(var gate=new Mutex(false,GateName)){
            if(!Acquire(gate,0))return 3;
            try{
                if(!File.Exists(Ready))return 2;
                if(ProfileBusy())return 3;
                int result=Sync(page,origin);
                if(result==2)File.Delete(Ready);
                return result;
            }catch(FileNotFoundException){return 7;}
            catch(Exception){return 5;}
            finally{gate.ReleaseMutex();}
        }
    }
    [STAThread] static int Main(string[] args){
        try{
            Directory.CreateDirectory(Root);
            if(args.Length==1 && args[0]=="open")return Login();
            if(args.Length==1 && args[0]=="sync"){
                int code=Query(Page,Origin);
                if(code!=0)Save(new {state=code==2 || code==3?"LOGIN":code==4?"PAGE":code==7?"FIREFOX":"CHECK"});
                return code;
            }
#if WEB_FIXTURE
            if(args.Length==2 && args[0]=="fixture"){
                var uri=new Uri(args[1]);
                if(uri.Scheme!="http" || uri.Host!="127.0.0.1")return 6;
                return Query(uri.AbsoluteUri,uri.GetLeftPart(UriPartial.Authority));
            }
#endif
            return 6;
        }catch(Exception){return 5;}
    }
}
