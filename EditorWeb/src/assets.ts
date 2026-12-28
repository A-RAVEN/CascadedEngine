// Cascaded 资产浏览器（底部通栏独立 dock，editor-asset-browser 3.1；unified-content-resource-model 3.2）。
//
// 由 CEF 资产面板加载，与右侧对象检查器页面
// （index.html + main.ts）分离。按宿主能力创建项目资产。连接后拉 `list-assets`、渲染**源文件夹树**、收到
// `assets-changed` 重拉、空态与错误显示。协议类型全部来自 protocol.ts（唯一事实源是 PROTOCOL.md）。
//
// unified-content-resource-model D5 / D6：
//   * 枚举根是内容根 `CAResources`，条目 `path` **一律相对内容根**（单基准，不再按 kind 区分）；
//   * 扁平条目按 `path` 的 `/` 派生**可展开文件夹树**：目录是节点（`<details>` 可折叠）、源文件是叶子；
//   * **产物不渲染**：`shader-library` / `script` / `texture` / `mesh` 四种产物即使漏到前端也不画
//     （服务端已经按 kind 隐藏，这里再挡一次，保证树里只有源文件叶子）。
//
// asset-browser-v2（design D1 / D2 / D3 / D4）：
//   * 选中：单击 `.tree-file` → 该行 `data-selected="1"`，详情区 `#asset-details`（`data-path`）按需拉
//     `asset-details`；响应按 path 对账丢弃过期；失败显示显式文案（不永卡「加载中」）。
//   * 过滤（纯前端）：`#asset-filter` 路径子串（大小写不敏感）；命中叶子的祖先**视觉强制展开**、
//     不改折叠记忆（`explicitOpen` 记录用户手动状态）；`#asset-count` 显示「命中 X / 共 N 条」/
//     「共 N 条」/「无命中」；刷新与 assets-changed 后重放过滤串。
//   * shLib 模块（纯加法）：`shader-module` 条目按虚拟 path 前缀派生库目录；库目录默认折叠。
//   * 测试门控：URL 查询串 `?assetV2=off-selection|off-filter|off-modules` 逐特性禁用（PROTOCOL.md §5，
//     生产前端不设时全部启用）。
//
// 条目**只有 path + kind 两个字段**（2026-11-25 用户裁定）：叶子忠实渲染这两个字段（文件名 + 中文种类名，
// 完整相对路径挂在 title 上）；详情不进列表载荷，选中后才取。

import type {
  AssetChangedFields,
  AssetDetails,
  AssetEntry,
  AssetMenuItem,
  CommandMessage,
  EventMessage,
  ResultMessage,
  ServerMessage,
} from './protocol';
import {
  PROTOCOL_VERSION,
  SHADER_MODULE_KIND,
  SOURCE_OMITTED_KIND,
  readAssetV2Gate,
} from './protocol';

/** 源类型 / 标记类型的中文类型名（PROTOCOL.md 2.6、§5）；未知类型原样显示。 */
const KIND_LABELS: Record<string, string> = {
  'shader-source': '着色器源文件',
  'shader-source-missing': '着色器源文件（源文件缺失）',
  'csharp-source': 'C# 源文件',
  'source-omitted': '生成绑定源（已略去）',
  'shader-module': '着色器模块',
  file: '文件（未知扩展名）',
};

/** 产物种类：不渲染（服务端已隐藏，前端再挡一次）。依据是 kind，不是扩展名白名单。 */
const PRODUCT_KINDS: readonly string[] = ['shader-library', 'script', 'texture', 'mesh'];

/** 测试门控（仅资产页 URL 查询参数；生产前端不设 = 全部启用，PROTOCOL.md §5）。 */
const assetV2Gate = readAssetV2Gate(location.search);
const selectionDisabled = assetV2Gate === 'off-selection';
const filterDisabled = assetV2Gate === 'off-filter';
const modulesHidden = assetV2Gate === 'off-modules';

