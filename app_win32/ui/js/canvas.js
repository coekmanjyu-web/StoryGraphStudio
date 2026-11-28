(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;
  const esc = SG.esc;

  let lastZoomTier = 'mid';

  SG.getStoryCardSize = (blk, zoom) => {
    if (zoom < 0.75) return { w: 284, h: 64 };
    if (zoom >= 1.3) return { w: 284, h: 256 };
    return { w: 284, h: 162 };
  };

  SG.getNodeAnchor = (domain, src, dst, zoom) => {
    if (domain === 'story_line') {
      const s = SG.getStoryCardSize(src, zoom);
      const d = SG.getStoryCardSize(dst, zoom);
      return { sx: src.x + s.w, sy: src.y + s.h * 0.5, tx: dst.x, ty: dst.y + d.h * 0.5 };
    }
    if (domain === 'character_rel') {
      return { sx: src.x + 236, sy: src.y + 54, tx: dst.x, ty: dst.y + 54 };
    }
    return { sx: src.mapX, sy: src.mapY, tx: dst.mapX, ty: dst.mapY };
  };

  SG.updateWorldTransform = (tabKey) => {
    const vp = SG.viewports[tabKey];
    const worldId = tabKey === 'story' ? 'storyWorld' : (tabKey === 'characters' ? 'charWorld' : 'locWorld');
    const zoomId = tabKey === 'story' ? 'storyZoomText' : (tabKey === 'characters' ? 'charZoomText' : 'locZoomText');
    $(worldId).style.transform = `translate(${vp.panX}px, ${vp.panY}px) scale(${vp.zoom})`;
    $(zoomId).textContent = `${Math.round(vp.zoom * 100)}%`;

    if (tabKey === 'story') {
      const hint = $('semanticZoomHint');
      if (vp.zoom < 0.75) hint.textContent = '语义缩放 (<75%)：精简标题卡片层';
      else if (vp.zoom >= 1.3) hint.textContent = '语义缩放 (≥130%)：已自动展开 Prompt、正文与关联细节';
      else hint.textContent = '语义缩放 (75%~129%)：剧情简述与关联标签层（放大 ≥130% 展开细节）';
    }
  };

  SG.screenToWorld = (tabKey, clientX, clientY) => {
    const vpEl = $(tabKey === 'story' ? 'storyViewport' : (tabKey === 'characters' ? 'charViewport' : 'locViewport'));
    const rect = vpEl.getBoundingClientRect();
    const vp = SG.viewports[tabKey];
    return {
      x: (clientX - rect.left - vp.panX) / vp.zoom,
      y: (clientY - rect.top - vp.panY) / vp.zoom,
    };
  };

  SG.zoomTier = (z) => {
    if (z < 0.75) return 'low';
    if (z >= 1.3) return 'high';
    return 'mid';
  };

  SG.renderOutlineTree = () => {
    const st = SG.state;
    const container = $('outlineTree');
    const childrenByParent = new Map();
    for (const b of st.blocks) {
      const p = b.parentId || '';
      if (!childrenByParent.has(p)) childrenByParent.set(p, []);
      childrenByParent.get(p).push(b);
    }
    for (const arr of childrenByParent.values()) {
      arr.sort((a, b) => (a.orderIndex - b.orderIndex) || (a.timelineOrder - b.timelineOrder) || a.id.localeCompare(b.id));
    }

    const html = [];
    const visited = new Set();
    const walk = (parentId, depth) => {
      const list = childrenByParent.get(parentId) || [];
      for (const b of list) {
        if (visited.has(b.id)) continue;
        visited.add(b.id);
        const sel = st.project.selectedBlockId === b.id ? 'selected' : '';
        const auth = SG.getAuthoringBadgeInfo(b);
        html.push(`
          <div class="tree-row ${sel}" data-bid="${esc(b.id)}" style="padding-left:${8 + depth * 14}px">
            <span class="tree-dot" style="background:${esc(b.accentColor || '#6366F1')}"></span>
            <span class="tree-title" title="${esc(b.title)}">${esc(b.title)}</span>
            ${auth.kind !== 'empty' ? `<span class="tree-auth-tag ${auth.cls}">${auth.text}</span>` : ''}
            <button class="tree-add-btn" data-add-child="${esc(b.id)}" title="添加子块">+</button>
          </div>
        `);
        walk(b.id, depth + 1);
      }
    };
    walk('', 0);
    container.innerHTML = html.join('') || '<div class="empty-state">暂无故事块</div>';

    container.querySelectorAll('.tree-row').forEach((row) => {
      row.addEventListener('click', (e) => {
        const addBtn = e.target.closest('[data-add-child]');
        if (addBtn) {
          e.stopPropagation();
          SG.openCreateBlockModal(addBtn.dataset.addChild);
          return;
        }
        SG.jumpToBlock(row.dataset.bid);
      });
    });
  };

  SG.renderBreadcrumbs = () => {
    const crumbs = [{ id: '', title: '全部章节' }];
    const chain = [];
    let cur = SG.state.project.currentParentId || '';
    const guard = new Set();
    while (cur && SG.blockMap.has(cur) && !guard.has(cur)) {
      guard.add(cur);
      const b = SG.blockMap.get(cur);
      chain.push({ id: b.id, title: b.title });
      cur = b.parentId || '';
    }
    chain.reverse().forEach((c) => crumbs.push(c));

    const bar = $('breadcrumbBar');
    bar.innerHTML = crumbs.map((c, idx) => {
      const isLast = idx === crumbs.length - 1;
      return `
        <button class="crumb-btn ${isLast ? 'current' : ''}" data-pid="${esc(c.id)}">${esc(c.title)}</button>
        ${isLast ? '' : '<span style="color:#475569">/</span>'}
      `;
    }).join('');
    bar.querySelectorAll('.crumb-btn').forEach((btn) => {
      btn.addEventListener('click', () => {
        SG.ui.selectedEdgeId = '';
        SG.hideEdgeEditorBar();
        SG.send({ type: 'navigate_parent', parentId: btn.dataset.pid });
      });
    });
  };

  SG.selectEdgeForEdit = (edgeId) => {
    SG.ui.selectedEdgeId = edgeId;
    const edge = SG.edgeMap.get(edgeId);
    if (!edge) {
      SG.hideEdgeEditorBar();
      return;
    }
    $('edgeEditLabel').value = edge.label || '';
    $('edgeEditColor').value = edge.color || '#38BDF8';
    $('edgeEditDirected').checked = !!edge.directed;
    $('edgeEditorBar').classList.remove('hidden');
    SG.renderActiveCanvasOnly();
  };

  SG.hideEdgeEditorBar = () => {
    $('edgeEditorBar').classList.add('hidden');
  };

  SG.renderEdgesSvg = (tabKey, domain, svgEl, nodesById) => {
    const vp = SG.viewports[tabKey];
    const domainEdges = SG.state.edges.filter(
      (e) => e.domain === domain && nodesById.has(e.sourceId) && nodesById.has(e.targetId)
    );

    const defs = domainEdges.map((e) => {
      if (!e.directed) return '';
      return `
        <marker id="arr_${esc(e.id)}" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="6.5" markerHeight="6.5" orient="auto-start-reverse">
          <path d="M 0 1.5 L 9 5 L 0 8.5 z" fill="${esc(e.color || '#38BDF8')}"></path>
        </marker>
      `;
    }).join('');

    const parts = [`<defs>${defs}</defs>`];
    for (const e of domainEdges) {
      const src = nodesById.get(e.sourceId);
      const dst = nodesById.get(e.targetId);
      const a = SG.getNodeAnchor(domain, src, dst, vp.zoom);
      const c1x = a.sx + (e.c1x ?? 80);
      const c1y = a.sy + (e.c1y ?? 0);
      const c2x = a.tx + (e.c2x ?? -80);
      const c2y = a.ty + (e.c2y ?? 0);
      const d = `M ${a.sx} ${a.sy} C ${c1x} ${c1y}, ${c2x} ${c2y}, ${a.tx} ${a.ty}`;
      const isSel = SG.ui.selectedEdgeId === e.id;
      const strokeW = isSel ? 4.2 : 2.6;
      const markerAttr = e.directed ? `marker-end="url(#arr_${esc(e.id)})"` : '';
      const midX = 0.125 * a.sx + 0.375 * c1x + 0.375 * c2x + 0.125 * a.tx;
      const midY = 0.125 * a.sy + 0.375 * c1y + 0.375 * c2y + 0.125 * a.ty;

      parts.push(`
        <g data-edge-id="${esc(e.id)}">
          <path class="edge-vis" d="${d}" stroke="${esc(e.color || '#38BDF8')}" stroke-width="${strokeW}" stroke-opacity="${isSel ? 1 : 0.88}" ${markerAttr} />
          <path class="edge-hit" d="${d}" data-edge-id="${esc(e.id)}" />
          <circle cx="${midX}" cy="${midY}" r="${isSel ? 5.5 : 4}" fill="${esc(e.color || '#38BDF8')}" stroke="#0b0f18" stroke-width="1.5" style="pointer-events:none" />
          ${isSel ? `
            <line x1="${a.sx}" y1="${a.sy}" x2="${c1x}" y2="${c1y}" stroke="#94a3b8" stroke-dasharray="4 3" stroke-width="1.2" />
            <line x1="${a.tx}" y1="${a.ty}" x2="${c2x}" y2="${c2y}" stroke="#94a3b8" stroke-dasharray="4 3" stroke-width="1.2" />
            <circle class="edge-handle" data-handle="1" data-edge-id="${esc(e.id)}" cx="${c1x}" cy="${c1y}" r="6.5" fill="#fff" stroke="${esc(e.color || '#38BDF8')}" stroke-width="2.5" />
            <circle class="edge-handle" data-handle="2" data-edge-id="${esc(e.id)}" cx="${c2x}" cy="${c2y}" r="6.5" fill="#fff" stroke="${esc(e.color || '#38BDF8')}" stroke-width="2.5" />
          ` : ''}
        </g>
      `);
    }
    svgEl.innerHTML = parts.join('');

    svgEl.querySelectorAll('.edge-hit').forEach((hit) => {
      hit.addEventListener('mouseenter', (ev) => {
        const edge = SG.edgeMap.get(hit.dataset.edgeId);
        if (!edge) return;
        const prefix = domain === 'story_line' ? '故事线' : (domain === 'character_rel' ? '人物关系' : '路线');
        const tip = $('edgeHoverTooltip');
        tip.textContent = `${prefix}：${edge.label || '未命名连线'}`;
        tip.style.left = `${ev.clientX + 14}px`;
        tip.style.top = `${ev.clientY - 30}px`;
        tip.classList.remove('hidden');
      });
      hit.addEventListener('mousemove', (ev) => {
        const tip = $('edgeHoverTooltip');
        tip.style.left = `${ev.clientX + 14}px`;
        tip.style.top = `${ev.clientY - 30}px`;
      });
      hit.addEventListener('mouseleave', () => $('edgeHoverTooltip').classList.add('hidden'));
      hit.addEventListener('mousedown', (ev) => {
        ev.stopPropagation();
        SG.selectEdgeForEdit(hit.dataset.edgeId);
      });
    });

    svgEl.querySelectorAll('.edge-handle').forEach((handle) => {
      handle.addEventListener('mousedown', (ev) => {
        ev.stopPropagation();
        const edge = SG.edgeMap.get(handle.dataset.edgeId);
        if (!edge) return;
        const hIdx = handle.dataset.handle;
        const src = nodesById.get(edge.sourceId);
        const dst = nodesById.get(edge.targetId);
        const anchor = SG.getNodeAnchor(domain, src, dst, vp.zoom);
        const onMove = (mv) => {
          const w = SG.screenToWorld(tabKey, mv.clientX, mv.clientY);
          if (hIdx === '1') {
            edge.c1x = w.x - anchor.sx;
            edge.c1y = w.y - anchor.sy;
          } else {
            edge.c2x = w.x - anchor.tx;
            edge.c2y = w.y - anchor.ty;
          }
          SG.renderEdgesSvg(tabKey, domain, svgEl, nodesById);
        };
        const onUp = () => {
          window.removeEventListener('mousemove', onMove);
          window.removeEventListener('mouseup', onUp);
          SG.send({
            type: 'update_edge',
            id: edge.id,
            c1x: edge.c1x,
            c1y: edge.c1y,
            c2x: edge.c2x,
            c2y: edge.c2y,
            silent: true,
          });
        };
        window.addEventListener('mousemove', onMove);
        window.addEventListener('mouseup', onUp);
      });
    });
  };

  SG.bindNodeInteractions = ({ el, node, tabKey, domain, nodesById, svgEl, onMoved, onClickSelect, onDoubleClick }) => {
    el.addEventListener('mousedown', (ev) => {
      if (ev.target.closest('.node-port') || ev.target.closest('.child-pill')) return;
      ev.stopPropagation();
      const startClientX = ev.clientX;
      const startClientY = ev.clientY;
      const origX = domain === 'location_route' ? node.mapX : node.x;
      const origY = domain === 'location_route' ? node.mapY : node.y;
      let moved = false;

      const onMove = (mv) => {
        const dx = (mv.clientX - startClientX) / SG.viewports[tabKey].zoom;
        const dy = (mv.clientY - startClientY) / SG.viewports[tabKey].zoom;
        if (!moved && Math.hypot(mv.clientX - startClientX, mv.clientY - startClientY) > 4) {
          moved = true;
        }
        if (!moved) return;
        const nx = Math.round(origX + dx);
        const ny = Math.round(origY + dy);
        if (domain === 'location_route') {
          node.mapX = nx;
          node.mapY = ny;
          el.style.left = `${nx - (node.radius || 70)}px`;
          el.style.top = `${ny - (node.radius || 70)}px`;
          const coordText = el.querySelector('.loc-coord');
          if (coordText) coordText.textContent = `(${nx}, ${ny})`;
        } else {
          node.x = nx;
          node.y = ny;
          el.style.left = `${nx}px`;
          el.style.top = `${ny}px`;
        }
        SG.renderEdgesSvg(tabKey, domain, svgEl, nodesById);
      };

      const onUp = () => {
        window.removeEventListener('mousemove', onMove);
        window.removeEventListener('mouseup', onUp);
        if (moved) onMoved(node);
        else onClickSelect(node);
      };
      window.addEventListener('mousemove', onMove);
      window.addEventListener('mouseup', onUp);
    });

    if (onDoubleClick) {
      el.addEventListener('dblclick', (ev) => {
        ev.stopPropagation();
        onDoubleClick(node);
      });
    }

    const outPort = el.querySelector('.node-port.out');
    if (outPort) {
      outPort.addEventListener('mousedown', (ev) => {
        ev.stopPropagation();
        const anchor = SG.getNodeAnchor(domain, node, node, SG.viewports[tabKey].zoom);
        const preview = document.createElementNS('http://www.w3.org/2000/svg', 'path');
        preview.setAttribute('fill', 'none');
        preview.setAttribute('stroke', '#38BDF8');
        preview.setAttribute('stroke-width', '2.5');
        preview.setAttribute('stroke-dasharray', '6 4');
        svgEl.appendChild(preview);

        const onMove = (mv) => {
          const w = SG.screenToWorld(tabKey, mv.clientX, mv.clientY);
          const d = `M ${anchor.sx} ${anchor.sy} C ${anchor.sx + 70} ${anchor.sy}, ${w.x - 70} ${w.y}, ${w.x} ${w.y}`;
          preview.setAttribute('d', d);
        };
        const onUp = (up) => {
          window.removeEventListener('mousemove', onMove);
          window.removeEventListener('mouseup', onUp);
          preview.remove();
          const hitEl = document.elementFromPoint(up.clientX, up.clientY)?.closest('[data-node-id]');
          if (hitEl && hitEl.dataset.nodeId && hitEl.dataset.nodeId !== node.id) {
            const defLabel = domain === 'story_line' ? '剧情衔接' : (domain === 'character_rel' ? '关系连线' : '通路');
            const defColor = domain === 'story_line' ? '#38BDF8' : (domain === 'character_rel' ? '#F472B6' : '#F59E0B');
            SG.send({
              type: 'create_edge',
              domain,
              sourceId: node.id,
              targetId: hitEl.dataset.nodeId,
              label: defLabel,
              color: defColor,
              directed: domain !== 'location_route',
            });
            SG.showToast('已创建连线，可点击线段修改名称与颜色');
          }
        };
        window.addEventListener('mousemove', onMove);
        window.addEventListener('mouseup', onUp);
      });
    }
  };

  SG.renderStoryCanvas = () => {
    SG.renderBreadcrumbs();
    const st = SG.state;
    const curParent = st.project.currentParentId || '';
    const visible = st.blocks
      .filter((b) => (b.parentId || '') === curParent)
      .sort((a, b) => (a.orderIndex - b.orderIndex) || a.id.localeCompare(b.id));
    const visibleMap = new Map(visible.map((b) => [b.id, b]));
    const zoom = SG.viewports.story.zoom;
    lastZoomTier = SG.zoomTier(zoom);

    const layer = $('storyNodesLayer');
    layer.innerHTML = '';

    for (const blk of visible) {
      const card = document.createElement('div');
      card.className = `story-card ${st.project.selectedBlockId === blk.id ? 'selected' : ''}`;
      card.dataset.nodeId = blk.id;
      card.style.left = `${blk.x}px`;
      card.style.top = `${blk.y}px`;
      if (st.project.selectedBlockId === blk.id) {
        card.style.borderColor = blk.accentColor || '#6366F1';
      }

      const locName = blk.locationId && SG.locMap.has(blk.locationId) ? SG.locMap.get(blk.locationId).name : '';
      const charChips = (blk.characterIds || [])
        .map((cid) => SG.charMap.get(cid))
        .filter(Boolean)
        .map((c) => `<span class="mini-char-tag">${esc(c.name)}</span>`)
        .join('');
      const childCount = (blk.childrenIds || []).filter((id) => SG.blockMap.has(id)).length;
      const hasCand = !!(st.pendingCandidates && st.pendingCandidates[blk.id]);
      const auth = SG.getAuthoringBadgeInfo(blk);
      const effSum = SG.getEffectiveSummary(blk);
      const effCon = SG.getEffectiveContent(blk);

      let bodyHtml = '';
      if (zoom >= 0.75) {
        bodyHtml += `
          <div class="card-meta-line">
            ${auth.kind !== 'empty' ? `<span class="auth-badge ${auth.cls}">${auth.text}</span>` : ''}
            ${blk.timelineLabel ? `<span class="meta-chip" title="时间">⏱ ${esc(blk.timelineLabel)}</span>` : ''}
            ${locName ? `<span class="meta-chip" title="地点">📍 ${esc(locName)}</span>` : ''}
            ${hasCand ? '<span class="meta-chip" style="color:#6ee7b7;border-color:rgba(16,185,129,0.5)">待审候选稿</span>' : ''}
          </div>
          ${charChips ? `<div class="card-char-row">${charChips}</div>` : ''}
          <div class="card-summary">${esc(effSum || '（暂无剧情简述，可人工总结或由 AI 回写）')}</div>
        `;
      }
      if (zoom >= 1.3) {
        const contentPreview = effCon ? effCon.slice(0, 76) + (effCon.length > 76 ? '…' : '') : '（尚无正文）';
        bodyHtml += `
          <div class="card-detail-box">
            <div><strong>Prompt：</strong>${esc((blk.prompt || '点击右侧编写创作指令').slice(0, 72))}</div>
            <div class="detail-sub"><strong>正文：</strong>${esc(contentPreview)}</div>
          </div>
        `;
      }

      card.innerHTML = `
        <div class="card-accent-bar" style="background:${esc(blk.accentColor || '#6366F1')}"></div>
        <div class="card-inner">
          <div class="card-head">
            <div class="card-title" title="${esc(blk.title)}">${esc(blk.title)}</div>
            ${childCount > 0 ? `<button class="child-pill" title="双击或点击进入子块">${childCount} 子块</button>` : ''}
          </div>
          ${bodyHtml}
        </div>
        <div class="node-port in" title="连线输入端"></div>
        <div class="node-port out" title="按住拖向另一块可新建故事线"></div>
      `;

      const childBtn = card.querySelector('.child-pill');
      if (childBtn) {
        childBtn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          SG.ui.selectedEdgeId = '';
          SG.hideEdgeEditorBar();
          SG.send({ type: 'navigate_parent', parentId: blk.id });
        });
      }

      SG.bindNodeInteractions({
        el: card,
        node: blk,
        tabKey: 'story',
        domain: 'story_line',
        nodesById: visibleMap,
        svgEl: $('storyEdgeSvg'),
        onMoved: (b) => SG.send({ type: 'move_block', id: b.id, x: b.x, y: b.y }),
        onClickSelect: (b) => {
          SG.flushActiveBlockEdits();
          SG.ui.selectedEdgeId = '';
          SG.hideEdgeEditorBar();
          SG.send({ type: 'select_block', blockId: b.id });
        },
        onDoubleClick: (b) => {
          SG.flushActiveBlockEdits();
          SG.ui.selectedEdgeId = '';
          SG.hideEdgeEditorBar();
          SG.send({ type: 'navigate_parent', parentId: b.id });
        },
      });

      layer.appendChild(card);
    }

    SG.renderEdgesSvg('story', 'story_line', $('storyEdgeSvg'), visibleMap);
    SG.updateWorldTransform('story');
  };

  SG.openCreateBlockModal = (presetParentId) => {
    const st = SG.state;
    const parentId = presetParentId !== undefined ? presetParentId : (st.project.currentParentId || '');
    const siblings = st.blocks.filter((b) => (b.parentId || '') === parentId);
    const parentBlk = parentId ? SG.blockMap.get(parentId) : null;

    SG.openModal(parentBlk ? `在「${parentBlk.title}」下新建子块` : '新建故事块', `
      <div class="form-row">
        <label>块标题</label>
        <div class="title-color-row">
          <input id="mBlkTitle" type="text" placeholder="例如：第三章：雾散之时" value="新建情节块" />
          <input id="mBlkColor" type="color" value="#6366F1" />
        </div>
      </div>
      <div class="two-col">
        <div class="form-row">
          <label>时间标签</label>
          <input id="mBlkTimeLabel" type="text" placeholder="如：次日清晨 06:30" />
        </div>
        <div class="form-row">
          <label>时间排序号</label>
          <input id="mBlkTimeOrder" type="number" value="${(st.blocks.length + 1) * 10}" />
        </div>
      </div>
      <div class="form-row">
        <label>发生地点（可留空）</label>
        <select id="mBlkLoc">
          <option value="">（暂不指定地点）</option>
          ${st.locations.map((l) => `<option value="${esc(l.id)}">${esc(l.name)}</option>`).join('')}
        </select>
      </div>
      <div class="form-row">
        <label>手动放入参与人物</label>
        <div id="mBlkChars" class="char-multi-grid">
          ${st.characters.length
            ? st.characters.map((c) => `
                <label class="char-check-chip">
                  <input type="checkbox" value="${esc(c.id)}" />
                  <span>${esc(c.name)}</span>
                </label>`).join('')
            : '<span style="font-size:11px;color:var(--text-dim)">暂无人物，可在人物关系链中添加</span>'}
        </div>
      </div>
      <div class="form-row">
        <label>创作 Prompt</label>
        <textarea id="mBlkPrompt" rows="3" placeholder="写给 AI 或自己的该块剧情指令..."></textarea>
      </div>
      <div class="form-row">
        <div class="label-with-tool">
          <label>手动连接关联区块（可选，不添加则不连线）</label>
          <button id="mBtnAddDraftEdge" type="button" class="btn btn-ghost btn-xs">+ 添加连线</button>
        </div>
        <div id="mDraftEdges" class="edge-draft-list"></div>
      </div>
      <div class="modal-actions">
        <button id="mBtnCancel" type="button" class="btn btn-ghost btn-sm">取消</button>
        <button id="mBtnSubmit" type="button" class="btn btn-accent btn-sm">创建故事块</button>
      </div>
    `, (root) => {
      const draftBox = root.querySelector('#mDraftEdges');
      const addDraftRow = () => {
        if (!siblings.length) {
          SG.showToast('当前层级暂无其他块可供连接', true);
          return;
        }
        const row = document.createElement('div');
        row.className = 'edge-draft-row';
        row.innerHTML = `
          <select class="ed-dir">
            <option value="from_other">由已有块 → 本块</option>
            <option value="from_new">由本块 → 已有块</option>
          </select>
          <select class="ed-target">
            ${siblings.map((s) => `<option value="${esc(s.id)}">${esc(s.title)}</option>`).join('')}
          </select>
          <input class="ed-label" type="text" value="情节推进" placeholder="线名" />
          <input class="ed-color" type="color" value="#38BDF8" />
          <button type="button" class="icon-btn ed-del">✕</button>
        `;
        row.querySelector('.ed-del').addEventListener('click', () => row.remove());
        draftBox.appendChild(row);
      };
      root.querySelector('#mBtnAddDraftEdge').addEventListener('click', addDraftRow);
      root.querySelector('#mBtnCancel').addEventListener('click', SG.closeModal);
      root.querySelector('#mBtnSubmit').addEventListener('click', () => {
        const cids = [];
        root.querySelectorAll('#mBlkChars input:checked').forEach((c) => cids.push(c.value));
        const initialEdges = [];
        draftBox.querySelectorAll('.edge-draft-row').forEach((r) => {
          initialEdges.push({
            direction: r.querySelector('.ed-dir').value,
            targetBlockId: r.querySelector('.ed-target').value,
            label: r.querySelector('.ed-label').value || '情节推进',
            color: r.querySelector('.ed-color').value || '#38BDF8',
            directed: true,
          });
        });
        SG.send({
          type: 'create_block',
          parentId,
          title: root.querySelector('#mBlkTitle').value.trim() || '新建情节块',
          accentColor: root.querySelector('#mBlkColor').value,
          timelineLabel: root.querySelector('#mBlkTimeLabel').value.trim(),
          timelineOrder: Number(root.querySelector('#mBlkTimeOrder').value) || 0,
          locationId: root.querySelector('#mBlkLoc').value,
          characterIds: cids,
          prompt: root.querySelector('#mBlkPrompt').value,
          initialEdges,
        });
        if (parentId !== (st.project.currentParentId || '')) {
          SG.send({ type: 'navigate_parent', parentId });
        }
        SG.closeModal();
      });
    });
  };

  SG.openCreateEdgeModal = (domain) => {
    const st = SG.state;
    let items = [];
    if (domain === 'story_line') {
      const curParent = st.project.currentParentId || '';
      items = st.blocks.filter((b) => (b.parentId || '') === curParent).map((b) => ({ id: b.id, name: b.title }));
    } else if (domain === 'character_rel') {
      items = st.characters.map((c) => ({ id: c.id, name: c.name }));
    } else {
      items = st.locations.map((l) => ({ id: l.id, name: l.name }));
    }
    if (items.length < 2) {
      SG.showToast('当前视图至少需要 2 个节点才能连线', true);
      return;
    }

    const title = domain === 'story_line' ? '手动连接故事块' : (domain === 'character_rel' ? '新建人物关系链' : '新建地点路线');
    SG.openModal(title, `
      <div class="form-row">
        <label>起始节点</label>
        <select id="mEdgeSrc">${items.map((x) => `<option value="${esc(x.id)}">${esc(x.name)}</option>`).join('')}</select>
      </div>
      <div class="form-row">
        <label>目标节点</label>
        <select id="mEdgeDst">${items.map((x, idx) => `<option value="${esc(x.id)}" ${idx === 1 ? 'selected' : ''}>${esc(x.name)}</option>`).join('')}</select>
      </div>
      <div class="two-col">
        <div class="form-row">
          <label>线名（鼠标悬停显示）</label>
          <input id="mEdgeLabel" type="text" value="${domain === 'story_line' ? '主线推进' : (domain === 'character_rel' ? '同盟 / 试探' : '通行道路')}" />
        </div>
        <div class="form-row">
          <label>线条颜色</label>
          <input id="mEdgeColor" type="color" value="${domain === 'location_route' ? '#F59E0B' : '#38BDF8'}" />
        </div>
      </div>
      <label class="toggle-chip">
        <input id="mEdgeDir" type="checkbox" ${domain !== 'location_route' ? 'checked' : ''} />
        <span>显示方向箭头</span>
      </label>
      <div class="modal-actions">
        <button id="mBtnCancel" type="button" class="btn btn-ghost btn-sm">取消</button>
        <button id="mBtnSubmit" type="button" class="btn btn-accent btn-sm">创建连线</button>
      </div>
    `, (root) => {
      root.querySelector('#mBtnCancel').addEventListener('click', SG.closeModal);
      root.querySelector('#mBtnSubmit').addEventListener('click', () => {
        const src = root.querySelector('#mEdgeSrc').value;
        const dst = root.querySelector('#mEdgeDst').value;
        if (src === dst) {
          SG.showToast('起始与目标节点不能相同', true);
          return;
        }
        SG.send({
          type: 'create_edge',
          domain,
          sourceId: src,
          targetId: dst,
          label: root.querySelector('#mEdgeLabel').value.trim(),
          color: root.querySelector('#mEdgeColor').value,
          directed: root.querySelector('#mEdgeDir').checked,
        });
        SG.closeModal();
      });
    });
  };

  SG.setupCanvasPanZoom = (tabKey, vpId) => {
    const vpEl = $(vpId);
    let panning = false;
    let lx = 0;
    let ly = 0;

    vpEl.addEventListener('mousedown', (ev) => {
      if (ev.target !== vpEl && !ev.target.classList.contains('canvas-world') && ev.target.tagName !== 'svg') return;
      SG.ui.selectedEdgeId = '';
      SG.hideEdgeEditorBar();
      SG.renderActiveCanvasOnly();
      panning = true;
      lx = ev.clientX;
      ly = ev.clientY;
    });

    window.addEventListener('mousemove', (ev) => {
      if (tabKey === 'locations' && SG.ui.activeTab === 'locations') {
        const w = SG.screenToWorld('locations', ev.clientX, ev.clientY);
        $('locCursorCoord').textContent = `坐标: (${Math.round(w.x)}, ${Math.round(w.y)})`;
      }
      if (!panning) return;
      const vp = SG.viewports[tabKey];
      vp.panX += ev.clientX - lx;
      vp.panY += ev.clientY - ly;
      lx = ev.clientX;
      ly = ev.clientY;
      SG.updateWorldTransform(tabKey);
    });

    window.addEventListener('mouseup', () => { panning = false; });

    vpEl.addEventListener('wheel', (ev) => {
      ev.preventDefault();
      const vp = SG.viewports[tabKey];
      const rect = vpEl.getBoundingClientRect();
      const mx = ev.clientX - rect.left;
      const my = ev.clientY - rect.top;
      const wx = (mx - vp.panX) / vp.zoom;
      const wy = (my - vp.panY) / vp.zoom;

      const factor = ev.deltaY < 0 ? 1.12 : 0.89;
      const prevZoom = vp.zoom;
      vp.zoom = Math.max(vp.minZoom, Math.min(vp.maxZoom, vp.zoom * factor));
      vp.panX = mx - wx * vp.zoom;
      vp.panY = my - wy * vp.zoom;

      if (tabKey === 'story') {
        const newTier = SG.zoomTier(vp.zoom);
        if (newTier !== lastZoomTier) {
          SG.renderStoryCanvas();
        } else {
          SG.updateWorldTransform('story');
        }
        if ($('chkAutoFocusOnZoom').checked && ev.deltaY < 0 && vp.zoom >= 1.3 && (prevZoom < 1.3 || !SG.state.project.selectedBlockId)) {
          const curParent = SG.state.project.currentParentId || '';
          const siblings = SG.state.blocks.filter((b) => (b.parentId || '') === curParent);
          let hit = siblings.find((b) => {
            const sz = SG.getStoryCardSize(b, vp.zoom);
            return wx >= b.x - 20 && wx <= b.x + sz.w + 20 && wy >= b.y - 20 && wy <= b.y + sz.h + 20;
          });
          if (!hit && siblings.length) {
            let bestDist = Infinity;
            for (const b of siblings) {
              const sz = SG.getStoryCardSize(b, vp.zoom);
              const d = Math.hypot(wx - (b.x + sz.w * 0.5), wy - (b.y + sz.h * 0.5));
              if (d < bestDist && d < 320) {
                bestDist = d;
                hit = b;
              }
            }
          }
          if (hit) {
            SG.switchRightTab('inspector');
            if (SG.state.project.selectedBlockId !== hit.id) {
              SG.flushActiveBlockEdits();
              SG.send({ type: 'select_block', blockId: hit.id });
            }
            $('inspPrompt').scrollIntoView({ behavior: 'smooth', block: 'center' });
          }
        }
      } else {
        SG.updateWorldTransform(tabKey);
      }
    }, { passive: false });
  };

  SG.fitCanvasView = (tabKey) => {
    const vp = SG.viewports[tabKey];
    const vpEl = $(tabKey === 'story' ? 'storyViewport' : (tabKey === 'characters' ? 'charViewport' : 'locViewport'));
    const rect = vpEl.getBoundingClientRect();
    let pts = [];
    if (tabKey === 'story') {
      const curParent = SG.state.project.currentParentId || '';
      pts = SG.state.blocks.filter((b) => (b.parentId || '') === curParent).map((b) => ({ x: b.x + 142, y: b.y + 80 }));
    } else if (tabKey === 'characters') {
      pts = SG.state.characters.map((c) => ({ x: c.x + 118, y: c.y + 54 }));
    } else {
      pts = SG.state.locations.map((l) => ({ x: l.mapX, y: l.mapY }));
    }
    if (!pts.length) {
      vp.panX = 60; vp.panY = 90; vp.zoom = 1.0;
    } else {
      const minX = Math.min(...pts.map((p) => p.x)) - 180;
      const maxX = Math.max(...pts.map((p) => p.x)) + 180;
      const minY = Math.min(...pts.map((p) => p.y)) - 140;
      const maxY = Math.max(...pts.map((p) => p.y)) + 140;
      const spanW = Math.max(200, maxX - minX);
      const spanH = Math.max(200, maxY - minY);
      vp.zoom = Math.max(vp.minZoom, Math.min(1.25, Math.min(rect.width / spanW, rect.height / spanH)));
      vp.panX = (rect.width - (minX + maxX) * vp.zoom) * 0.5;
      vp.panY = (rect.height - (minY + maxY) * vp.zoom) * 0.5;
    }
    SG.renderActiveCanvasOnly();
  };

  SG.stepZoom = (tabKey, factor) => {
    const vp = SG.viewports[tabKey];
    vp.zoom = Math.max(vp.minZoom, Math.min(vp.maxZoom, vp.zoom * factor));
    SG.renderActiveCanvasOnly();
  };
})();
