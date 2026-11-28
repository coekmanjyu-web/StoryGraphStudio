(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;
  const esc = SG.esc;

  let wrFlushTimer = null;
  let wrCachedSel = null;
  let boundWriterId = '';

  function syncTwin(twinId, value) {
    const el = $(twinId);
    if (el && document.activeElement !== el && el.value !== value) {
      el.value = value;
    }
  }

  function refreshEffectivePreview(blk) {
    const sumEl = $('wrEffSummaryPreview');
    const conEl = $('wrEffContentPreview');
    if (sumEl) sumEl.textContent = SG.getEffectiveSummary(blk) || '（人工总结与 AI 简述均为空）';
    if (conEl) conEl.textContent = SG.getEffectiveContent(blk) || '（人工撰写与 AI 正文均为空）';
  }

  function refreshWriterCounters(blk) {
    const hVal = ($('wrHumanContent')?.value) || '';
    const aVal = ($('wrAiContent')?.value) || '';
    const hsVal = ($('wrHumanSummary')?.value) || '';
    const asVal = ($('wrAiSummary')?.value) || '';
    if ($('wrHumanCount')) $('wrHumanCount').textContent = `${hVal.length} 字`;
    if ($('wrAiCount')) $('wrAiCount').textContent = `${aVal.length} 字`;
    if ($('wrHumanSumCount')) $('wrHumanSumCount').textContent = `${hsVal.length} 字`;
    if ($('wrWordStats')) $('wrWordStats').textContent = `人工 ${hVal.length} · AI ${aVal.length} 字`;

    const draft = blk ? {
      ...blk,
      humanContent: hVal,
      content: aVal,
      humanSummary: hsVal,
      summary: asVal,
      contentMode: SG.normalizeHybridMode($('wrContentMode')?.value),
      summaryMode: SG.normalizeHybridMode($('wrSummaryMode')?.value),
    } : null;

    const badge = $('wrAuthBadge');
    if (badge && draft) {
      const info = SG.getAuthoringBadgeInfo(draft);
      badge.textContent = info.text;
      badge.className = `auth-badge ${info.cls}`;
    }
    if (draft) refreshEffectivePreview(draft);
  }

  SG.flushWriterEdits = (silent = true) => {
    if (wrFlushTimer) {
      clearTimeout(wrFlushTimer);
      wrFlushTimer = null;
    }
    const bid = boundWriterId;
    if (!bid || !SG.blockMap.has(bid)) return false;
    const blk = SG.blockMap.get(bid);

    const payload = {
      type: 'update_block',
      id: bid,
      prompt: $('wrPrompt').value,
      humanContent: $('wrHumanContent').value,
      humanSummary: $('wrHumanSummary').value,
      content: $('wrAiContent').value,
      summary: $('wrAiSummary').value,
      contentMode: SG.normalizeHybridMode($('wrContentMode').value),
      summaryMode: SG.normalizeHybridMode($('wrSummaryMode').value),
    };

    const changed =
      (blk.prompt || '') !== payload.prompt ||
      (blk.humanContent || '') !== payload.humanContent ||
      (blk.humanSummary || '') !== payload.humanSummary ||
      (blk.content || '') !== payload.content ||
      (blk.summary || '') !== payload.summary ||
      SG.normalizeHybridMode(blk.contentMode) !== payload.contentMode ||
      SG.normalizeHybridMode(blk.summaryMode) !== payload.summaryMode;

    if (!changed) return false;

    Object.assign(blk, {
      prompt: payload.prompt,
      humanContent: payload.humanContent,
      humanSummary: payload.humanSummary,
      content: payload.content,
      summary: payload.summary,
      contentMode: payload.contentMode,
      summaryMode: payload.summaryMode,
    });

    syncTwin('inspPrompt', payload.prompt);
    syncTwin('inspHumanContent', payload.humanContent);
    syncTwin('inspHumanSummary', payload.humanSummary);
    syncTwin('inspContent', payload.content);
    syncTwin('inspSummary', payload.summary);
    syncTwin('inspContentMode', payload.contentMode);
    syncTwin('inspSummaryMode', payload.summaryMode);
    refreshWriterCounters(blk);

    SG.send({ ...payload, silent });
    return true;
  };

  function scheduleWriterFlush() {
    if (wrFlushTimer) clearTimeout(wrFlushTimer);
    wrFlushTimer = setTimeout(() => SG.flushWriterEdits(true), 450);
  }

  SG.hideWriterSelectionBar = () => {
    wrCachedSel = null;
    $('wrSelRewriteBar')?.classList.add('hidden');
  };

  SG.refreshWriterSelectionBar = () => {
    const ta = $('wrHumanContent');
    const bar = $('wrSelRewriteBar');
    if (!ta || !bar) return;
    const bid = SG.state.project.selectedBlockId;
    const hasPending = !!(bid && SG.state.pendingCandidates && SG.state.pendingCandidates[bid]);
    if (!bid || SG.state.aiBusy || hasPending || SG.ui.activeTab !== 'writer') {
      SG.hideWriterSelectionBar();
      return;
    }
    const s = ta.selectionStart || 0;
    const e = ta.selectionEnd || 0;
    if (e > s) {
      wrCachedSel = { blockId: bid, start: s, end: e };
      $('wrSelCountBadge').textContent = `已选人工正文 ${e - s} 字`;
      bar.classList.remove('hidden');
    } else if (!bar.contains(document.activeElement)) {
      SG.hideWriterSelectionBar();
    }
  };

  SG.triggerWriterSelectionRewrite = (mode, customInstruction = '') => {
    const bid = SG.state.project.selectedBlockId;
    const ta = $('wrHumanContent');
    if (!bid || !ta || SG.state.aiBusy) return;
    let sel = wrCachedSel;
    if (!sel || sel.blockId !== bid) {
      const s = ta.selectionStart || 0;
      const e = ta.selectionEnd || 0;
      if (e > s) sel = { blockId: bid, start: s, end: e };
    }
    if (!sel || sel.end <= sel.start) {
      SG.showToast('请先在人工撰写区内拖动选中要局部修改的文字片段', true);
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
    SG.flushWriterEdits(true);
    SG.hideWriterSelectionBar();
    SG.send({
      type: 'ai_rewrite_selection',
      blockId: bid,
      beforeText,
      selectedText,
      afterText,
      mode,
      instruction: customInstruction,
      targetField: 'human_content',
    });
  };

  SG.updateWriterStreamDom = () => {
    SG.updateStreamBoxDom({
      boxEl: $('wrStreamBox'),
      titleEl: $('wrStreamTitle'),
      reasonWrapEl: $('wrStreamReasonWrap'),
      reasonEl: $('wrStreamReason'),
      textEl: $('wrStreamText'),
    });
  };

  SG.renderWriterCandidateBox = () => {
    SG.renderCandidateCardInto(
      $('wrCandidateReviewBox'),
      SG.state.project.selectedBlockId,
      () => {
        SG.renderWriterCandidateBox();
        if (typeof SG.renderCandidateReviewBox === 'function') SG.renderCandidateReviewBox();
      });
  };

  function getSiblingsForBlock(blk) {
    const p = blk.parentId || '';
    return SG.state.blocks
      .filter((b) => (b.parentId || '') === p)
      .sort((a, b) => (a.orderIndex - b.orderIndex) || (a.timelineOrder - b.timelineOrder) || a.id.localeCompare(b.id));
  }

  SG.renderWriterView = () => {
    const emptyEl = $('writerEmpty');
    const bodyEl = $('writerBody');
    if (!emptyEl || !bodyEl) return;

    const st = SG.state;
    const bid = st.project.selectedBlockId;
    const blk = bid ? SG.blockMap.get(bid) : null;
    if (!blk) {
      boundWriterId = '';
      emptyEl.classList.remove('hidden');
      bodyEl.classList.add('hidden');
      return;
    }
    emptyEl.classList.add('hidden');
    bodyEl.classList.remove('hidden');

    const activeEl = document.activeElement;
    const editingSame = boundWriterId === blk.id;
    boundWriterId = blk.id;

    $('wrBlockIdBadge').textContent = blk.id;
    const pathChain = [];
    let cur = blk.parentId || '';
    const guard = new Set();
    while (cur && SG.blockMap.has(cur) && !guard.has(cur)) {
      guard.add(cur);
      const p = SG.blockMap.get(cur);
      pathChain.push(p.title);
      cur = p.parentId || '';
    }
    const crumbPrefix = pathChain.length ? `${pathChain.reverse().join(' / ')} / ` : '';
    $('wrBreadcrumb').textContent = `${crumbPrefix}${blk.title || '未命名块'}`;

    const siblings = getSiblingsForBlock(blk);
    const idx = siblings.findIndex((b) => b.id === blk.id);
    $('btnWrPrevBlock').disabled = idx <= 0;
    $('btnWrNextBlock').disabled = idx < 0 || idx >= siblings.length - 1;

    if (!editingSame || activeEl !== $('wrPrompt')) $('wrPrompt').value = blk.prompt || '';
    if (!editingSame || activeEl !== $('wrHumanContent')) $('wrHumanContent').value = blk.humanContent || '';
    if (!editingSame || activeEl !== $('wrHumanSummary')) $('wrHumanSummary').value = blk.humanSummary || '';
    if (!editingSame || activeEl !== $('wrAiContent')) $('wrAiContent').value = blk.content || '';
    if (!editingSame || activeEl !== $('wrAiSummary')) $('wrAiSummary').value = blk.summary || '';
    if (!editingSame || activeEl !== $('wrContentMode')) $('wrContentMode').value = SG.normalizeHybridMode(blk.contentMode);
    if (!editingSame || activeEl !== $('wrSummaryMode')) $('wrSummaryMode').value = SG.normalizeHybridMode(blk.summaryMode);

    $('writerSplit').classList.toggle('focus-mode', !!SG.ui.writerFocusMode);
    $('btnWrFocusToggle').textContent = SG.ui.writerFocusMode ? '退出专注' : '专注手写';
    $('btnWrFocusToggle').classList.toggle('btn-accent', !!SG.ui.writerFocusMode);
    $('btnWrFocusToggle').classList.toggle('btn-ghost', !SG.ui.writerFocusMode);

    $('btnWrContinueFromHuman').disabled = !!st.aiBusy;
    $('btnWrAiGenerate').disabled = !!st.aiBusy;
    $('btnWrAiSummaryOnly').disabled = !!st.aiBusy;
    const wrRev = $('btnWrAiReview');
    if (wrRev) wrRev.disabled = !!st.aiBusy;
    $('btnWrAiStop').classList.toggle('hidden', !st.aiBusy);

    refreshWriterCounters(blk);
    SG.updateWriterStreamDom();
    SG.renderWriterCandidateBox();
    SG.refreshWriterSelectionBar();
  };

  SG.initWriterBindings = () => {
    $('btnWriterEmptyCreate')?.addEventListener('click', () => SG.openCreateBlockModal());

    $('btnWrPrevBlock')?.addEventListener('click', () => {
      const blk = SG.blockMap.get(SG.state.project.selectedBlockId);
      if (!blk) return;
      const sibs = getSiblingsForBlock(blk);
      const idx = sibs.findIndex((b) => b.id === blk.id);
      if (idx > 0) {
        SG.flushWriterEdits(true);
        SG.send({ type: 'select_block', blockId: sibs[idx - 1].id });
      }
    });

    $('btnWrNextBlock')?.addEventListener('click', () => {
      const blk = SG.blockMap.get(SG.state.project.selectedBlockId);
      if (!blk) return;
      const sibs = getSiblingsForBlock(blk);
      const idx = sibs.findIndex((b) => b.id === blk.id);
      if (idx >= 0 && idx < sibs.length - 1) {
        SG.flushWriterEdits(true);
        SG.send({ type: 'select_block', blockId: sibs[idx + 1].id });
      }
    });

    $('btnWrLocateCanvas')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (bid) SG.jumpToBlock(bid);
    });

    $('btnWrFocusToggle')?.addEventListener('click', () => {
      SG.ui.writerFocusMode = !SG.ui.writerFocusMode;
      SG.renderWriterView();
    });

    const inputPairs = [
      ['wrPrompt', 'inspPrompt'],
      ['wrHumanContent', 'inspHumanContent'],
      ['wrHumanSummary', 'inspHumanSummary'],
      ['wrAiContent', 'inspContent'],
      ['wrAiSummary', 'inspSummary'],
      ['wrContentMode', 'inspContentMode'],
      ['wrSummaryMode', 'inspSummaryMode'],
    ];

    inputPairs.forEach(([wrId, inspId]) => {
      const el = $(wrId);
      if (!el) return;
      el.addEventListener('input', () => {
        const blk = boundWriterId ? SG.blockMap.get(boundWriterId) : null;
        syncTwin(inspId, el.value);
        if (blk) refreshWriterCounters(blk);
        if (wrId === 'wrHumanContent') SG.refreshWriterSelectionBar();
        scheduleWriterFlush();
      });
      el.addEventListener('change', () => {
        const blk = boundWriterId ? SG.blockMap.get(boundWriterId) : null;
        syncTwin(inspId, el.value);
        if (blk) refreshWriterCounters(blk);
        SG.flushWriterEdits(false);
      });
    });

    ['mouseup', 'keyup', 'select'].forEach((evt) => {
      $('wrHumanContent')?.addEventListener(evt, () => SG.refreshWriterSelectionBar());
    });

    $('wrSelRewriteBar')?.querySelectorAll('[data-wr-rw-mode]').forEach((btn) => {
      btn.addEventListener('click', () => SG.triggerWriterSelectionRewrite(btn.dataset.wrRwMode, ''));
    });
    $('btnWrSelCustomGo')?.addEventListener('click', () => {
      SG.triggerWriterSelectionRewrite('custom', $('wrSelCustomInst').value.trim());
    });
    $('wrSelCustomInst')?.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') {
        ev.preventDefault();
        SG.triggerWriterSelectionRewrite('custom', $('wrSelCustomInst').value.trim());
      }
    });
    $('btnWrSelCloseBar')?.addEventListener('click', SG.hideWriterSelectionBar);

    $('btnWrContinueFromHuman')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (!bid) return;
      SG.flushWriterEdits(false);
      SG.send({ type: 'ai_generate_block', blockId: bid, continueFromHuman: true });
    });

    $('btnWrPullAiReplace')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      const blk = bid ? SG.blockMap.get(bid) : null;
      if (!blk) return;
      SG.flushWriterEdits(true);
      if (!SG.isBlankText(blk.humanContent)) {
        if (!confirm('当前人工撰写区已有内容，确定用右侧 AI 正文替换吗？（可用 Ctrl+Z 撤销）')) {
          return;
        }
      }
      SG.send({ type: 'hybrid_transfer', blockId: bid, action: 'ai_to_human_replace' });
    });

    $('btnWrPullAiAppend')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (!bid) return;
      SG.flushWriterEdits(true);
      SG.send({ type: 'hybrid_transfer', blockId: bid, action: 'ai_to_human_append' });
    });

    $('btnWrPullAiSum')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      const blk = bid ? SG.blockMap.get(bid) : null;
      if (!blk) return;
      SG.flushWriterEdits(true);
      if (!SG.isBlankText(blk.humanSummary)) {
        if (!confirm('当前人工总结区已有内容，确定用 AI 简述覆盖吗？（可用 Ctrl+Z 撤销）')) {
          return;
        }
      }
      SG.send({ type: 'hybrid_transfer', blockId: bid, action: 'ai_sum_to_human_replace' });
    });

    $('btnWrPushHumanToAi')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (!bid) return;
      SG.flushWriterEdits(true);
      SG.send({ type: 'hybrid_transfer', blockId: bid, action: 'human_to_ai_replace' });
    });

    $('btnWrAiGenerate')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (!bid) return;
      SG.flushWriterEdits(false);
      SG.send({ type: 'ai_generate_block', blockId: bid, continueFromHuman: false });
    });

    $('btnWrAiStop')?.addEventListener('click', () => SG.send({ type: 'ai_cancel' }));
    $('btnWrCancelStream')?.addEventListener('click', () => SG.send({ type: 'ai_cancel' }));

    $('btnWrAiSummaryOnly')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (!bid) return;
      SG.flushWriterEdits(false);
      SG.send({ type: 'ai_generate_summary', blockId: bid });
    });

    $('btnWrAiReview')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (!bid) return;
      SG.flushWriterEdits(false);
      if (SG.switchRightTab) SG.switchRightTab('chat');
      SG.send({ type: 'ai_review_block', blockId: bid });
    });

    $('btnWrPreviewCtx')?.addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      if (!bid) return;
      SG.flushWriterEdits(true);
      SG.ui.lastPreviewReq = bid;
      const hasHuman = !SG.isBlankText($('wrHumanContent')?.value);
      SG.send({ type: 'preview_context', blockId: bid, continueFromHuman: hasHuman });
    });
  };
})();