function must<T extends Element>(selector: string): T {
  const element = document.querySelector<T>(selector);
  if (element === null) {
    throw new Error(`资产浏览器页面缺少元素：${selector}`);
  }
  return element;
}

const statusEl = must<HTMLSpanElement>('#connection-status');
const refreshButton = must<HTMLButtonElement>('#refresh-assets');
const filterInput = must<HTMLInputElement>('#asset-filter');
const tree = must<HTMLDivElement>('#asset-tree');
const emptyEl = must<HTMLParagraphElement>('#asset-empty');
const errorEl = must<HTMLDivElement>('#asset-error');
const countEl = must<HTMLSpanElement>('#asset-count');
const detailsEl = must<HTMLDivElement>('#asset-details');

let socket: WebSocket | null = null;
let nextRequestId = 1;
/** 最近一次 list-assets 的 requestId：只渲染这条请求的结果，避免旧结果覆盖新列表。 */
let latestRequestId = 0;
/** 最近一次 asset-details 的 requestId：只接受这条请求的响应（按请求 + path 双重对账）。 */
let latestDetailsRequestId = 0;

/** 最近一次 list-assets 的完整条目（过滤/重渲染从它算，不重新发请求）。 */
let assets: AssetEntry[] = [];
/** 当前选中条目的 path（空串 = 没选中）。 */
let selectedPath = '';
/** 过滤串（输入框的当前值；过滤是否生效还要看门控与是否为空）。 */
let filterText = '';
/** 用户手动展开/折叠过的目录（path → open）。过滤的视觉强制展开**不写**这里（不改折叠记忆）。 */
const explicitOpen = new Map<string, boolean>();

/** 树节点：目录（带子节点）或文件叶子。`name` 是这一段的名字，`path` 是相对内容根的完整路径。 */
interface TreeNode {
  name: string;
  path: string;
  children: Map<string, TreeNode>;
  files: AssetEntry[];
}

function createNode(name: string, path: string): TreeNode {
  return { name, path, children: new Map<string, TreeNode>(), files: [] };
}

/** 扁平条目 → 树（`path` 的 `/` 段派生目录节点，最后一段是文件叶子）。 */
function buildTree(entries: AssetEntry[]): TreeNode {
  const root = createNode('', '');
  for (const entry of entries) {
    const segments = entry.path.split('/').filter((segment) => segment.length !== 0);
    if (segments.length === 0) {
      continue;
    }
    let node = root;
    for (let index = 0; index + 1 < segments.length; ++index) {
      const segment = segments[index];
      let child = node.children.get(segment);
      if (child === undefined) {
        child = createNode(segment, node.path === '' ? segment : `${node.path}/${segment}`);
        node.children.set(segment, child);
      }
      node = child;
    }
    node.files.push(entry);
  }
  return root;
}

function kindLabel(kind: string, path: string): string {
  const type = catalog.find((c) => c.typeId === labels[path]);
  if (type) return type.icon + ' ' + type.menu;
  if (kind === 'file' && /\.scene$/i.test(path)) return '场景资源';
  if (kind === 'file' && /\.obj$/i.test(path)) return 'OBJ 网格源';
  return KIND_LABELS[kind] ?? kind;
}

function isFilterActive(): boolean {
  return !filterDisabled && filterText.length !== 0;
}

/** 库目录（`<库名>.shLib`）：默认折叠（纯前端行为；展开后见模块子行）。 */
function isLibraryDirectory(path: string): boolean {
  return path.toLowerCase().endsWith('.shlib');
}

/** 可渲染条目：产物按 kind 挡住；测试门控 off-modules 时再挡住模块条目（红态构造）。 */
function visibleAssets(): AssetEntry[] {
  return assets.filter((entry) => {
    if (PRODUCT_KINDS.includes(entry.kind)) {
      return false;
    }
    return !(modulesHidden && entry.kind === SHADER_MODULE_KIND);
  });
}

