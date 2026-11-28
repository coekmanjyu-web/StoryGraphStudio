(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;
  const esc = SG.esc;

  let searchTimer = null;

  function highlightEscapedSnippet(snippet, query) {
    const raw = String(snippet || '');
    const q = String(query || '').trim();
    if (!q) return esc(raw);
    const low = raw.toLowerCase();
    const qLow = q.toLowerCase();
    let out = '';
    let pos = 0;
    while (pos < raw.length) {
      const idx = low.indexOf(qLow, pos);
      if (idx === -1) {
        out += esc(raw.slice(pos));
        break;
      }
      out += esc(raw.slice(pos, idx));
      out += `<mark class="search-mark">${esc(raw.slice(idx, idx + q.length))}</mark>`;
      pos = idx + q.length;
    }
    return out;
  }

  SG.openGlobalSearchModal = () => {
    SG.openModal('全局全文检索（跨故事块、人物、地点、物件与设定）', `
      <div class="search-bar-row">
        <input id="mSearchInput" type="text" value="${esc(SG.ui.searchQuery || '')}" placeholder="输入关键词搜索标题、正文、简述、人物、地点、物件功能或设定..." />
      </div>
      <div class="search-scope-pills">
        <span style="font-size:11.5px;color:var(--text-muted)">范围：</span>
        ${[
          ['all', '全部'],
          ['blocks', '故事块'],
          ['characters', '人物'],
          ['locations', '地点'],
          ['settings', '物件/设定'],
        ].map(([k, lbl]) => `
          <button type="button" class="search-scope-pill ${(SG.ui.searchScope || 'all') === k ? 'active' : ''}" data-scope="${k}">${lbl}</button>
        `).join('')}
        <span id="mSearchMeta" style="margin-left:auto;font-size:11.5px;color:var(--text-muted)">输入关键词实时定位</span>
      </div>
      <div id="mSearchResults" class="search-results-list">
        <div class="empty-state" style="padding:24px">支持搜索全部章节正文、剧情简述、Prompt 指令、人物设定与地点描述。</div>
      </div>
      <div class="modal-actions">
        <button id="mBtnSearchClose" type="button" class="btn btn-ghost btn-sm">关闭 (Esc)</button>
      </div>
    `, (root) => {
      const inp = root.querySelector('#mSearchInput');
      const runQuery = () => {
        SG.ui.searchQuery = inp.value;
        const q = inp.value.trim();
        if (!q) {
          root.querySelector('#mSearchMeta').textContent = '输入关键词实时定位';
          root.querySelector('#mSearchResults').innerHTML =
            '<div class="empty-state" style="padding:24px">支持搜索全部章节正文、剧情简述、Prompt 指令、人物设定与地点描述。</div>';
          return;
        }
        SG.send({ type: 'global_search', query: q, scope: SG.ui.searchScope || 'all' });
      };

      inp.addEventListener('input', () => {
        if (searchTimer) clearTimeout(searchTimer);
        searchTimer = setTimeout(runQuery, 140);
      });
      root.querySelectorAll('[data-scope]').forEach((btn) => {
        btn.addEventListener('click', () => {
          SG.ui.searchScope = btn.dataset.scope;
          root.querySelectorAll('[data-scope]').forEach((x) => x.classList.toggle('active', x.dataset.scope === SG.ui.searchScope));
          runQuery();
        });
      });
      root.querySelector('#mBtnSearchClose').addEventListener('click', SG.closeModal);
      setTimeout(() => { inp.focus(); inp.select(); }, 20);
      if ((SG.ui.searchQuery || '').trim()) runQuery();
    }, { wide: true, kind: 'global_search' });
  };

  SG.renderSearchResults = (data) => {
    if (SG.ui.openModalKind !== 'global_search') return;
    const metaEl = $('mSearchMeta');
    const listEl = $('mSearchResults');
    if (!metaEl || !listEl) return;

    const hits = data.hits || [];
    metaEl.textContent = `共找到 ${hits.length} 条匹配${hits.length >= 120 ? '（仅显示前 120 条）' : ''}`;
    if (!hits.length) {
      listEl.innerHTML = '<div class="empty-state" style="padding:24px">未找到包含该关键词的内容</div>';
      return;
    }

    const kindBadge = {
      block: '<span class="cap-pill live">故事块</span>',
      character: '<span class="cap-pill ok">人物</span>',
      location: '<span class="cap-pill" style="color:#fbbf24;border-color:rgba(245,158,11,0.4)">地点</span>',
      setting: '<span class="cap-pill" style="color:#5eead4;border-color:rgba(20,184,166,0.45)">物件/设定</span>',
    };

    listEl.innerHTML = hits.map((h, idx) => `
      <div class="search-hit-card" data-hit-idx="${idx}">
        <div class="search-hit-top">
          <span class="search-hit-title">${esc(h.title || h.id)}</span>
          <div class="search-hit-meta">
            ${kindBadge[h.kind] || ''}
            <span class="cap-pill">${esc(h.fieldLabel || h.field)}</span>
            ${h.timelineLabel ? `<span style="color:var(--amber)">${esc(h.timelineLabel)}</span>` : ''}
          </div>
        </div>
        <div class="search-hit-snippet">${highlightEscapedSnippet(h.snippet, data.query)}</div>
      </div>
    `).join('');

    listEl.querySelectorAll('[data-hit-idx]').forEach((card) => {
      card.addEventListener('click', () => {
        const hit = hits[Number(card.dataset.hitIdx)];
        if (!hit) return;
        SG.closeModal();
        if (hit.kind === 'block') {
          SG.ui.pendingFocusField = hit.field || 'human_content';
          const openWriter = hit.field === 'human_content' || hit.field === 'human_summary';
          SG.jumpToBlock(hit.id, openWriter ? 'writer' : 'story');
        } else if (hit.kind === 'character') {
          SG.ui.activeCharTraceId = hit.id;
          SG.switchMainTab('characters');
          const ch = SG.charMap.get(hit.id);
          if (ch) {
            const rect = $('charViewport').getBoundingClientRect();
            SG.viewports.characters.panX = rect.width * 0.5 - (ch.x + 118) * SG.viewports.characters.zoom;
            SG.viewports.characters.panY = rect.height * 0.42 - (ch.y + 54) * SG.viewports.characters.zoom;
            SG.renderCharCanvas();
          }
        } else if (hit.kind === 'location') {
          SG.ui.activeLocTraceId = hit.id;
          SG.switchMainTab('locations');
          const loc = SG.locMap.get(hit.id);
          if (loc) {
            const rect = $('locViewport').getBoundingClientRect();
            SG.viewports.locations.panX = rect.width * 0.5 - loc.mapX * SG.viewports.locations.zoom;
            SG.viewports.locations.panY = rect.height * 0.42 - loc.mapY * SG.viewports.locations.zoom;
            SG.renderLocCanvas();
          }
        } else if (hit.kind === 'setting') {
          SG.ui.activeSettingId = hit.id;
          SG.ui.settingKindFilter = 'all';
          SG.switchMainTab('settings');
        }
      });
    });
  };

  SG.openGitModal = () => {
    const g = SG.state.git;
    SG.openModal('Git 版本管理与多结局分支', `
      <div class="form-row">
        <label>工作区状态</label>
        <div style="font-size:12px;color:${g.bound ? '#7dd3fc' : '#fbbf24'}">
          ${g.bound ? `工作区：${esc(SG.state.project.workspaceDir)} | 当前分支：${esc(g.currentBranch)}` : '尚未绑定本地工作区文件夹，提交快照时将引导你先选择工作区。'}
        </div>
      </div>
      <div class="form-row">
        <label>提交剧情快照（自动保存分文件 JSON 并 Commit）</label>
        <div class="title-color-row">
          <input id="mGitMsg" type="text" placeholder="例如：完成第一章终稿与伏笔连线" value="剧情里程碑快照" />
          <button id="mBtnGitSnap" type="button" class="btn btn-accent btn-sm">提交快照</button>
        </div>
      </div>
      <div class="two-col" style="grid-template-columns:1fr 1fr">
        <div class="form-row">
          <label>创建新剧情/结局分支</label>
          <div class="title-color-row">
            <input id="mNewBranch" type="text" placeholder="如：ending-betrayal" />
            <button id="mBtnNewBranch" type="button" class="btn btn-ghost btn-sm">新建并切换</button>
          </div>
        </div>
        <div class="form-row">
          <label>切换已有分支</label>
          <div class="title-color-row">
            <select id="mSwitchBranch" style="flex:1">
              ${(g.branches || []).map((b) => `<option value="${esc(b)}" ${b === g.currentBranch ? 'selected' : ''}>${esc(b)}</option>`).join('') || '<option value="">暂无分支</option>'}
            </select>
            <button id="mBtnSwitchBranch" type="button" class="btn btn-ghost btn-sm" ${(g.branches || []).length ? '' : 'disabled'}>切换</button>
          </div>
        </div>
      </div>
      <div class="form-row">
        <label>最近提交记录</label>
        <div class="git-list">
          ${(g.commits || []).map((c) => `
            <div class="git-commit-row">
              <span class="git-hash">${esc(c.hash)}</span>
              <span style="color:var(--text-dim)">${esc(c.date)}</span>
              <span>${esc(c.message)}</span>
            </div>
          `).join('') || '<span style="color:var(--text-dim);font-size:12px">暂无提交历史</span>'}
        </div>
      </div>
      <div class="modal-actions">
        ${!g.isRepo ? '<button id="mBtnGitInit" type="button" class="btn btn-ghost btn-sm">仅初始化 Git</button>' : ''}
        <button id="mBtnClose" type="button" class="btn btn-accent btn-sm">完成</button>
      </div>
    `, (root) => {
      root.querySelector('#mBtnClose').addEventListener('click', SG.closeModal);
      root.querySelector('#mBtnGitInit')?.addEventListener('click', () => {
        SG.flushActiveBlockEdits();
        SG.send({ type: 'git_init' });
        SG.closeModal();
      });
      root.querySelector('#mBtnGitSnap').addEventListener('click', () => {
        SG.flushActiveBlockEdits();
        SG.send({ type: 'git_snapshot', message: root.querySelector('#mGitMsg').value.trim() });
        SG.closeModal();
      });
      root.querySelector('#mBtnNewBranch').addEventListener('click', () => {
        SG.flushActiveBlockEdits();
        SG.send({ type: 'git_create_branch', branchName: root.querySelector('#mNewBranch').value.trim() });
        SG.closeModal();
      });
      root.querySelector('#mBtnSwitchBranch').addEventListener('click', () => {
        SG.flushActiveBlockEdits();
        SG.send({ type: 'git_switch_branch', branchName: root.querySelector('#mSwitchBranch').value });
        SG.closeModal();
      });
    });
  };

  SG.openExportModal = () => {
    SG.openModal('导出小说成品', `
      <p style="margin:0;color:var(--text-muted);font-size:12.5px">将按章节大块与子块的层级顺序拼装全文，并弹出 Windows 保存对话框选择目标文件：</p>
      <div style="display:flex;flex-direction:column;gap:8px">
        <button id="mExpMdSum" type="button" class="btn btn-accent btn-sm">导出 Markdown（含各块剧情简述引用）</button>
        <button id="mExpMdPure" type="button" class="btn btn-ghost btn-sm">导出 Markdown（仅导出纯章节标题与正文）</button>
        <button id="mExpTxt" type="button" class="btn btn-emerald btn-sm">导出纯文本小说 (.txt)</button>
      </div>
    `, (root) => {
      root.querySelector('#mExpMdSum').addEventListener('click', () => {
        SG.flushActiveBlockEdits();
        SG.send({ type: 'export_novel', format: 'md_with_summary' });
        SG.closeModal();
      });
      root.querySelector('#mExpMdPure').addEventListener('click', () => {
        SG.flushActiveBlockEdits();
        SG.send({ type: 'export_novel', format: 'md_plain' });
        SG.closeModal();
      });
      root.querySelector('#mExpTxt').addEventListener('click', () => {
        SG.flushActiveBlockEdits();
        SG.send({ type: 'export_novel', format: 'txt' });
        SG.closeModal();
      });
    });
  };

  SG.openContextPreviewModal = (data) => {
    SG.openModal('链式上下文编译预览（含可缓存前缀拆分与预算控制）', `
      <div style="font-size:12px;color:#93c5fd;line-height:1.6">
        上游保留: ${data.upstreamCount} 块 | 紧邻衔接: ${data.tailExcerptChars || 0} 字 | 指定原文 (@:full): ${data.fullDetailCount} 块 |
        预计: ~${data.estimatedTokens}${data.tokenBudget > 0 ? ` / ${data.tokenBudget}` : ''} Tokens
        ${data.truncated ? `<span style="color:#fbbf24">（已按预算裁剪：省略 ${data.droppedUpstreamCount || 0} 个远端上游块）</span>` : ''}
        ${data.cycleDetected ? '<span style="color:#fda4af">（检测到连线回环，已防环）</span>' : ''}
      </div>
      <div class="form-row">
        <label>1. System 核心约束</label>
        <div class="code-preview" style="max-height:110px">${esc(data.systemPrompt)}</div>
      </div>
      <div class="form-row">
        <label>2. 可缓存稳定背景前缀（上级章 + 人物关系 + 地点 + 上游简述，Claude 自动标注 ephemeral 缓存）</label>
        <div class="code-preview" style="max-height:160px">${esc(data.cacheableContext || '（空）')}</div>
      </div>
      <div class="form-row">
        <label>3. 动态指令尾部（紧邻前文末尾衔接 + @:full 原文细节 + 当前块创作指令）</label>
        <div class="code-preview" style="max-height:190px">${esc(data.dynamicUserPrompt || data.userPrompt)}</div>
      </div>
      <div class="modal-actions">
        <button id="mBtnClose" type="button" class="btn btn-accent btn-sm">关闭</button>
      </div>
    `, (root) => {
      root.querySelector('#mBtnClose').addEventListener('click', SG.closeModal);
    }, { wide: true, kind: 'context_preview' });
  };
})();
