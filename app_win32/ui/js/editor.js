(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;
  const esc = SG.esc;

  function syncTwin(twinId, value) {
    const el = $(twinId);
    if (el && document.activeElement !== el && el.value !== value) {
      el.value = value;
    }
  }

  SG.getActiveInspProseField = () => (SG.ui.inspProseTab === 'ai' ? 'content' : 'human_content');
  SG.getActiveInspProseTextarea = () => $(SG.ui.inspProseTab === 'ai' ? 'inspContent' : 'inspHumanContent');

  SG.applyInspProseTab = (tabName) => {
    SG.ui.inspProseTab = tabName === 'ai' ? 'ai' : 'human';
    const isHuman = SG.ui.inspProseTab === 'human';
    $('btnInspProseHuman')?.classList.toggle('active', isHuman);
    $('btnInspProseAi')?.classList.toggle('active', !isHuman);
    $('inspHumanContent')?.classList.toggle('hidden', !isHuman);
    $('inspContent')?.classList.toggle('hidden', isHuman);

    const ta = SG.getActiveInspProseTextarea();
    if ($('inspContentCount') && ta) {
      $('inspContentCount').textContent = `${(ta.value || '').length} 字`;
    }
    SG.hideSelectionRewriteBar();
    SG.refreshSelectionRewriteBar();
  };

  SG.collectInspectorPayload = () => {
    const bid = SG.ui.inspectorBoundId;
    if (!bid || !SG.blockMap.has(bid)) return null;
    const charIds = [];
    $('inspCharMultiGrid').querySelectorAll('input[type="checkbox"]:checked').forEach((chk) => {
      charIds.push(chk.value);
    });
    const settingIds = [];
    $('inspSettingMultiGrid')?.querySelectorAll('input[type="checkbox"]:checked').forEach((chk) => {
      settingIds.push(chk.value);
    });
    return {
      type: 'update_block',
      id: bid,
      title: $('inspTitle').value,
      accentColor: $('inspColor').value,
      timelineLabel: $('inspTimelineLabel').value,
      timelineOrder: Number($('inspTimelineOrder').value) || 0,
      locationId: $('inspLocationSelect').value,
      characterIds: charIds,
      settingIds,
      prompt: $('inspPrompt').value,
      summary: $('inspSummary').value,
      content: $('inspContent').value,
      humanSummary: $('inspHumanSummary').value,
      humanContent: $('inspHumanContent').value,
      contentMode: SG.normalizeHybridMode($('inspContentMode').value),
      summaryMode: SG.normalizeHybridMode($('inspSummaryMode').value),
    };
  };

  SG.flushInspectorEdits = (silent = true) => {
    if (SG.ui.flushTimer) {
      clearTimeout(SG.ui.flushTimer);
      SG.ui.flushTimer = null;
    }
    const payload = SG.collectInspectorPayload();
    if (!payload) return false;
    const blk = SG.blockMap.get(payload.id);
    if (!blk) return false;

    const changed =
      (blk.title || '') !== payload.title ||
      (blk.accentColor || '#6366F1') !== payload.accentColor ||
      (blk.timelineLabel || '') !== payload.timelineLabel ||
      (blk.timelineOrder ?? 0) !== payload.timelineOrder ||
      (blk.locationId || '') !== payload.locationId ||
      JSON.stringify(blk.characterIds || []) !== JSON.stringify(payload.characterIds) ||
      JSON.stringify(blk.settingIds || []) !== JSON.stringify(payload.settingIds) ||
      (blk.prompt || '') !== payload.prompt ||
      (blk.summary || '') !== payload.summary ||
      (blk.content || '') !== payload.content ||
      (blk.humanSummary || '') !== payload.humanSummary ||
      (blk.humanContent || '') !== payload.humanContent ||
      SG.normalizeHybridMode(blk.contentMode) !== payload.contentMode ||
      SG.normalizeHybridMode(blk.summaryMode) !== payload.summaryMode;

    if (!changed) return false;
    Object.assign(blk, {
      title: payload.title,
      accentColor: payload.accentColor,
      timelineLabel: payload.timelineLabel,
      timelineOrder: payload.timelineOrder,
      locationId: payload.locationId,
      characterIds: payload.characterIds,
      settingIds: payload.settingIds,
      prompt: payload.prompt,
      summary: payload.summary,
      content: payload.content,
      humanSummary: payload.humanSummary,
      humanContent: payload.humanContent,
      contentMode: payload.contentMode,
      summaryMode: payload.summaryMode,
    });

    syncTwin('wrPrompt', payload.prompt);
    syncTwin('wrHumanContent', payload.humanContent);
    syncTwin('wrHumanSummary', payload.humanSummary);
    syncTwin('wrAiContent', payload.content);
    syncTwin('wrAiSummary', payload.summary);
    syncTwin('wrContentMode', payload.contentMode);
    syncTwin('wrSummaryMode', payload.summaryMode);

    SG.send({ ...payload, silent });
    return true;
  };

  SG.flushActiveBlockEdits = (silent = true) => {
    if (typeof SG.flushSettingEdits === 'function') SG.flushSettingEdits(silent);
    const act = document.activeElement;
    if (SG.ui.activeTab === 'writer' || (act && act.closest && act.closest('#view-writer'))) {
      if (typeof SG.flushWriterEdits === 'function') SG.flushWriterEdits(silent);
      SG.flushInspectorEdits(silent);
    } else {
      SG.flushInspectorEdits(silent);
      if (typeof SG.flushWriterEdits === 'function') SG.flushWriterEdits(silent);
    }
  };

  SG.scheduleInspectorFlush = () => {
    if (SG.ui.flushTimer) clearTimeout(SG.ui.flushTimer);
    SG.ui.flushTimer = setTimeout(() => SG.flushInspectorEdits(true), 450);
  };

  SG.syncInspectorTwinsOnInput = (inspId, val) => {
    const map = {
      inspPrompt: 'wrPrompt',
      inspHumanContent: 'wrHumanContent',
      inspHumanSummary: 'wrHumanSummary',
      inspContent: 'wrAiContent',
      inspSummary: 'wrAiSummary',
      inspContentMode: 'wrContentMode',
      inspSummaryMode: 'wrSummaryMode',
    };
    const twinId = map[inspId];
    if (twinId) syncTwin(twinId, val);
  };

  SG.updateBlockStreamDom = () => {
    SG.updateStreamBoxDom({
      boxEl: $('blockStreamBox'),
      titleEl: $('blkStreamTitle'),
      reasonWrapEl: $('blkStreamReasonWrap'),
      reasonEl: $('blkStreamReason'),
      textEl: $('blkStreamText'),
    });
  };

  SG.renderCandidateReviewBox = () => {
    SG.renderCandidateCardInto(
      $('candidateReviewBox'),
      SG.state.project.selectedBlockId,
      () => {
        SG.renderCandidateReviewBox();
        if (typeof SG.renderWriterCandidateBox === 'function') SG.renderWriterCandidateBox();
      });
  };

  SG.hideSelectionRewriteBar = () => {
    SG.ui.cachedSelection = null;
    $('selRewriteBar')?.classList.add('hidden');
  };

  SG.refreshSelectionRewriteBar = () => {
    const ta = SG.getActiveInspProseTextarea();
    const bar = $('selRewriteBar');
    if (!ta || !bar) return;
    const bid = SG.state.project.selectedBlockId;
    const hasPendingCand = !!(bid && SG.state.pendingCandidates && SG.state.pendingCandidates[bid]);
    if (!bid || SG.state.aiBusy || hasPendingCand) {
      SG.hideSelectionRewriteBar();
      return;
    }
    const s = ta.selectionStart || 0;
    const e = ta.selectionEnd || 0;
    if (e > s) {
      const targetField = SG.getActiveInspProseField();
      SG.ui.cachedSelection = { blockId: bid, start: s, end: e, targetField };
      const tag = targetField === 'human_content' ? '人工正文' : 'AI 正文';
      $('selCountBadge').textContent = `已选${tag} ${e - s} 字`;
      bar.classList.remove('hidden');
    } else if (!bar.contains(document.activeElement)) {
      SG.hideSelectionRewriteBar();
    }
  };

  SG.triggerSelectionRewrite = (mode, customInstruction = '') => {
    const bid = SG.state.project.selectedBlockId;
    const ta = SG.getActiveInspProseTextarea();
    const targetField = SG.getActiveInspProseField();
    if (!bid || !ta || SG.state.aiBusy) return;
    let sel = SG.ui.cachedSelection;
    if (!sel || sel.blockId !== bid || sel.targetField !== targetField) {
      const s = ta.selectionStart || 0;
      const e = ta.selectionEnd || 0;
      if (e > s) sel = { blockId: bid, start: s, end: e, targetField };
    }
    if (!sel || sel.end <= sel.start) {
      SG.showToast('请先在正文输入框内拖动选中要局部修改的文字片段', true);
      return;
    }
    const fullVal = ta.value || '';
    const beforeText = fullVal.slice(0, sel.start);
    const selectedText = fullVal.slice(sel.start, sel.end);
    const afterText = fullVal.slice(sel.end);
    if (!selectedText.trim()) {
      SG.showToast('选中文本为空白，无法改写', true);
      return;
    }
    SG.flushActiveBlockEdits(true);
    SG.hideSelectionRewriteBar();
    SG.send({
      type: 'ai_rewrite_selection',
      blockId: bid,
      beforeText,
      selectedText,
      afterText,
      mode,
      instruction: customInstruction,
      targetField,
    });
  };

  SG.renderInspector = () => {
    const st = SG.state;
    const bid = st.project.selectedBlockId;
    const blk = bid ? SG.blockMap.get(bid) : null;
    if (!blk) {
      SG.ui.inspectorBoundId = '';
      $('inspectorEmpty').classList.remove('hidden');
      $('inspectorBody').classList.add('hidden');
      return;
    }
    $('inspectorEmpty').classList.add('hidden');
    $('inspectorBody').classList.remove('hidden');

    const activeEl = document.activeElement;
    const editingSame = SG.ui.inspectorBoundId === blk.id;
    SG.ui.inspectorBoundId = blk.id;

    $('inspBlockIdBadge').textContent = blk.id;
    if (!editingSame || activeEl !== $('inspTitle')) $('inspTitle').value = blk.title || '';
    if (!editingSame || activeEl !== $('inspColor')) $('inspColor').value = blk.accentColor || '#6366F1';
    if (!editingSame || activeEl !== $('inspTimelineLabel')) $('inspTimelineLabel').value = blk.timelineLabel || '';
    if (!editingSame || activeEl !== $('inspTimelineOrder')) $('inspTimelineOrder').value = blk.timelineOrder ?? 0;
    if (!editingSame || activeEl !== $('inspPrompt')) $('inspPrompt').value = blk.prompt || '';
    if (!editingSame || activeEl !== $('inspHumanSummary')) $('inspHumanSummary').value = blk.humanSummary || '';
    if (!editingSame || activeEl !== $('inspSummary')) $('inspSummary').value = blk.summary || '';
    if (!editingSame || activeEl !== $('inspHumanContent')) $('inspHumanContent').value = blk.humanContent || '';
    if (!editingSame || activeEl !== $('inspContent')) $('inspContent').value = blk.content || '';
    if (!editingSame || activeEl !== $('inspContentMode')) $('inspContentMode').value = SG.normalizeHybridMode(blk.contentMode);
    if (!editingSame || activeEl !== $('inspSummaryMode')) $('inspSummaryMode').value = SG.normalizeHybridMode(blk.summaryMode);

    if (SG.ui.pendingFocusField === 'human_content') {
      SG.ui.inspProseTab = 'human';
    } else if (SG.ui.pendingFocusField === 'content') {
      SG.ui.inspProseTab = 'ai';
    } else if (!editingSame && SG.isBlankText(blk.humanContent) && !SG.isBlankText(blk.content)) {
      // 如果切换到只有 AI 正文的旧块，自动切到 AI 标签页方便查看；有人工正文或空白默认停在人工标签
      SG.ui.inspProseTab = 'ai';
    } else if (!editingSame) {
      SG.ui.inspProseTab = 'human';
    }
    SG.applyInspProseTab(SG.ui.inspProseTab);

    const locSel = $('inspLocationSelect');
    locSel.innerHTML = '<option value="">（未指定地点）</option>' +
      st.locations.map((l) => `<option value="${esc(l.id)}">${esc(l.name)}</option>`).join('');
    locSel.value = blk.locationId || '';

    const selectedChars = new Set(blk.characterIds || []);
    const pillsEl = $('inspCharActivePills');
    pillsEl.innerHTML = (blk.characterIds || [])
      .map((id) => SG.charMap.get(id))
      .filter(Boolean)
      .map((c) => `<button type="button" class="entity-pill" data-inspect-char="${esc(c.id)}" title="点击查看人物设定与参与情节">${esc(c.name)} · ${esc(c.role || '人物')}</button>`)
      .join('') || '<span style="font-size:11px;color:var(--text-dim)">暂未指派参与人物</span>';
    pillsEl.querySelectorAll('[data-inspect-char]').forEach((btn) => {
      btn.addEventListener('click', () => SG.openCharacterQuickModal(btn.dataset.inspectChar));
    });

    const gridEl = $('inspCharMultiGrid');
    gridEl.innerHTML = st.characters.length
      ? st.characters.map((c) => `
          <label class="char-check-chip">
            <input type="checkbox" value="${esc(c.id)}" ${selectedChars.has(c.id) ? 'checked' : ''} />
            <span>${esc(c.name)}</span>
          </label>
        `).join('')
      : '<span style="font-size:11px;color:var(--text-dim)">请先在「人物关系链」新建人物</span>';
    gridEl.querySelectorAll('input[type="checkbox"]').forEach((chk) => {
      chk.addEventListener('change', () => SG.flushInspectorEdits(false));
    });

    const selectedSets = new Set(blk.settingIds || []);
    const setPillsEl = $('inspSettingActivePills');
    if (setPillsEl) {
      setPillsEl.innerHTML = (blk.settingIds || [])
        .map((id) => SG.settingMap.get(id))
        .filter(Boolean)
        .map((s) => `<button type="button" class="entity-pill" data-inspect-setting="${esc(s.id)}" title="点击查看物件/设定详情">${s.kind === 'other' ? '📜' : '🗡️'} ${esc(s.name)}</button>`)
        .join('') || '<span style="font-size:11px;color:var(--text-dim)">暂未显式关联物件或设定（参与人物持有物件将自动注入）</span>';
      setPillsEl.querySelectorAll('[data-inspect-setting]').forEach((btn) => {
        btn.addEventListener('click', () => SG.openSettingQuickModal(btn.dataset.inspectSetting));
      });
    }
    const setGridEl = $('inspSettingMultiGrid');
    if (setGridEl) {
      const sets = st.settings || [];
      setGridEl.innerHTML = sets.length
        ? sets.map((s) => `
            <label class="char-check-chip">
              <input type="checkbox" value="${esc(s.id)}" ${selectedSets.has(s.id) ? 'checked' : ''} />
              <span>${s.kind === 'other' ? '📜' : '🗡️'} ${esc(s.name)}</span>
            </label>
          `).join('')
        : '<span style="font-size:11px;color:var(--text-dim)">可在「🧰 物件与设定」页新建特殊物件或世界观设定</span>';
      setGridEl.querySelectorAll('input[type="checkbox"]').forEach((chk) => {
        chk.addEventListener('change', () => SG.flushInspectorEdits(false));
      });
    }

    const refPicker = $('inspRefPicker');
    refPicker.innerHTML = '<option value="">选择参考块...</option>' +
      st.blocks
        .filter((b) => b.id !== blk.id)
        .map((b) => `<option value="${esc(b.id)}">${esc(b.title)} (${esc(b.id)})</option>`)
        .join('');

    const aiBtn = $('btnAiGenerateBlock');
    const stopBtn = $('btnAiStopBlock');
    aiBtn.disabled = !!st.aiBusy;
    aiBtn.textContent = st.aiBusy
      ? (st.aiTaskKind === 'summary' ? '正在回写 AI 简述...' : 'AI 流式写作中...')
      : 'AI 沿故事线续写（自动写简述）';
    stopBtn.classList.toggle('hidden', !st.aiBusy);
    $('btnAiSummaryOnly').disabled = !!st.aiBusy;
    const revBtn = $('btnAiReviewBlock');
    if (revBtn) revBtn.disabled = !!st.aiBusy;
    $('btnInspCopyAiSum').disabled = !!st.aiBusy || SG.isBlankText(blk.summary);
    $('btnInspCopyAiToHuman').disabled = !!st.aiBusy || SG.isBlankText(blk.content);

    SG.updateBlockStreamDom();
    SG.renderCandidateReviewBox();
    SG.refreshSelectionRewriteBar();

    if (SG.ui.pendingFocusField) {
      const fMap = SG.ui.activeTab === 'writer'
        ? {
            title: 'inspTitle',
            prompt: 'wrPrompt',
            human_content: 'wrHumanContent',
            human_summary: 'wrHumanSummary',
            content: 'wrAiContent',
            summary: 'wrAiSummary',
            timeline_label: 'inspTimelineLabel',
          }
        : {
            title: 'inspTitle',
            prompt: 'inspPrompt',
            human_content: 'inspHumanContent',
            human_summary: 'inspHumanSummary',
            summary: 'inspSummary',
            content: 'inspContent',
            timeline_label: 'inspTimelineLabel',
          };
      const targetId = fMap[SG.ui.pendingFocusField];
      SG.ui.pendingFocusField = '';
      const targetEl = targetId ? $(targetId) : null;
      if (targetEl) {
        setTimeout(() => {
          targetEl.scrollIntoView({ behavior: 'smooth', block: 'center' });
          targetEl.focus();
        }, 40);
      }
    }

    SG.send({ type: 'preview_context', blockId: blk.id });
  };
})();