/** 过滤后的条目（大小写不敏感的子串；过滤未激活时等于全部可渲染条目）。 */
function filteredAssets(total: AssetEntry[]): AssetEntry[] {
  if (!isFilterActive()) {
    return total;
  }
  const needle = filterText.toLowerCase();
  return total.filter((entry) => entry.path.toLowerCase().includes(needle));
}

/** 计数文本（design D2）：「共 N 条」/「命中 X / 共 N 条」/ 命中 0 用「无命中」。 */
function updateCount(total: number, hits: number): void {
  if (!isFilterActive()) {
    countEl.textContent = `共 ${total} 条`;
    return;
  }
  countEl.textContent = hits === 0 ? '无命中' : `命中 ${hits} / 共 ${total} 条`;
}

/** 目录节点：`<details>` 可折叠；过滤激活时命中叶子的祖先视觉强制展开（写 open，不改记忆）。 */
function renderDirectory(node: TreeNode, forceOpen: boolean): HTMLLIElement {
  const item = document.createElement('li');
  item.className = 'tree-dir';
  const details = document.createElement('details');
  // 目录节点的完整 path 挂到 details 上：oracle 的 open 读数按 path 区分同名目录（库里的 Shaders
  // 与顶层 Shaders 同名，只按文字会读错）。
  details.dataset.path = node.path;
  const remembered = explicitOpen.get(node.path);
  details.open = forceOpen || (remembered === undefined ? !isLibraryDirectory(node.path) : remembered);
  details.addEventListener('toggle', () => {
    if (forceOpen) {
      // 过滤期的展开是视觉强制的，不写折叠记忆（清空过滤后按原记忆还原）。
      return;
    }
    explicitOpen.set(node.path, details.open);
  });
  const summary = document.createElement('summary');
  summary.textContent = node.name;
  summary.title = node.path;
  details.appendChild(summary);
  const list = document.createElement('ul');
  for (const child of Array.from(node.children.values()).sort((left, right) =>
    left.name.localeCompare(right.name, 'zh-Hans-CN'),
  )) {
    list.appendChild(renderDirectory(child, forceOpen));
  }
  for (const entry of node.files.slice().sort((left, right) => left.path.localeCompare(right.path, 'zh-Hans-CN'))) {
    list.appendChild(renderFile(entry));
  }
  details.appendChild(list);
  item.appendChild(details);
  return item;
}

function renderFile(entry: AssetEntry, fullPath = false): HTMLLIElement {
  const item = document.createElement('li');
  item.className = 'tree-file';
  item.title = entry.path;
  // DOM 契约（design D4）：每个条目行带 data-path / data-kind；选中行 data-selected="1"。
  item.dataset.path = entry.path;
  item.dataset.kind = entry.kind;
  if (entry.path === selectedPath) {
    item.dataset.selected = '1';
  }
  const name = document.createElement('span');
  name.className = 'file-name';
  const segments = entry.path.split('/');
  name.textContent = fullPath ? entry.path : segments[segments.length - 1];
  const kind = document.createElement('span');
  kind.className = 'file-kind';
  const type = catalog.find((c) => c.typeId === labels[entry.path]);
  if (type) {
    item.classList.add('declared');
    kind.title = type.icon + ' ' + type.menu;
  }
  kind.textContent = kindLabel(entry.kind, entry.path);
  item.appendChild(name);
  item.appendChild(kind);
  return item;
}

