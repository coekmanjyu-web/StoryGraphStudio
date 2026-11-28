(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;
  const esc = SG.esc;

  const normalizeKind = (k) => (k === 'other' || k === 'foreshadow' ? k : 'item');
  const normalizeStatus = (s) => (s === 'resolved' ? 'resolved' : 'open');

  SG.collectSettingEditorPayload = () => {
    const sid = SG.ui.settingBoundId;
    if (!sid || !SG.settingMap.has(sid)) return null;
    const holderIds = [];
    $('setHolderMultiGrid')?.querySelectorAll('input[type="checkbox"]:checked').forEach((chk) => {
      holderIds.push(chk.value);
    });
    return {
      type: 'update_setting',
      id: sid,
      kind: normalizeKind($('setEditKind')?.value),
      status: normalizeStatus($('setEditStatus')?.value),
      name: $('setEditName')?.value || '',
      category: $('setEditCategory')?.value || '',
      accentColor: $('setEditColor')?.value || '#14B8A6',
      functionSummary: $('setEditFunction')?.value || '',
      holderIds,
      holderNotes: $('setEditHolderNotes')?.value || '',
      locationId: $('setEditLocation')?.value || '',
      description: $('setEditDescription')?.value || '',
    };
  };

  SG.flushSettingEdits = (silent = true) => {
    if (SG.ui.settingFlushTimer) {
      clearTimeout(SG.ui.settingFlushTimer);
      SG.ui.settingFlushTimer = null;
    }
    const payload = SG.collectSettingEditorPayload();
    if (!payload) return false;
    const st = SG.settingMap.get(payload.id);
    if (!st) return false;

    const changed =
      normalizeKind(st.kind) !== payload.kind ||
      normalizeStatus(st.status) !== payload.status ||
      (st.name || '') !== payload.name ||
      (st.category || '') !== payload.category ||
      (st.accentColor || '#14B8A6') !== payload.accentColor ||
      (st.functionSummary || '') !== payload.functionSummary ||
      JSON.stringify(st.holderIds || []) !== JSON.stringify(payload.holderIds) ||
      (st.holderNotes || '') !== payload.holderNotes ||
      (st.locationId || '') !== payload.locationId ||
      (st.description || '') !== payload.description;

    if (!changed) return false;

    Object.assign(st, {
      kind: payload.kind,
      status: payload.status,
      name: payload.name,
      category: payload.category,
      accentColor: payload.accentColor,
      functionSummary: payload.functionSummary,
      holderIds: payload.holderIds,
      holderNotes: payload.holderNotes,
      locationId: payload.locationId,
      description: payload.description,
    });

    SG.send({ ...payload, silent });
    if (silent) {
      SG.renderSettingsListOnly();
    }
    return true;
  };

  SG.scheduleSettingFlush = () => {
    if (SG.ui.settingFlushTimer) clearTimeout(SG.ui.settingFlushTimer);
    SG.ui.settingFlushTimer = setTimeout(() => SG.flushSettingEdits(true), 450);
  };

  function getFilteredSettings() {
    const all = (SG.state.settings || []).slice().sort((a, b) => {
      if ((a.kind || 'item') !== (b.kind || 'item')) return (a.kind || 'item') === 'item' ? -1 : 1;
      if ((a.orderIndex ?? 0) !== (b.orderIndex ?? 0)) return (a.orderIndex ?? 0) - (b.orderIndex ?? 0);
      return String(a.id).localeCompare(String(b.id));
    });

    const kf = SG.ui.settingKindFilter || 'all';
    const cf = SG.ui.settingCatFilter || '';
    const hf = SG.ui.settingHolderFilter || '';
    const q = (SG.ui.settingQuery || '').trim().toLowerCase();

    return all.filter((s) => {
      if (kf !== 'all' && normalizeKind(s.kind) !== kf) return false;
      if (cf && (s.category || '') !== cf) return false;
      if (hf && !(s.holderIds || []).includes(hf)) return false;
      if (q) {
        const holderNames = (s.holderIds || [])
          .map((id) => SG.charMap.get(id)?.name || '')
          .join(' ');
        const hay = [
          s.name, s.category, s.functionSummary, s.holderNotes, s.description, holderNames, s.id,
        ].join(' ').toLowerCase();
        if (!hay.includes(q)) return false;
      }
      return true;
    });
  }

  function getLinkedBlocksForSetting(setting) {
    if (!setting) return [];
    const sid = setting.id;
    const isItem = normalizeKind(setting.kind) === 'item';
    const holderSet = new Set(setting.holderIds || []);
    return (SG.state.blocks || [])
      .filter((b) => {
        if ((b.settingIds || []).includes(sid)) return true;
        if (isItem && holderSet.size > 0) {
          return (b.characterIds || []).some((cid) => holderSet.has(cid));
        }
        return false;
      })
      .sort((a, b) => (a.timelineOrder ?? 0) - (b.timelineOrder ?? 0));
  }

  SG.renderSettingsListOnly = () => {
    const listEl = $('settingsCardList');
    if (!listEl) return;
    const all = SG.state.settings || [];
    const itemCnt = all.filter((s) => normalizeKind(s.kind) === 'item').length;
    const otherCnt = all.filter((s) => normalizeKind(s.kind) === 'other').length;
    const fsCnt = all.filter((s) => normalizeKind(s.kind) === 'foreshadow').length;
    const fsOpenCnt = all.filter((s) => normalizeKind(s.kind) === 'foreshadow' && normalizeStatus(s.status) !== 'resolved').length;

    const pillAll = $('btnSetFilterAll');
    const pillItem = $('btnSetFilterItem');
    const pillOther = $('btnSetFilterOther');
    const pillFs = $('btnSetFilterForeshadow');
    if (pillAll) pillAll.textContent = `全部 (${all.length})`;
    if (pillItem) pillItem.textContent = `🗡️ 物件设定 (${itemCnt})`;
    if (pillOther) pillOther.textContent = `📜 其他设定 (${otherCnt})`;
    if (pillFs) pillFs.textContent = `🧵 伏笔账本 (${fsOpenCnt}/${fsCnt})`;
    document.querySelectorAll('[data-set-kind]').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.setKind === (SG.ui.settingKindFilter || 'all'));
    });

    const filtered = getFilteredSettings();
    if (!filtered.length) {
      listEl.innerHTML = `<div class="empty-state" style="padding:28px 16px">
        <p>${all.length ? '当前筛选条件下暂无匹配的设定' : '尚未创建任何物件或其他设定'}</p>
        <p style="font-size:11.5px;color:var(--text-dim);margin-top:4px">点击上方「+ 新建物件设定」记录特殊物件的功能与持有者，或「+ 新建其他设定」记录世界观规则。</p>
      </div>`;
      return;
    }

    listEl.innerHTML = filtered.map((s) => {
      const kind = normalizeKind(s.kind);
      const isItem = kind === 'item';
      const isFs = kind === 'foreshadow';
      const isResolved = normalizeStatus(s.status) === 'resolved';
      const active = s.id === SG.ui.activeSettingId;
      const holders = (s.holderIds || [])
        .map((id) => SG.charMap.get(id)?.name)
        .filter(Boolean);
      const explicitCnt = (SG.state.blocks || []).filter((b) => (b.settingIds || []).includes(s.id)).length;
      const defaultColor = isFs ? '#F59E0B' : (isItem ? '#14B8A6' : '#A78BFA');
      const kindLabel = isFs ? '伏笔' : (isItem ? '物件' : '设定');
      return `
        <div class="setting-card ${active ? 'active' : ''}" data-set-id="${esc(s.id)}" style="border-left-color:${esc(s.accentColor || defaultColor)}">
          <div class="setting-card-top">
            <span class="setting-kind-tag ${isItem ? 'item' : 'other'}">${kindLabel}</span>
            ${isFs ? `<span class="setting-cat-pill">${isResolved ? '✅ 已回收' : '⏳ 未回收'}</span>` : ''}
            ${s.category ? `<span class="setting-cat-pill">${esc(s.category)}</span>` : ''}
            <span class="setting-card-title">${esc(s.name || '未命名')}</span>
          </div>
          ${s.functionSummary ? `<div class="setting-card-func">${esc(s.functionSummary)}</div>` : ''}
          <div class="setting-card-meta">
            ${holders.length
              ? `<span>${isItem ? '持有' : '关联'}：${esc(holders.join('、'))}</span>`
              : (s.holderNotes ? `<span>${esc(s.holderNotes)}</span>` : '<span style="color:var(--text-dim)">未指定持有者</span>')}
            ${explicitCnt > 0 ? `<span class="setting-block-badge">关联 ${explicitCnt} 块</span>` : ''}
          </div>
        </div>
      `;
    }).join('');

    listEl.querySelectorAll('[data-set-id]').forEach((card) => {
      card.addEventListener('click', () => {
        SG.flushSettingEdits(true);
        SG.ui.activeSettingId = card.dataset.setId;
        SG.renderSettingsView();
      });
    });
  };

  SG.renderSettingsView = () => {
    const all = SG.state.settings || [];

    // 动态更新分类筛选下拉框
    const catSel = $('setFilterCat');
    if (catSel) {
      const cats = Array.from(new Set(all.map((s) => (s.category || '').trim()).filter(Boolean))).sort();
      const curCat = SG.ui.settingCatFilter || '';
      catSel.innerHTML = '<option value="">全部分类</option>' +
        cats.map((c) => `<option value="${esc(c)}">${esc(c)}</option>`).join('');
      catSel.value = cats.includes(curCat) ? curCat : '';
      SG.ui.settingCatFilter = catSel.value;
    }

    // 动态更新持有者筛选下拉框
    const holdSel = $('setFilterHolder');
    if (holdSel) {
      const curH = SG.ui.settingHolderFilter || '';
      holdSel.innerHTML = '<option value="">全部持有者/人物</option>' +
        (SG.state.characters || []).map((c) => `<option value="${esc(c.id)}">${esc(c.name)}</option>`).join('');
      holdSel.value = SG.charMap.has(curH) ? curH : '';
      SG.ui.settingHolderFilter = holdSel.value;
    }

    const filtered = getFilteredSettings();
    if (!SG.ui.activeSettingId || !SG.settingMap.has(SG.ui.activeSettingId)) {
      SG.ui.activeSettingId = filtered.length ? filtered[0].id : (all.length ? all[0].id : '');
    }

    SG.renderSettingsListOnly();

    const st = SG.ui.activeSettingId ? SG.settingMap.get(SG.ui.activeSettingId) : null;
    const emptyEl = $('settingsEditorEmpty');
    const bodyEl = $('settingsEditorBody');
    if (!st) {
      SG.ui.settingBoundId = '';
      emptyEl?.classList.remove('hidden');
      bodyEl?.classList.add('hidden');
      return;
    }

    emptyEl?.classList.add('hidden');
    bodyEl?.classList.remove('hidden');

    const activeEl = document.activeElement;
    const same = SG.ui.settingBoundId === st.id;
    SG.ui.settingBoundId = st.id;

    const kind = normalizeKind(st.kind);
    const isItem = kind === 'item';
    const isFs = kind === 'foreshadow';
    $('setEditIdBadge').textContent = st.id;
    if (!same || activeEl !== $('setEditKind')) $('setEditKind').value = kind;
    const statusSel = $('setEditStatus');
    if (statusSel) {
      statusSel.classList.toggle('hidden', !isFs);
      if (!same || activeEl !== statusSel) statusSel.value = normalizeStatus(st.status);
    }
    if (!same || activeEl !== $('setEditName')) $('setEditName').value = st.name || '';
    if (!same || activeEl !== $('setEditCategory')) $('setEditCategory').value = st.category || '';
    if (!same || activeEl !== $('setEditColor')) $('setEditColor').value = st.accentColor || (isItem ? '#14B8A6' : '#A78BFA');
    if (!same || activeEl !== $('setEditFunction')) $('setEditFunction').value = st.functionSummary || '';
    if (!same || activeEl !== $('setEditHolderNotes')) $('setEditHolderNotes').value = st.holderNotes || '';
    if (!same || activeEl !== $('setEditDescription')) $('setEditDescription').value = st.description || '';

    $('setEditHolderLabel').textContent = isItem ? '持有者（关联人物 · 自动随持有者注入 AI 上下文）' : '关联人物 / 掌管者（可选）';
    $('setEditFuncLabel').textContent = isItem ? '特殊物件功能 / 能力效果' : '核心规则 / 体系摘要';
    $('setEditDescLabel').textContent = isItem ? '物件设定详述（外观、来历、触发条件、代价与伏笔）' : '其他设定详述（背景、细则、例外与剧情约束）';

    const locSel = $('setEditLocation');
    locSel.innerHTML = '<option value="">（未绑定地点）</option>' +
      (SG.state.locations || []).map((l) => `<option value="${esc(l.id)}">${esc(l.name)}</option>`).join('');
    locSel.value = st.locationId || '';

    const holderSet = new Set(st.holderIds || []);
    const activePills = $('setHolderActivePills');
    activePills.innerHTML = (st.holderIds || [])
      .map((id) => SG.charMap.get(id))
      .filter(Boolean)
      .map((c) => `<button type="button" class="entity-pill" data-set-inspect-char="${esc(c.id)}" title="查看人物设定">${esc(c.name)} · ${esc(c.role || '人物')}</button>`)
      .join('') || `<span style="font-size:11px;color:var(--text-dim)">暂未绑定${isItem ? '持有者' : '关联人物'}</span>`;
    activePills.querySelectorAll('[data-set-inspect-char]').forEach((btn) => {
      btn.addEventListener('click', () => SG.openCharacterQuickModal(btn.dataset.setInspectChar));
    });

    const holderGrid = $('setHolderMultiGrid');
    holderGrid.innerHTML = (SG.state.characters || []).length
      ? SG.state.characters.map((c) => `
          <label class="char-check-chip">
            <input type="checkbox" value="${esc(c.id)}" ${holderSet.has(c.id) ? 'checked' : ''} />
            <span>${esc(c.name)}</span>
          </label>
        `).join('')
      : '<span style="font-size:11px;color:var(--text-dim)">可在「人物关系链」先创建人物，或在下方直接填写持有者说明</span>';
    holderGrid.querySelectorAll('input[type="checkbox"]').forEach((chk) => {
      chk.addEventListener('change', () => SG.flushSettingEdits(false));
    });

    // 出场 / 关联故事块回溯
    const traceEl = $('setTraceBlockList');
    const hits = getLinkedBlocksForSetting(st);
    $('setTraceCount').textContent = `${hits.length} 个故事块`;
    traceEl.innerHTML = hits.length
      ? hits.map((b) => {
          const explicit = (b.settingIds || []).includes(st.id);
          return `
            <div class="setting-trace-item" data-jump-blk="${esc(b.id)}">
              <div class="setting-trace-top">
                <span class="setting-trace-title">${esc(b.title)}</span>
                <span class="cap-pill ${explicit ? 'live' : ''}">${explicit ? '显式关联' : '持有者出场'}</span>
              </div>
              <div class="setting-trace-sub">${esc(b.timelineLabel || '未填时间')} · ${esc((b.effectiveSummary || b.summary || b.prompt || '').slice(0, 72))}</div>
            </div>
          `;
        }).join('')
      : '<div style="font-size:12px;color:var(--text-dim);padding:8px 0">暂无故事块关联此设定，可在右侧「块编辑」中勾选绑定。</div>';
    traceEl.querySelectorAll('[data-jump-blk]').forEach((el) => {
      el.addEventListener('click', () => SG.jumpToBlock(el.dataset.jumpBlk, 'story'));
    });
  };

  SG.openSettingQuickModal = (settingId) => {
    const st = SG.settingMap.get(settingId);
    if (!st) return;
    const isItem = normalizeKind(st.kind) === 'item';
    const holders = (st.holderIds || [])
      .map((id) => SG.charMap.get(id)?.name)
      .filter(Boolean);
    const locName = st.locationId && SG.locMap.has(st.locationId) ? SG.locMap.get(st.locationId).name : '';
    const hits = getLinkedBlocksForSetting(st);

    SG.openModal(`${isItem ? '🗡️ 物件设定' : '📜 其他设定'}：${st.name}`, `
      <div style="display:flex;flex-wrap:wrap;gap:6px;margin-bottom:8px">
        <span class="cap-pill live">${isItem ? '物件设定' : '其他设定'}</span>
        ${st.category ? `<span class="cap-pill">${esc(st.category)}</span>` : ''}
        ${locName ? `<span class="cap-pill">地点：${esc(locName)}</span>` : ''}
      </div>
      ${st.functionSummary ? `<div class="form-row"><label>核心功能 / 规则</label><div class="code-preview" style="max-height:90px">${esc(st.functionSummary)}</div></div>` : ''}
      <div class="form-row">
        <label>${isItem ? '持有者' : '关联人物'}</label>
        <div style="font-size:12.5px;color:var(--text)">${esc(holders.join('、') || '（未绑定人物）')}${st.holderNotes ? ` — ${esc(st.holderNotes)}` : ''}</div>
      </div>
      ${st.description ? `<div class="form-row"><label>详细设定</label><div class="code-preview" style="max-height:140px">${esc(st.description)}</div></div>` : ''}
      <div class="form-row">
        <label>关联出场块 (${hits.length})</label>
        <div class="trace-cards" style="max-height:130px;overflow:auto">
          ${hits.map((b) => `<button type="button" class="btn btn-ghost btn-xs" data-qjump-blk="${esc(b.id)}">${esc(b.title)}</button>`).join('') || '<span style="font-size:12px;color:var(--text-dim)">暂无</span>'}
        </div>
      </div>
      <div class="modal-actions">
        <button id="mBtnGoSettingEdit" type="button" class="btn btn-accent btn-sm">前往设定页编辑</button>
        <button id="mBtnCloseSetQuick" type="button" class="btn btn-ghost btn-sm">关闭</button>
      </div>
    `, (root) => {
      root.querySelector('#mBtnCloseSetQuick').addEventListener('click', SG.closeModal);
      root.querySelector('#mBtnGoSettingEdit').addEventListener('click', () => {
        SG.closeModal();
        SG.ui.activeSettingId = st.id;
        SG.switchMainTab('settings');
      });
      root.querySelectorAll('[data-qjump-blk]').forEach((btn) => {
        btn.addEventListener('click', () => {
          SG.closeModal();
          SG.jumpToBlock(btn.dataset.qjumpBlk, 'story');
        });
      });
    });
  };

  SG.initSettingsBindings = () => {
    document.querySelectorAll('[data-set-kind]').forEach((btn) => {
      btn.addEventListener('click', () => {
        SG.flushSettingEdits(true);
        SG.ui.settingKindFilter = btn.dataset.setKind;
        SG.renderSettingsView();
      });
    });

    $('setFilterCat')?.addEventListener('change', (e) => {
      SG.ui.settingCatFilter = e.target.value;
      SG.renderSettingsView();
    });
    $('setFilterHolder')?.addEventListener('change', (e) => {
      SG.ui.settingHolderFilter = e.target.value;
      SG.renderSettingsView();
    });
    $('setFilterQuery')?.addEventListener('input', (e) => {
      SG.ui.settingQuery = e.target.value;
      SG.renderSettingsListOnly();
    });

    const createNew = (kind) => {
      SG.flushSettingEdits(true);
      SG.ui.settingKindFilter = 'all';
      SG.send({
        type: 'create_setting',
        kind,
        status: 'open',
        name: kind === 'foreshadow' ? '新伏笔条目' : (kind === 'item' ? '新特殊物件' : '新世界观设定'),
        category: kind === 'foreshadow' ? '核心伏笔' : (kind === 'item' ? '关键道具' : '世界规则'),
        accentColor: kind === 'foreshadow' ? '#F59E0B' : (kind === 'item' ? '#14B8A6' : '#A78BFA'),
      });
    };

    $('btnCreateItemSetting')?.addEventListener('click', () => createNew('item'));
    $('btnCreateOtherSetting')?.addEventListener('click', () => createNew('other'));
    $('btnCreateForeshadowSetting')?.addEventListener('click', () => createNew('foreshadow'));
    $('btnEmptyCreateItem')?.addEventListener('click', () => createNew('item'));
    $('btnEmptyCreateOther')?.addEventListener('click', () => createNew('other'));
    $('btnEmptyCreateForeshadow')?.addEventListener('click', () => createNew('foreshadow'));

    [
      'setEditKind', 'setEditStatus', 'setEditName', 'setEditCategory', 'setEditColor',
      'setEditFunction', 'setEditHolderNotes', 'setEditLocation', 'setEditDescription',
    ].forEach((id) => {
      const el = $(id);
      if (!el) return;
      el.addEventListener('input', () => SG.scheduleSettingFlush());
      el.addEventListener('change', () => SG.flushSettingEdits(false));
    });

    $('btnSaveSettingNow')?.addEventListener('click', () => {
      SG.flushSettingEdits(false);
      SG.showToast('已保存物件与设定修改');
    });

    $('btnDeleteSettingNow')?.addEventListener('click', () => {
      const sid = SG.ui.activeSettingId;
      const st = sid ? SG.settingMap.get(sid) : null;
      if (!st) return;
      if (confirm(`确定要删除「${st.name}」吗？（可用 Ctrl+Z 撤销）`)) {
        SG.ui.activeSettingId = '';
        SG.ui.settingBoundId = '';
        SG.send({ type: 'delete_setting', id: st.id });
      }
    });
  };
})();
