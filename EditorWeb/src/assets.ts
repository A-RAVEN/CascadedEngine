// Cascaded 资产浏览器（底部通栏独立 dock，editor-asset-browser 3.1；unified-content-resource-model 3.2）。
//
// 独立页面：由编辑器服务的**第二个 WebView2 控制器**加载（design D6 / D9），与右侧对象检查器页面
// （index.html + main.ts）分离。只做资产浏览：连接后拉 `list-assets`、渲染**源文件夹树**、收到
// `assets-changed` 重拉、空态与错误显示。协议类型全部来自 protocol.ts（唯一事实源是 PROTOCOL.md）。
//
// unified-content-resource-model D5 / D6：
//   * 枚举根是内容根 `CAResources`，条目 `path` **一律相对内容根**（单基准，不再按 kind 区分）；
//   * 扁平条目按 `path` 的 `/` 派生**可展开文件夹树**：目录是节点（`<details>` 可折叠）、源文件是叶子；
//   * **产物不渲染**：`shader-library` / `script` / `texture` / `mesh` 四种产物即使漏到前端也不画
//     （服务端已经按 kind 隐藏，这里再挡一次，保证树里只有源文件叶子）。
//
// 条目**只有 path + kind 两个字段**（2026-11-25 用户裁定）：叶子忠实渲染这两个字段（文件名 + 中文种类名，
// 完整相对路径挂在 title 上）。

import type {
  AssetChangedFields,
  AssetEntry,
  CommandMessage,
  EventMessage,
  ResultMessage,
  ServerMessage,
} from './protocol';
import { PROTOCOL_VERSION, SOURCE_OMITTED_KIND } from './protocol';

/** 源类型 / 标记类型的中文类型名（PROTOCOL.md 2.6、§5）；未知类型原样显示。 */
const KIND_LABELS: Record<string, string> = {
  'shader-source': '着色器源文件',
  'shader-source-missing': '着色器源文件（源文件缺失）',
  'csharp-source': 'C# 源文件',
  'source-omitted': '生成绑定源（已略去）',
  file: '文件（未知扩展名）',
};

/** 产物种类：不渲染（服务端已隐藏，前端再挡一次）。依据是 kind，不是扩展名白名单。 */
const PRODUCT_KINDS: readonly string[] = ['shader-library', 'script', 'texture', 'mesh'];

function must<T extends Element>(selector: string): T {
  const element = document.querySelector<T>(selector);
  if (element === null) {
    throw new Error(`资产浏览器页面缺少元素：${selector}`);
  }
  return element;
}

const statusEl = must<HTMLSpanElement>('#connection-status');
const refreshButton = must<HTMLButtonElement>('#refresh-assets');
const tree = must<HTMLDivElement>('#asset-tree');
const emptyEl = must<HTMLParagraphElement>('#asset-empty');
const errorEl = must<HTMLDivElement>('#asset-error');
const summaryEl = must<HTMLSpanElement>('#asset-summary');

let socket: WebSocket | null = null;
let nextRequestId = 1;
/** 最近一次 list-assets 的 requestId：只渲染这条请求的结果，避免旧结果覆盖新列表。 */
let latestRequestId = 0;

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

function kindLabel(kind: string): string {
  return KIND_LABELS[kind] ?? kind;
}

/** 目录节点：`<details open>` 可折叠；文件名/种类两段，完整相对路径挂在 title 上。 */
function renderDirectory(node: TreeNode): HTMLLIElement {
  const item = document.createElement('li');
  item.className = 'tree-dir';
  const details = document.createElement('details');
  details.open = true;
  const summary = document.createElement('summary');
  summary.textContent = node.name;
  summary.title = node.path;
  details.appendChild(summary);
  const list = document.createElement('ul');
  for (const child of Array.from(node.children.values()).sort((left, right) =>
    left.name.localeCompare(right.name, 'zh-Hans-CN'),
  )) {
    list.appendChild(renderDirectory(child));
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
  const name = document.createElement('span');
  name.className = 'file-name';
  const segments = entry.path.split('/');
  name.textContent = fullPath ? entry.path : segments[segments.length - 1];
  const kind = document.createElement('span');
  kind.className = 'file-kind';
  kind.textContent = kindLabel(entry.kind);
  item.appendChild(name);
  item.appendChild(kind);
  return item;
}

function renderAssets(assets: AssetEntry[]): void {
  // 产物不渲染：按 kind 过滤（不是按扩展名猜）。
  const visible = assets.filter((entry) => !PRODUCT_KINDS.includes(entry.kind));
  tree.replaceChildren();
  errorEl.hidden = true;
  summaryEl.textContent = `共 ${visible.length} 条`;
  if (visible.length === 0) {
    // 空内容根是合法空态（ok=true + 空数组），不显示成错误。
    tree.hidden = true;
    emptyEl.hidden = false;
    emptyEl.textContent = '内容根 CAResources 下没有源文件（空根是合法空态，不是错误）。';
    return;
  }
  // `source-omitted` 的 path 是**取回目录**（相对工程根），不是内容根里的文件：顶层一行显示完整路径，
  // 不按 `/` 拆成目录树（拆开会造出一串虚假目录）。
  const omitted = visible.filter((entry) => entry.kind === SOURCE_OMITTED_KIND);
  const treeEntries = visible.filter((entry) => entry.kind !== SOURCE_OMITTED_KIND);
  const root = buildTree(treeEntries);
  const list = document.createElement('ul');
  list.className = 'tree-root';
  for (const child of Array.from(root.children.values()).sort((left, right) =>
    left.name.localeCompare(right.name, 'zh-Hans-CN'),
  )) {
    list.appendChild(renderDirectory(child));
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

function renderAssetError(code: string, message: string): void {
  tree.replaceChildren();
  tree.hidden = true;
  emptyEl.hidden = true;
  summaryEl.textContent = '内容根不可用';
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

function handleResult(message: ResultMessage): void {
  if (!message.ok) {
    if (message.requestId === latestRequestId) {
      renderAssetError(message.error.code, message.error.message);
    }
    return;
  }
  if (message.value.assets !== undefined && message.requestId === latestRequestId) {
    renderAssets(message.value.assets);
  }
}

function handleEvent(message: EventMessage): void {
  // 只关心资产变化：事件只提示增删条数，条目本体靠重拉 list-assets 取（PROTOCOL.md 2.5）。
  if (message.event !== 'assets-changed') {
    return;
  }
  const fields = message.fields as AssetChangedFields;
  summaryEl.textContent = `资产变化：新增 ${fields.added}、移除 ${fields.removed} 条，重拉中…`;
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
  if (socket !== null) {
    socket.close();
    socket = null;
  }
  latestRequestId = 0;
  tree.replaceChildren();
  tree.hidden = true;
  errorEl.hidden = true;
  emptyEl.hidden = false;
  emptyEl.textContent = '尚未加载资产列表。';
  summaryEl.textContent = '';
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
    handleMessage(event.data);
  };
  ws.onerror = () => {
    setStatus('连接错误', 'error');
  };
  ws.onclose = (event: CloseEvent) => {
    setStatus(`已断开（code=${event.code}）`, 'warn');
  };
}

refreshButton.addEventListener('click', () => {
  requestAssets();
});

connect();