function renderTree(): void {
  const total = visibleAssets();
  const shown = filteredAssets(total);
  tree.replaceChildren();
  errorEl.hidden = true;
  updateCount(total.length, shown.length);
  if (total.length === 0) {
    // 空内容根是合法空态（ok=true + 空数组），不显示成错误。
    tree.hidden = true;
    emptyEl.hidden = false;
    emptyEl.textContent = '内容根 CAResources 下没有源文件（空根是合法空态，不是错误）。';
    return;
  }
  if (shown.length === 0) {
    // 过滤命中 0 用专用文案（design D2：不复用空根文案）。
    tree.hidden = true;
    emptyEl.hidden = false;
    emptyEl.textContent = '无命中';
    return;
  }
  // `source-omitted` 的 path 是**取回目录**（相对工程根），不是内容根里的文件：顶层一行显示完整路径，
  // 不按 `/` 拆成目录树（拆开会造出一串虚假目录）。
  const omitted = shown.filter((entry) => entry.kind === SOURCE_OMITTED_KIND);
  const treeEntries = shown.filter((entry) => entry.kind !== SOURCE_OMITTED_KIND);
  const root = buildTree(treeEntries);
  const forceOpen = isFilterActive();
  const list = document.createElement('ul');
  list.className = 'tree-root';
  for (const child of Array.from(root.children.values()).sort((left, right) =>
    left.name.localeCompare(right.name, 'zh-Hans-CN'),
  )) {
    list.appendChild(renderDirectory(child, forceOpen));
  }
  for (const entry of root.files.slice().sort((left, right) => left.path.localeCompare(right.path, 'zh-Hans-CN'))) {
    list.appendChild(renderFile(entry));
  }
  for (const entry of omitted) {
    list.appendChild(renderFile(entry, true));
  }
  tree.appendChild(list);
  emptyEl.hidden = true;
  tree.hidden = false;
}

/** 列表刷新：保留仍然存在的选中，路径不在了就清空选中与详情（design D1）。 */
function renderAssets(nextAssets: AssetEntry[]): void {
  assets = nextAssets;
  requestCatalog();
  const total = visibleAssets();
  if (selectedPath !== '' && !total.some((entry) => entry.path === selectedPath)) {
    clearSelection();
  }
  renderTree();
  tree.querySelector('[data-selected="1"]')?.scrollIntoView({ block: 'nearest' });
}

function renderAssetError(code: string, message: string): void {
  tree.replaceChildren();
  tree.hidden = true;
  emptyEl.hidden = true;
  countEl.textContent = '内容根不可用';
  errorEl.hidden = false;
  errorEl.textContent = `内容根不可用：${code} ${message}`;
}

function setStatus(text: string, className: string): void {
  statusEl.textContent = text;
  statusEl.className = className;
}

function requestAssets(): void {
  if (socket === null || socket.readyState !== WebSocket.OPEN) {
    return;
  }
  const requestId = nextRequestId++;
  latestRequestId = requestId;
  // 非对象作用域命令：不带 objectId（PROTOCOL.md 2.3）。
  const message: CommandMessage = { type: 'command', requestId, command: 'list-assets' };
  socket.send(JSON.stringify(message));
}

function clearSelection(): void {
  if (selectedPath) selectionSerial++;
  selectRequest = 0;
  selectedPath = '';
  latestDetailsRequestId = 0;
  detailsEl.removeAttribute('data-path');
  detailsEl.dataset.state = 'empty';
  detailsEl.textContent = '未选中条目。';
}

function updateSelectionDom(): void {
  for (const row of Array.from(tree.querySelectorAll<HTMLElement>('.tree-file'))) {
    if (row.dataset.path === selectedPath) {
      row.dataset.selected = '1';
    } else {
      row.removeAttribute('data-selected');
    }
  }
}

/** 选中一条目（门控 off-selection 时整体禁用，红态构造用）。 */
function selectEntry(path: string, kind: string): void {
  if (selectionDisabled || path.length === 0) {
    return;
  }
  // A Hierarchy click or closing the Inspector may have changed the host's target.
  const editable = extensions.some((suffix) => path.toLowerCase().endsWith(suffix.toLowerCase()));
  if (path === selectedPath && !notice.textContent && !editable) return;
  selectedPath = path;
  selectionSerial++;
  selectRequest = 0;
  notice.textContent = '';
  if (editable) {
    selectRequest = author({ action: 'select', generation, path, sequence: selectionSerial });
  }
  updateSelectionDom();
  requestDetails(path, kind);
}

