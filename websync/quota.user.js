// ==UserScript==
// @name         TrafficMonitor · agy 网页额度同步
// @namespace    trafficmonitor.codexquota
// @version      1.6.2
// @description  在日常 Firefox 中打开 Antigravity 的 View Usage 并同步额度
// @match        http://127.0.0.1/*
// @match        https://antigravity.google.com/*
// @run-at       document-idle
// @noframes
// @grant        GM_getValue
// @grant        GM_setValue
// @grant        GM_deleteValue
// @downloadURL  none
// @updateURL    none
// ==/UserScript==
(async () => {
  "use strict";
  const origin = "https://antigravity.google.com";
  const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
  const slot = "tm-agy-window-task";
  const controller = /^http:\/\/127\.0\.0\.1:39267\/[0-9a-f]{32}\/control$/;
  const statusText = {
    TAB: "已连接，等待同步", ready: "已同步", LOGIN: "请打开官网登录，再点立即重试",
    CHECK: "未收到额度。请确认官网已登录，然后点立即重试", PAGE: "未能读取 View Usage，请检查官网面板后重试"
  };
  if (location.origin === "http://127.0.0.1:39267" && /^\/[a-f0-9]{32}\/control$/.test(location.pathname)) {
    const status = document.getElementById("status"), retry = document.getElementById("retry");
    if (!status || !retry) return;
    async function post(route, data) {
      const response = await fetch(new URL(route, location.href), {method:"POST", headers:{"X-Quota-Control":"1"},
        credentials:"omit", redirect:"error", body:data ? JSON.stringify(data) : null});
      if (response.status===404 && route.startsWith("result/")) return {};
      if (!response.ok) throw Error("local bridge");
      return response.json();
    }
    retry.disabled = false;
    retry.onclick = () => post("retry").catch(() => {status.textContent = "等待 TrafficMonitor";});
    for (;;) {
      try {
        const receipt = GM_getValue(slot);
        if (receipt && receipt.back===location.href && receipt.result) {
          await post("result/"+receipt.id,receipt.result);
          GM_deleteValue(slot);
        }
        if (document.hidden) {
          status.textContent="等待独立窗口的同步标签页可见";
        } else {
          const job = await post("job");
          status.textContent = statusText[job.status] || "等待同步";
          if (job.id && /^[0-9a-f]{32}$/.test(job.id)) {
            GM_setValue(slot,{id:job.id,back:location.href,started:Date.now()});
            // The official site defers mounting the model picker in an unseen tab.
            location.replace(origin+"/u/0/remote#tm-agy="+job.id);
            return;
          }
        }
      } catch {status.textContent = "等待 TrafficMonitor 网页同步服务";}
      await sleep(1800);
    }
  }
  if (location.origin !== origin || !/^\/(?:u\/\d+\/)?remote\/?$/.test(location.pathname)) return;
  const match = /^#tm-agy=([0-9a-f]{32})$/.exec(location.hash);
  if (!match) return;
  const task = GM_getValue(slot);
  if (!task || task.id!==match[1] || !controller.test(task.back) || task.result || Date.now()-task.started>65000) return;
  function finish(result) {
    if (GM_getValue(slot)?.id!==task.id) return;
    GM_setValue(slot,{...task,result});
    location.replace(task.back);
  }
  function readPanel(root = document) {
    // Components may live in a shadow tree or a same-origin frame.
    const doc = root.ownerDocument || root, view = doc.defaultView;
    const elements = [...root.querySelectorAll("*")];
    for (const e of elements) {
      let nested = e.shadowRoot;
      if (e.localName === "iframe") {
        try {
          const child = e.contentDocument;
          if (child?.body && child.location.origin === location.origin) nested = child;
        } catch {}
      }
      if (nested) {
        const result = readPanel(nested);
        if (result.state !== "wait") return result;
      }
    }
    const normalize = s => (s || "").replace(/\s+/g, " ").trim();
    const visible = e => e.getClientRects().length && view.getComputedStyle(e).visibility === "visible";
    const gemini = /^(Gemini Models|Gemini 模型)$/i;
    const claude = /^(Claude (?:and|&) GPT models|Claude (?:和|与) GPT 模型)$/i;
    const weekly = /(?:weekly limit|每周限额|每周限制|周额度)/ig;
    const five = /(?:5\s*h(?:our)?\s*limit|5\s*小时(?:限额|限制|额度))/ig;
    function readGroup(text) {
      const rows = [...text.matchAll(new RegExp(weekly.source + "|" + five.source, "ig"))];
      if (rows.length !== 2) return null;
      const result = {};
      for (let i = 0; i < rows.length; ++i) {
        const row = text.slice(rows[i].index, rows[i+1]?.index);
        const pct = row.match(/(\d{1,3}(?:\.\d+)?)\s*%\s*(?:left|remaining|剩余)|剩余\s*(\d{1,3}(?:\.\d+)?)\s*%/i);
        if (!pct) return null;
        const remaining = Number(pct[1] ?? pct[2]);
        if (remaining > 100) return null;
        const duration = row.match(/(?:resets?\s+in|重置倒计时)\s*[:：]?\s*((?:\d+\s*(?:days?|hours?|minutes?|[dhm]|天|小时|分钟)\s*)+)/i)
          || row.match(/((?:\d+\s*(?:天|小时|分钟)\s*)+)(?:后重置)/);
        let seconds = null;
        if (duration) {
          seconds = 0;
          for (const m of duration[1].matchAll(/(\d+)\s*(days?|hours?|minutes?|[dhm]|天|小时|分钟)/ig))
            seconds += Number(m[1]) * (/^(d|天)/i.test(m[2]) ? 86400 : /^(h|小时)/i.test(m[2]) ? 3600 : 60);
        }
        result[/weekly|周/i.test(rows[i][0]) ? "week" : "five"] = {remaining, seconds};
      }
      return result.week && result.five ? result : null;
    }
    const panel=root.querySelector('[data-testid="model-quota-panel"]');
    if (panel?.querySelector('[data-testid="model-quota-refreshing"]') && visible(panel)) return {state:"loading"};
    const headings = elements.filter(e => e.children.length <= 3 && gemini.test(normalize(e.textContent)) && visible(e));
    for (const heading of headings) {
      for (let box = heading.parentElement; box && box !== doc.body; box = box.parentElement) {
        if (!box.innerText) continue;
        const text = normalize(box.innerText);
        const groups = text.match(/(?:Gemini Models|Gemini 模型)\s*(.*?)\s*(?:Claude (?:and|&) GPT models|Claude (?:和|与) GPT 模型)\s*(.*)/i);
        if (!groups) continue;
        const a=readGroup(groups[1]), b=readGroup(groups[2]);
        if (a && b) return {state:"ready",gemini:a,claude:b};
      }
    }
    const controls = [...root.querySelectorAll('button,[role="button"],[role="combobox"],[role^="menuitem"],[aria-haspopup],a')].filter(visible);
    const label = e => normalize([e.getAttribute("aria-label"), e.getAttribute("title"), e.innerText].filter(Boolean).join(" "));
    const usageText = /^(?:View Usage|查看用量|查看使用情况|查看额度)$/i;
    const byTestId = id => {
      const e=root.querySelector('[data-testid="'+id+'"]');return e && visible(e) ? e : null;
    };
    const usage = byTestId("model-selector-view-usage") || controls.find(e => usageText.test(normalize(e.innerText)) || usageText.test(normalize(e.getAttribute("aria-label"))))
      || elements.find(e => !e.childElementCount && usageText.test(normalize(e.textContent)) && visible(e));
    const modelText = /^(?:Gemini\s+\d|Claude\s+(?:Opus|Sonnet)|GPT[-\s]\d)/i;
    const picker = byTestId("model-selector-trigger") || controls.find(e => /(?:^(?:select|choose|switch) (?:a )?model|选择模型|切换模型)/i.test(label(e)))
      || controls.find(e => modelText.test(normalize(e.innerText)) && !e.closest('[role="menu"],[role="listbox"],aside,nav'))
      || elements.find(e => !e.childElementCount && modelText.test(normalize(e.textContent)) && visible(e)
        && !e.closest('aside,nav,[role="menu"],[role="listbox"]') && e.getBoundingClientRect().top > view.innerHeight/2);
    const target=usage || picker;
    if (target) return {state:usage ? "usage":"picker", target};
    if (controls.some(e => /^(?:sign in(?: with google)?|log in|continue with google|登录|使用 Google 账号登录)$/i.test(normalize(e.innerText))))
      return {state:"login"};
    return {state:"wait"};
  }
  const end = Date.now() + 32000;
  let previous = "", attempts = 0;
  const seen=new Set();
  while (Date.now() < end && GM_getValue(slot)?.id === task.id) {
    const data = readPanel();
    seen.add(data.state);
    if (data.state === "ready" || data.state === "login") {
      finish(data); return;
    }
    if (data.state !== previous) { attempts = 0; previous = data.state; }
    if ((data.state === "usage" || data.state === "picker") && attempts < 3) {
      const hit = data.target;
      const el = hit.closest('button,[role^="menuitem"],[role="combobox"],[role="button"],[aria-haspopup]') || hit;
      if (el) {
        const view = el.ownerDocument.defaultView;
        const rect = el.getBoundingClientRect();
        const init = {bubbles:true, cancelable:true, composed:true, view, pointerType:"mouse",
          clientX:rect.x+rect.width/2, clientY:rect.y+rect.height/2};
        if (data.state === "usage") {
          // Mouse-enter does not bubble. Deliver it to the hovered label and its row ancestors.
          for (let row=hit, depth=0; row && depth<5 && row!==el.ownerDocument.body; row=row.parentElement,depth++) {
            row.dispatchEvent(new view.PointerEvent("pointerenter",{...init,bubbles:false}));
            row.dispatchEvent(new view.MouseEvent("mouseenter",{...init,bubbles:false}));
          }
          for (const type of ["pointerover","pointermove"]) hit.dispatchEvent(new view.PointerEvent(type, init));
          for (const type of ["mouseover","mousemove"]) hit.dispatchEvent(new view.MouseEvent(type,init));
          el.dispatchEvent(new view.KeyboardEvent("keydown",{bubbles:true,key:"ArrowRight",code:"ArrowRight"}));
          await sleep(250);
        }
        if ((data.state === "picker" || attempts > 0) && readPanel().state===data.state) {
          hit.dispatchEvent(new view.PointerEvent("pointerdown",{...init,button:0,buttons:1}));
          hit.dispatchEvent(new view.MouseEvent("mousedown",{...init,button:0,buttons:1}));
          hit.dispatchEvent(new view.PointerEvent("pointerup",{...init,button:0}));
          hit.dispatchEvent(new view.MouseEvent("mouseup",{...init,button:0}));
          await sleep(180);
          if (hit.isConnected && readPanel().state === data.state) hit.click();
        }
        attempts++;
      }
    }
    await sleep(600);
  }
  if (GM_getValue(slot)?.id === task.id) finish({state:"page", steps:[...seen].join(","),
    frames:[...document.querySelectorAll("iframe")].slice(0,5).map(f=>{
      try {const h=new URL(f.src,location.href).hostname;
        return h===location.hostname?"same":/(?:^|\.)(?:google\.com|googleusercontent\.com|gstatic\.com|antigravity\.google)$/.test(h)?h:"other";
      } catch {return "other";}
    }).join(",")});
})();
