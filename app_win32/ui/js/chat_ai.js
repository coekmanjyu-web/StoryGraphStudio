(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;
  const esc = SG.esc;

  SG.renderDoubaoControls = () => {
    const st = SG.state;
    const db = st.doubao || {};
    const topBtn = $('btnDoubaoPanel');
    const topDot = $('doubaoTopDot');
    const topText = $('doubaoTopText');
    if (topBtn && topDot && topText) {
      topBtn.classList.toggle('active', !!db.visible);
      topDot.className = 'dot-doubao ' + (db.generating ? 'busy' : (db.ready ? 'ready' : 'idle'));
      topText.textContent = db.visible ? '豆包网页 · 开' : '豆包网页';
    }

    const bar = $('doubaoControlBar');
    if (!bar) return;
    const showBar = st.activeProvider === 'doubao_web' || !!db.visible;
    bar.classList.toggle('hidden', !showBar);
    if (!showBar) return;

    const pill = $('doubaoCtrlStatus');
    if (pill) {
      if (db.generating || db.activeReqId) {
        pill.className = 'doubao-status-pill busy';
        pill.textContent = '🔵 豆包生成中...';
      } else if (db.ready) {
        pill.className = 'doubao-status-pill ready';
        pill.textContent = '🟢 豆包已就绪';
      } else if (db.visible) {
        pill.className = 'doubao-status-pill idle';
        pill.textContent = '🟡 请在右侧登录豆包';
      } else {
        pill.className = 'doubao-status-pill idle';
        pill.textContent = '⚪ 点击显示豆包网页';
      }
    }
    const titleEl = $('doubaoCtrlTitle');
    if (titleEl) {
      titleEl.textContent = db.title || 'doubao.com/chat';
      titleEl.title = db.url || 'https://www.doubao.com/chat/';
    }
    const visBtn = $('btnDoubaoToggleVis');
    if (visBtn) {
      visBtn.textContent = db.visible ? '👁 隐藏框' : '👁 显示框';
    }
  };

  SG.renderAiQuickBar = () => {
    const st = SG.state;
    const prof = SG.getActiveProfile();
    $('quickProviderSel').value = st.activeProvider || 'deepseek';

    const mSel = $('quickModelSel');
    const detected = st.detectedModels || [];
    const curModel = prof.model || '';
    const opts = [];
    const seen = new Set();
    for (const m of detected) {
      seen.add(m.id);
      const tag = m.supportsThinking ? ' [思考]' : '';
      opts.push(`<option value="${esc(m.id)}">${esc(m.id)}${tag}</option>`);
    }
    if (curModel && !seen.has(curModel)) {
      opts.unshift(`<option value="${esc(curModel)}">${esc(curModel)}${detected.length ? ' (当前)' : ''}</option>`);
    }
    if (!opts.length) {
      opts.push('<option value="">（点击↻实时拉取或✎手动输入）</option>');
    }
    mSel.innerHTML = opts.join('');
    if (curModel) mSel.value = curModel;

    const detBtn = $('btnQuickDetectModels');
    detBtn.disabled = !!st.modelsDetecting;
    detBtn.textContent = st.modelsDetecting ? '…' : '↻';

    const cap = st.activeModelCapability || {};
    const tSel = $('quickThinkingSel');
    if (cap.supportsThinking && (cap.thinkingLevels || []).length > 0) {
      tSel.disabled = false;
      tSel.innerHTML = cap.thinkingLevels.map((lv) => `<option value="${esc(lv.id)}">${esc(lv.label)}</option>`).join('');
      const hasLv = cap.thinkingLevels.some((lv) => lv.id === prof.thinkingLevel);
      tSel.value = hasLv ? prof.thinkingLevel : cap.thinkingLevels[0].id;
    } else {
      tSel.disabled = true;
      tSel.innerHTML = '<option value="auto">当前模型不支持思考调节</option>';
      tSel.value = 'auto';
    }

    const probeBtn = $('btnQuickProbe');
    probeBtn.disabled = !!st.probeBusy;
    probeBtn.textContent = st.probeBusy ? '探测中' : '实测';

    const capBadge = $('quickCapBadge');
    if (st.modelsDetecting) {
      capBadge.className = 'cap-pill live';
      capBadge.textContent = '正在实时检测...';
    } else if (st.lastProbe && st.lastProbe.summary) {
      capBadge.className = st.lastProbe.ok ? 'cap-pill ok' : 'cap-pill err';
      capBadge.textContent = st.lastProbe.ok ? `实测 ${st.lastProbe.latencyMs}ms` : '探测失败';
      capBadge.title = st.lastProbe.ok ? st.lastProbe.summary : st.lastProbe.errorMessage;
    } else if (cap.liveDetected) {
      capBadge.className = 'cap-pill live';
      capBadge.textContent = cap.supportsThinking ? '已检测 · 支持思考' : '已实时检测';
      capBadge.title = cap.contextWindow ? `上下文窗口：${cap.contextWindow}` : '已通过实时 /models 接口校验';
    } else {
      capBadge.className = 'cap-pill';
      capBadge.textContent = cap.supportsThinking ? '支持思考(未探测)' : '未实时检测';
    }
    if (st.activeProvider === 'doubao_web') {
      const db = st.doubao || {};
      capBadge.className = db.ready ? 'cap-pill ok' : 'cap-pill';
      capBadge.textContent = db.generating ? '网页生成中...' : (db.ready ? '网页框已就绪' : '需在右侧登录');
      capBadge.title = '豆包网页版通过右侧内置 Edge 浏览器框自动填词发送并抓取回复';
    }
    SG.renderDoubaoControls();
  };

  SG.updateChatStreamDom = () => {
    const bubble = $('chatStreamBubble');
    if (!bubble) return;
    const s = SG.streaming;
    const show = s.active && s.taskKind === 'chat';
    bubble.classList.toggle('hidden', !show);
    if (!show) return;

    $('chatStreamRole').textContent = `剧情顾问 AI（${s.model || ''} · 流式输出中...）`;
    const rWrap = $('chatStreamReasonWrap');
    const rBody = $('chatStreamReason');
    if (s.reasoning) {
      rWrap.classList.remove('hidden');
      rBody.textContent = s.reasoning;
    } else {
      rWrap.classList.add('hidden');
      rBody.textContent = '';
    }
    const txtEl = $('chatStreamText');
    txtEl.textContent = s.text || '正在思考并建立流式回复...';
    bubble.scrollTop = bubble.scrollHeight;
  };

  SG.renderChatPanel = () => {
    const st = SG.state;
    const box = $('chatMessages');
    if (!st.chatHistory.length) {
      box.innerHTML = `
        <div class="chat-msg assistant">
          <div class="chat-msg-role">剧情顾问 AI</div>
          <div>你好！你可以和我讨论章节走向、顺着人物/地点/时间线排查伏笔，或者直接让我帮你新建故事块与自动连线。</div>
        </div>
      `;
    } else {
      box.innerHTML = st.chatHistory.map((m, idx) => {
        const hasActions = m.actionsJson && m.actionsJson.length > 0;
        const hasReasoning = m.reasoning && m.reasoning.length > 0;
        return `
          <div class="chat-msg ${m.role === 'user' ? 'user' : 'assistant'}">
            <div class="chat-msg-role">${m.role === 'user' ? '作者' : '剧情顾问 AI'}</div>
            ${hasReasoning ? `
              <details class="chat-reasoning">
                <summary>查看模型思考过程 (${m.reasoning.length} 字)</summary>
                <div class="chat-reasoning-body">${esc(m.reasoning)}</div>
              </details>
            ` : ''}
            <div>${esc(m.text)}</div>
            ${hasActions ? `
              <div class="chat-action-box">
                <span style="font-size:11.5px;color:#a7f3d0">${m.applied ? '✓ 已应用到画布' : 'AI 提供了故事线调整建议'}</span>
                ${m.applied ? '' : `<button class="btn btn-emerald btn-xs" data-apply-chat="${idx}">一键应用到画布</button>`}
              </div>
            ` : ''}
          </div>
        `;
      }).join('');

      box.querySelectorAll('[data-apply-chat]').forEach((btn) => {
        btn.addEventListener('click', () => {
          SG.send({ type: 'apply_ai_actions', chatIndex: Number(btn.dataset.applyChat) });
        });
      });
    }
    box.scrollTop = box.scrollHeight;
    SG.updateChatStreamDom();

    $('btnSendChat').disabled = !!st.aiBusy;
    $('btnSendChat').textContent = st.aiBusy ? '生成中...' : '发送讨论';
    $('btnStopChat').classList.toggle('hidden', !st.aiBusy);
  };

  SG.openAiSettingsModal = (subTab = 'config', isRefresh = false) => {
    const st = SG.state;
    const ui = SG.ui;
    ui.aiModalSubTab = subTab || 'config';
    const prof = SG.getActiveProfile();
    const sumCfg = st.summaryConfig || { enabled: false, provider: 'deepseek', model: 'deepseek-flash' };
    const provMeta = SG.PROVIDERS.find((x) => x.id === st.activeProvider) || SG.PROVIDERS[0];
    const detected = st.detectedModels || [];
    const cap = st.activeModelCapability || {};

    const sameContextRefresh = isRefresh && ui.lastAiModalProvider === st.activeProvider && ui.lastAiModalSubTab === ui.aiModalSubTab;
    ui.lastAiModalProvider = st.activeProvider;
    ui.lastAiModalSubTab = ui.aiModalSubTab;

    let draftUrl = prof.baseUrl ?? provMeta.defUrl ?? '';
    let draftModel = prof.model ?? provMeta.defModel ?? '';
    let draftKey = prof.apiKey || '';
    let draftCid = prof.oauthClientId || '';
    let draftCsec = prof.oauthClientSecret || '';
    let draftAuthUrl = prof.oauthAuthUrl || '';
    let draftTokenUrl = prof.oauthTokenUrl || '';
    let draftScope = prof.oauthScope || '';
    let draftLoginUrl = prof.loginUrl || '';
    let draftLoginUser = prof.loginUsername || '';
    let draftTailChars = st.aiConfig?.upstreamTailChars ?? 600;
    let draftChatLim = st.aiConfig?.maxChatContextTokens ?? 8000;
    let draftSumEnabled = !!sumCfg.enabled;
    let draftSumProv = sumCfg.provider || 'deepseek';
    let draftSumModel = sumCfg.model || 'deepseek-flash';

    if (sameContextRefresh && $('modalBackdrop') && !$('modalBackdrop').classList.contains('hidden')) {
      const root = $('modalContent');
      const activeEl = document.activeElement;
      if (root.querySelector('#mAiUrl')) draftUrl = root.querySelector('#mAiUrl').value;
      if (root.querySelector('#mAiModel') && activeEl === root.querySelector('#mAiModel')) {
        draftModel = root.querySelector('#mAiModel').value;
      }
      if (root.querySelector('#mAiKey')) draftKey = root.querySelector('#mAiKey').value;
      if (root.querySelector('#mOauthCid')) draftCid = root.querySelector('#mOauthCid').value;
      if (root.querySelector('#mOauthCsec')) draftCsec = root.querySelector('#mOauthCsec').value;
      if (root.querySelector('#mOauthAuthUrl')) draftAuthUrl = root.querySelector('#mOauthAuthUrl').value;
      if (root.querySelector('#mOauthTokenUrl')) draftTokenUrl = root.querySelector('#mOauthTokenUrl').value;
      if (root.querySelector('#mOauthScope')) draftScope = root.querySelector('#mOauthScope').value;
      if (root.querySelector('#mLoginUrl')) draftLoginUrl = root.querySelector('#mLoginUrl').value;
      if (root.querySelector('#mLoginUser')) draftLoginUser = root.querySelector('#mLoginUser').value;
      if (root.querySelector('#mAiTailChars')) draftTailChars = Number(root.querySelector('#mAiTailChars').value);
      if (root.querySelector('#mAiChatCtx')) draftChatLim = Number(root.querySelector('#mAiChatCtx').value);
      if (root.querySelector('#mSumEnabled')) draftSumEnabled = root.querySelector('#mSumEnabled').checked;
      if (root.querySelector('#mSumProvider')) draftSumProv = root.querySelector('#mSumProvider').value;
      if (root.querySelector('#mSumModel')) draftSumModel = root.querySelector('#mSumModel').value;
    }

    const authMode = prof.authMode || 'api_key';
    const authBadge = authMode === 'oauth'
      ? (prof.hasOauthToken ? '✓ OAuth 已登录' : '未完成 OAuth 登录')
      : (authMode === 'account_login'
          ? (prof.apiKey ? `✓ 已登录 (${prof.accountLabel || prof.loginUsername || '账号'})` : '未登录账号')
          : (prof.apiKey ? '✓ 已填 API Key' : (st.activeProvider === 'ollama' ? '本地免密' : '未填 API Key')));

    const providerCardsHtml = SG.PROVIDERS.map((p) => {
      const pp = (st.providerProfiles && st.providerProfiles[p.id]) || {};
      const okCred = p.id === 'ollama' || p.id === 'doubao_web' || !!(pp.apiKey || pp.hasOauthToken);
      return `
        <button type="button" class="provider-card ${st.activeProvider === p.id ? 'active' : ''}" data-pick-prov="${p.id}">
          <div class="provider-card-name">${esc(p.name)}</div>
          <div class="provider-card-sub">${esc(p.sub)} ${okCred ? '· ●' : ''}</div>
        </button>
      `;
    }).join('');

    const configTabHtml = `
      <div class="provider-grid">${providerCardsHtml}</div>
      ${st.activeProvider === 'doubao_web' ? `
        <div class="doubao-settings-banner">
          <div style="font-weight:600;color:#7dd3fc;margin-bottom:4px">🌐 豆包网页版（内置可见浏览器直连 · 无需 API Key）</div>
          <div style="font-size:12px;color:var(--text-muted);line-height:1.55">
            本模式会在主窗口右侧打开真实可见的豆包网页框（独立持久登录态）。你可以在右侧自由扫码/手机登录、切换对话、开启深度思考；
            点击续写、局部改写、审稿或讨论时，软件会自动将故事图谱 Prompt 填入豆包输入框并发送，实时抓取回复回写到编辑器。
          </div>
          <div style="margin-top:8px;display:flex;gap:8px;flex-wrap:wrap">
            <button type="button" class="btn btn-accent btn-xs" id="mBtnOpenDoubaoPane">🌐 显示/打开右侧豆包网页框</button>
            <button type="button" class="btn btn-ghost btn-xs" id="mBtnDoubaoNewChat">➕ 新建豆包对话</button>
          </div>
        </div>
      ` : ''}
      ${st.activeProvider === 'qwen' ? `
        <div style="display:flex;gap:6px;align-items:center;flex-wrap:wrap">
          <span style="font-size:11.5px;color:var(--text-muted)">百炼节点：</span>
          <button type="button" class="chip-btn" data-qwen-url="https://dashscope.aliyuncs.com/compatible-mode/v1">中国大陆 (阿里云百炼)</button>
          <button type="button" class="chip-btn" data-qwen-url="https://dashscope-intl.aliyuncs.com/compatible-mode/v1">新加坡国际版</button>
        </div>
      ` : ''}
      <div class="form-row">
        <label>
          <span>API Base URL</span>
          <button type="button" class="link-btn" id="mBtnGoAuth">认证状态：${esc(authBadge)}（去配置登录）</button>
        </label>
        <input id="mAiUrl" type="text" value="${esc(draftUrl)}" placeholder="https://..." />
      </div>

      <div class="form-row">
        <div class="label-with-tool">
          <label>主写作模型选择与实时检测</label>
          <button id="mBtnDetectModels" type="button" class="btn btn-ghost btn-xs" ${st.modelsDetecting ? 'disabled' : ''}>
            ${st.modelsDetecting ? '正在拉取模型列表...' : '↻ 实时拉取模型与能力'}
          </button>
        </div>
        <div class="title-color-row">
          <input id="mAiModel" type="text" value="${esc(draftModel)}" placeholder="输入或从下方实时列表中点选模型 ID" />
          <button id="mBtnProbeModel" type="button" class="btn btn-primary-soft btn-xs" ${st.probeBusy ? 'disabled' : ''}>
            ${st.probeBusy ? '探测中...' : '⚡ 实测当前模型'}
          </button>
        </div>
        ${st.modelDetectError ? `<div style="font-size:11.5px;color:#fda4af">检测提示：${esc(st.modelDetectError)}</div>` : ''}
        ${detected.length ? `
          <div class="model-cap-list">
            ${detected.map((m) => `
              <div class="model-cap-row ${m.id === draftModel ? 'active' : ''}" data-pick-model="${esc(m.id)}">
                <span><strong>${esc(m.id)}</strong>${m.displayName && m.displayName !== m.id ? ` <span style="color:var(--text-muted)">(${esc(m.displayName)})</span>` : ''}</span>
                <span style="display:flex;gap:5px;align-items:center">
                  ${m.contextWindow ? `<span class="cap-pill">${Math.round(m.contextWindow / 1000)}K</span>` : ''}
                  ${m.supportsThinking ? '<span class="cap-pill live">支持思考</span>' : '<span class="cap-pill">无思考调节</span>'}
                </span>
              </div>
            `).join('')}
          </div>
        ` : ''}
      </div>

      <div class="two-col" style="grid-template-columns:1fr 90px 120px">
        <div class="form-row">
          <label>思考等级（按所选模型动态适配）</label>
          <select id="mAiThinking" ${cap.supportsThinking && (cap.thinkingLevels || []).length ? '' : 'disabled'}>
            ${cap.supportsThinking && (cap.thinkingLevels || []).length
              ? (() => {
                  const curLv = cap.thinkingLevels.some((l) => l.id === prof.thinkingLevel) ? prof.thinkingLevel : cap.thinkingLevels[0].id;
                  return cap.thinkingLevels.map((l) => `<option value="${esc(l.id)}" ${curLv === l.id ? 'selected' : ''}>${esc(l.label)}</option>`).join('');
                })()
              : '<option value="auto">当前模型不支持思考调节</option>'}
          </select>
        </div>
        <div class="form-row">
          <label>温度</label>
          <input id="mAiTemp" type="number" step="0.1" min="0" max="2" value="${prof.temperature ?? 0.8}" />
        </div>
        <div class="form-row">
          <label>续写上下文预算</label>
          <input id="mAiCtx" type="number" step="1000" min="1000" value="${prof.maxContextTokens || 12000}" />
        </div>
      </div>

      <div class="two-col" style="grid-template-columns:1fr 1fr">
        <div class="form-row">
          <label>紧邻前文末尾自动衔接字数（0=关闭）</label>
          <input id="mAiTailChars" type="number" step="100" min="0" max="4000" value="${draftTailChars}" />
        </div>
        <div class="form-row">
          <label>AI 讨论视图上下文预算 (Tokens)</label>
          <input id="mAiChatCtx" type="number" step="1000" min="1000" max="128000" value="${draftChatLim}" />
        </div>
      </div>

      <!-- 轻量自动简述专用模型 -->
      <div class="summary-cfg-box">
        <label class="toggle-chip" style="font-weight:700;color:#e2e8f0">
          <input id="mSumEnabled" type="checkbox" ${draftSumEnabled ? 'checked' : ''} />
          <span>为「自动回写剧情简述」单独指定轻量快模型（始终强制关闭思考模式，省时省钱）</span>
        </label>
        <div class="two-col" style="grid-template-columns:140px 1fr">
          <select id="mSumProvider">
            ${SG.PROVIDERS.map((p) => `<option value="${p.id}" ${p.id === draftSumProv ? 'selected' : ''}>${esc(p.name)}</option>`).join('')}
          </select>
          <input id="mSumModel" type="text" value="${esc(draftSumModel)}" placeholder="例如 deepseek-flash / gemini-2.5-flash / qwen-turbo" />
        </div>
      </div>

      ${st.lastProbe && (st.lastProbe.summary || st.lastProbe.errorMessage) ? `
        <div class="probe-box ${st.lastProbe.ok ? 'ok' : 'err'}">
          ${st.lastProbe.ok ? esc(st.lastProbe.summary) : ('探测失败：' + esc(st.lastProbe.errorMessage))}
        </div>
      ` : ''}

      <div class="form-row">
        <label>全局文风 / 视角 / 禁词设定（写入可缓存稳定前缀）</label>
        <textarea id="mGlobalStyle" rows="2">${esc(st.project.globalStylePrompt || '')}</textarea>
      </div>
    `;

    const authTabHtml = `
      <div class="dpapi-badge">🛡 本机安全：所有 API Key 与 OAuth 令牌均通过 Windows DPAPI (CryptProtectData) 加密存储，绝明文落盘或提交进 Git</div>
      <div class="form-row">
        <label>当前提供商「${esc(provMeta.name)}」的认证方式</label>
        <div style="display:flex;gap:8px;flex-wrap:wrap">
          <label class="toggle-chip"><input type="radio" name="mAuthMode" value="api_key" ${authMode === 'api_key' ? 'checked' : ''} /><span>API Key 认证</span></label>
          <label class="toggle-chip"><input type="radio" name="mAuthMode" value="oauth" ${authMode === 'oauth' ? 'checked' : ''} /><span>OAuth 2.0 浏览器登录</span></label>
          <label class="toggle-chip"><input type="radio" name="mAuthMode" value="account_login" ${authMode === 'account_login' ? 'checked' : ''} /><span>账号密码登录接口</span></label>
        </div>
      </div>

      <div id="authPaneKey" class="${authMode === 'api_key' ? '' : 'hidden'}">
        <div class="form-row">
          <div class="label-with-tool">
            <label>API Key</label>
            ${provMeta.consoleUrl ? `<button type="button" class="link-btn" id="mBtnOpenConsole">前往官方控制台获取 Key ↗</button>` : ''}
          </div>
          <input id="mAiKey" type="password" value="${esc(draftKey)}" placeholder="输入 ${esc(provMeta.name)} API Key..." />
        </div>
      </div>

      <div id="authPaneOauth" class="${authMode === 'oauth' ? '' : 'hidden'}" style="display:flex;flex-direction:column;gap:8px">
        <div style="display:flex;align-items:center;justify-content:space-between;background:var(--bg-input);padding:8px 10px;border-radius:8px;border:1px solid var(--border)">
          <span style="font-size:12px;color:${prof.hasOauthToken ? '#6ee7b7' : 'var(--text-muted)'}">
            状态：${prof.hasOauthToken ? '已授权并持有有效 OAuth 令牌' : '尚未授权（将通过本机 127.0.0.1 PKCE 回调唤起浏览器登录）'}
          </span>
          ${prof.hasOauthToken ? '<button type="button" id="mBtnOauthLogout" class="btn btn-danger-soft btn-xs">退出登录</button>' : ''}
        </div>
        <div class="two-col" style="grid-template-columns:1fr 1fr">
          <div class="form-row">
            <label>OAuth Client ID</label>
            <input id="mOauthCid" type="text" value="${esc(draftCid)}" placeholder="填写你申请的 OAuth Client ID" />
          </div>
          <div class="form-row">
            <label>OAuth Client Secret（可选）</label>
            <input id="mOauthCsec" type="password" value="${esc(draftCsec)}" placeholder="公开客户端可留空" />
          </div>
        </div>
        <div class="form-row">
          <label>Authorization URL</label>
          <input id="mOauthAuthUrl" type="text" value="${esc(draftAuthUrl)}" placeholder="https://accounts.google.com/o/oauth2/v2/auth" />
        </div>
        <div class="form-row">
          <label>Token URL</label>
          <input id="mOauthTokenUrl" type="text" value="${esc(draftTokenUrl)}" placeholder="https://oauth2.googleapis.com/token" />
        </div>
        <div class="form-row">
          <label>Scope</label>
          <input id="mOauthScope" type="text" value="${esc(draftScope)}" placeholder="openid email ..." />
        </div>
        <div style="display:flex;gap:8px">
          <button type="button" id="mBtnStartOauth" class="btn btn-accent btn-sm" ${st.authBusy ? 'disabled' : ''}>
            ${st.authBusy ? '正在等待浏览器授权回调...' : '打开浏览器 OAuth 登录'}
          </button>
          ${st.authBusy ? '<button type="button" id="mBtnCancelOauth" class="btn btn-danger-soft btn-sm">取消等待</button>' : ''}
        </div>
      </div>

      <div id="authPaneAcc" class="${authMode === 'account_login' ? '' : 'hidden'}" style="display:flex;flex-direction:column;gap:8px">
        <div style="font-size:12px;color:var(--text-muted)">
          适用于带登录接口的中转网关（POST JSON 获取 Bearer Token；密码仅用于当次请求，不落盘）。
        </div>
        <div class="form-row">
          <label>登录接口 URL (POST)</label>
          <input id="mLoginUrl" type="text" value="${esc(draftLoginUrl)}" placeholder="https://your-gateway.example.com/api/user/login" />
        </div>
        <div class="two-col" style="grid-template-columns:1fr 1fr">
          <div class="form-row">
            <label>账号 / 邮箱</label>
            <input id="mLoginUser" type="text" value="${esc(draftLoginUser)}" placeholder="username or email" />
          </div>
          <div class="form-row">
            <label>密码</label>
            <input id="mLoginPass" type="password" value="" placeholder="输入登录密码" />
          </div>
        </div>
        <div style="display:flex;gap:8px;align-items:center">
          <button type="button" id="mBtnAccLogin" class="btn btn-accent btn-sm" ${st.authBusy ? 'disabled' : ''}>
            ${st.authBusy ? '正在登录...' : '账号登录并获取令牌'}
          </button>
          ${prof.apiKey && authMode === 'account_login' ? '<button type="button" id="mBtnAccLogout" class="btn btn-danger-soft btn-xs">退出登录</button>' : ''}
        </div>
      </div>
    `;

    SG.openModal('AI 多模型接口、上下文编排与 DPAPI 登录设置', `
      <div class="modal-subtabs">
        <button type="button" class="modal-subtab ${ui.aiModalSubTab === 'config' ? 'active' : ''}" data-subtab="config">接口、模型与上下文预算</button>
        <button type="button" class="modal-subtab ${ui.aiModalSubTab === 'auth' ? 'active' : ''}" data-subtab="auth">登录与凭据加密 (DPAPI)</button>
      </div>
      ${ui.aiModalSubTab === 'config' ? configTabHtml : authTabHtml}
      <div class="modal-actions">
        <button id="mBtnCancel" type="button" class="btn btn-ghost btn-sm">关闭</button>
        <button id="mBtnSubmit" type="button" class="btn btn-accent btn-sm">保存并应用配置</button>
      </div>
    `, (root) => {
      root.querySelectorAll('[data-subtab]').forEach((btn) => {
        btn.addEventListener('click', () => SG.openAiSettingsModal(btn.dataset.subtab));
      });
      root.querySelector('#mBtnCancel').addEventListener('click', SG.closeModal);

      if (ui.aiModalSubTab === 'config') {
        root.querySelectorAll('[data-pick-prov]').forEach((btn) => {
          btn.addEventListener('click', () => SG.send({ type: 'switch_provider', provider: btn.dataset.pickProv }));
        });
        root.querySelector('#mBtnOpenDoubaoPane')?.addEventListener('click', () => {
          SG.send({ type: 'doubao_set_visible', visible: true });
          SG.closeModal();
        });
        root.querySelector('#mBtnDoubaoNewChat')?.addEventListener('click', () => {
          SG.send({ type: 'doubao_new_chat' });
          SG.closeModal();
        });
        root.querySelectorAll('[data-qwen-url]').forEach((btn) => {
          btn.addEventListener('click', () => { root.querySelector('#mAiUrl').value = btn.dataset.qwenUrl; });
        });
        root.querySelector('#mBtnGoAuth').addEventListener('click', () => SG.openAiSettingsModal('auth'));
        root.querySelectorAll('[data-pick-model]').forEach((row) => {
          row.addEventListener('click', () => {
            root.querySelector('#mAiModel').value = row.dataset.pickModel;
            SG.send({ type: 'select_model', model: row.dataset.pickModel });
          });
        });
        root.querySelector('#mAiModel').addEventListener('change', (ev) => {
          const v = ev.target.value.trim();
          if (v) SG.send({ type: 'select_model', model: v });
        });
        root.querySelector('#mBtnDetectModels').addEventListener('click', () => {
          SG.send({ type: 'detect_models', baseUrl: root.querySelector('#mAiUrl').value.trim() });
        });
        root.querySelector('#mBtnProbeModel').addEventListener('click', () => {
          SG.send({
            type: 'probe_model',
            model: root.querySelector('#mAiModel').value.trim(),
            thinkingLevel: root.querySelector('#mAiThinking').value,
          });
        });
        root.querySelector('#mBtnSubmit').addEventListener('click', () => {
          SG.send({
            type: 'save_provider_config',
            provider: st.activeProvider,
            baseUrl: root.querySelector('#mAiUrl').value.trim(),
            model: root.querySelector('#mAiModel').value.trim(),
            thinkingLevel: root.querySelector('#mAiThinking').value,
            temperature: Number(root.querySelector('#mAiTemp').value) || 0.8,
            maxContextTokens: Math.max(0, Number(root.querySelector('#mAiCtx').value) || 12000),
            upstreamTailChars: Math.max(0, Number(root.querySelector('#mAiTailChars').value) || 0),
            maxChatContextTokens: Math.max(1000, Number(root.querySelector('#mAiChatCtx').value) || 8000),
            summaryModel: {
              enabled: root.querySelector('#mSumEnabled').checked,
              provider: root.querySelector('#mSumProvider').value,
              model: root.querySelector('#mSumModel').value.trim(),
            },
            globalStylePrompt: root.querySelector('#mGlobalStyle').value,
            detectModels: true,
          });
          SG.closeModal();
        });
      } else {
        root.querySelectorAll('input[name="mAuthMode"]').forEach((r) => {
          r.addEventListener('change', () => {
            const m = r.value;
            root.querySelector('#authPaneKey').classList.toggle('hidden', m !== 'api_key');
            root.querySelector('#authPaneOauth').classList.toggle('hidden', m !== 'oauth');
            root.querySelector('#authPaneAcc').classList.toggle('hidden', m !== 'account_login');
          });
        });
        const openCon = root.querySelector('#mBtnOpenConsole');
        if (openCon && provMeta.consoleUrl) {
          openCon.addEventListener('click', () => SG.send({ type: 'open_external_url', url: provMeta.consoleUrl }));
        }
        root.querySelector('#mBtnStartOauth')?.addEventListener('click', () => {
          SG.send({
            type: 'oauth_login',
            oauthClientId: root.querySelector('#mOauthCid').value.trim(),
            oauthClientSecret: root.querySelector('#mOauthCsec').value.trim(),
            oauthAuthUrl: root.querySelector('#mOauthAuthUrl').value.trim(),
            oauthTokenUrl: root.querySelector('#mOauthTokenUrl').value.trim(),
            oauthScope: root.querySelector('#mOauthScope').value.trim(),
          });
        });
        root.querySelector('#mBtnCancelOauth')?.addEventListener('click', () => SG.send({ type: 'oauth_cancel' }));
        root.querySelector('#mBtnOauthLogout')?.addEventListener('click', () => SG.send({ type: 'logout_provider' }));
        root.querySelector('#mBtnAccLogout')?.addEventListener('click', () => SG.send({ type: 'logout_provider' }));
        root.querySelector('#mBtnAccLogin')?.addEventListener('click', () => {
          SG.send({
            type: 'account_login',
            loginUrl: root.querySelector('#mLoginUrl').value.trim(),
            username: root.querySelector('#mLoginUser').value.trim(),
            password: root.querySelector('#mLoginPass').value,
          });
        });
        root.querySelector('#mBtnSubmit').addEventListener('click', () => {
          const selMode = root.querySelector('input[name="mAuthMode"]:checked')?.value || 'api_key';
          SG.send({
            type: 'save_provider_config',
            provider: st.activeProvider,
            authMode: selMode,
            apiKey: root.querySelector('#mAiKey').value.trim(),
            oauthClientId: root.querySelector('#mOauthCid').value.trim(),
            oauthClientSecret: root.querySelector('#mOauthCsec').value.trim(),
            oauthAuthUrl: root.querySelector('#mOauthAuthUrl').value.trim(),
            oauthTokenUrl: root.querySelector('#mOauthTokenUrl').value.trim(),
            oauthScope: root.querySelector('#mOauthScope').value.trim(),
            loginUrl: root.querySelector('#mLoginUrl').value.trim(),
            loginUsername: root.querySelector('#mLoginUser').value.trim(),
            detectModels: true,
          });
          SG.closeModal();
        });
      }
    }, { wide: true, kind: 'ai_settings' });
  };

  SG.openUsageMeterModal = () => {
    const u = SG.state.usage || { summary: {}, models: [], history: [] };
    const sum = u.summary || {};
    const overallHit = sum.cacheSupported && sum.overallCacheHitRate >= 0
      ? `${sum.overallCacheHitRate.toFixed(1)}%`
      : '不支持';

    SG.openModal('分模型 Token 流量计与缓存命中率', `
      <div class="usage-kpi-grid">
        <div class="usage-kpi">
          <div class="usage-kpi-lbl">累计输入 Token</div>
          <div class="usage-kpi-val">${SG.fmtTokens(sum.totalInputTokens || 0)}</div>
        </div>
        <div class="usage-kpi">
          <div class="usage-kpi-lbl">累计输出 Token</div>
          <div class="usage-kpi-val">${SG.fmtTokens(sum.totalOutputTokens || 0)}</div>
        </div>
        <div class="usage-kpi">
          <div class="usage-kpi-lbl">思考推理 Token</div>
          <div class="usage-kpi-val">${SG.fmtTokens(sum.totalThinkingTokens || 0)}</div>
        </div>
        <div class="usage-kpi">
          <div class="usage-kpi-lbl">综合缓存命中率</div>
          <div class="usage-kpi-val" style="color:${overallHit === '不支持' ? 'var(--text-muted)' : '#34d399'}">${overallHit}</div>
        </div>
      </div>

      <div class="form-row">
        <label>各模型独立统计（仅对返回缓存字段的模型统计命中率，不支持则标注「不支持」）</label>
        <div class="usage-table-wrap">
          <table class="usage-table">
            <thead>
              <tr>
                <th>提供商 / 模型</th>
                <th>次数</th>
                <th>输入</th>
                <th>输出</th>
                <th>思考</th>
                <th>缓存命中</th>
                <th>缓存命中率</th>
                <th>操作</th>
              </tr>
            </thead>
            <tbody>
              ${(u.models || []).length ? u.models.map((m) => {
                const hitHtml = m.cacheSupported && m.cacheHitRate >= 0
                  ? `<div class="hit-bar-wrap"><div class="hit-bar-track"><div class="hit-bar-fill" style="width:${Math.min(100, m.cacheHitRate).toFixed(0)}%"></div></div><span>${m.cacheHitRate.toFixed(1)}%</span></div>`
                  : '<span class="badge-unsup">不支持</span>';
                return `
                  <tr>
                    <td><strong>${esc(m.provider)}</strong> / ${esc(m.model)}</td>
                    <td>${m.requestCount}</td>
                    <td>${SG.fmtTokens(m.inputTokens)}</td>
                    <td>${SG.fmtTokens(m.outputTokens)}</td>
                    <td>${SG.fmtTokens(m.thinkingTokens)}</td>
                    <td>${m.cacheSupported ? SG.fmtTokens(m.cacheReadTokens) : '<span class="badge-unsup">不支持</span>'}</td>
                    <td>${hitHtml}</td>
                    <td><button type="button" class="link-btn" data-clear-model="${esc(m.key)}">清零</button></td>
                  </tr>
                `;
              }).join('') : '<tr><td colspan="8" style="text-align:center;color:var(--text-dim);padding:18px">暂无调用记录，完成一次 AI 写作、讨论或探测后将自动统计</td></tr>'}
            </tbody>
          </table>
        </div>
      </div>

      <div class="form-row">
        <label>最近调用明细（最多保留 50 条）</label>
        <div class="usage-table-wrap" style="max-height:170px">
          <table class="usage-table">
            <thead>
              <tr>
                <th>时间</th>
                <th>任务</th>
                <th>模型</th>
                <th>输入</th>
                <th>输出</th>
                <th>缓存命中</th>
                <th>耗时</th>
              </tr>
            </thead>
            <tbody>
              ${(u.history || []).length ? u.history.map((h) => `
                <tr>
                  <td>${esc(h.timestamp)}</td>
                  <td>${esc(h.taskType)}</td>
                  <td>${esc(h.provider)}/${esc(h.model)}</td>
                  <td>${h.inputTokens}</td>
                  <td>${h.outputTokens}</td>
                  <td>${h.cacheSupported ? h.cacheReadTokens : '<span class="badge-unsup">不支持</span>'}</td>
                  <td>${h.latencyMs} ms</td>
                </tr>
              `).join('') : '<tr><td colspan="7" style="text-align:center;color:var(--text-dim);padding:14px">暂无明细</td></tr>'}
            </tbody>
          </table>
        </div>
      </div>

      <div class="modal-actions">
        <button id="mBtnUsageClearAll" type="button" class="btn btn-danger-soft btn-sm">清空全部统计</button>
        <button id="mBtnUsageExportCsv" type="button" class="btn btn-emerald btn-sm">导出 CSV 账单</button>
        <button id="mBtnUsageClose" type="button" class="btn btn-accent btn-sm">关闭</button>
      </div>
    `, (root) => {
      root.querySelectorAll('[data-clear-model]').forEach((btn) => {
        btn.addEventListener('click', () => SG.send({ type: 'usage_clear_model', key: btn.dataset.clearModel }));
      });
      root.querySelector('#mBtnUsageClearAll').addEventListener('click', () => {
        if (confirm('确定要清空所有模型的 Token 流量计记录吗？')) {
          SG.send({ type: 'usage_clear_all' });
        }
      });
      root.querySelector('#mBtnUsageExportCsv').addEventListener('click', () => SG.send({ type: 'usage_export_csv' }));
      root.querySelector('#mBtnUsageClose').addEventListener('click', SG.closeModal);
    }, { wide: true, kind: 'usage' });
  };

  function openGlobalRulesModal() {
    const st = SG.state;
    const curVal = (st.project && st.project.globalStylePrompt) || '';
    const chips = [
      { label: '单女主/无后宫', text: '单女主纯爱锁死，绝不后宫、不暧昧其他女性角色。' },
      { label: '第三人称限知', text: '全程采用第三人称紧贴主角的限知视角，严禁随意切上帝视角剧透他人内心。' },
      { label: '严禁跨场景抢戏', text: '严格遵守当前场景的剧情边界，绝不提前写出后续场景的关键事件或底牌。' },
      { label: '禁用AI腔套话', text: '禁止使用“空气仿佛凝固”“眼中闪过一丝”“嘴角勾起一抹”等高频 AI 套话，用具体动作与对白推进。' },
      { label: '强对话与节奏', text: '节奏明快、冲突直接、情绪张力强，每段不超过 4 行，多用短句与对话推动情节。' },
      { label: '设定按需出场', text: '关联人物与物件仅在剧情自然需要时提及，切勿强行罗列设定。' },
    ];
    const body = `
      <div class="field-group">
        <label>全局写作要求 / 文风基调 / 视角约束 / 禁忌红线</label>
        <div class="hint-text" style="margin-bottom:8px;">
          此处内容会保存在当前工程的 <code>project.json</code> 中，并作为最高优先级「【全局写作要求与铁律】」自动注入每次 AI 续写、局部改写与 AI 讨论的可缓存稳定前缀。
        </div>
        <div style="display:flex;flex-wrap:wrap;gap:6px;margin-bottom:10px;" id="globalRuleChips">
          ${chips.map((c, i) => `<button type="button" class="btn btn-ghost btn-sm" data-chip-idx="${i}" title="${esc(c.text)}">+ ${esc(c.label)}</button>`).join('')}
        </div>
        <textarea id="mGlobalRulesText" rows="11" style="width:100%;resize:vertical;line-height:1.6;" placeholder="例如：&#10;1. 视角与文风：第三人称限知视角，冷峻克制，注重环境氛围与微动作。&#10;2. 剧情红线：单女主锁死，绝不后宫；严禁跨场景抢戏提前剧透。&#10;3. 禁词清单：禁止出现“空气仿佛凝固”“瞳孔骤缩”等套话。">${esc(curVal)}</textarea>
        <div style="display:flex;justify-content:space-between;align-items:center;margin-top:8px;">
          <span id="mGlobalRulesStat" class="hint-text"></span>
          <span class="hint-text">快捷键：Ctrl+Enter 保存</span>
        </div>
      </div>
      <div class="modal-actions">
        <button id="mGlobalRulesClear" class="btn btn-ghost">清空</button>
        <button id="mGlobalRulesCancel" class="btn btn-ghost">取消</button>
        <button id="mGlobalRulesSave" class="btn btn-accent">保存全局要求</button>
      </div>
    `;
    SG.openModal('📋 全局要求与写作规范', body, (root) => {
      const ta = root.querySelector('#mGlobalRulesText');
      const stat = root.querySelector('#mGlobalRulesStat');
      const updateStat = () => {
        const v = ta.value || '';
        const bytes = new TextEncoder().encode(v).length;
        const estTok = Math.ceil(bytes / 3);
        stat.textContent = `当前 ${v.length} 字 · 约 ${estTok} Tokens（已计入稳定缓存前缀）`;
      };
      updateStat();
      ta.addEventListener('input', updateStat);
      root.querySelectorAll('#globalRuleChips button').forEach((btn) => {
        btn.addEventListener('click', () => {
          const i = Number(btn.dataset.chipIdx);
          const rule = chips[i]?.text || '';
          if (!rule) return;
          const cur = ta.value.trim();
          if (cur.includes(rule)) {
            SG.showToast('该条快捷要求已存在', false);
            return;
          }
          ta.value = cur ? `${cur}\n- ${rule}` : `- ${rule}`;
          updateStat();
          ta.focus();
        });
      });
      const doSave = () => {
        SG.send({
          type: 'update_project_meta',
          title: (SG.state.project && SG.state.project.title) || '',
          author: (SG.state.project && SG.state.project.author) || '',
          globalStylePrompt: ta.value,
        });
        SG.closeModal();
        SG.showToast('全局写作要求已更新（别忘按 Ctrl+S 保存工作区）', false);
      };
      ta.addEventListener('keydown', (e) => {
        if ((e.ctrlKey || e.metaKey) && e.key === 'Enter') {
          e.preventDefault();
          doSave();
        }
      });
      root.querySelector('#mGlobalRulesClear').addEventListener('click', () => { ta.value = ''; updateStat(); ta.focus(); });
      root.querySelector('#mGlobalRulesCancel').addEventListener('click', SG.closeModal);
      root.querySelector('#mGlobalRulesSave').addEventListener('click', doSave);
      setTimeout(() => ta.focus(), 30);
    }, { wide: true, kind: 'global_rules' });
  }
  SG.openGlobalRulesModal = openGlobalRulesModal;

})();