/** 按需拉详情（PROTOCOL.md 2.7）：请求带 path + kind；失败/断线显示显式文案，不永卡加载中。 */
function requestDetails(path: string, kind: string): void {
  detailsEl.dataset.path = path;
  detailsEl.dataset.state = 'loading';
  if (socket === null || socket.readyState !== WebSocket.OPEN) {
    latestDetailsRequestId = 0;
    detailsEl.dataset.state = 'error';
    detailsEl.textContent = '连接已断开';
    return;
  }
  const requestId = nextRequestId++;
  latestDetailsRequestId = requestId;
  detailsEl.textContent = '加载中…';
  const message: CommandMessage = {
    type: 'command',
    requestId,
    command: 'asset-details',
    args: { path, kind },
  };
  socket.send(JSON.stringify(message));
}

let sceneEditing = false;
const menu = document.querySelector<HTMLFormElement>('#asset-create')!;
const rootNew = document.querySelector<HTMLButtonElement>('#asset-new')!;
const notice = document.querySelector<HTMLOutputElement>('#asset-notice')!;
let catalog: AssetMenuItem[] = [];
let extensions: string[] = [];
let labels: Record<string, string> = {};
let generation = '';
let enabled = false;
let catalogRequest = 0;
let selectRequest = 0;
let createRequest = 0;
let selectionSerial = 0;
let beforeCreate = 0;
let openAt: { x: number; y: number; directory: string } | null = null;

function author(args: CommandMessage['args']): number {
  if (!enabled || socket?.readyState !== WebSocket.OPEN) return 0;
  const requestId = nextRequestId++;
  socket.send(JSON.stringify({ type: 'command', command: 'asset-authoring', requestId, args }));
  return requestId;
}

let canDrag = false;
let serial = 0;
let suppressClick = false;
let press: { x: number; y: number; path: string; gesture: string; request: number;
  version: string; ticket?: string; moved: boolean; sent: boolean } | null = null;

function confirmDrag(): void {
  if (!press || !press.moved || !press.ticket || press.sent) return;
  press.sent = true;
  author({ action: 'drag', path: press.path, generation: press.version, gesture: press.gesture, ticket: press.ticket });
}
tree.addEventListener('mousedown', (e) => {
  press = null;
  suppressClick = false;
  const row = (e.target as Element)?.closest<HTMLElement>('.tree-file');
  const path = row?.dataset.path;
  if (!canDrag || !generation || !path || e.button !== 0) return;
  const gesture = String(++serial);
  press = { x: e.clientX, y: e.clientY, path, gesture, version: generation, moved: false, sent: false,
    request: author({ action: 'drag', generation, path, gesture }) };
});
tree.addEventListener('dragstart', (e) => e.preventDefault());
tree.addEventListener('dblclick', (e) => {
  const row = (e.target as Element)?.closest<HTMLElement>('.tree-file');
  const path = row?.dataset.path;
  if (!sceneEditing || !path || !/\.scene$/i.test(path)) return;
  if (socket?.readyState !== WebSocket.OPEN || sceneRequest) return;
  sceneRequest = nextRequestId++;
  sceneActionPath = path;
  const command: CommandMessage = {
    type: 'command', requestId: sceneRequest, command: 'scene-asset-action', args: { action: 'open', path }
  };
  socket.send(JSON.stringify(command));
});
window.addEventListener('mousemove', (e) => {
  if (!press || !(e.buttons & 1)) return;
  if (Math.hypot(e.clientX - press.x, e.clientY - press.y) < 5) return;
  suppressClick = press.moved = true;
  confirmDrag();
});
window.addEventListener('mouseup', () => { press = null; });
window.addEventListener('blur', () => { press = null; });
window.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && press) { press = null; suppressClick = true; }
});

