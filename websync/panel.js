(() => {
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

  const result=readPanel();
  if (!result.target) return result;
  const rect=result.target.getBoundingClientRect();
  return {state:result.state,x:Math.round(rect.left+rect.width/2),y:Math.round(rect.top+rect.height/2)};
})()
