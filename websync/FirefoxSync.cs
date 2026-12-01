using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Reflection;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using Microsoft.Win32;
using Map = System.Collections.Generic.Dictionary<string,object>;

internal static class FirefoxSync {
    const int Port = 39267;
    const string Host = "127.0.0.1:39267";
    static readonly string Root = Path.Combine(Environment.GetEnvironmentVariable("LOCALAPPDATA"),"TrafficMonitor","AgyWeb");
    static readonly JavaScriptSerializer Json = new JavaScriptSerializer();
    static readonly UTF8Encoding Utf8 = new UTF8Encoding(false,true);
    static readonly Stopwatch Clock = Stopwatch.StartNew();
    static long Now { get { return Clock.ElapsedMilliseconds; } }
    static long Due, Deadline, LastRetry=-1, LastControl=-1, LastClaim=-1, LastOpen=-1, LastResult=-1;
    static string Key, Pending, Status = "TAB";
    static int Interval;
    static bool Paused;
    static string Resource(string name) {
        using(var reader=new StreamReader(Assembly.GetExecutingAssembly().GetManifestResourceStream(name),Utf8)) return reader.ReadToEnd();
    }
    static void Save(object value) {
        string path=Path.Combine(Root,"usage.json"), tmp=path+".tmp";
        File.WriteAllText(tmp,Json.Serialize(value),Utf8);
        for(int attempt=0;;attempt++){
            try{if(File.Exists(path))File.Replace(tmp,path,null);else File.Move(tmp,path);return;}
            catch(IOException){if(attempt>=4)throw;Thread.Sleep(25);}
        }
    }
    static void State(string value) {
        Status=value;
        Save(new {state=value});
    }
    static void Retry() {
        if(LastRetry>=0 && Now-LastRetry<1000)return;
        LastRetry=Now;Paused=false;Pending=null;Due=0;
    }
    static object Row(Map group,string name) {
        var row=(Map)group[name];
        var number=row["remaining"];
        if(!(number is int || number is decimal || number is double))throw new FormatException();
        decimal remaining=Convert.ToDecimal(number,CultureInfo.InvariantCulture);
        if(remaining<0 || remaining>100)throw new FormatException();
        object seconds=row["seconds"];
        if(seconds!=null && (!(seconds is int) || (int)seconds<0 || (int)seconds>8*86400))throw new FormatException();
        return new {remaining=remaining,seconds=seconds};
    }
    static object Group(Map data,string name) {
        var group=(Map)data[name];
        return new {five=Row(group,"five"),week=Row(group,"week")};
    }
    static void Finish(string body) {
        var data=Json.Deserialize<Map>(body);
        var state=data["state"] as string;
        if(state=="ready") {
            var captured=(long)(DateTime.UtcNow-new DateTime(1970,1,1)).TotalSeconds;
            Save(new {state=state,captured=captured,gemini=Group(data,"gemini"),claude=Group(data,"claude")});
            Status="ready";
        }else{
            if(state!="login" && state!="page" && state!="check")throw new FormatException();
            Paused=true;Status=state.ToUpperInvariant();
            string steps=data.ContainsKey("steps")?data["steps"] as string:null;
            string frames=data.ContainsKey("frames")?data["frames"] as string:null;
            Save(new {state=Status,steps=steps!=null && Regex.IsMatch(steps,"^(wait|usage|picker|loading)(,(wait|usage|picker|loading)){0,3}$")?steps:"",
                frames=frames!=null && frames.Length<=200 && Regex.IsMatch(frames,"^[a-z0-9.,-]*$")?frames:""});
        }
        LastResult=Now;Pending=null; Due=Now+Interval*1000L;
    }
    static string Line(Stream stream) {
        var bytes=new List<byte>();
        while(bytes.Count<=2048){
            int c=stream.ReadByte();
            if(c<0)throw new EndOfStreamException();
            if(c==10)return Encoding.ASCII.GetString(bytes.ToArray()).TrimEnd('\r');
            bytes.Add((byte)c);
        }
        throw new InvalidDataException();
    }
    static void Reply(Stream stream,int code,string type,string content) {
        var body=Utf8.GetBytes(content);
        var header=Encoding.ASCII.GetBytes("HTTP/1.1 "+code+(code==200?" OK":" Error")+"\r\nConnection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\nX-Content-Type-Options: nosniff\r\nContent-Type: "+type+"; charset=utf-8\r\nContent-Length: "+body.Length+"\r\n\r\n");
        stream.Write(header,0,header.Length);stream.Write(body,0,body.Length);
    }
    static void Serve(TcpClient client) {
        client.ReceiveTimeout=1500;client.SendTimeout=1500;
        using(var stream=client.GetStream()){
            var request=Line(stream).Split(' ');
            var headers=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
            for(int i=0;;i++){
                string line=Line(stream);if(line.Length==0)break;
                int split=line.IndexOf(':');if(i>=48 || split<=0)throw new InvalidDataException();
                headers.Add(line.Substring(0,split),line.Substring(split+1).Trim());
            }
            var prefix="/"+Key+"/";
            if(request.Length!=3 || !headers.ContainsKey("Host") || headers["Host"]!=Host || !request[1].StartsWith(prefix,StringComparison.Ordinal)){
                Reply(stream,404,"text/plain","");return;
            }
            string route=request[1].Substring(prefix.Length);
            if(request[0]=="GET" && route=="control"){
                LastOpen=Now;Reply(stream,200,"text/html",Resource("control.html"));return;
            }
            if(request[0]=="GET" && route=="quota.user.js"){
                Reply(stream,200,"application/javascript",Resource("quota.user.js"));return;
            }
            if(request[0]!="POST" || !headers.ContainsKey("X-Quota-Control") || headers["X-Quota-Control"]!="1" ||
                (headers.ContainsKey("Origin") && headers["Origin"]!="http://"+Host) || headers.ContainsKey("Transfer-Encoding")){
                Reply(stream,403,"text/plain","");return;
            }
            if(route=="status"){
                Reply(stream,200,"application/json",Json.Serialize(new {status=Status,pending=Pending!=null,now=Now,
                    lastRetry=LastRetry,lastControl=LastControl,lastClaim=LastClaim,lastOpen=LastOpen,lastResult=LastResult}));return;
            }
            if(route=="retry"){Retry();Reply(stream,200,"application/json","{}");return;}
            if(route=="job"){
                LastControl=Now;string issued=null;
                if(!Paused && Pending==null && Now>=Due){
                    LastClaim=Now;Pending=issued=Guid.NewGuid().ToString("N"); Deadline=Now+65000;
                }
                Reply(stream,200,"application/json",Json.Serialize(new {id=issued,status=Status}));return;
            }
            if(Pending!=null && Now<Deadline && route=="result/"+Pending){
                int count;
                if(!headers.ContainsKey("Content-Length") || !int.TryParse(headers["Content-Length"],out count) || count<2 || count>2048){
                    Reply(stream,400,"text/plain","");return;
                }
                byte[] bytes=new byte[count];
                for(int pos=0;pos<count;){
                    int n=stream.Read(bytes,pos,count-pos);if(n==0)throw new EndOfStreamException();pos+=n;
                }
                try { Finish(Utf8.GetString(bytes)); }
                catch(Exception){Reply(stream,400,"text/plain","");return;}
                Reply(stream,200,"application/json","{}");return;
            }
            Reply(stream,404,"text/plain","");
        }
    }
    static int Listen() {
        var listener=new TcpListener(IPAddress.Loopback,Port);
        listener.ExclusiveAddressUse=true;listener.Start();
        try {
            Directory.CreateDirectory(Root);
            var keyPath=Path.Combine(Root,"controller.key");
            Key=File.Exists(keyPath)?File.ReadAllText(keyPath):"";
            if(!Regex.IsMatch(Key,"^[a-f0-9]{32}$")){Key=Guid.NewGuid().ToString("N");File.WriteAllText(keyPath,Key,Utf8);}
            State("TAB");
            using(var refresh=new EventWaitHandle(false,EventResetMode.AutoReset,@"Local\TrafficMonitorAgyWebRefresh")){
                for(;;){
                    if(refresh.WaitOne(0))Retry();
                    if(Pending!=null && Now>=Deadline){Pending=null;Paused=true;State("CHECK");}
                    if(!Paused && Pending==null && Now>Due+15000 && Status!="TAB")State("TAB");
                    if(!listener.Pending()){Thread.Sleep(120);continue;}
                    using(var client=listener.AcceptTcpClient()){try{Serve(client);}catch(IOException){}catch(SocketException){}catch(ArgumentException){}}
                }
            }
        } finally{listener.Stop();}
    }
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

    [STAThread]
    static int Main(string[] args) {
        try {
            if(args.Length==2 && args[0]=="serve" && int.TryParse(args[1],out Interval) && Interval>=120 && Interval<=1800)
                return Listen();
            if(args.Length==1 && args[0]=="open"){
                var path=Path.Combine(Root,"controller.key");
                for(int i=0;!File.Exists(path) && i<30;i++)Thread.Sleep(100);
                var key=File.ReadAllText(path);
                if(!Regex.IsMatch(key,"^[a-f0-9]{32}$"))return 1;
                using(Process.Start(new ProcessStartInfo(Firefox(),"-new-window http://"+Host+"/"+key+"/control"){UseShellExecute=false})){}
                return 0;
            }
        }catch(Exception){return 1;}
        return 1;
    }
}