function requestCatalog(): void {
  catalogRequest = author({ action: 'catalog', paths: assets.filter(a => a.kind === 'file').map(a => a.path) });
}

function handleAuthoring(message: ResultMessage): boolean {
  if (press && press.request === message.requestId) {
    if (message.ok) { press.ticket = message.value.ticket; confirmDrag(); }
    return true;
  }
  if (catalogRequest && message.requestId === catalogRequest) {
    catalogRequest = 0;
    if (!message.ok) { notice.textContent = message.error.message; return true; }
    generation = message.value.generation!;
    catalog = message.value.items!;
    extensions = message.value.extensions ?? catalog.map(item => item.extension);
    labels = message.value.labels!;
    const label = detailsEl.querySelector<HTMLElement>('[data-asset-kind]');
    if (label) label.textContent = kindLabel(label.dataset.assetKind!, selectedPath);
    rootNew.hidden = catalog.length === 0;
    renderTree();
    if (openAt && catalog.length) showMenu(openAt);
    openAt = null;
    return true;
  }
  if (createRequest && message.requestId === createRequest) {
    createRequest = 0;
    if (!message.ok) {
      notice.textContent = message.error.message;
      requestCatalog();
      return true;
    }
    if (selectionSerial === beforeCreate) {
      const path = message.value.path!;
      filterInput.value = filterText = '';
      const parts = path.split('/');
      for (let i = 1; i < parts.length; i++) explicitOpen.set(parts.slice(0, i).join('/'), true);
      selectEntry(path, 'file');
    }
    requestAssets();
    return true;
  }
  if (selectRequest && message.requestId === selectRequest) {
    selectRequest = 0;
    if (!message.ok) {
      notice.textContent = message.error.message;
      requestCatalog();
    }
    return true;
  }
  return false;
}

function showMenu({ x, y, directory }: { x: number; y: number; directory: string }): void {
  menu.replaceChildren();
  menu.onsubmit = e => e.preventDefault();
  menu.hidden = false;
  const version = generation;
  const position = () => {
    menu.style.left = Math.max(0, Math.min(x, innerWidth - menu.offsetWidth - 4)) + 'px';
    menu.style.top = Math.max(0, Math.min(y, innerHeight - menu.offsetHeight - 4)) + 'px';
  };
  let previous = '';
  for (const item of catalog) {
    const parts = item.menu.split('/');
    const title = parts.pop()!;
    const group = parts.join(' / ') || '新建';
    if (previous !== group) {
      const header = document.createElement('strong');
      header.textContent = group;
      menu.append(header);
      previous = group;
    }
    const pick = document.createElement('button');
    pick.type = 'button';
    pick.dataset.typeId = item.typeId;
    pick.textContent = item.icon + ' ' + title + ' ' + item.extension;
    pick.onclick = () => {
      const input = document.createElement('input');
      input.required = true;
      input.placeholder = '文件名';
      input.setAttribute('aria-label', '新资产名称');
      const submit = document.createElement('button');
      submit.textContent = '创建 ' + item.menu;
      menu.replaceChildren((directory || 'CAResources') + ' / ', input, item.extension, submit);
      menu.onsubmit = e => {
        e.preventDefault();
        if (createRequest) return;
        beforeCreate = selectionSerial;
        createRequest = author({ action: 'create', generation: version, directory, typeId: item.typeId, name: input.value });
        menu.hidden = true;
      };
      position();
      input.focus();
    };
    menu.append(pick);
  }
  position();
}

