#pragma once

static const wchar_t* kOverlayInitScript = LR"DP_JS(
(() => {
  if (window.top !== window.self || window.__DESKPANE_MOUNTED__) return;
  window.__DESKPANE_MOUNTED__ = true;

  const state = {
    locked: false,
    sleepDelay: '5000',
    autoMute: true,
    lightGlass: false,
    monitorIndex: 0,
    monitors: [{ index: 0, label: '显示器 1 (主)' }],
    spotlightOpen: false
  };

  const SLEEP_LABELS = {
    instant: '切出即冻结',
    '5000': '5秒后冻结',
    '30000': '30秒后冻结',
    never: '保持常驻'
  };

  const post = (type, payload) => {
    try {
      window.chrome?.webview?.postMessage(JSON.stringify(payload ? { type, ...payload } : { type }));
    } catch {}
  };

  // Attach non-passive wheel interceptor ONLY on WeRead so all other sites keep 100% GPU compositor scrolling
  if (location.hostname.includes('weread.qq.com')) {
    let lastTurnTs = 0;
    const TURN_COOLDOWN_MS = 80;

    const findWeReadBtn = (dir) => {
      const target = dir === 'next' ? '下一页' : '上一页';
      const fallback = dir === 'next' ? '下一章' : '上一章';
      const nodes = document.querySelectorAll(
        'button, a, [role="button"], .renderTarget_pager_button_right, .renderTarget_pager_button_left'
      );
      let fb = null;
      for (let i = 0; i < nodes.length; i++) {
        const el = nodes[i];
        const r = el.getBoundingClientRect();
        if (r.width <= 0 || r.height <= 0) continue;
        const txt = (el.textContent || '').trim();
        if (txt.includes(target)) return el;
        if (!fb && txt.includes(fallback)) fb = el;
      }
      return fb;
    };

    const isInsideScrollableOverlay = (target) => {
      let el = target && target.nodeType === 1 ? target : (target ? target.parentElement : null);
      const vw = window.innerWidth || 1280;
      const panelRe = /(review|comment|thought|catalog|notepanel|searchpanel|dialog|modal|drawer|popup|popover|floatpanel|floatlayer)/i;
      while (el && el !== document.body && el !== document.documentElement) {
        if (el.getAttribute && (el.getAttribute('role') === 'dialog' || el.getAttribute('aria-modal') === 'true')) {
          return true;
        }
        const cls = typeof el.className === 'string' ? el.className : '';
        if (cls && panelRe.test(cls)) return true;
        const cs = getComputedStyle(el);
        const ov = cs.overflowY;
        if ((ov === 'auto' || ov === 'scroll' || ov === 'overlay') && el.scrollHeight > el.clientHeight + 2) {
          if (el.clientWidth < vw * 0.92 || cs.position === 'fixed' || cs.position === 'absolute') {
            return true;
          }
        }
        if ((cs.position === 'fixed' || cs.position === 'absolute') &&
            el.clientWidth > 180 && el.clientWidth < vw * 0.85 &&
            el.clientHeight > 180 && (parseInt(cs.zIndex, 10) || 0) > 10) {
          return true;
        }
        el = el.parentElement;
      }
      return false;
    };

    window.addEventListener('wheel', (e) => {
      if (state.spotlightOpen || Math.abs(e.deltaY) < 4) return;
      if (isInsideScrollableOverlay(e.target)) return;
      const btn = findWeReadBtn(e.deltaY > 0 ? 'next' : 'prev');
      if (!btn) return;
      e.preventDefault();
      const now = performance.now();
      if (now - lastTurnTs < TURN_COOLDOWN_MS) return;
      lastTurnTs = now;
      btn.click();
    }, { passive: false, capture: true });
  }

  function mountUI() {
    if (!document.documentElement || document.getElementById('__deskpane_host')) return;

    const host = document.createElement('div');
    host.id = '__deskpane_host';
    host.style.cssText = 'position:fixed;inset:0;pointer-events:none;z-index:2147483647;';
    document.documentElement.appendChild(host);

    const shadow = host.attachShadow({ mode: 'closed' });
    shadow.innerHTML = `
      <style>
        :host {
          --glass-elev: rgba(26, 28, 35, 0.92);
          --glass-border: rgba(255, 255, 255, 0.14);
          --glass-rim: rgba(255, 255, 255, 0.22);
          --glass-text: #f5f5f7;
          --glass-muted: rgba(235, 235, 245, 0.58);
          --glass-hover: rgba(255, 255, 255, 0.10);
          --seg-bg: rgba(0, 0, 0, 0.30);
          --seg-active: rgba(255, 255, 255, 0.18);
          --shadow: 0 22px 54px -12px rgba(0,0,0,0.45), 0 6px 18px -4px rgba(0,0,0,0.24), inset 0 1px 0 var(--glass-rim);
          font-family: "Segoe UI Variable", "Segoe UI", "Microsoft YaHei UI", sans-serif;
        }
        .light {
          --glass-elev: rgba(255, 254, 251, 0.95);
          --glass-border: rgba(60, 48, 35, 0.12);
          --glass-rim: rgba(255, 255, 255, 0.92);
          --glass-text: #1c1917;
          --glass-muted: rgba(68, 64, 60, 0.64);
          --glass-hover: rgba(28, 25, 23, 0.07);
          --seg-bg: rgba(28, 25, 23, 0.07);
          --seg-active: rgba(255, 255, 255, 0.95);
          --shadow: 0 20px 48px -12px rgba(40,30,15,0.22), 0 4px 14px -4px rgba(40,30,15,0.1), inset 0 1px 0 var(--glass-rim);
        }
        * { box-sizing: border-box; }
        .glass-elev {
          background: var(--glass-elev);
          backdrop-filter: blur(34px) saturate(190%);
          -webkit-backdrop-filter: blur(34px) saturate(190%);
          border: 1px solid var(--glass-border);
          color: var(--glass-text); box-shadow: var(--shadow);
        }
        button {
          border: none; background: transparent; color: var(--glass-text);
          font-family: inherit; cursor: pointer; display: inline-flex;
          align-items: center; justify-content: center; gap: 5px;
          transition: background 0.14s ease, transform 0.10s ease;
        }
        button:active { transform: scale(0.95); }
        .chip-btn { height: 28px; padding: 0 10px; border-radius: 999px; font-size: 12px; font-weight: 500; }
        .chip-btn:hover, .spot-item:hover { background: var(--glass-hover); }
        .popover {
          position: fixed; top: 56px; left: 50%; transform: translateX(-50%);
          width: 304px; border-radius: 18px; padding: 14px 16px;
          display: none; flex-direction: column; gap: 12px; font-)DP_JS"
LR"DP_JS(size: 12px;
          pointer-events: auto;
        }
        .popover.open { display: flex; }
        .row { display: flex; align-items: center; justify-content: space-between; gap: 8px; }
        .muted { font-size: 11px; color: var(--glass-muted); }
        .segs {
          display: grid; grid-template-columns: repeat(4, 1fr); gap: 4px;
          padding: 4px; border-radius: 12px; background: var(--seg-bg);
        }
        .mon-list {
          display: flex; flex-wrap: wrap; gap: 5px;
          padding: 4px; border-radius: 12px; background: var(--seg-bg);
        }
        .seg { height: 26px; border-radius: 8px; font-size: 11px; font-weight: 500; opacity: 0.72; }
        .mon-btn {
          flex: 1 1 auto; min-width: 78px; height: 26px; padding: 0 8px;
          border-radius: 8px; font-size: 11px; font-weight: 500; opacity: 0.72;
        }
        .seg.active, .mon-btn.active {
          background: var(--seg-active); opacity: 1; box-shadow: 0 1px 4px rgba(0,0,0,0.14);
        }
        .sw {
          position: relative; width: 36px; height: 20px; border-radius: 99px;
          background: var(--seg-bg); border: 1px solid var(--glass-border); flex-shrink: 0;
        }
        .sw::after {
          content: ''; position: absolute; top: 2px; left: 2px; width: 14px; height: 14px;
          border-radius: 50%; background: #fff; box-shadow: 0 1px 3px rgba(0,0,0,0.3);
          transition: transform 0.20s cubic-bezier(0.34, 1.56, 0.64, 1);
        }
        .sw.on { background: #6366f1; border-color: rgba(129,140,248,0.5); }
        .sw.on::after { transform: translateX(16px); }
        .prefs-catcher { position: fixed; inset: 0; display: none; pointer-events: auto; }
        .prefs-catcher.open { display: block; }
        .backdrop {
          position: fixed; inset: 0; background: rgba(0, 0, 0, 0.16);
          opacity: 0; pointer-events: none; will-change: opacity;
          transition: opacity 0.16s ease;
        }
        .backdrop.open { opacity: 1; pointer-events: auto; }
        .spot {
          position: fixed; top: 15vh; left: 50%; width: min(560px, 92vw);
          transform: translate(-50%, -8px) scale(0.98); opacity: 0; pointer-events: none;
          will-change: transform, opacity; border-radius: 20px; overflow: hidden;
          transition: transform 0.16s cubic-bezier(0.16, 1, 0.3, 1), opacity 0.14s ease;
        }
        .spot.open { transform: translate(-50%, 0) scale(1); opacity: 1; pointer-events: auto; }
        .spot-head {
          display: flex; align-items: center; gap: 10px; padding: 14px 16px;
          border-bottom: 1px solid var(--glass-border);
        }
        .spot-input {
          flex: 1; border: none; background: transparent; outline: none;
          color: var(--glass-text); font-size: 14px; font-weight: 500; font-family: inherit;
        }
        .spot-input::placeholder { color: var(--glass-muted); }
        .go-btn {
          padding: 6px 12px; border-radius: 10px; background: #6366f1; color: #fff;
          font-size: 12px; font-weight: 500;
        }
        .go-btn:hover { background: #4f46e5; }
        .spot-body { padding: 8px; display: flex; flex-direction: column; gap: 2px; }
        .spot-item {
          width: 100%; justify-content: flex-start; padding: 9px 12px; border-radius: 12px;
          font-size: 13px; text-align: left;
        }
        .spot-foot {
          padding: 7px 16px; border-top: 1px solid var(--glass-border);
          display: flex; justify-content: flex-end; font-size: 11px; color: var(--glass-muted);
        }
        svg { width: 15px; height: 15px; stroke: currentColor; fill: none; stroke-width: 2; stroke-linecap: round; stroke-linejoin: round; }
      </style>

      <div id="root">
        <div class="prefs-catcher" id="prefsCatcher"></div>
        <div class="glass-elev popover" id="popover">
          <div class="row"><strong>桌面偏好</strong></div>
          <div>
            <div class="row" style="margin-bottom:6px;"><span>显示位置</span><span class="muted" id="monLbl">显示器 1</span></div>
            <div class="mon-list" id="monList"></div>
          </div>
          <div>
            <div class="row" style="margin-bottom:6px;"><span>失焦自动休眠</span><span class="muted" id="sleepLbl">5秒后冻结</span></div>
            <div class="segs" id="segs">
              <button class="seg" data-v="instant">立即</button>
              <button class="seg active" data-v="5000">5秒</button>
              <button class="seg" data-v="30000">30秒</button>
              <button class="seg" data-v="never">常驻</button>
            </div>
          </div>
          <div class="row"><span>失焦自动静音</span><button class="sw on" id="swMute"></button></div>
          <div class="row"><span>浅色毛玻璃浮层</span><button class="sw" id="swGlass"></button></div>
          <div class="row" style="padding-top:4px;border-top:1px solid var(--glass-border);">
            <button class="chip-btn" id="bHome" style="padding:0 8px;">返回主页</button>
            <button class="chip-btn" id="bQuit" style="color:#f87171;padding:0 8px;">退出 Desk Pane</button>
          </div>
        </div>

        <div class="backdrop" id="backdrop"></div>
        <div class="glass-elev spot" id="spot">
          <div class="spot-head">
            <svg viewBox="0 0 24 24" style="width:18px;height:18px;color:#818cf8;flex-shrink:0;"><circle cx="12" cy="12" r="10"/><polygon points="16.24 7.76 14.12 14.12 7.76 16.24 9.88 9.88 16.24 7.76"/></svg>
            <input class="spot-input" id="spotInput" placeholder="输入网址、本地 .html 路径或 / 指令..." />
            <button class="go-btn" id="spotGo">前往 ↵</button>
          </div>
          <div class="spot-body">
            <button class="spot-item" id="sPickFile">📂 打开HTML...</button>
            <button class="spot-item" data-url="https://weread.qq.com">📖 微信读书</button>
            <button class="spot-item" data-url="https://www.google.com">🔍 谷歌搜索</button>
            <button class="spot-item" id="sHome">🏠 返回主页</button>
          </div>
          <div)DP_JS"
LR"DP_JS( class="spot-foot"><span>Esc 收起</span></div>
        </div>
      </div>
    `;

    const $ = (id) => shadow.getElementById(id);
    const root = $('root'), prefsCatcher = $('prefsCatcher'), popover = $('popover');
    const backdrop = $('backdrop'), spot = $('spot'), spotInput = $('spotInput');
    const swMute = $('swMute'), swGlass = $('swGlass'), sleepLbl = $('sleepLbl');
    const monLbl = $('monLbl'), monList = $('monList');
    const segBtns = Array.from(shadow.querySelectorAll('.seg'));

    let popoverOpen = false;
    let lastMonKey = '';

    const setPopover = (open) => {
      if (popoverOpen === open) return;
      popoverOpen = open;
      popover.classList.toggle('open', open);
      prefsCatcher.classList.toggle('open', open);
      post('prefsState', { open });
    };

    const openSpot = () => {
      if (state.spotlightOpen) return;
      setPopover(false);
      state.spotlightOpen = true;
      backdrop.classList.add('open');
      spot.classList.add('open');
      post('spotState', { open: true });
      spotInput.value = location.protocol === 'file:'
        ? decodeURIComponent(location.pathname).replace(/^\/([A-Za-z]:)/, '$1')
        : location.href;
      requestAnimationFrame(() => { spotInput.focus(); spotInput.select(); });
    };

    const closeSpot = () => {
      if (!state.spotlightOpen) return;
      state.spotlightOpen = false;
      backdrop.classList.remove('open');
      spot.classList.remove('open');
      post('spotState', { open: false });
    };

    const submitInput = (raw) => {
      const v = (raw || '').trim();
      if (!v) return;
      if (v === '/open') { closeSpot(); post('pickLocalFile'); return; }
      if (v === '/lock') { state.locked = !state.locked; syncUI(); post('setLocked', { value: state.locked }); closeSpot(); return; }
      if (v === '/glass') { state.lightGlass = !state.lightGlass; syncUI(); post('setLightGlass', { value: state.lightGlass }); closeSpot(); return; }
      if (v === '/home') { closeSpot(); post('goHome'); return; }
      if (v === '/quit') { closeSpot(); post('quit'); return; }
      closeSpot();
      post('navigate', { url: v });
    };

    const renderMonitors = () => {
      const mons = Array.isArray(state.monitors) && state.monitors.length
        ? state.monitors : [{ index: 0, label: '显示器 1' }];
      const key = state.monitorIndex + '|' + mons.map(m => m.index + ':' + m.label).join(',');
      if (key === lastMonKey) return;
      lastMonKey = key;

      const active = mons.find(m => m.index === state.monitorIndex) || mons[0];
      monLbl.textContent = active ? active.label : '显示器 1';
      monList.textContent = '';
      for (const m of mons) {
        const btn = document.createElement('button');
        btn.className = m.index === state.monitorIndex ? 'mon-btn active' : 'mon-btn';
        btn.textContent = m.label;
        btn.onclick = () => {
          state.monitorIndex = m.index;
          renderMonitors();
          post('setMonitor', { value: String(m.index) });
        };
        monList.appendChild(btn);
      }
    };

    const syncUI = () => {
      root.classList.toggle('light', !!state.lightGlass);
      swMute.classList.toggle('on', !!state.autoMute);
      swGlass.classList.toggle('on', !!state.lightGlass);
      sleepLbl.textContent = SLEEP_LABELS[state.sleepDelay] || '5秒后冻结';
      for (const b of segBtns) b.classList.toggle('active', b.dataset.v === state.sleepDelay);
      renderMonitors();
    };

    prefsCatcher.addEventListener('mousedown', (e) => { e.stopPropagation(); setPopover(false); });
    $('bHome').onclick = () => { setPopover(false); post('goHome'); };
    $('bQuit').onclick = () => post('quit');

    for (const btn of segBtns) {
      btn.onclick = () => {
        state.sleepDelay = btn.dataset.v;
        syncUI();
        post('setSleepDelay', { value: state.sleepDelay });
      };
    }
    swMute.onclick = () => { state.autoMute = !state.autoMute; syncUI(); post('setAutoMute', { value: state.autoMute }); };
    swGlass.onclick = () => { state.lightGlass = !state.lightGlass; syncUI(); post('setLightGlass', { value: state.lightGlass }); };

    backdrop.onclick = closeSpot;
    $('spotGo').onclick = () => submitInput(spotInput.value);
    spotInput.onkeydown = (e) => {
      if (e.key === 'Enter') { e.preventDefault(); submitInput(spotInput.value); }
      else if (e.key === 'Escape') closeSpot();
    };
    $('sPickFile').onclick = () => { closeSpot(); post('pickLocalFile'); };
    $('sHome').onclick = () => { closeSpot(); post('goHome'); };
    shadow.querySelectorAll('[data-url]').forEach(btn => {
      btn.onclick = () => submitInput(btn.getAttribute('data-url'));
    });

    window.addEventListener('keydown', (e) => {
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') {
        e.preventDefault();
        state.spotlightOpen ? closeSpot() : openSpot();
      } else if (e.key === 'Escape') {
        if (state.spotlightOpen) closeSpot();
        else if (popoverOpen) setPopover(false);
      }
    }, true);

    window.__deskPaneReceive = (msg) => {
      if (!msg) return;
      if (msg.type === 'openSpotlight') openSpot();
      else if (msg.type === 'toggleSpotlight') state.spotlightOpen ? closeSpot() : openSpot();
      else if (msg.type === 'togglePrefs') { closeSpot(); setPopover(!popoverOpen); }
      else if (msg.type === 'syncState') {
        Object.assign(state, msg.state || {});
        syncUI();
      }
    };

    syncUI();
    post('ready');

    // Notify native host only after real visible page content has painted (prevents dismissing startup cache onto a blank SPA shell)
    let paintedSent = false;
    const hasRealContent = () => {
      const b = document.body;
      if (!b) return false;
      if ((b.innerText || '').trim().length > 0) return true;
      return !!b.querySelector('img,canvas,svg,video,iframe,input,button');
    };
    const notifyPainted = () => {
      if (paintedSent) return;
      paintedSent = )DP_JS"
LR"DP_JS(true;
      requestAnimationFrame(() => requestAnimationFrame(() => post('contentPainted')));
    };
    const checkPaint = () => {
      if (paintedSent) return true;
      if (document.readyState !== 'loading' && hasRealContent()) {
        notifyPainted();
        return true;
      }
      return false;
    };
    if (!checkPaint()) {
      const obs = new MutationObserver(() => { if (checkPaint()) obs.disconnect(); });
      if (document.documentElement) obs.observe(document.documentElement, { childList: true, subtree: true, characterData: true });
      window.addEventListener('load', () => { if (!checkPaint()) setTimeout(() => { obs.disconnect(); notifyPainted(); }, 600); }, { once: true });
      setTimeout(() => { obs.disconnect(); if (!paintedSent && hasRealContent()) notifyPainted(); }, 4000);
    }
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', mountUI, { once: true });
  } else {
    mountUI();
  }
})();
)DP_JS";
