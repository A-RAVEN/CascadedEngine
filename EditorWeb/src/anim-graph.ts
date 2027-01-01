// ANIM-03 US4：只读动画自动分层拓扑视图（纯 TypeScript + SVG，无第三方依赖）。
// C# 代码是唯一真相源：本页只通过现有 WebSocket 通道发送只读命令 anim-inspect（format=json）
// 拉取快照并渲染；严格只读 —— 零节点拖拽编辑、零坐标落盘（不使用 localStorage/文件/网络 POST）、零撤销栈。

interface AnimNode {
  key: string;
  name: string;
  terminal: boolean;
  active: boolean;
  progress: number;
}

interface AnimEdge {
  from: string;
  fromName: string;
  to: string;
  toName: string;
  condition: string;
  priority: number;
  blendSeconds: number;
  kind: string;
  active: boolean;
  exitNormalizedTime: number;
}

interface AnimTransitionRecord {
  from: string;
  fromName: string;
  to: string;
  toName: string;
  condition: string;
  kind: string;
  time: number;
}

interface AnimMontageSlot {
  slot: string;
  montage: string;
  section: string;
  active: boolean;
  blendingOut: boolean;
  weight: number;
  time: number;
  duration: number;
  progress: number;
  blendOutRemaining: number;
  activeNotifyStates: number;
}

interface AnimLayer {
  name: string;
  weight: number;
}

interface AnimInertializer {
  active: boolean;
  duration: number;
  remaining: number;
  progress: number;
}

interface AnimSnapshot {
  entityId: string;
  machineName: string;
  initialState: string;
  currentState: string;
  currentStateName: string;
  currentProgress: number;
  time: number;
  lastFromState: string;
  lastToState: string;
  lastConditionExpr: string;
  lastTransitionTime: number;
  nodes: AnimNode[];
  edges: AnimEdge[];
  recentTransitions: AnimTransitionRecord[];
  montageSlots: AnimMontageSlot[];
  layers: AnimLayer[];
  inertializer: AnimInertializer;
  warnings: string[];
}

interface LayoutNode {
  key: string;
  label: string;
  x: number;
  y: number;
  w: number;
  h: number;
  terminal: boolean;
  any: boolean;
}

const SVG_NS = 'http://www.w3.org/2000/svg';
const NODE_W = 164;
const NODE_H = 50;
const COL_GAP = 96;
const ROW_GAP = 28;
const MARGIN = 40;

