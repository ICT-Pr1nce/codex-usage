"""Run the production headless reader against an offline, visible-document quota panel."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = """<meta charset=utf-8><button data-testid="model-selector-trigger" id=m>Gemini 4 Neon High</button>
<button data-testid="model-selector-view-usage" id=u hidden>View Usage</button><section hidden><div>Gemini Models</div>
<div>Weekly limit</div><div>99% left</div><div>Resets in 6d 23h</div>
<div>5h limit</div><div>99% left</div><div>Resets in 4h 48m</div>
<div>Claude and GPT models</div><div>Weekly limit</div><div>44% left</div><div>Resets in 4d 10h</div>
<div>5h limit</div><div>100% left</div></section>
<script>if(document.hidden) throw Error("model picker requires a visible tab");m.onclick=()=>u.hidden=false;u.onpointerover=()=>document.querySelector("section").hidden=false;</script>"""

def main():
    class Pages(BaseHTTPRequestHandler):
        def log_message(self,*args): pass
        def do_GET(self):
            if self.path=="/login":
                body="<button>Sign in</button>"
            elif self.path in ("/first","/again"):
                script = ("localStorage.setItem('fixture-session','ok');" if self.path=="/first" else
                          "if(localStorage.getItem('fixture-session')!=='ok')document.body.innerHTML='<button>Sign in</button>';")
                body=FIXTURE+"<script>"+script+"</script>"
            else:
                self.send_error(404);return
            data=body.encode("utf8")
            self.send_response(200);self.send_header("Content-Type","text/html; charset=utf-8")
            self.send_header("Content-Length",str(len(data)));self.end_headers();self.wfile.write(data)

    with tempfile.TemporaryDirectory() as directory:
        temp=Path(directory); helper=temp/"Fixture.exe"
        csc=Path(os.environ["WINDIR"])/"Microsoft.NET/Framework/v4.0.30319/csc.exe"
        subprocess.run([str(csc),"/nologo","/target:winexe","/define:WEB_FIXTURE","/r:System.Web.Extensions.dll",
                        "/resource:"+str(ROOT/"websync/panel.js")+",panel.js","/out:"+str(helper),str(ROOT/"websync/FirefoxSync.cs")],cwd=ROOT,check=True)
        server=ThreadingHTTPServer(("127.0.0.1",0),Pages)
        threading.Thread(target=server.serve_forever,daemon=True).start()
        env=dict(os.environ,LOCALAPPDATA=directory)
        state=temp/"TrafficMonitor/AgyWeb"; (state/"FirefoxProfile").mkdir(parents=True)
        def run(page,code):
            result=subprocess.run([str(helper),"fixture","http://127.0.0.1:%d/%s"%(server.server_port,page)],env=env,timeout=75)
            assert result.returncode==code,(page,result.returncode)
        try:
            run("first",2)
            (state/"background-enabled").touch()
            for page in ("first","again"):
                run(page,0)
                data=json.loads((state/"usage.json").read_text())
                assert data["state"]=="ready"
                assert data["gemini"]=={"week":{"remaining":99,"seconds":601200},"five":{"remaining":99,"seconds":17280}}
                assert data["claude"]=={"week":{"remaining":44,"seconds":381600},"five":{"remaining":100,"seconds":None}}
            run("login",2)
            assert not (state/"background-enabled").exists()
            run("again",2)
        finally:
            server.shutdown();server.server_close()
    print("PASS: two independent headless launches, persistent browser session, menu interaction, four quota windows and sign-out pause")

if __name__=="__main__":
    main()

