"""Exercise the shipped controller and page reader in Firefox against a local quota panel."""
from http.client import HTTPConnection
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = """<meta charset=utf-8><button data-testid="model-selector-trigger" id=m>Gemini 4 Neon High</button>
<button data-testid="model-selector-view-usage" id=u hidden>View Usage</button><section hidden><div>Gemini Models</div>
<div>Weekly limit</div><div>99% left</div><div>Resets in 6d 23h</div>
<div>5h limit</div><div>99% left</div><div>Resets in 4h 48m</div>
<div>Claude and GPT models</div><div>Weekly limit</div><div>44% left</div><div>Resets in 4d 10h</div>
<div>5h limit</div><div>100% left</div></section>
<script>if(document.hidden) throw Error("model picker requires a visible tab");m.onclick=()=>u.hidden=false;u.onpointerover=()=>document.querySelector("section").hidden=false;</script>"""
# Both fixture routes share a test origin; localStorage provides the three script-private storage grants.
GRANTS = """<script>
const GM_getValue=k=>JSON.parse(localStorage.getItem(k)||"null");
const GM_setValue=(k,v)=>localStorage.setItem(k,JSON.stringify(v));
const GM_deleteValue=k=>localStorage.removeItem(k);
</script><script src="/reader.js"></script>"""

def main():
    with tempfile.TemporaryDirectory() as directory:
        temp = Path(directory)
        with socket.socket() as sock:
            sock.bind(("127.0.0.1",0))
            port = sock.getsockname()[1]
        helper = temp/"AgyWebSync.exe"
        cs = temp/"FirefoxSync.cs"
        cs.write_text((ROOT/"websync/FirefoxSync.cs").read_text("utf-8-sig").replace("39267",str(port))
                      .replace("TrafficMonitorAgyWebRefresh","AgyWebFixture"+str(port)), "utf-8-sig")
        csc = Path(os.environ["WINDIR"])/"Microsoft.NET/Framework/v4.0.30319/csc.exe"
        subprocess.run([str(csc),"/nologo","/target:winexe","/r:System.Web.Extensions.dll",
                        "/resource:websync/control.html,control.html","/resource:websync/quota.user.js,quota.user.js",
                        "/out:"+str(helper),str(cs)],cwd=ROOT,check=True)
        def bridge(method, path, body=None, headers=None):
            conn=HTTPConnection("127.0.0.1",port,timeout=5)
            try:
                conn.request(method,path,body,headers or {})
                response=conn.getresponse()
                return response.status,response.read()
            finally: conn.close()
        class Pages(BaseHTTPRequestHandler):
            def log_message(self,*args): pass
            def send(self,code,mime,body):
                self.send_response(code);self.send_header("Content-Type",mime+"; charset=utf-8")
                self.send_header("Content-Length",str(len(body)));self.end_headers();self.wfile.write(body)
            def do_GET(self):
                if self.path=="/reader.js":
                    script=reader.replace("http://127.0.0.1:39267",base).replace("https://antigravity.google.com",base)
                    script=script.replace(r"127\.0\.0\.1:39267",r"127\.0\.0\.1:"+str(server.server_port))
                    self.send(200,"application/javascript",script.encode());return
                if self.path=="/u/0/remote":
                    self.send(200,"text/html",(FIXTURE+GRANTS).encode());return
                code,body=bridge("GET",self.path)
                self.send(code,"text/html",body+GRANTS.encode() if code==200 else body)
            def do_POST(self):
                body=self.rfile.read(int(self.headers.get("Content-Length",0)))
                code,data=bridge("POST",self.path,body,{"X-Quota-Control": self.headers.get("X-Quota-Control","")})
                self.send(code,"application/json",data)
        server=ThreadingHTTPServer(("127.0.0.1",0),Pages)
        base="http://127.0.0.1:"+str(server.server_port)
        threading.Thread(target=server.serve_forever,daemon=True).start()
        process=subprocess.Popen([str(helper),"serve","120"],env=dict(os.environ,LOCALAPPDATA=directory))
        browser=None
        try:
            state=temp/"TrafficMonitor/AgyWeb"
            for _ in range(100):
                if (state/"usage.json").exists(): break
                time.sleep(.1)
            key=(state/"controller.key").read_text()
            prefix="/"+key+"/"
            assert bridge("GET","/invalid/control")[0]==404
            assert bridge("POST",prefix+"job")[0]==403
            assert bridge("POST",prefix+"job",headers={"X-Quota-Control":"1","Origin":"https://example.org"})[0]==403
            code,script=bridge("GET",prefix+"quota.user.js")
            assert code==200
            reader=script.decode("utf-8-sig")
            profile=temp/"profile";profile.mkdir()
            firefox=Path(os.environ["ProgramFiles"])/"Mozilla Firefox/firefox.exe"
            browser=subprocess.Popen([str(firefox),"-no-remote","-headless","-profile",str(profile),base+prefix+"control"],
                                     stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            for _ in range(180):
                data=json.loads((state/"usage.json").read_text())
                if data["state"]=="ready":break
                time.sleep(.25)
            assert data["state"]=="ready",data
            assert data["gemini"]=={"week":{"remaining":99,"seconds":601200},"five":{"remaining":99,"seconds":17280}}
            assert data["claude"]=={"week":{"remaining":44,"seconds":381600},"five":{"remaining":100,"seconds":None}}
            headers={"X-Quota-Control":"1"}
            assert json.loads(bridge("POST",prefix+"job",headers=headers)[1])["id"] is None
            print("PASS: Firefox opened the fixture picker and View Usage, delivered all four windows via the bridge; cadence and origin checks passed")
        finally:
            if browser:
                subprocess.run(["taskkill","/PID",str(browser.pid),"/T","/F"],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
                browser.wait(timeout=10)
            process.terminate();process.wait(timeout=10)
            server.shutdown();server.server_close()
if __name__=="__main__":
    main()
