(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;

  SG.switchMainTab = (tab) => {
    SG.flushActiveBlockEdits(true);
    if (typeof SG.flushSettingEdits === 'function') SG.flushSettingEdits(true);
    SG.ui.activeTab = tab;
    SG.ui.selectedEdgeId = '';
    SG.hideEdgeEditorBar();
    document.querySelectorAll('.view-tab').forEach((b) => b.classList.toggle('active', b.dataset.tab === tab));
    document.querySelectorAll('.stage-view').forEach((v) => v.classList.toggle('active', v.id === `view-${tab}`));
    SG.renderActiveCanvasOnly();
  };

  SG.switchRightTab = (rtab) => {
    SG.ui.rightTab = rtab;
    document.querySelectorAll('.right-tab').forEach((b) => b.classList.toggle('active', b.dataset.rtab === rtab));
    $('rtab-inspector').classList.toggle('active', rtab === 'inspector');
    $('rtab-chat').classList.toggle('active', rtab === 'chat');
  };

  SG.jumpToBlock = (blockId, targetMainTab = 'story') => {
    const blk = SG.blockMap.get(blockId);
    if (!blk) return;
    SG.flushActiveBlockEdits();
    SG.switchMainTab(targetMainTab);
    if (targetMainTab !== 'writer') {
      SG.switchRightTab('inspector');
    }
    const targetParent = blk.parentId || '';
    if ((SG.state.project.currentParentId || '') !== targetParent) {
      SG.send({ type: 'navigate_parent', parentId: targetParent });
    }
    SG.send({ type: 'select_block', blockId: blk.id });

    if (targetMainTab === 'story') {
      const vpEl = $('storyViewport');
      const vp = SG.viewports.story;
      const rect = vpEl.getBoundingClientRect();
      vp.panX = rect.width * 0.5 - (blk.x + 142) * vp.zoom;
      vp.panY = rect.height * 0.45 - (blk.y + 80) * vp.zoom;
      SG.updateWorldTransform('story');
    }
  };

  SG.renderActiveCanvasOnly = () => {
    if (SG.ui.activeTab === 'story') SG.renderStoryCanvas();
    else if (SG.ui.activeTab === 'writer') SG.renderWriterView();
    else if (SG.ui.activeTab === 'characters') SG.renderCharCanvas();
    else if (SG.ui.activeTab === 'locations') SG.renderLocCanvas();
    else if (SG.ui.activeTab === 'settings') SG.renderSettingsView();
    else if (SG.ui.activeTab === 'timeline') SG.renderTimelineView();
  };

  SG.renderAll = () => {
    SG.rebuildMaps();
    SG.renderTopbar();
    SG.renderAiQuickBar();
    SG.renderOutlineTree();
    SG.renderActiveCanvasOnly();
    SG.renderInspector();
    SG.renderChatPanel();
    if (SG.ui.openModalKind === 'usage') {
      SG.openUsageMeterModal();
    } else if (SG.ui.openModalKind === 'ai_settings') {
      SG.openAiSettingsModal(SG.ui.aiModalSubTab, true);
    }
  };

  function handleServerMessage(msg) {
    if (!msg || typeof msg !== 'object') return;
    if (msg.type === 'state') {
      Object.assign(SG.state, msg.payload);
      if (!SG.state.aiBusy) {
        SG.streaming.active = false;
      }
      SG.renderAll();
    } else if (msg.type === 'selection_changed') {
      const prevParent = SG.state.project.currentParentId || '';
      SG.state.project.selectedBlockId = msg.selectedBlockId || '';
      SG.state.project.currentParentId = msg.currentParentId || '';
      SG.renderOutlineTree();
      if (prevParent !== SG.state.project.currentParentId || SG.ui.activeTab === 'writer') {
        SG.renderActiveCanvasOnly();
      } else if (SG.ui.activeTab === 'story') {
        document.querySelectorAll('#storyWorld .story-node').forEach((el) => {
          el.classList.toggle('selected', el.dataset.id === SG.state.project.selectedBlockId);
        });
      }
      SG.renderInspector();
    } else if (msg.type === 'block_patched' && msg.block) {
      const b = msg.block;
      const list = SG.state.blocks || [];
      const idx = list.findIndex((x) => x.id === b.id);
      const prevTitle = idx >= 0 ? list[idx].title : '';
      if (idx >= 0) list[idx] = b;
      else list.push(b);
      if (SG.blockMap) SG.blockMap.set(b.id, b);
      else SG.rebuildMaps();
      if (!SG.state.lastBlockReasonings) SG.state.lastBlockReasonings = {};
      if (msg.lastReasoning) SG.state.lastBlockReasonings[b.id] = msg.lastReasoning;
      else delete SG.state.lastBlockReasonings[b.id];

      const prevSel = SG.state.project.selectedBlockId || '';
      const prevParent = SG.state.project.currentParentId || '';
      if (typeof msg.selectedBlockId === 'string') SG.state.project.selectedBlockId = msg.selectedBlockId;
      if (typeof msg.currentParentId === 'string') SG.state.project.currentParentId = msg.currentParentId;
      const selChanged = (prevSel !== SG.state.project.selectedBlockId) || (prevParent !== SG.state.project.currentParentId);

      SG.state.project.dirty = !!msg.dirty;
      if (typeof msg.canUndo === 'boolean') {
        SG.state.undo = {
          canUndo: msg.canUndo,
          canRedo: !!msg.canRedo,
          undoLabel: msg.undoLabel || '',
          redoLabel: msg.redoLabel || '',
        };
      }
      SG.renderTopbar();
      if (prevTitle !== b.title || selChanged) SG.renderOutlineTree();
      SG.renderActiveCanvasOnly();
      if (SG.state.project.selectedBlockId === b.id || selChanged) SG.renderInspector();
    } else if (msg.type === 'dirty_changed') {
      SG.state.project.dirty = !!msg.dirty;
      if (typeof msg.canUndo === 'boolean') {
        SG.state.undo = {
          canUndo: msg.canUndo,
          canRedo: !!msg.canRedo,
          undoLabel: msg.undoLabel || '',
          redoLabel: msg.redoLabel || '',
        };
      }
      SG.renderTopbar();
    } else if (msg.type === 'doubao_status') {
      SG.state.doubao = msg.payload || SG.state.doubao;
      SG.renderDoubaoControls();
      if (SG.state.activeProvider === 'doubao_web') {
        SG.renderAiQuickBar();
      }
    } else if (msg.type === 'toast') {
      SG.showToast(msg.message || '', !!msg.isError);
    } else if (msg.type === 'ai_stream_delta') {
      if (msg.reset) {
        SG.streaming = {
          active: true,
          taskKind: msg.taskKind || '',
          blockId: msg.blockId || '',
          model: msg.model || '',
          text: '',
          reasoning: '',
        };
      } else {
        SG.streaming.active = true;
        if (msg.textDelta) SG.streaming.text += msg.textDelta;
        if (msg.reasoningDelta) SG.streaming.reasoning += msg.reasoningDelta;
      }
      if (SG.streaming.taskKind === 'chat') {
        SG.updateChatStreamDom();
      } else {
        SG.updateBlockStreamDom();
        SG.updateWriterStreamDom();
      }
    } else if (msg.type === 'setting_created') {
      if (msg.id) {
        SG.ui.activeSettingId = msg.id;
        if (SG.ui.activeTab === 'settings') SG.renderSettingsView();
      }
    } else if (msg.type === 'search_results') {
      SG.renderSearchResults(msg);
    } else if (msg.type === 'context_preview') {
      const tailTxt = msg.tailExcerptChars ? `  |  衔接: ${msg.tailExcerptChars}字` : '';
      const truncTxt = msg.truncated ? `  |  裁剪-${msg.droppedUpstreamCount || 0}块` : '';
      $('ctxDiagCounts').textContent = `上游简述块: ${msg.upstreamCount}${tailTxt}  |  指定原文: ${msg.fullDetailCount}${truncTxt}`;
      const budTxt = msg.tokenBudget > 0 ? ` / ${msg.tokenBudget}` : '';
      $('ctxDiagTokens').textContent = `预计发送 Token: ~${msg.estimatedTokens}${budTxt}` + (msg.cycleDetected ? '（已自动防环）' : '');
      if (SG.ui.lastPreviewReq === msg.blockId) {
        SG.ui.lastPreviewReq = null;
        SG.openContextPreviewModal(msg);
      }
    }
  }

  function init() {
    if (SG.bridge) {
      SG.bridge.addEventListener('message', (ev) => handleServerMessage(ev.data));
    }

    document.querySelectorAll('.view-tab').forEach((btn) => {
      btn.addEventListener('click', () => SG.switchMainTab(btn.dataset.tab));
    });
    document.querySelectorAll('.right-tab').forEach((btn) => {
      btn.addEventListener('click', () => SG.switchRightTab(btn.dataset.rtab));
    });

    $('projectTitleInput').addEventListener('change', (e) => {
      SG.send({ type: 'update_project_meta', title: e.target.value.trim() || '未命名小说' });
    });

    $('btnNewProject').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'new_project' }); });
    $('btnOpenWorkspace').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'open_workspace' }); });
    $('workspacePathPill').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'open_workspace' }); });
    $('btnSaveWorkspace').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'save_workspace' }); });
    $('btnSaveAsWorkspace').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'save_workspace_as' }); });
    $('btnLoadDemo').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'load_demo' }); });

    $('btnUndo').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'undo' }); });
    $('btnRedo').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.send({ type: 'redo' }); });
    $('btnGlobalSearch').addEventListener('click', () => { SG.flushActiveBlockEdits(); SG.openGlobalSearchModal(); });

    $('btnUsageMeter').addEventListener('click', SG.openUsageMeterModal);
    $('btnGitModal').addEventListener('click', SG.openGitModal);
    $('btnGlobalRulesModal')?.addEventListener('click', () => SG.openGlobalRulesModal());
    $('btnExportModal').addEventListener('click', SG.openExportModal);
    $('btnDoubaoPanel')?.addEventListener('click', () => SG.send({ type: 'doubao_toggle_panel' }));
    $('btnDoubaoToggleVis')?.addEventListener('click', () => SG.send({ type: 'doubao_toggle_panel' }));
    $('btnDoubaoNewChat')?.addEventListener('click', () => SG.send({ type: 'doubao_new_chat' }));
    $('btnDoubaoReload')?.addEventListener('click', () => SG.send({ type: 'doubao_reload' }));
    $('btnDoubaoToggleWidth')?.addEventListener('click', () => {
      const cur = Number(SG.state.doubao?.width) || 460;
      const next = cur < 500 ? 560 : (cur < 620 ? 660 : 420);
      SG.send({ type: 'doubao_set_width', width: next });
    });
    $('btnDoubaoCaptureLatest')?.addEventListener('click', () => SG.send({ type: 'doubao_capture_latest' }));
    $('btnAiSettingsModal').addEventListener('click', () => SG.openAiSettingsModal('config'));

    $('quickProviderSel').addEventListener('change', (e) => SG.send({ type: 'switch_provider', provider: e.target.value }));
    $('quickModelSel').addEventListener('change', (e) => {
      if (e.target.value) SG.send({ type: 'select_model', model: e.target.value });
    });
    $('btnQuickManualModel').addEventListener('click', () => {
      const cur = SG.getActiveProfile().model || '';
      const typed = prompt('请输入要使用的模型 ID（如 gemini-2.5-pro / claude-sonnet-4-5 / qwen-max）：', cur);
      if (typed && typed.trim()) SG.send({ type: 'select_model', model: typed.trim() });
    });
    $('btnQuickDetectModels').addEventListener('click', () => SG.send({ type: 'detect_models' }));
    $('quickThinkingSel').addEventListener('change', (e) => SG.send({ type: 'select_thinking_level', thinkingLevel: e.target.value }));
    $('btnQuickProbe').addEventListener('click', () => SG.send({ type: 'probe_model' }));

    $('btnToggleOutline').addEventListener('click', () => {
      $('outlineSidebar').classList.add('collapsed');
      $('btnExpandOutline').classList.remove('hidden');
    });
    $('btnExpandOutline').addEventListener('click', () => {
      $('outlineSidebar').classList.remove('collapsed');
      $('btnExpandOutline').classList.add('hidden');
    });

    $('btnCreateBlockModal').addEventListener('click', () => SG.openCreateBlockModal());
    $('btnEmptyCreateBlock').addEventListener('click', () => SG.openCreateBlockModal());
    $('btnCreateStoryEdgeModal').addEventListener('click', () => SG.openCreateEdgeModal('story_line'));
    $('btnCreateCharModal').addEventListener('click', () => SG.openCharacterModal(null));
    $('btnCreateCharEdgeModal').addEventListener('click', () => SG.openCreateEdgeModal('character_rel'));
    $('btnCreateLocModal').addEventListener('click', () => SG.openLocationModal(null));
    $('btnCreateLocEdgeModal').addEventListener('click', () => SG.openCreateEdgeModal('location_route'));

    $('btnStoryZoomIn').addEventListener('click', () => SG.stepZoom('story', 1.15));
    $('btnStoryZoomOut').addEventListener('click', () => SG.stepZoom('story', 0.87));
    $('btnStoryFit').addEventListener('click', () => SG.fitCanvasView('story'));

    $('btnCharZoomIn').addEventListener('click', () => SG.stepZoom('characters', 1.15));
    $('btnCharZoomOut').addEventListener('click', () => SG.stepZoom('characters', 0.87));
    $('btnCharFit').addEventListener('click', () => SG.fitCanvasView('characters'));

    $('btnLocZoomIn').addEventListener('click', () => SG.stepZoom('locations', 1.15));
    $('btnLocZoomOut').addEventListener('click', () => SG.stepZoom('locations', 0.87));
    $('btnLocFit').addEventListener('click', () => SG.fitCanvasView('locations'));

    $('btnCloseCharTrace').addEventListener('click', () => { SG.ui.activeCharTraceId = ''; SG.renderCharCanvas(); });
    $('btnEditActiveChar').addEventListener('click', () => {
      if (SG.charMap.has(SG.ui.activeCharTraceId)) SG.openCharacterModal(SG.charMap.get(SG.ui.activeCharTraceId));
    });
    $('btnCloseLocTrace').addEventListener('click', () => { SG.ui.activeLocTraceId = ''; SG.renderLocCanvas(); });
    $('btnEditActiveLoc').addEventListener('click', () => {
      if (SG.locMap.has(SG.ui.activeLocTraceId)) SG.openLocationModal(SG.locMap.get(SG.ui.activeLocTraceId));
    });

    ['tlFilterChar', 'tlFilterLoc', 'tlFilterMin', 'tlFilterMax', 'tlFilterQuery'].forEach((id) => {
      $(id).addEventListener('input', SG.renderTimelineView);
      $(id).addEventListener('change', SG.renderTimelineView);
    });
    $('btnResetTimelineFilter').addEventListener('click', () => {
      $('tlFilterChar').value = '';
      $('tlFilterLoc').value = '';
      $('tlFilterMin').value = '';
      $('tlFilterMax').value = '';
      $('tlFilterQuery').value = '';
      SG.renderTimelineView();
    });

    const pushEdgeEdit = () => {
      const eid = SG.ui.selectedEdgeId;
      if (!eid || !SG.edgeMap.has(eid)) return;
      const e = SG.edgeMap.get(eid);
      e.label = $('edgeEditLabel').value;
      e.color = $('edgeEditColor').value;
      e.directed = $('edgeEditDirected').checked;
      SG.send({ type: 'update_edge', id: e.id, label: e.label, color: e.color, directed: e.directed });
    };
    $('edgeEditLabel').addEventListener('change', pushEdgeEdit);
    $('edgeEditColor').addEventListener('input', pushEdgeEdit);
    $('edgeEditDirected').addEventListener('change', pushEdgeEdit);
    $('btnEdgeResetCurve').addEventListener('click', () => {
      if (!SG.ui.selectedEdgeId) return;
      SG.send({ type: 'update_edge', id: SG.ui.selectedEdgeId, c1x: 80, c1y: 0, c2x: -80, c2y: 0 });
    });
    $('btnEdgeDelete').addEventListener('click', () => {
      if (!SG.ui.selectedEdgeId) return;
      const id = SG.ui.selectedEdgeId;
      SG.ui.selectedEdgeId = '';
      SG.hideEdgeEditorBar();
      SG.send({ type: 'delete_edge', id });
    });
    $('btnEdgeCloseBar').addEventListener('click', () => {
      SG.ui.selectedEdgeId = '';
      SG.hideEdgeEditorBar();
      SG.renderActiveCanvasOnly();
    });

    [
      'inspTitle', 'inspColor', 'inspTimelineLabel', 'inspTimelineOrder',
      'inspLocationSelect', 'inspPrompt', 'inspHumanSummary', 'inspSummary',
      'inspHumanContent', 'inspContent', 'inspContentMode', 'inspSummaryMode'
    ].forEach((id) => {
      $(id).addEventListener('input', () => {
        SG.syncInspectorTwinsOnInput(id, $(id).value);
        if (id === 'inspHumanContent' || id === 'inspContent') {
          const activeTa = SG.getActiveInspProseTextarea();
          if (activeTa) $('inspContentCount').textContent = `${activeTa.value.length} 字`;
          SG.refreshSelectionRewriteBar();
        }
        SG.scheduleInspectorFlush();
      });
      $(id).addEventListener('change', () => {
        SG.syncInspectorTwinsOnInput(id, $(id).value);
        SG.flushInspectorEdits(false);
      });
    });

    ['mouseup', 'keyup', 'select'].forEach((evt) => {
      $('inspHumanContent').addEventListener(evt, () => SG.refreshSelectionRewriteBar());
      $('inspContent').addEventListener(evt, () => SG.refreshSelectionRewriteBar());
    });
    $('btnInspProseHuman').addEventListener('click', () => SG.applyInspProseTab('human'));
    $('btnInspProseAi').addEventListener('click', () => SG.applyInspProseTab('ai'));
    $('btnOpenInWriter').addEventListener('click', () => {
      SG.flushActiveBlockEdits(true);
      SG.switchMainTab('writer');
    });
    $('btnInspOpenWriterFull').addEventListener('click', () => {
      SG.flushActiveBlockEdits(true);
      SG.switchMainTab('writer');
    });
    $('btnInspCopyAiSum').addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      const blk = bid ? SG.blockMap.get(bid) : null;
      if (!blk) return;
      SG.flushActiveBlockEdits(true);
      if (!SG.isBlankText(blk.humanSummary)) {
        if (!confirm('当前人工总结区已有内容，确定用 AI 简述替换吗？（可用 Ctrl+Z 撤销）')) return;
      }
      SG.send({ type: 'hybrid_transfer', blockId: bid, action: 'ai_sum_to_human_replace' });
    });
    $('btnInspCopyAiToHuman').addEventListener('click', () => {
      const bid = SG.state.project.selectedBlockId;
      const blk = bid ? SG.blockMap.get(bid) : null;
      if (!blk) return;
      SG.flushActiveBlockEdits(true);
      if (!SG.isBlankText(blk.humanContent)) {
        if (!confirm('当前人工正文区已有内容，确定用 AI 正文替换吗？（可用 Ctrl+Z 撤销）')) return;
      }
      SG.send({ type: 'hybrid_transfer', blockId: bid, action: 'ai_to_human_replace' });
    });

    $('selRewriteBar').querySelectorAll('[data-rw-mode]').forEach((btn) => {
      btn.addEventListener('click', () => SG.triggerSelectionRewrite(btn.dataset.rwMode, ''));
    });
    $('btnSelCustomGo').addEventListener('click', () => {
      const inst = $('selCustomInst').value.trim();
      SG.triggerSelectionRewrite('custom', inst);
    });
    $('selCustomInst').addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') {
        ev.preventDefault();
        SG.triggerSelectionRewrite('custom', $('selCustomInst').value.trim());
      }
    });
    $('btnSelCloseBar').addEventListener('click', SG.hideSelectionRewriteBar);

    $('btnSaveBlockFields').addEventListener('click', () => {
      SG.flushActiveBlockEdits(false);
      SG.showToast('已应用块修改');
    });
    $('btnDrillIntoBlock').addEventListener('click', () => {
      if (!SG.state.project.selectedBlockId) return;
      SG.flushActiveBlockEdits();
      SG.switchMainTab('story');
      SG.send({ type: 'navigate_parent', parentId: SG.state.project.selectedBlockId });
    });
    $('btnAddChildBlock').addEventListener('click', () => {
      if (!SG.state.project.selectedBlockId) return;
      SG.openCreateBlockModal(SG.state.project.selectedBlockId);
    });
    $('btnDeleteBlock').addEventListener('click', () => {
      const id = SG.state.project.selectedBlockId;
      if (!id || !SG.blockMap.has(id)) return;
      if (confirm(`确定要删除故事块「${SG.blockMap.get(id).title}」及其全部子块吗？`)) {
        SG.send({ type: 'delete_block', id });
      }
    });
    $('btnJumpLocOnMap').addEventListener('click', () => {
      const lid = $('inspLocationSelect').value;
      if (lid && SG.locMap.has(lid)) {
        SG.ui.activeLocTraceId = lid;
        const loc = SG.locMap.get(lid);
        SG.switchMainTab('locations');
        const rect = $('locViewport').getBoundingClientRect();
        SG.viewports.locations.panX = rect.width * 0.5 - loc.mapX * SG.viewports.locations.zoom;
        SG.viewports.locations.panY = rect.height * 0.45 - loc.mapY * SG.viewports.locations.zoom;
        SG.renderLocCanvas();
      } else {
        SG.switchMainTab('locations');
      }
    });
    $('btnJumpTimelineView').addEventListener('click', () => SG.switchMainTab('timeline'));
    $('btnJumpSettingsView')?.addEventListener('click', () => SG.switchMainTab('settings'));

    $('btnInsertRef').addEventListener('click', () => {
      const refId = $('inspRefPicker').value;
      if (!refId) return;
      const ta = $('inspPrompt');
      const token = `@${refId}:full`;
      const s = ta.selectionStart || 0;
      const e = ta.selectionEnd || 0;
      ta.value = ta.value.slice(0, s) + token + ta.value.slice(e);
      SG.syncInspectorTwinsOnInput('inspPrompt', ta.value);
      ta.focus();
      ta.selectionStart = ta.selectionEnd = s + token.length;
      SG.flushInspectorEdits(false);
    });

    $('btnPreviewCompiledCtx').addEventListener('click', () => {
      if (!SG.state.project.selectedBlockId) return;
      SG.flushActiveBlockEdits(true);
      SG.ui.lastPreviewReq = SG.state.project.selectedBlockId;
      SG.send({ type: 'preview_context', blockId: SG.state.project.selectedBlockId });
    });

    $('btnAiGenerateBlock').addEventListener('click', () => {
      if (!SG.state.project.selectedBlockId) return;
      SG.flushActiveBlockEdits(false);
      SG.send({ type: 'ai_generate_block', blockId: SG.state.project.selectedBlockId, continueFromHuman: false });
    });
    $('btnAiStopBlock').addEventListener('click', () => SG.send({ type: 'ai_cancel' }));
    $('btnCancelStreamCard').addEventListener('click', () => SG.send({ type: 'ai_cancel' }));
    $('btnAiSummaryOnly').addEventListener('click', () => {
      if (!SG.state.project.selectedBlockId) return;
      SG.flushActiveBlockEdits(false);
      SG.send({ type: 'ai_generate_summary', blockId: SG.state.project.selectedBlockId });
    });
    $('btnAiReviewBlock')?.addEventListener('click', () => {
      if (!SG.state.project.selectedBlockId) return;
      SG.flushActiveBlockEdits(false);
      if (SG.switchRightTab) SG.switchRightTab('chat');
      SG.send({ type: 'ai_review_block', blockId: SG.state.project.selectedBlockId });
    });

    document.querySelectorAll('.chip-btn[data-prompt]').forEach((btn) => {
      btn.addEventListener('click', () => {
        $('chatInput').value = btn.dataset.prompt;
        $('chatInput').focus();
      });
    });
    const sendChat = () => {
      const text = $('chatInput').value.trim();
      if (!text || SG.state.aiBusy) return;
      $('chatInput').value = '';
      SG.send({ type: 'ai_chat', message: text, autoApply: $('chkAutoApplyAi').checked });
    };
    $('btnSendChat').addEventListener('click', sendChat);
    $('btnStopChat').addEventListener('click', () => SG.send({ type: 'ai_cancel' }));
    $('chatInput').addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter' && (ev.ctrlKey || !ev.shiftKey)) {
        ev.preventDefault();
        sendChat();
      }
    });
    $('btnClearChat').addEventListener('click', () => SG.send({ type: 'clear_chat' }));

    $('btnModalClose').addEventListener('click', SG.closeModal);
    $('modalBackdrop').addEventListener('mousedown', (ev) => {
      if (ev.target === $('modalBackdrop')) SG.closeModal();
    });

    window.addEventListener('keydown', (ev) => {
      const k = (ev.key || '').toLowerCase();
      const inEditable = ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'TEXTAREA' || ev.target.isContentEditable);

      if (ev.ctrlKey && !ev.shiftKey && k === 's') {
        ev.preventDefault();
        SG.flushActiveBlockEdits();
        SG.send({ type: 'save_workspace' });
      } else if (ev.ctrlKey && !ev.shiftKey && k === 'o') {
        ev.preventDefault();
        SG.flushActiveBlockEdits();
        SG.send({ type: 'open_workspace' });
      } else if (ev.ctrlKey && ev.shiftKey && k === 'f') {
        ev.preventDefault();
        SG.flushActiveBlockEdits();
        SG.openGlobalSearchModal();
      } else if (ev.ctrlKey && !ev.shiftKey && k === 'z' && (!inEditable || ev.altKey)) {
        ev.preventDefault();
        SG.flushActiveBlockEdits();
        SG.send({ type: 'undo' });
      } else if (ev.ctrlKey && ((k === 'y' && !ev.shiftKey) || (k === 'z' && ev.shiftKey)) && (!inEditable || ev.altKey)) {
        ev.preventDefault();
        SG.flushActiveBlockEdits();
        SG.send({ type: 'redo' });
      } else if (ev.key === 'Escape') {
        if (!$('modalBackdrop').classList.contains('hidden')) {
          SG.closeModal();
        } else if (!$('selRewriteBar').classList.contains('hidden')) {
          SG.hideSelectionRewriteBar();
        } else if (!$('wrSelRewriteBar')?.classList.contains('hidden')) {
          SG.hideWriterSelectionBar();
        } else if (SG.ui.selectedEdgeId) {
          SG.ui.selectedEdgeId = '';
          SG.hideEdgeEditorBar();
          SG.renderActiveCanvasOnly();
        }
      }
    });

    SG.setupCanvasPanZoom('story', 'storyViewport');
    SG.setupCanvasPanZoom('characters', 'charViewport');
    SG.setupCanvasPanZoom('locations', 'locViewport');
    SG.initWriterBindings();
    if (typeof SG.initSettingsBindings === 'function') SG.initSettingsBindings();

    SG.send({ type: 'init' });
  }

  document.addEventListener('DOMContentLoaded', init);
})();