function must<T extends Element>(selector: string): T {
  const element = document.querySelector<T>(selector);
  if (element === null) {
    throw new Error(`页面缺少元素：${selector}`);
  }
  return element;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function svgEl<K extends keyof SVGElementTagNameMap>(tag: K): SVGElementTagNameMap[K] {
  return document.createElementNS(SVG_NS, tag);
}

function shorten(text: string, maxLength: number): string {
  const single = text.replace(/\s+/g, ' ').trim();
  return single.length > maxLength ? `${single.slice(0, maxLength - 1)}…` : single;
}

const svgRoot = must<SVGSVGElement>('#anim-svg');
const canvas = must<HTMLDivElement>('#anim-canvas');
const statusEl = must<HTMLSpanElement>('#anim-status');
const entitySelect = must<HTMLSelectElement>('#anim-entity');
const detailsEl = must<HTMLDivElement>('#anim-details');
const resetViewButton = must<HTMLButtonElement>('#anim-reset-view');
const backAssetsButton = must<HTMLButtonElement>('#anim-back-assets');

let socket: WebSocket | null = null;
let nextRequestId = 1;
let pendingRequestId: number | null = null;
let pendingModeRequestId: number | null = null;
let pollTimer: number | null = null;
let reconnectTimer: number | null = null;
let snapshots = new Map<string, AnimSnapshot>();
let currentEntityId = '';
let renderedEntityId = '';
let currentSignature = '';
let renderedSignature = '';

let viewportGroup: SVGGElement | null = null;
let edgeEls: Array<{ el: SVGGElement; index: number }> = [];
let nodeEls = new Map<string, { el: SVGGElement; w: number; fill: SVGRectElement }>();
let layoutNodes = new Map<string, LayoutNode>();
let layoutBounds = { minX: 0, minY: 0, maxX: 1, maxY: 1 };
const view = { x: 0, y: 0, scale: 1 };

function setStatus(text: string, className: string): void {
  statusEl.textContent = text;
  statusEl.className = className;
}

function updateViewTransform(): void {
  viewportGroup?.setAttribute('transform', `translate(${view.x.toFixed(2)} ${view.y.toFixed(2)}) scale(${view.scale.toFixed(4)})`);
}

function fitViewToLayout(): void {
  const cw = canvas.clientWidth;
  const ch = canvas.clientHeight;
  const w = Math.max(1, layoutBounds.maxX - layoutBounds.minX + MARGIN * 2);
  const h = Math.max(1, layoutBounds.maxY - layoutBounds.minY + MARGIN * 2);
  if (cw <= 0 || ch <= 0) {
    view.x = 0;
    view.y = 0;
    view.scale = 1;
    updateViewTransform();
    return;
  }
  const scale = Math.min(1.25, Math.max(0.2, Math.min((cw - 24) / w, (ch - 24) / h)));
  view.scale = scale;
  view.x = (cw - w * scale) / 2 - (layoutBounds.minX - MARGIN) * scale;
  view.y = (ch - h * scale) / 2 - (layoutBounds.minY - MARGIN) * scale;
  updateViewTransform();
}

function buildLayout(snapshot: AnimSnapshot): Map<string, LayoutNode> {
  const nodes = snapshot.nodes ?? [];
  const edges = snapshot.edges ?? [];
  const depth = new Map<string, number>();
  if (snapshot.initialState) depth.set(snapshot.initialState, 0);

  // 拓扑深度分层：沿显式转换做有界最长路径松弛（循环图按节点数封顶，保持确定性）。
  const maxIter = Math.max(1, nodes.length * 2 + 2);
  for (let iter = 0; iter < maxIter; ++iter) {
    let changed = false;
    for (const edge of edges) {
      if (!edge || edge.kind === 'any' || edge.from === '*' || edge.from === edge.to) continue;
      const fromDepth = depth.get(edge.from);
      if (fromDepth === undefined) continue;
      const candidate = fromDepth + 1;
      if (candidate > nodes.length) continue;
      const toDepth = depth.get(edge.to);
      if (toDepth === undefined || toDepth < candidate) {
        depth.set(edge.to, candidate);
        changed = true;
      }
    }
    if (!changed) break;
  }

  let maxDepth = 0;
  for (const value of depth.values()) {
    if (value > maxDepth) maxDepth = value;
  }
  for (const node of nodes) {
    if (node && !depth.has(node.key)) depth.set(node.key, maxDepth + 1);
  }
  let rightDepth = maxDepth;
  for (const node of nodes) {
    const d = depth.get(node.key) ?? 0;
    if (d > rightDepth) rightDepth = d;
  }

  const anyExists = edges.some((edge) => !!edge && (edge.kind === 'any' || edge.from === '*'));
  const colOffset = anyExists ? 1 : 0;
  const columns = new Map<number, LayoutNode[]>();
  const addColumn = (column: number, item: LayoutNode): void => {
    const list = columns.get(column);
    if (list) list.push(item);
    else columns.set(column, [item]);
  };

  if (anyExists) {
    addColumn(0, { key: '__any__', label: 'Any', x: 0, y: 0, w: NODE_W, h: NODE_H, terminal: false, any: true });
  }
  for (const node of nodes) {
    if (!node) continue;
    const column = (depth.get(node.key) ?? rightDepth) + colOffset;
    addColumn(column, {
      key: node.key,
      label: node.name || node.key,
      x: 0,
      y: 0,
      w: NODE_W,
      h: NODE_H,
      terminal: !!node.terminal,
      any: false,
    });
  }

  const result = new Map<string, LayoutNode>();
  const colKeys = Array.from(columns.keys()).sort((a, b) => a - b);
  colKeys.forEach((colKey, colIndex) => {
    const items = columns.get(colKey) ?? [];
    items.forEach((item, rowIndex) => {
      item.x = MARGIN + colIndex * (NODE_W + COL_GAP);
      item.y = MARGIN + rowIndex * (NODE_H + ROW_GAP);
      result.set(item.key, item);
    });
  });
  return result;
}

function clearSvg(): void {
  while (svgRoot.firstChild !== null) svgRoot.removeChild(svgRoot.firstChild);
  viewportGroup = null;
  edgeEls = [];
  nodeEls = new Map();
  layoutNodes = new Map();
}

function rebuildTopology(snapshot: AnimSnapshot): void {
  clearSvg();
  const defs = svgEl('defs');
  const makeMarker = (id: string, fill: string): void => {
    const marker = svgEl('marker');
    marker.setAttribute('id', id);
    marker.setAttribute('viewBox', '0 0 10 10');
    marker.setAttribute('refX', '9');
    marker.setAttribute('refY', '5');
    marker.setAttribute('markerWidth', '6');
    marker.setAttribute('markerHeight', '6');
    marker.setAttribute('orient', 'auto-start-reverse');
    const arrowPath = svgEl('path');
    arrowPath.setAttribute('d', 'M 0 0 L 10 5 L 0 10 z');
    arrowPath.setAttribute('fill', fill);
    marker.appendChild(arrowPath);
    defs.appendChild(marker);
  };
  makeMarker('arrow', '#5b6270');
  makeMarker('arrow-active', '#7fc0ff');
  svgRoot.appendChild(defs);

  viewportGroup = svgEl('g');
  svgRoot.appendChild(viewportGroup);

  layoutNodes = buildLayout(snapshot);
  let minX = Number.POSITIVE_INFINITY;
  let minY = Number.POSITIVE_INFINITY;
  let maxX = Number.NEGATIVE_INFINITY;
  let maxY = Number.NEGATIVE_INFINITY;
  for (const node of layoutNodes.values()) {
    minX = Math.min(minX, node.x);
    minY = Math.min(minY, node.y);
    maxX = Math.max(maxX, node.x + node.w);
    maxY = Math.max(maxY, node.y + node.h);
  }
  layoutBounds = Number.isFinite(minX)
    ? { minX, minY, maxX, maxY }
    : { minX: 0, minY: 0, maxX: NODE_W, maxY: NODE_H };

  const edgeLayer = svgEl('g');
  const nodeLayer = svgEl('g');
  viewportGroup.appendChild(edgeLayer);
  viewportGroup.appendChild(nodeLayer);

  const edges = snapshot.edges ?? [];
  for (let i = 0; i < edges.length; ++i) {
    const edge = edges[i];
    if (!edge) continue;
    const isAny = edge.kind === 'any' || edge.from === '*';
    const src = isAny ? layoutNodes.get('__any__') : layoutNodes.get(edge.from);
    const dst = layoutNodes.get(edge.to);
    if (!src || !dst) continue;

    const sx = src.x + src.w;
    const sy = src.y + src.h / 2;
    const tx = dst.x;
    const ty = dst.y + dst.h / 2;
    let pathData: string;
    let labelX: number;
    let labelY: number;
    if (src.key === dst.key) {
      const loopX = sx + 48;
      pathData = `M ${sx} ${sy - 10} C ${loopX} ${sy - 42}, ${loopX} ${sy + 42}, ${sx} ${sy + 10}`;
      labelX = loopX + 4;
      labelY = sy - 26;
    } else if (tx >= sx) {
      const bulge = Math.max(40, (tx - sx) * 0.5);
      pathData = `M ${sx} ${sy} C ${sx + bulge} ${sy}, ${tx - bulge} ${ty}, ${tx} ${ty}`;
      labelX = (sx + tx) / 2;
      labelY = (sy + ty) / 2 - 7;
    } else {
      const bottom = Math.max(src.y + src.h, dst.y + dst.h) + 56;
      pathData = `M ${sx} ${sy + 8} C ${sx + 56} ${bottom}, ${tx - 56} ${bottom}, ${tx} ${ty + 6}`;
      labelX = (sx + tx) / 2;
      labelY = bottom - 8;
    }

    const group = svgEl('g');
    group.setAttribute('class', 'edge');
    const line = svgEl('path');
    line.setAttribute('class', 'line');
    line.setAttribute('d', pathData);
    group.appendChild(line);

    const label = svgEl('text');
    label.setAttribute('class', 'label');
    label.setAttribute('x', String(labelX));
    label.setAttribute('y', String(labelY));
    label.setAttribute('text-anchor', 'middle');
    label.textContent = shorten(edge.condition || edge.kind, 30);
    group.appendChild(label);

    const title = svgEl('title');
    title.textContent = `${edge.kind}: ${edge.from} → ${edge.to} : ${edge.condition}`;
    group.appendChild(title);

    edgeLayer.appendChild(group);
    edgeEls.push({ el: group, index: i });
  }

  for (const node of layoutNodes.values()) {
    const group = svgEl('g');
    group.setAttribute('class', node.terminal ? 'node terminal' : 'node');
    group.setAttribute('data-key', node.key);

    const box = svgEl('rect');
    box.setAttribute('class', 'box');
    box.setAttribute('x', String(node.x));
    box.setAttribute('y', String(node.y));
    box.setAttribute('width', String(node.w));
    box.setAttribute('height', String(node.h));
    box.setAttribute('rx', '8');
    group.appendChild(box);

    const label = svgEl('text');
    label.setAttribute('class', 'label');
    label.setAttribute('x', String(node.x + 10));
    label.setAttribute('y', String(node.y + 20));
    label.textContent = shorten(node.label, 22);
    group.appendChild(label);

    const sub = svgEl('text');
    sub.setAttribute('class', 'sub');
    sub.setAttribute('x', String(node.x + 10));
    sub.setAttribute('y', String(node.y + 33));
    sub.textContent = node.any ? 'AnyTransition' : node.key;
    group.appendChild(sub);

    const progressBg = svgEl('rect');
    progressBg.setAttribute('class', 'progress-bg');
    progressBg.setAttribute('x', String(node.x + 10));
    progressBg.setAttribute('y', String(node.y + node.h - 11));
    progressBg.setAttribute('width', String(node.w - 20));
    progressBg.setAttribute('height', '4');
    progressBg.setAttribute('rx', '2');
    group.appendChild(progressBg);

    const progressFill = svgEl('rect');
    progressFill.setAttribute('class', 'progress-fill');
    progressFill.setAttribute('x', String(node.x + 10));
    progressFill.setAttribute('y', String(node.y + node.h - 11));
    progressFill.setAttribute('width', '0');
    progressFill.setAttribute('height', '4');
    progressFill.setAttribute('rx', '2');
    group.appendChild(progressFill);

    nodeLayer.appendChild(group);
    nodeEls.set(node.key, { el: group, w: node.w - 20, fill: progressFill });
  }

  fitViewToLayout();
}

function updateHighlights(snapshot: AnimSnapshot): void {
  for (const node of snapshot.nodes ?? []) {
    if (!node) continue;
    const entry = nodeEls.get(node.key);
    if (!entry) continue;
    entry.el.classList.toggle('active', !!node.active);
    const progress = Math.max(0, Math.min(1, Number(node.progress) || 0));
    entry.fill.setAttribute('width', String(entry.w * progress));
  }
  const latestEdges = snapshot.edges ?? [];
  for (const item of edgeEls) {
    const latest = latestEdges[item.index];
    item.el.classList.toggle('active', !!(latest && latest.active));
  }
}

function renderDetails(snapshot: AnimSnapshot): void {
  detailsEl.textContent = '';
  detailsEl.className = '';
  const add = (text: string, className = ''): void => {
    const row = document.createElement('div');
    row.className = className ? `kv ${className}` : 'kv';
    row.textContent = text;
    detailsEl.appendChild(row);
  };
  add(`实体: ${snapshot.entityId}`);
  if (snapshot.machineName) add(`状态机: ${snapshot.machineName}`);
  const progressPct = `${Math.round((Number(snapshot.currentProgress) || 0) * 100)}%`;
  add(`活跃状态: ${snapshot.currentStateName || snapshot.currentState} (${progressPct})`);
  const slot = (snapshot.montageSlots ?? [])[0];
  if (slot && slot.active) {
    add(`Montage: ${slot.montage} [${slot.section}] 权重 ${slot.weight.toFixed(2)} 进度 ${Math.round(slot.progress * 100)}%`);
  } else {
    add('Montage: 空闲', 'muted');
  }
  const inertializer = snapshot.inertializer;
  if (inertializer && inertializer.active) {
    add(`Inertializer: 剩余 ${inertializer.remaining.toFixed(3)}s / ${inertializer.duration.toFixed(3)}s`);
  } else {
    add('Inertializer: 空闲', 'muted');
  }
  const layers = snapshot.layers ?? [];
  if (layers.length > 0) {
    add('层权重: ' + layers.map((layer) => `${layer.name}=${layer.weight.toFixed(2)}`).join(' | '));
  }
  const recent = snapshot.recentTransitions ?? [];
  if (recent.length > 0) {
    add('最近转换:');
    for (const record of recent.slice(0, 6)) {
      add(`  ${record.from} → ${record.to} @ ${record.time.toFixed(2)}s [${record.condition}]`, 'muted');
    }
  }
  const warnings = snapshot.warnings ?? [];
  if (warnings.length > 0) {
    add(`拓扑体检告警 (${warnings.length}):`, 'warn');
    for (const warning of warnings) add('  ! ' + warning, 'warn');
  } else {
    add('拓扑体检: 通过（无不可达 / 死胡同状态）', 'muted');
  }
}

function computeSignature(snapshot: AnimSnapshot): string {
  const nodePart = (snapshot.nodes ?? []).map((n) => `${n.key}:${n.name}:${n.terminal ? 1 : 0}`).join(',');
  const edgePart = (snapshot.edges ?? [])
    .map((e) => `${e.kind}:${e.from}>${e.to}:${e.condition}:${e.priority}:${e.exitNormalizedTime}`)
    .join(',');
  return `${snapshot.entityId}|${snapshot.machineName}|${snapshot.initialState}|${nodePart}|${edgePart}`;
}

function syncEntityOptions(ids: string[]): void {
  const existing = Array.from(entitySelect.options).map((option) => option.value);
  const same = existing.length === ids.length && existing.every((value, index) => value === ids[index]);
  if (!same) {
    entitySelect.textContent = '';
    for (const id of ids) {
      const option = document.createElement('option');
      option.value = id;
      option.textContent = id;
      entitySelect.appendChild(option);
    }
  }
  if (currentEntityId && ids.includes(currentEntityId)) {
    entitySelect.value = currentEntityId;
  } else if (ids.length > 0) {
    currentEntityId = ids[0];
    entitySelect.value = currentEntityId;
  }
}

function renderEmptyDetails(): void {
  detailsEl.textContent = '当前没有已注册的动画运行时。';
  detailsEl.className = 'muted';
}

function render(): void {
  const ids = Array.from(snapshots.keys()).sort((a, b) => a.localeCompare(b));
  syncEntityOptions(ids);
  const snapshot = currentEntityId ? snapshots.get(currentEntityId) : undefined;
  if (!snapshot) {
    clearSvg();
    renderedSignature = '';
    renderedEntityId = '';
    renderEmptyDetails();
    return;
  }
  const signature = computeSignature(snapshot);
  if (signature !== renderedSignature || currentEntityId !== renderedEntityId) {
    renderedSignature = signature;
    renderedEntityId = currentEntityId;
    rebuildTopology(snapshot);
  }
  updateHighlights(snapshot);
  renderDetails(snapshot);
}

function extractSnapshots(value: unknown): AnimSnapshot[] {
  if (!isRecord(value)) return [];
  if (Array.isArray(value.nodes)) return [value as unknown as AnimSnapshot];
  if (Array.isArray(value.entities)) {
    return (value.entities as unknown[]).filter(
      (item): item is AnimSnapshot => isRecord(item) && Array.isArray(item.nodes),
    );
  }
  return [];
}

function ingestSnapshots(list: AnimSnapshot[]): void {
  const next = new Map<string, AnimSnapshot>();
  for (const snapshot of list) {
    if (snapshot && typeof snapshot.entityId === 'string' && snapshot.entityId.length > 0) {
      next.set(snapshot.entityId, snapshot);
    }
  }
  snapshots = next;
  render();
}

function handleServerMessage(raw: string): void {
  let parsed: unknown;
  try {
    parsed = JSON.parse(raw);
  } catch {
    setStatus('无法解析服务端消息', 'error');
    return;
  }
  if (!isRecord(parsed) || parsed.type !== 'result') return;
  if (typeof parsed.requestId !== 'number') return;
  if (pendingModeRequestId !== null && parsed.requestId === pendingModeRequestId) {
    pendingModeRequestId = null;
    if (parsed.ok === true) {
      setStatus('已切回资产浏览器', 'ok');
    } else {
      let message = '未知错误';
      if (isRecord(parsed.error) && typeof parsed.error.message === 'string') {
        message = parsed.error.message;
      }
      setStatus('set-cef-mode 失败: ' + message, 'error');
    }
    return;
  }
  if (parsed.requestId !== pendingRequestId) return;
  pendingRequestId = null;
  if (parsed.ok === true) {
    const list = extractSnapshots(parsed.value);
    ingestSnapshots(list);
    setStatus(`已更新 ${new Date().toLocaleTimeString()}（${list.length} 个实体）`, 'ok');
    schedulePoll(500);
  } else {
    let message = '未知错误';
    if (isRecord(parsed.error) && typeof parsed.error.message === 'string') {
      message = parsed.error.message;
    }
    setStatus('anim-inspect 失败: ' + message, 'error');
    schedulePoll(1500);
  }
}

function schedulePoll(delayMs: number): void {
  if (pollTimer !== null) {
    window.clearTimeout(pollTimer);
    pollTimer = null;
  }
  pollTimer = window.setTimeout(() => {
    pollTimer = null;
    requestInspect();
  }, delayMs);
}

function requestInspect(): void {
  if (socket === null || socket.readyState !== WebSocket.OPEN) return;
  const requestId = nextRequestId++;
  pendingRequestId = requestId;
  socket.send(JSON.stringify({
    type: 'command',
    requestId,
    command: 'anim-inspect',
    args: { format: 'json' },
  }));
}

function requestBackToAssets(): void {
  if (socket === null || socket.readyState !== WebSocket.OPEN) {
    setStatus('未连接，无法切回资产浏览器', 'error');
    return;
  }
  const requestId = nextRequestId++;
  pendingModeRequestId = requestId;
  socket.send(JSON.stringify({
    type: 'command',
    requestId,
    command: 'set-cef-mode',
    args: { mode: 'assets' },
  }));
  setStatus('正在切回资产浏览器…', '');
}

function connect(): void {
  if (reconnectTimer !== null) {
    window.clearTimeout(reconnectTimer);
    reconnectTimer = null;
  }
  if (socket !== null) {
    try { socket.close(); } catch { /* ignore */ }
    socket = null;
  }
  const scheme = location.protocol === 'https:' ? 'wss' : 'ws';
  const url = `${scheme}://${location.host}/ws`;
  setStatus('连接中…', '');
  const ws = new WebSocket(url);
  socket = ws;
  ws.onopen = () => {
    ws.send(JSON.stringify({ type: 'hello', protocolVersion: 1 }));
    setStatus('已连接，等待快照…', 'ok');
    requestInspect();
  };
  ws.onmessage = (event: MessageEvent<string>) => {
    handleServerMessage(event.data);
  };
  ws.onerror = () => {
    setStatus('连接错误', 'error');
  };
  ws.onclose = () => {
    if (socket === ws) socket = null;
    pendingRequestId = null;
    pendingModeRequestId = null;
    if (pollTimer !== null) {
      window.clearTimeout(pollTimer);
      pollTimer = null;
    }
    setStatus('已断开，重连中…', 'error');
    reconnectTimer = window.setTimeout(() => {
      reconnectTimer = null;
      connect();
    }, 2000);
  };
}

// ---- 只读视图交互：滚轮缩放 + 拖拽平移 + 重置视图（不修改任何节点数据/不落盘） ----
canvas.addEventListener('wheel', (event: WheelEvent) => {
  event.preventDefault();
  const rect = canvas.getBoundingClientRect();
  const mx = event.clientX - rect.left;
  const my = event.clientY - rect.top;
  const factor = Math.exp(-event.deltaY * 0.0012);
  const nextScale = Math.min(3, Math.max(0.2, view.scale * factor));
  const k = nextScale / view.scale;
  view.x = mx - (mx - view.x) * k;
  view.y = my - (my - view.y) * k;
  view.scale = nextScale;
  updateViewTransform();
}, { passive: false });

let dragState: { pointerId: number; startX: number; startY: number; originX: number; originY: number } | null = null;

canvas.addEventListener('pointerdown', (event: PointerEvent) => {
  if (event.button !== 0) return;
  dragState = {
    pointerId: event.pointerId,
    startX: event.clientX,
    startY: event.clientY,
    originX: view.x,
    originY: view.y,
  };
  canvas.classList.add('dragging');
  try { canvas.setPointerCapture(event.pointerId); } catch { /* ignore */ }
});

canvas.addEventListener('pointermove', (event: PointerEvent) => {
  if (dragState === null || event.pointerId !== dragState.pointerId) return;
  view.x = dragState.originX + (event.clientX - dragState.startX);
  view.y = dragState.originY + (event.clientY - dragState.startY);
  updateViewTransform();
});

const endDrag = (event: PointerEvent): void => {
  if (dragState === null || event.pointerId !== dragState.pointerId) return;
  dragState = null;
  canvas.classList.remove('dragging');
  try { canvas.releasePointerCapture(event.pointerId); } catch { /* ignore */ }
};
canvas.addEventListener('pointerup', endDrag);
canvas.addEventListener('pointercancel', endDrag);

resetViewButton.addEventListener('click', () => {
  fitViewToLayout();
});

backAssetsButton.addEventListener('click', () => {
  requestBackToAssets();
});

entitySelect.addEventListener('change', () => {
  currentEntityId = entitySelect.value;
  render();
});

connect();
