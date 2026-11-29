(() => {
  'use strict';

  const SG = (window.SG = window.SG || {});

  SG.bridge = window.chrome && window.chrome.webview ? window.chrome.webview : null;
  SG.send = (payload) => {
    if (SG.bridge) SG.bridge.postMessage(payload);
  };

  SG.state = {
    project: {
      projectId: '',
      title: 'StoryGraph Studio',
      author: '',
      globalStylePrompt: '',
      workspaceDir: '',
      dirty: false,
      selectedBlockId: '',
      currentParentId: '',
    },
    blocks: [],
    edges: [],
    characters: [],
    locations: [],
    settings: [],
    aiConfig: {
      provider: 'deepseek',
      authMode: 'api_key',
      baseUrl: '',
      apiKey: '',
      model: '',
      thinkingLevel: 'auto',
      temperature: 0.8,
      maxContextTokens: 12000,
      upstreamTailChars: 600,
      maxChatContextTokens: 8000,
    },
    summaryConfig: { enabled: false, provider: 'deepseek', model: 'deepseek-flash' },
    activeProvider: 'deepseek',
    providerProfiles: {},
    detectedModels: [],
    activeModelCapability: { supportsThinking: false, thinkingLevels: [], supportsCache: false, liveDetected: false },
    modelsDetecting: false,
    modelDetectError: '',
    authBusy: false,
    probeBusy: false,
    lastProbe: null,
    usage: {
      summary: { totalRequests: 0, totalInputTokens: 0, totalOutputTokens: 0, totalThinkingTokens: 0, totalCacheReadTokens: 0, cacheSupported: false, overallCacheHitRate: -1 },
      activeModel: { requestCount: 0, inputTokens: 0, outputTokens: 0, cacheSupported: false, cacheHitRate: -1 },
      models: [],
      history: [],
    },
    aiBusy: false,
    aiTaskKind: '',
    aiTargetBlockId: '',
    pendingCandidates: {},
    lastBlockReasonings: {},
    undo: { canUndo: false, canRedo: false, undoLabel: '', redoLabel: '' },
    git: { bound: false, isRepo: false, currentBranch: '未绑定', branches: [], commits: [] },
    doubao: { visible: false, width: 460, ready: false, generating: false, url: '', title: '', messageCount: 0, activeReqId: '' },
    chatHistory: [],
  };

  SG.streaming = {
    active: false,
    taskKind: '',
    blockId: '',
    model: '',
    text: '',
    reasoning: '',
  };

  SG.ui = {
    openModalKind: '',
    aiModalSubTab: 'config',
    lastAiModalProvider: '',
    lastAiModalSubTab: '',
    activeTab: 'story',
    rightTab: 'inspector',
    inspProseTab: 'human',
    writerFocusMode: false,
    selectedEdgeId: '',
    activeCharTraceId: '',
    activeLocTraceId: '',
    activeSettingId: '',
    settingBoundId: '',
    settingKindFilter: 'all',
    settingCatFilter: '',
    settingHolderFilter: '',
    settingQuery: '',
    settingFlushTimer: null,
    toastTimer: null,
    flushTimer: null,
    inspectorBoundId: '',
    lastPreviewReq: null,
    pendingFocusField: '',
    candViewMode: 'diff',
    cachedSelection: null,
    searchQuery: '',
    searchScope: 'all',
  };

  SG.PROVIDERS = [
    { id: 'deepseek', name: 'DeepSeek', sub: '深度求索', consoleUrl: 'https://platform.deepseek.com/api_keys', defUrl: 'https://api.deepseek.com/v1', defModel: 'deepseek-flash' },
    { id: 'doubao_web', name: '豆包网页版', sub: '内置可见浏览器', consoleUrl: 'https://www.doubao.com/chat/', defUrl: 'https://www.doubao.com/chat/', defModel: 'doubao-web' },
    { id: 'gemini', name: 'Gemini', sub: 'Google 原生', consoleUrl: 'https://aistudio.google.com/apikey', defUrl: 'https://generativelanguage.googleapis.com/v1beta', defModel: 'gemini-2.5-flash' },
    { id: 'claude', name: 'Claude', sub: 'Anthropic 原生', consoleUrl: 'https://console.anthropic.com/settings/keys', defUrl: 'https://api.anthropic.com/v1', defModel: 'claude-sonnet-4-5' },
    { id: 'qwen', name: 'Qwen 千问', sub: '阿里云百炼', consoleUrl: 'https://bailian.console.aliyun.com/', defUrl: 'https://dashscope.aliyuncs.com/compatible-mode/v1', defModel: 'qwen-plus' },
    { id: 'openai', name: 'OpenAI', sub: 'GPT / o 系列', consoleUrl: 'https://platform.openai.com/api-keys', defUrl: 'https://api.openai.com/v1', defModel: 'gpt-4o' },
    { id: 'ollama', name: 'Ollama', sub: '本地模型', consoleUrl: '', defUrl: 'http://localhost:11434/v1', defModel: 'qwen2.5:14b' },
    { id: 'custom', name: '自定义', sub: 'OpenAI 兼容', consoleUrl: '', defUrl: '', defModel: '' },
  ];

  SG.viewports = {
    story: { panX: 50, panY: 85, zoom: 1.0, minZoom: 0.35, maxZoom: 2.2 },
    characters: { panX: 50, panY: 85, zoom: 1.0, minZoom: 0.4, maxZoom: 2.2 },
    locations: { panX: 50, panY: 85, zoom: 1.0, minZoom: 0.3, maxZoom: 4.0 },
  };

  SG.blockMap = new Map();
  SG.charMap = new Map();
  SG.locMap = new Map();
  SG.edgeMap = new Map();
  SG.settingMap = new Map();

  SG.$ = (id) => document.getElementById(id);
  SG.esc = (s) => String(s ?? '').replace(/[&<>"']/g, (m) => ({
    '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;',
  }[m]));

  SG.getActiveProfile = () => {
    const st = SG.state;
    return (st.providerProfiles && st.providerProfiles[st.activeProvider]) || st.aiConfig || {};
  };

  SG.fmtTokens = (n) => {
    const v = Number(n) || 0;
    if (v >= 1000000) return `${(v / 1000000).toFixed(2)}M`;
    if (v >= 1000) return `${(v / 1000).toFixed(1)}K`;
    return String(v);
  };

  SG.showToast = (msg, isError = false) => {
    const el = SG.$('toastBanner');
    if (!el) return;
    el.textContent = msg;
    el.className = isError ? 'toast error' : 'toast';
    if (SG.ui.toastTimer) clearTimeout(SG.ui.toastTimer);
    SG.ui.toastTimer = setTimeout(() => el.classList.add('hidden'), 3800);
  };

  SG.rebuildMaps = () => {
    SG.blockMap = new Map(SG.state.blocks.map((b) => [b.id, b]));
    SG.charMap = new Map(SG.state.characters.map((c) => [c.id, c]));
    SG.locMap = new Map(SG.state.locations.map((l) => [l.id, l]));
    SG.edgeMap = new Map(SG.state.edges.map((e) => [e.id, e]));
    SG.settingMap = new Map((SG.state.settings || []).map((s) => [s.id, s]));
  };

  SG.updateUndoButtons = () => {
    const u = SG.state.undo || {};
    const undoBtn = SG.$('btnUndo');
    const redoBtn = SG.$('btnRedo');
    if (undoBtn) {
      undoBtn.disabled = !u.canUndo;
      undoBtn.title = u.canUndo ? `撤销：${u.undoLabel || ''} (Ctrl+Z)` : '暂无可撤销操作 (Ctrl+Z)';
    }
    if (redoBtn) {
      redoBtn.disabled = !u.canRedo;
      redoBtn.title = u.canRedo ? `重做：${u.redoLabel || ''} (Ctrl+Y)` : '暂无可重做操作 (Ctrl+Y)';
    }
  };

  SG.renderTopbar = () => {
    const $ = SG.$;
    const st = SG.state;
    const titleInput = $('projectTitleInput');
    if (document.activeElement !== titleInput) {
      titleInput.value = st.project.title || '未命名小说';
    }
    const badge = $('dirtyBadge');
    badge.textContent = st.project.dirty ? '未保存 *' : '已保存';
    badge.className = st.project.dirty ? 'dirty-badge dirty' : 'dirty-badge clean';

    SG.updateUndoButtons();

    const ws = st.project.workspaceDir;
    const pill = $('workspacePathPill');
    if (ws) {
      const parts = ws.split(/[\\/]/).filter(Boolean);
      const shortName = parts.length > 2 ? `...\\${parts.slice(-2).join('\\')}` : ws;
      pill.textContent = `工作区: ${shortName}`;
      pill.title = `当前工作区：${ws}\n点击更换/打开工作区文件夹`;
    } else {
      pill.textContent = '未绑定工作区（点击打开或保存）';
      pill.title = '点击选择工作区文件夹';
    }

    $('gitBranchLabel').textContent = st.git.bound ? `Git: ${st.git.currentBranch}` : 'Git: 未绑定';

    const p = SG.getActiveProfile();
    const pMeta = SG.PROVIDERS.find((x) => x.id === st.activeProvider) || { name: st.activeProvider };
    const mShort = p.model || '未选模型';
    $('aiTopBadge').textContent = `${pMeta.name} · ${mShort.length > 18 ? mShort.slice(0, 17) + '…' : mShort}`;

    const uActive = st.usage?.activeModel || {};
    const uSum = st.usage?.summary || {};
    if ((uActive.requestCount || 0) > 0) {
      const hitStr = uActive.cacheSupported && uActive.cacheHitRate >= 0
        ? `缓存 ${uActive.cacheHitRate.toFixed(1)}%`
        : '缓存 不支持';
      $('meterTopText').textContent = `输入 ${SG.fmtTokens(uActive.inputTokens)} / 输出 ${SG.fmtTokens(uActive.outputTokens)} · ${hitStr}`;
    } else if ((uSum.totalRequests || 0) > 0) {
      const hitStr = uSum.cacheSupported && uSum.overallCacheHitRate >= 0
        ? `缓存 ${uSum.overallCacheHitRate.toFixed(1)}%`
        : '缓存 不支持';
      $('meterTopText').textContent = `总计 ${SG.fmtTokens((uSum.totalInputTokens || 0) + (uSum.totalOutputTokens || 0))} · ${hitStr}`;
    } else {
      $('meterTopText').textContent = 'Token 流量计';
    }
  };

  SG.openModal = (title, html, onMount, { wide = false, kind = '' } = {}) => {
    const $ = SG.$;
    SG.ui.openModalKind = kind;
    $('modalDialog').classList.toggle('wide', !!wide);
    $('modalTitle').textContent = title;
    $('modalContent').innerHTML = html;
    $('modalBackdrop').classList.remove('hidden');
    if (onMount) onMount($('modalContent'));
  };

  SG.closeModal = () => {
    const $ = SG.$;
    SG.ui.openModalKind = '';
    $('modalDialog').classList.remove('wide');
    $('modalBackdrop').classList.add('hidden');
    $('modalContent').innerHTML = '';
  };

  // 行级 LCS Diff（先剥离共同前后缀，对百章长稿亦保持毫秒级）
  SG.computeLineDiff = (oldText, newText) => {
    const a = String(oldText || '').split(/\r?\n/);
    const b = String(newText || '').split(/\r?\n/);
    let pre = 0;
    while (pre < a.length && pre < b.length && a[pre] === b[pre]) pre++;
    let suf = 0;
    while (suf < a.length - pre && suf < b.length - pre && a[a.length - 1 - suf] === b[b.length - 1 - suf]) suf++;

    const res = [];
    for (let i = 0; i < pre; i++) res.push({ type: 'same', text: a[i] });

    const midA = a.slice(pre, a.length - suf);
    const midB = b.slice(pre, b.length - suf);
    const m = midA.length;
    const n = midB.length;

    if (m === 0 && n === 0) {
      // identical
    } else if (m === 0) {
      for (const ln of midB) res.push({ type: 'add', text: ln });
    } else if (n === 0) {
      for (const ln of midA) res.push({ type: 'del', text: ln });
    } else if (m * n <= 160000) {
      const cols = n + 1;
      const dp = new Int32Array((m + 1) * cols);
      for (let i = m - 1; i >= 0; i--) {
        for (let j = n - 1; j >= 0; j--) {
          if (midA[i] === midB[j]) {
            dp[i * cols + j] = dp[(i + 1) * cols + (j + 1)] + 1;
          } else {
            const d1 = dp[(i + 1) * cols + j];
            const d2 = dp[i * cols + (j + 1)];
            dp[i * cols + j] = d1 >= d2 ? d1 : d2;
          }
        }
      }
      let i = 0;
      let j = 0;
      while (i < m && j < n) {
        if (midA[i] === midB[j]) {
          res.push({ type: 'same', text: midA[i] });
          i++;
          j++;
        } else if (dp[(i + 1) * cols + j] >= dp[i * cols + (j + 1)]) {
          res.push({ type: 'del', text: midA[i] });
          i++;
        } else {
          res.push({ type: 'add', text: midB[j] });
          j++;
        }
      }
      while (i < m) res.push({ type: 'del', text: midA[i++] });
      while (j < n) res.push({ type: 'add', text: midB[j++] });
    } else {
      for (const ln of midA) res.push({ type: 'del', text: ln });
      for (const ln of midB) res.push({ type: 'add', text: ln });
    }

    for (let i = a.length - suf; i < a.length; i++) res.push({ type: 'same', text: a[i] });
    return res;
  };

  SG.isBlankText = (s) => !String(s || '').trim();
  SG.normalizeHybridMode = (m) => (m === 'ai_first' || m === 'merge') ? m : 'human_first';

  SG.getEffectiveContent = (blk) => {
    if (!blk) return '';
    const h = blk.humanContent || '';
    const a = blk.content || '';
    const hasH = !SG.isBlankText(h);
    const hasA = !SG.isBlankText(a);
    const mode = SG.normalizeHybridMode(blk.contentMode);
    if (mode === 'ai_first') return hasA ? a : h;
    if (mode === 'merge') {
      if (hasH && hasA) return h + (h.endsWith('\n') ? '\n' : '\n\n') + a;
      return hasH ? h : a;
    }
    return hasH ? h : a;
  };

  SG.getEffectiveSummary = (blk) => {
    if (!blk) return '';
    const h = blk.humanSummary || '';
    const a = blk.summary || '';
    const hasH = !SG.isBlankText(h);
    const hasA = !SG.isBlankText(a);
    const mode = SG.normalizeHybridMode(blk.summaryMode);
    if (mode === 'ai_first') return hasA ? a : h;
    if (mode === 'merge') {
      if (hasH && hasA) return `【人工总结】${h}\n【AI 简述】${a}`;
      return hasH ? h : a;
    }
    return hasH ? h : a;
  };

  SG.getAuthoringBadgeInfo = (blk) => {
    if (!blk) return { kind: 'empty', cls: 'empty', text: '未撰' };
    const hasH = !SG.isBlankText(blk.humanContent);
    const hasA = !SG.isBlankText(blk.content);
    if (hasH && hasA) return { kind: 'hybrid', cls: 'hybrid', text: '✦ 混写' };
    if (hasH) return { kind: 'human', cls: 'human', text: '✍ 人工' };
    if (hasA) return { kind: 'ai', cls: 'ai', text: '🤖 AI' };
    return { kind: 'empty', cls: 'empty', text: '未撰' };
  };

  SG.updateStreamBoxDom = ({ boxEl, titleEl, reasonWrapEl, reasonEl, textEl }) => {
    if (!boxEl) return;
    const s = SG.streaming;
    const bid = SG.state.project.selectedBlockId;
    const show = s.active && s.taskKind !== 'chat' && (!s.blockId || s.blockId === bid);
    boxEl.classList.toggle('hidden', !show);
    if (!show) return;

    const kindMap = {
      rewrite: '局部改写',
      summary: '生成简述',
      continue_human: '承接人工续写',
    };
    const kindName = kindMap[s.taskKind] || '流式续写';
    titleEl.textContent = `${kindName}中 · ${s.model || ''}`;

    if (s.reasoning) {
      reasonWrapEl.classList.remove('hidden');
      reasonEl.textContent = s.reasoning;
    } else {
      reasonWrapEl.classList.add('hidden');
      reasonEl.textContent = '';
    }
    textEl.textContent = s.text || '正在连接模型并等待首字输出...';
    textEl.scrollTop = textEl.scrollHeight;
  };

  SG.renderCandidateCardInto = (box, bid, onRefresh) => {
    if (!box) return;
    const esc = SG.esc;
    const cand = (!SG.streaming.active && bid && SG.state.pendingCandidates)
      ? SG.state.pendingCandidates[bid]
      : null;

    if (!cand) {
      const lastReason = (!SG.streaming.active && bid && SG.state.lastBlockReasonings)
        ? (SG.state.lastBlockReasonings[bid] || '')
        : '';
      if (!lastReason) {
        box.classList.add('hidden');
        box.innerHTML = '';
        return;
      }
      box.classList.remove('hidden');
      box.innerHTML = `
        <details class="chat-reasoning" style="margin:0">
          <summary style="display:flex;align-items:center;justify-content:space-between;gap:8px">
            <span>查看上次 AI 生成思考过程 (${lastReason.length} 字 · 随工程保存，不导出/不占上下文)</span>
            <button type="button" class="btn btn-ghost btn-xs" data-clear-reason="1" style="padding:1px 6px;font-size:11px">清除</button>
          </summary>
          <div class="chat-reasoning-body">${esc(lastReason)}</div>
        </details>
      `;
      const clrBtn = box.querySelector('[data-clear-reason]');
      if (clrBtn) {
        clrBtn.addEventListener('click', (ev) => {
          ev.preventDefault();
          ev.stopPropagation();
          SG.send({ type: 'clear_block_reasoning', blockId: bid });
        });
      }
      return;
    }

    const isRewrite = cand.mode === 'rewrite_selection';
    const isContHuman = cand.mode === 'continue_human';
    const toHuman = cand.targetField === 'human_content';
    const viewMode = SG.ui.candViewMode || 'diff';

    let modeTitle = 'AI 续写候选稿（尚未覆盖原稿）';
    if (isRewrite) {
      modeTitle = toHuman ? '人工区·划词局部改写对比' : 'AI区·划词局部改写对比';
    } else if (isContHuman) {
      modeTitle = 'AI 承接人工正文续写（请对比后追加或存 AI 区）';
    }

    const oldDiffStr = isRewrite ? (cand.oldSelection || '') : (cand.oldContent || '');
    const newDiffStr = isRewrite ? (cand.newSelection || '') : (cand.candidateContent || '');
    const diffLines = SG.computeLineDiff(oldDiffStr, newDiffStr);

    const diffHtml = diffLines.map((ln) => {
      const prefix = ln.type === 'del' ? '− ' : (ln.type === 'add' ? '+ ' : '  ');
      return `<div class="diff-line ${ln.type}">${esc(prefix + ln.text)}</div>`;
    }).join('') || '<div class="diff-line same">（内容无文本差异）</div>';

    let actionsHtml = '';
    if (isRewrite) {
      const targetName = toHuman ? '人工撰写区' : 'AI 正文区';
      actionsHtml = `
        <button type="button" class="btn btn-emerald btn-xs" data-cand-action="replace_sum" data-tf="${esc(cand.targetField || 'content')}">替换${targetName}并更新AI简述</button>
        <button type="button" class="btn btn-accent btn-xs" data-cand-action="replace" data-tf="${esc(cand.targetField || 'content')}">仅替换${targetName}选段</button>
        <button type="button" class="btn btn-danger-soft btn-xs" data-cand-action="discard">放弃改写</button>
      `;
    } else if (isContHuman) {
      actionsHtml = `
        <button type="button" class="btn btn-emerald btn-xs" data-cand-action="replace_sum" data-tf="human_content">追加到人工撰写区并更新 AI 简述</button>
        <button type="button" class="btn btn-accent btn-xs" data-cand-action="replace" data-tf="human_content">仅追加到人工撰写区</button>
        <button type="button" class="btn btn-ghost btn-xs" data-cand-action="replace" data-tf="content">仅存入 AI 正文区</button>
        <button type="button" class="btn btn-danger-soft btn-xs" data-cand-action="discard">放弃</button>
      `;
    } else {
      actionsHtml = `
        <button type="button" class="btn btn-emerald btn-xs" data-cand-action="replace_sum" data-tf="human_content">采纳到人工撰写区并更新简述</button>
        <button type="button" class="btn btn-accent btn-xs" data-cand-action="replace" data-tf="human_content">采纳到人工撰写区</button>
        <button type="button" class="btn btn-ghost btn-xs" data-cand-action="append" data-tf="human_content">追加到人工撰写区</button>
        <button type="button" class="btn btn-ghost btn-xs" data-cand-action="replace" data-tf="content">采纳到 AI 区</button>
        <button type="button" class="btn btn-danger-soft btn-xs" data-cand-action="discard">放弃</button>
      `;
    }

    box.innerHTML = `
      <div class="cand-head">
        <span class="cand-title">
          ${esc(modeTitle)}
          ${cand.partialCancelled ? '<span class="cap-pill err" style="margin-left:4px">已手动停止（部分保留）</span>' : ''}
        </span>
        <div class="cand-tabs">
          <button type="button" class="cand-tab ${viewMode === 'diff' ? 'active' : ''}" data-cand-tab="diff">Diff 对比</button>
          <button type="button" class="cand-tab ${viewMode === 'preview' ? 'active' : ''}" data-cand-tab="preview">预览新稿</button>
        </div>
      </div>
      ${cand.reasoning ? `
        <details class="chat-reasoning">
          <summary>查看本次思考过程 (${cand.reasoning.length} 字)</summary>
          <div class="chat-reasoning-body">${esc(cand.reasoning)}</div>
        </details>
      ` : ''}
      ${viewMode === 'diff'
        ? `<div class="diff-view">${diffHtml}</div>`
        : `<div class="stream-preview-text">${esc(newDiffStr)}</div>`}
      <div class="cand-actions">${actionsHtml}</div>
    `;
    box.classList.remove('hidden');

    box.querySelectorAll('[data-cand-tab]').forEach((btn) => {
      btn.addEventListener('click', () => {
        SG.ui.candViewMode = btn.dataset.candTab;
        if (onRefresh) onRefresh();
      });
    });

    box.querySelectorAll('[data-cand-action]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const act = btn.dataset.candAction;
        if (act === 'discard') {
          SG.send({ type: 'ai_discard_candidate', blockId: bid });
          return;
        }
        const tf = btn.dataset.tf || cand.targetField || 'content';
        const autoSummary = act === 'replace_sum';
        const applyMode = act === 'append' ? 'append' : 'replace';
        SG.send({ type: 'ai_accept_candidate', blockId: bid, applyMode, autoSummary, targetField: tf });
      });
    });
  };
})();