function askMenu(e: MouseEvent, directory: string): void {
  if (!enabled || createRequest || directory.split('/').some(isLibraryDirectory)) return;
  e.preventDefault();
  openAt = { directory, x: e.clientX, y: e.clientY };
  requestCatalog();
}
rootNew.onclick = e => askMenu(e, '');
tree.addEventListener('contextmenu', e => {
  const target = e.target as Element;
  if (!target.closest('.tree-file')) askMenu(e, target.closest('details')?.dataset.path ?? '');
});
emptyEl.oncontextmenu = e => askMenu(e, '');
function dismissMenu(): void { menu.hidden = true; openAt = null; }
document.addEventListener('pointerdown', e => { if (!menu.contains(e.target as Node)) dismissMenu(); });
document.addEventListener('keydown', e => { if (e.key === 'Escape') dismissMenu(); });
let sceneRequest = 0;
let sceneActionPath = '';

function renderDetails(details: AssetDetails): HTMLDListElement {
  const list = document.createElement('dl');
  function field(label: string, value: string, title?: string): void {
    const term = document.createElement('dt');
    term.textContent = label;
    const description = document.createElement('dd');
    description.textContent = value;
    if (label === '类型') description.dataset.assetKind = details.kind;
    if (title) description.title = title;
    list.append(term, description);
  }
  field('路径', details.path);
  field('类型', kindLabel(details.kind, details.path));
  if (details.kind === SHADER_MODULE_KIND) {
    field('所属库', details.library ?? '-');
    field('源路径', details.sourcePath ?? '-');
    field('源文件', details.sourceExists === true ? '存在' : '缺失');
  } else {
    field('大小', details.sizeBytes === undefined ? '-' : `${details.sizeBytes} 字节`);
    const utc = details.modifiedUtc;
    field('修改', utc?.replace(/T(\d\d:\d\d):\d\d(?:\.\d+)?Z$/, ' $1 UTC') ?? '-', utc);
    field('存在', details.exists ? '是' : '否');
  }
  return list;
}

function handleDetailsResult(message: ResultMessage): void {
  // 双重对账：requestId 只认最新一次详情请求（迟到的旧请求丢弃），path 必须仍是当前选中（按 path 对账）。
  if (message.requestId !== latestDetailsRequestId) {
    return;
  }
  if (!message.ok) {
    detailsEl.dataset.state = 'error';
    detailsEl.textContent = `获取详情失败：${message.error.code} ${message.error.message}`;
    return;
  }
  const details = message.value as AssetDetails;
  if (details.path === undefined || details.path !== selectedPath) {
    return;
  }
  detailsEl.dataset.path = details.path;
  detailsEl.dataset.state = 'ready';
  detailsEl.replaceChildren(renderDetails(details));
  const path = details.path;
  if (!sceneEditing || !/\.(scene|obj)$/i.test(path)) return;
  const action = /\.scene$/i.test(path) ? 'open' : 'add-mesh';
  const button = document.createElement('button');
  button.textContent = action === 'open' ? '打开场景' : '添加网格';
  button.onclick = () => {
    if (socket?.readyState !== WebSocket.OPEN || sceneRequest) return;
    sceneRequest = nextRequestId++;
    sceneActionPath = path;
    button.disabled = true;
    const command: CommandMessage = {
      type: 'command', requestId: sceneRequest, command: 'scene-asset-action', args: { action, path }
    };
    socket.send(JSON.stringify(command));
  };
  detailsEl.prepend(button);
}

function handleResult(message: ResultMessage): void {
  if (handleAuthoring(message)) return;
  if (sceneRequest && message.requestId === sceneRequest) {
    sceneRequest = 0;
    if (selectedPath === sceneActionPath) {
      const button = detailsEl.querySelector('button');
      if (button) button.disabled = false;
      let output = detailsEl.querySelector('output');
      if (!output) { output = document.createElement('output'); detailsEl.append(output); }
      output.textContent = message.ok ? message.value.message ?? '' : message.error.message;
    }
    return;
  }
  if (latestDetailsRequestId !== 0 && message.requestId === latestDetailsRequestId) {
    handleDetailsResult(message);
    return;
  }
  if (message.requestId !== latestRequestId) {
    return;
  }
  if (!message.ok) {
    renderAssetError(message.error.code, message.error.message);
    return;
  }
  if (message.value.assets !== undefined) {
    renderAssets(message.value.assets);
  }
}

