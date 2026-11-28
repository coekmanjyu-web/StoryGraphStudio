(() => {
  'use strict';

  const SG = window.SG;
  const $ = SG.$;
  const esc = SG.esc;

  SG.renderCharCanvas = () => {
    const layer = $('charNodesLayer');
    layer.innerHTML = '';

    for (const c of SG.state.characters) {
      const card = document.createElement('div');
      card.className = `char-card ${SG.ui.activeCharTraceId === c.id ? 'selected' : ''}`;
      card.dataset.nodeId = c.id;
      card.style.left = `${c.x}px`;
      card.style.top = `${c.y}px`;
      card.style.borderColor = SG.ui.activeCharTraceId === c.id ? (c.accentColor || '#10B981') : '';
      card.innerHTML = `
        <div class="char-name">${esc(c.name)}</div>
        <div class="char-role" style="color:${esc(c.accentColor || '#10B981')}">${esc(c.role || '未设身份')}</div>
        <div class="char-profile">${esc(c.profile || '暂无人物设定')}</div>
        <div class="node-port in"></div>
        <div class="node-port out" title="拖向另一人物新建关系线"></div>
      `;

      SG.bindNodeInteractions({
        el: card,
        node: c,
        tabKey: 'characters',
        domain: 'character_rel',
        nodesById: SG.charMap,
        svgEl: $('charEdgeSvg'),
        onMoved: (ch) => SG.send({ type: 'move_character', id: ch.id, x: ch.x, y: ch.y }),
        onClickSelect: (ch) => {
          SG.ui.activeCharTraceId = ch.id;
          SG.renderCharCanvas();
          SG.renderCharTraceDock();
        },
        onDoubleClick: (ch) => SG.openCharacterModal(ch),
      });

      layer.appendChild(card);
    }

    SG.renderEdgesSvg('characters', 'character_rel', $('charEdgeSvg'), SG.charMap);
    SG.updateWorldTransform('characters');
    SG.renderCharTraceDock();
  };

  SG.renderCharTraceDock = () => {
    const dock = $('charTraceDock');
    const cid = SG.ui.activeCharTraceId;
    if (!cid || !SG.charMap.has(cid)) {
      dock.classList.add('hidden');
      return;
    }
    const ch = SG.charMap.get(cid);
    const hits = SG.state.blocks
      .filter((b) => (b.characterIds || []).includes(ch.id))
      .sort((a, b) => (a.timelineOrder - b.timelineOrder) || a.id.localeCompare(b.id));

    $('charTraceTitle').textContent = `人物「${ch.name}」参与的情节时间线（共 ${hits.length} 处）`;
    const listEl = $('charTraceList');
    listEl.innerHTML = hits.length
      ? hits.map((b) => `
          <div class="trace-card" data-jump-bid="${esc(b.id)}">
            <div class="trace-card-title">${esc(b.title)}</div>
            <div class="trace-card-time">${esc(b.timelineLabel || ('时间序 #' + b.timelineOrder))}</div>
            <div class="trace-card-sum">${esc(SG.getEffectiveSummary(b) || '暂无简述')}</div>
          </div>
        `).join('')
      : '<div style="color:var(--text-muted);font-size:12px;">该人物暂未关联到任何故事块，可在故事块编辑区勾选加入。</div>';

    listEl.querySelectorAll('[data-jump-bid]').forEach((el) => {
      el.addEventListener('click', () => SG.jumpToBlock(el.dataset.jumpBid));
    });
    dock.classList.remove('hidden');
  };

  SG.renderLocCanvas = () => {
    const layer = $('locNodesLayer');
    layer.innerHTML = '';

    for (const loc of SG.state.locations) {
      const r = Math.max(36, loc.radius || 70);
      const color = loc.regionColor || '#F59E0B';
      const node = document.createElement('div');
      node.className = `loc-node ${SG.ui.activeLocTraceId === loc.id ? 'selected' : ''}`;
      node.dataset.nodeId = loc.id;
      node.style.left = `${loc.mapX - r}px`;
      node.style.top = `${loc.mapY - r}px`;
      node.style.width = `${r * 2}px`;
      node.style.height = `${r * 2}px`;
      node.style.border = `2px solid ${color}`;
      node.style.background = `${color}22`;
      node.innerHTML = `
        <div class="loc-dot" style="background:${esc(color)}"></div>
        <div class="loc-name">${esc(loc.name)}</div>
        <div class="loc-coord">(${Math.round(loc.mapX)}, ${Math.round(loc.mapY)})</div>
        <div class="node-port in"></div>
        <div class="node-port out" title="拖向另一地点新建路线"></div>
      `;

      SG.bindNodeInteractions({
        el: node,
        node: loc,
        tabKey: 'locations',
        domain: 'location_route',
        nodesById: SG.locMap,
        svgEl: $('locEdgeSvg'),
        onMoved: (l) => SG.send({ type: 'move_location', id: l.id, mapX: l.mapX, mapY: l.mapY }),
        onClickSelect: (l) => {
          SG.ui.activeLocTraceId = l.id;
          SG.renderLocCanvas();
          SG.renderLocTraceDock();
        },
        onDoubleClick: (l) => SG.openLocationModal(l),
      });

      layer.appendChild(node);
    }

    SG.renderEdgesSvg('locations', 'location_route', $('locEdgeSvg'), SG.locMap);
    SG.updateWorldTransform('locations');
    SG.renderLocTraceDock();
  };

  SG.renderLocTraceDock = () => {
    const dock = $('locTraceDock');
    const lid = SG.ui.activeLocTraceId;
    if (!lid || !SG.locMap.has(lid)) {
      dock.classList.add('hidden');
      return;
    }
    const loc = SG.locMap.get(lid);
    const hits = SG.state.blocks
      .filter((b) => b.locationId === loc.id)
      .sort((a, b) => (a.timelineOrder - b.timelineOrder) || a.id.localeCompare(b.id));

    $('locTraceTitle').textContent = `地点「${loc.name}」发生的情节（共 ${hits.length} 处）`;
    const listEl = $('locTraceList');
    listEl.innerHTML = hits.length
      ? hits.map((b) => `
          <div class="trace-card" data-jump-bid="${esc(b.id)}">
            <div class="trace-card-title">${esc(b.title)}</div>
            <div class="trace-card-time">${esc(b.timelineLabel || ('时间序 #' + b.timelineOrder))}</div>
            <div class="trace-card-sum">${esc(SG.getEffectiveSummary(b) || '暂无简述')}</div>
          </div>
        `).join('')
      : '<div style="color:var(--text-muted);font-size:12px;">该地点暂无已发生的故事块。</div>';

    listEl.querySelectorAll('[data-jump-bid]').forEach((el) => {
      el.addEventListener('click', () => SG.jumpToBlock(el.dataset.jumpBid));
    });
    dock.classList.remove('hidden');
  };

  SG.getBlockHierarchyLabel = (blk) => {
    const names = [];
    let cur = blk.parentId;
    const guard = new Set();
    while (cur && SG.blockMap.has(cur) && !guard.has(cur)) {
      guard.add(cur);
      const p = SG.blockMap.get(cur);
      names.push(p.title);
      cur = p.parentId;
    }
    return names.length ? names.reverse().join(' / ') : '顶层章节';
  };

  SG.renderTimelineView = () => {
    const charSel = $('tlFilterChar');
    const locSel = $('tlFilterLoc');
    const prevChar = charSel.value;
    const prevLoc = locSel.value;

    charSel.innerHTML = '<option value="">全部人物</option>' +
      SG.state.characters.map((c) => `<option value="${esc(c.id)}">${esc(c.name)}</option>`).join('');
    locSel.innerHTML = '<option value="">全部地点</option>' +
      SG.state.locations.map((l) => `<option value="${esc(l.id)}">${esc(l.name)}</option>`).join('');

    if (prevChar && SG.charMap.has(prevChar)) charSel.value = prevChar;
    if (prevLoc && SG.locMap.has(prevLoc)) locSel.value = prevLoc;

    const fChar = charSel.value;
    const fLoc = locSel.value;
    const fMin = $('tlFilterMin').value !== '' ? Number($('tlFilterMin').value) : -Infinity;
    const fMax = $('tlFilterMax').value !== '' ? Number($('tlFilterMax').value) : Infinity;
    const q = ($('tlFilterQuery').value || '').trim().toLowerCase();

    const hits = SG.state.blocks.filter((b) => {
      if (fChar && !(b.characterIds || []).includes(fChar)) return false;
      if (fLoc && b.locationId !== fLoc) return false;
      if (b.timelineOrder < fMin || b.timelineOrder > fMax) return false;
      if (q) {
        const hay = `${b.title} ${b.timelineLabel} ${b.prompt} ${b.humanSummary} ${b.summary} ${b.humanContent} ${b.content}`.toLowerCase();
        if (!hay.includes(q)) return false;
      }
      return true;
    }).sort((a, b) => (a.timelineOrder - b.timelineOrder) || a.id.localeCompare(b.id));

    const listEl = $('timelineList');
    if (!hits.length) {
      listEl.innerHTML = '<div class="empty-state">没有符合当前筛选条件的情节块</div>';
      return;
    }

    listEl.innerHTML = hits.map((b) => {
      const locName = b.locationId && SG.locMap.has(b.locationId) ? SG.locMap.get(b.locationId).name : '';
      const chars = (b.characterIds || []).map((id) => SG.charMap.get(id)).filter(Boolean);
      const auth = SG.getAuthoringBadgeInfo(b);
      const effSum = SG.getEffectiveSummary(b);
      return `
        <div class="timeline-item" style="border-left-color:${esc(b.accentColor || '#6366F1')}">
          <div class="tl-time-col">
            <span class="tl-order-badge">序号 #${b.timelineOrder}</span>
            <span class="tl-time-str">${esc(b.timelineLabel || '未设时间')}</span>
          </div>
          <div>
            <div class="tl-title-row">
              <span class="tl-title">${esc(b.title)}</span>
              ${auth.kind !== 'empty' ? `<span class="auth-badge ${auth.cls}">${auth.text}</span>` : ''}
              <span class="tl-crumb">所属：${esc(SG.getBlockHierarchyLabel(b))}</span>
            </div>
            <div class="tl-summary">${esc(effSum || b.prompt || '暂无简述')}</div>
            <div class="tl-tags">
              ${locName ? `<span class="meta-chip">📍 ${esc(locName)}</span>` : ''}
              ${chars.map((c) => `<span class="mini-char-tag">${esc(c.name)}</span>`).join('')}
            </div>
          </div>
          <div style="display:flex;gap:6px">
            <button class="btn btn-emerald btn-sm" data-write-bid="${esc(b.id)}">✍ 撰写</button>
            <button class="btn btn-ghost btn-sm" data-jump-bid="${esc(b.id)}">定位画布</button>
          </div>
        </div>
      `;
    }).join('');

    listEl.querySelectorAll('[data-write-bid]').forEach((btn) => {
      btn.addEventListener('click', () => SG.jumpToBlock(btn.dataset.writeBid, 'writer'));
    });
    listEl.querySelectorAll('[data-jump-bid]').forEach((btn) => {
      btn.addEventListener('click', () => SG.jumpToBlock(btn.dataset.jumpBid, 'story'));
    });
  };

  SG.openCharacterModal = (existing) => {
    const isEdit = !!existing;
    SG.openModal(isEdit ? `编辑人物：${existing.name}` : '新建人物', `
      <div class="form-row">
        <label>姓名</label>
        <div class="title-color-row">
          <input id="mCharName" type="text" value="${esc(existing?.name || '')}" placeholder="人物姓名" />
          <input id="mCharColor" type="color" value="${esc(existing?.accentColor || '#10B981')}" />
        </div>
      </div>
      <div class="form-row">
        <label>定位 / 身份</label>
        <input id="mCharRole" type="text" value="${esc(existing?.role || '')}" placeholder="如：主角 / 幕后黑手 / 导师" />
      </div>
      <div class="form-row">
        <label>外貌、性格、动机与秘密</label>
        <textarea id="mCharProfile" rows="4" placeholder="人物核心设定...">${esc(existing?.profile || '')}</textarea>
      </div>
      <div class="modal-actions">
        ${isEdit ? '<button id="mBtnDelete" type="button" class="btn btn-danger-soft btn-sm">删除人物</button>' : ''}
        <button id="mBtnCancel" type="button" class="btn btn-ghost btn-sm">取消</button>
        <button id="mBtnSubmit" type="button" class="btn btn-accent btn-sm">${isEdit ? '保存修改' : '创建人物'}</button>
      </div>
    `, (root) => {
      root.querySelector('#mBtnCancel').addEventListener('click', SG.closeModal);
      if (isEdit) {
        root.querySelector('#mBtnDelete').addEventListener('click', () => {
          SG.send({ type: 'delete_character', id: existing.id });
          if (SG.ui.activeCharTraceId === existing.id) SG.ui.activeCharTraceId = '';
          SG.closeModal();
        });
      }
      root.querySelector('#mBtnSubmit').addEventListener('click', () => {
        const name = root.querySelector('#mCharName').value.trim();
        if (!name) {
          SG.showToast('人物姓名不能为空', true);
          return;
        }
        SG.send({
          type: isEdit ? 'update_character' : 'create_character',
          ...(isEdit ? { id: existing.id } : {}),
          name,
          role: root.querySelector('#mCharRole').value.trim(),
          profile: root.querySelector('#mCharProfile').value,
          accentColor: root.querySelector('#mCharColor').value,
        });
        SG.closeModal();
      });
    });
  };

  SG.openCharacterQuickModal = (charId) => {
    const ch = SG.charMap.get(charId);
    if (!ch) return;
    const hits = SG.state.blocks
      .filter((b) => (b.characterIds || []).includes(ch.id))
      .sort((a, b) => a.timelineOrder - b.timelineOrder);
    const rels = SG.state.edges.filter((e) => e.domain === 'character_rel' && (e.sourceId === ch.id || e.targetId === ch.id));

    SG.openModal(`人物详情：${ch.name}`, `
      <div style="display:flex;align-items:center;gap:8px">
        <span class="tree-dot" style="width:10px;height:10px;background:${esc(ch.accentColor)}"></span>
        <strong>${esc(ch.name)}</strong>
        <span style="color:var(--text-muted)">${esc(ch.role)}</span>
      </div>
      <div class="code-preview" style="max-height:110px">${esc(ch.profile || '暂无详细设定')}</div>
      <div class="form-row">
        <label>人物关系链（${rels.length} 条）</label>
        <div style="font-size:12px;color:#cbd5e1">
          ${rels.map((r) => {
            const otherId = r.sourceId === ch.id ? r.targetId : r.sourceId;
            const other = SG.charMap.get(otherId);
            return `<div>• ${other ? esc(other.name) : esc(otherId)}：${esc(r.label)}</div>`;
          }).join('') || '暂无关系连线'}
        </div>
      </div>
      <div class="form-row">
        <label>参与的情节块（${hits.length} 处，按时间线排列）</label>
        <div class="git-list">
          ${hits.map((b) => `
            <div class="git-commit-row" style="cursor:pointer;justify-content:space-between" data-jump="${esc(b.id)}">
              <span>${esc(b.title)} <span style="color:var(--amber)">[${esc(b.timelineLabel || ('#' + b.timelineOrder))}]</span></span>
              <span class="link-btn">跳转定位</span>
            </div>
          `).join('') || '<span style="color:var(--text-dim);font-size:12px">暂无关联情节</span>'}
        </div>
      </div>
      <div class="modal-actions">
        <button id="mBtnGoCharView" type="button" class="btn btn-ghost btn-sm">前往关系链画布</button>
        <button id="mBtnClose" type="button" class="btn btn-accent btn-sm">关闭</button>
      </div>
    `, (root) => {
      root.querySelectorAll('[data-jump]').forEach((el) => {
        el.addEventListener('click', () => {
          SG.closeModal();
          SG.jumpToBlock(el.dataset.jump);
        });
      });
      root.querySelector('#mBtnGoCharView').addEventListener('click', () => {
        SG.closeModal();
        SG.ui.activeCharTraceId = ch.id;
        SG.switchMainTab('characters');
      });
      root.querySelector('#mBtnClose').addEventListener('click', SG.closeModal);
    });
  };

  SG.openLocationModal = (existing) => {
    const isEdit = !!existing;
    SG.openModal(isEdit ? `编辑地点：${existing.name}` : '新建地点', `
      <div class="form-row">
        <label>地点名称</label>
        <div class="title-color-row">
          <input id="mLocName" type="text" value="${esc(existing?.name || '')}" placeholder="例如：白岩灯塔" />
          <input id="mLocColor" type="color" value="${esc(existing?.regionColor || '#F59E0B')}" />
        </div>
      </div>
      <div style="display:grid;grid-template-columns:1fr 1fr 1fr;gap:8px">
        <div class="form-row">
          <label>版图 X 坐标</label>
          <input id="mLocX" type="number" value="${Math.round(existing?.mapX ?? 260)}" />
        </div>
        <div class="form-row">
          <label>版图 Y 坐标</label>
          <input id="mLocY" type="number" value="${Math.round(existing?.mapY ?? 220)}" />
        </div>
        <div class="form-row">
          <label>区域半径</label>
          <input id="mLocR" type="number" min="30" max="260" value="${Math.round(existing?.radius ?? 72)}" />
        </div>
      </div>
      <div class="form-row">
        <label>地理特征、势力与氛围描述</label>
        <textarea id="mLocDesc" rows="4" placeholder="描述这里的地形、气候与核心设施...">${esc(existing?.description || '')}</textarea>
      </div>
      <div class="modal-actions">
        ${isEdit ? '<button id="mBtnDelete" type="button" class="btn btn-danger-soft btn-sm">删除地点</button>' : ''}
        <button id="mBtnCancel" type="button" class="btn btn-ghost btn-sm">取消</button>
        <button id="mBtnSubmit" type="button" class="btn btn-accent btn-sm">${isEdit ? '保存修改' : '创建地点'}</button>
      </div>
    `, (root) => {
      root.querySelector('#mBtnCancel').addEventListener('click', SG.closeModal);
      if (isEdit) {
        root.querySelector('#mBtnDelete').addEventListener('click', () => {
          SG.send({ type: 'delete_location', id: existing.id });
          if (SG.ui.activeLocTraceId === existing.id) SG.ui.activeLocTraceId = '';
          SG.closeModal();
        });
      }
      root.querySelector('#mBtnSubmit').addEventListener('click', () => {
        const name = root.querySelector('#mLocName').value.trim();
        if (!name) {
          SG.showToast('地点名称不能为空', true);
          return;
        }
        SG.send({
          type: isEdit ? 'update_location' : 'create_location',
          ...(isEdit ? { id: existing.id } : {}),
          name,
          mapX: Number(root.querySelector('#mLocX').value) || 0,
          mapY: Number(root.querySelector('#mLocY').value) || 0,
          radius: Number(root.querySelector('#mLocR').value) || 70,
          regionColor: root.querySelector('#mLocColor').value,
          description: root.querySelector('#mLocDesc').value,
        });
        SG.closeModal();
      });
    });
  };
})();