function handleEvent(message: EventMessage): void {
  // 只关心资产变化：事件只提示增删条数，条目本体靠重拉 list-assets 取（PROTOCOL.md 2.5）。
  if (message.event !== 'assets-changed') {
    return;
  }
  const fields = message.fields as AssetChangedFields;
  countEl.textContent = `资产变化：新增 ${fields.added}、移除 ${fields.removed} 条，重拉中…`;
  // 过滤串保留在输入框里；重拉后的 renderAssets → renderTree 会重放它并重算计数（design D2）。
  if (fields.added === 0 && fields.removed === 0) {
    dismissMenu();
    press = null;
  }
  requestAssets();
}

function handleMessage(raw: string): void {
  let parsed: ServerMessage;
  try {
    parsed = JSON.parse(raw) as ServerMessage;
  } catch {
    return;
  }
  switch (parsed.type) {
    case 'welcome':
      sceneEditing = parsed.sceneEditing === true;
      enabled = parsed.assetAuthoring === true;
      canDrag = enabled && parsed.assetDrag === true;
      // 连接后立即拉一次资产列表（PROTOCOL.md §5）。
      requestAssets();
      break;
    case 'result':
      handleResult(parsed);
      break;
    case 'event':
      handleEvent(parsed);
      break;
    default:
      break;
  }
}

function connect(): void {
  enabled = false;
  canDrag = false;
  press = null;
  catalog = [];
  extensions = [];
  catalogRequest = selectRequest = createRequest = 0;
  rootNew.hidden = menu.hidden = true;
  notice.textContent = '';
  sceneEditing = false;
  sceneRequest = 0;
  if (socket !== null) {
    socket.close();
    socket = null;
  }
  latestRequestId = 0;
  assets = [];
  clearSelection();
  tree.replaceChildren();
  tree.hidden = true;
  errorEl.hidden = true;
  emptyEl.hidden = false;
  emptyEl.textContent = '尚未加载资产列表。';
  countEl.textContent = '';
  const scheme = location.protocol === 'https:' ? 'wss' : 'ws';
  const url = `${scheme}://${location.host}/ws`;
  setStatus('连接中…', 'pending');
  const ws = new WebSocket(url);
  socket = ws;
  ws.onopen = () => {
    setStatus('已连接', 'ok');
    ws.send(JSON.stringify({ type: 'hello', protocolVersion: PROTOCOL_VERSION }));
  };
  ws.onmessage = (event: MessageEvent<string>) => {
    if (ws === socket) handleMessage(event.data);
  };
  ws.onerror = () => {
    setStatus('连接错误', 'error');
  };
  ws.onclose = (event: CloseEvent) => {
    setStatus(`已断开（code=${event.code}）`, 'warn');
    // 详情请求进行中时断线：显式错误文案，不永卡「加载中」（design D1 失败态）。
    if (latestDetailsRequestId !== 0 && detailsEl.textContent === '加载中…') {
      detailsEl.dataset.state = 'error';
      detailsEl.textContent = '连接已断开';
    }
  };
}

refreshButton.addEventListener('click', () => {
  requestAssets();
});

// 过滤输入：记录串并重渲染（计数、命中/无命中、祖先强制展开都由 renderTree 统一算）。
filterInput.addEventListener('input', () => {
  filterText = filterInput.value;
  renderTree();
});

// 选中：事件委托（目录 summary 的点击不命中 .tree-file，不会误选）。
tree.addEventListener('click', (event) => {
  if (suppressClick && event.detail !== 0) { suppressClick = false; return; }
  const target = event.target as Element | null;
  const row = target === null ? null : target.closest('.tree-file');
  if (row === null) {
    return;
  }
  selectEntry(row.getAttribute('data-path') ?? '', row.getAttribute('data-kind') ?? '');
});

connect();
