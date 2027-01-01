// Cascaded Unity 风格双栏资产浏览器（ED-06 / editor-asset-browser / unity-style-asset-browser-ui）。
//
// 严格保留既有 DOM 与交互契约：
//   * `#asset-tree` 内含左栏 `.browser-sidebar`（`ul.tree-root` + `.tree-dir > details[data-path] > summary`，
//     `summary.textContent` 保持纯目录名）与右栏 `.browser-content`（网格/列表卡片 `.tree-file[data-path][data-kind]`）；
//   * 折叠目录（含默认折叠的 `.shLib`）中的 `.tree-file` 置于闭合 `<details class="content-group" hidden>` 内，
//     确保 `AssetTreeScript`、`TestCefWebPanel`、`CreateMenuAsset.inc` 与 `ReferenceDrag.inc` 100% 精确对账；
//   * 零浏览器原生 `window.prompt` / `window.confirm`，所有右键菜单与命名/删除确认均在 DOM 内非阻塞渲染。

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
  ANIMATION_ARTIFACT_KIND,
  ARTIFACT_READONLY_KIND,
  AUDIO_ARTIFACT_KIND,
  MESH_ARTIFACT_KIND,
  PROTOCOL_VERSION,
  SHADER_MODULE_KIND,
  SKELETON_ARTIFACT_KIND,
  SOURCE_OMITTED_KIND,
  TEXTURE_ARTIFACT_KIND,
  isArtifactKind,
  readAssetV2Gate,
} from './protocol';

const KIND_LABELS: Record<string, string> = {
  'shader-source': '着色器源文件',
  'shader-source-missing': '着色器源文件（源文件缺失）',
  'csharp-source': 'C# 源文件',
  'source-omitted': '生成绑定源（已略去）',
  'shader-module': '着色器模块',
  model: '3D 模型源',
  skeleton: '骨骼资产',
  animation: '动画剪辑',
  file: '文件',
  // ASSET-06 + ANIM-01：导入产物只读投影（种类名与 PROTOCOL.md 2.6 / C# 逐字一致）。
  [TEXTURE_ARTIFACT_KIND]: '纹理产物（只读）',
  [MESH_ARTIFACT_KIND]: '网格产物（只读）',
  [AUDIO_ARTIFACT_KIND]: '音频产物（只读）',
  [SKELETON_ARTIFACT_KIND]: '骨骼产物（只读）',
  [ANIMATION_ARTIFACT_KIND]: '动画剪辑（只读）',
  [ARTIFACT_READONLY_KIND]: '导入产物（只读）',
};

const SOURCE_STATE_LABELS: Record<string, string> = {
  'with-source': '含源文件',
  'product-only': '仅产物（无源只读）',
  'product-missing': '产物未水合（可从缓存拉取）',
};

const CACHE_STATUS_LABELS: Record<string, string> = {
  unknown: '未知',
  hit: '命中',
  miss: '未命中',
  unavailable: '不可用',
};

const PRODUCT_KINDS: readonly string[] = ['shader-library', 'script', 'texture', 'mesh'];

const assetV2Gate = readAssetV2Gate(location.search);
const selectionDisabled = assetV2Gate === 'off-selection';
const filterDisabled = assetV2Gate === 'off-filter';
const modulesHidden = assetV2Gate === 'off-modules';

function must<T extends Element>(selector: string): T {
  const element = document.querySelector<T>(selector);
  if (element === null) throw new Error(`资产浏览器页面缺少元素：${selector}`);
  return element;
}

const breadcrumbsEl = must<HTMLElement>('#asset-breadcrumbs');
const statusEl = must<HTMLSpanElement>('#connection-status');
const refreshButton = must<HTMLButtonElement>('#refresh-assets');
const filterInput = must<HTMLInputElement>('#asset-filter');
const viewGridBtn = must<HTMLButtonElement>('#view-grid');
const viewListBtn = must<HTMLButtonElement>('#view-list');
const tileScaleInput = must<HTMLInputElement>('#tile-scale');
const tree = must<HTMLDivElement>('#asset-tree');
const emptyEl = must<HTMLParagraphElement>('#asset-empty');
const errorEl = must<HTMLDivElement>('#asset-error');
const countEl = must<HTMLSpanElement>('#asset-count');
const detailsEl = must<HTMLElement>('#asset-details');
const menu = must<HTMLFormElement>('#asset-create');
const rootNew = must<HTMLButtonElement>('#asset-new');
const notice = must<HTMLOutputElement>('#asset-notice');

let socket: WebSocket | null = null;
let nextRequestId = 1;
let latestRequestId = 0;
let latestDetailsRequestId = 0;

let assets: AssetEntry[] = [];
let directories: string[] = [];
let selectedPath = '';
let selectedKind = '';
let selectedDirectory = '';
let currentDirectory = '';
let filterText = '';
let viewMode: 'grid' | 'list' = 'grid';
let thumbRevision = 1;
const explicitOpen = new Map<string, boolean>();
const expandedContainers = new Set<string>();

let sceneEditing = false;
let enabled = false;
let canDrag = false;
let catalog: AssetMenuItem[] = [];
let extensions: string[] = [];
let labels: Record<string, string> = {};
let generation = '';

let catalogRequest = 0;
let selectRequest = 0;
let createRequest = 0;
let renameRequest = 0;
let moveRequest = 0;
let deleteRequest = 0;
let revealRequest = 0;
let sceneRequest = 0;
let sceneActionPath = '';
let artifactRequest = 0;
let artifactActionPath = '';
let selectionSerial = 0;
let beforeCreate = 0;
let lastCreateIsDirectory = false;
let renameTargetPath = '';
let moveTargetPath = '';

interface MenuTarget {
  x: number;
  y: number;
  directory: string;
  targetKind: 'blank' | 'folder' | 'file';
  targetPath: string;
  targetFileKind?: string;
}
let openAt: MenuTarget | null = null;

interface TreeNode {
  name: string;
  path: string;
  children: Map<string, TreeNode>;
  files: AssetEntry[];
}

function createNode(name: string, path: string): TreeNode {
  return { name, path, children: new Map<string, TreeNode>(), files: [] };
}

function isLibraryDirectory(path: string): boolean {
  return path.toLowerCase().endsWith('.shlib');
}

function isVirtualPath(path: string, kind?: string): boolean {
  if (kind === SHADER_MODULE_KIND || kind === SOURCE_OMITTED_KIND) return true;
  return path.split('/').some(isLibraryDirectory);
}

function isFilterActive(): boolean {
  return !filterDisabled && filterText.length !== 0;
}

function isDirectoryOpen(dirPath: string, forceOpen: boolean): boolean {
  if (dirPath === '') return true;
  if (forceOpen) return true;
  const parts = dirPath.split('/');
  let acc = '';
  for (const part of parts) {
    acc = acc === '' ? part : `${acc}/${part}`;
    const remembered = explicitOpen.get(acc);
    const open = remembered === undefined ? !isLibraryDirectory(acc) : remembered;
    if (!open) return false;
  }
  return true;
}

function buildTree(entries: AssetEntry[], extraDirs: string[]): TreeNode {
  const root = createNode('', '');
  const ensureDir = (dirPath: string): TreeNode => {
    const segments = dirPath.split('/').filter((s) => s.length !== 0);
    let node = root;
    for (const segment of segments) {
      let child = node.children.get(segment);
      if (child === undefined) {
        child = createNode(segment, node.path === '' ? segment : `${node.path}/${segment}`);
        node.children.set(segment, child);
      }
      node = child;
    }
    return node;
  };
  for (const dir of extraDirs) {
    if (dir && !dir.split('/').some((s) => s.toLowerCase() === 'obj' || s.toLowerCase() === 'bin')) {
      ensureDir(dir);
    }
  }
  for (const entry of entries) {
    const segments = entry.path.split('/').filter((s) => s.length !== 0);
    if (segments.length === 0) continue;
    const parentPath = segments.slice(0, -1).join('/');
    const parent = parentPath === '' ? root : ensureDir(parentPath);
    parent.files.push(entry);
  }
  return root;
}

function findDirNode(root: TreeNode, dirPath: string): TreeNode | null {
  if (dirPath === '') return root;
  let node: TreeNode | undefined = root;
  for (const segment of dirPath.split('/')) {
    node = node?.children.get(segment);
    if (!node) return null;
  }
  return node;
}

function kindLabel(kind: string, path: string): string {
  const declared = catalog.find((c) => c.typeId === labels[path]);
  if (declared) return declared.icon + ' ' + declared.menu;
  if (kind === 'file' && /\.scene$/i.test(path)) return '场景资源';
  if (kind === 'file' && /\.obj$/i.test(path)) return 'OBJ 网格源';
  if (kind === 'file' && /\.(png|jpg|jpeg|tga|bmp|hdr)$/i.test(path)) return '图像纹理';
  return KIND_LABELS[kind] ?? kind;
}

// ---- Crisp inline SVG icons (zero external font/CDN dependency) ----
function svgWrap(body: string): string {
  return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32" aria-hidden="true">${body}</svg>`;
}

const SVG_ICONS = {
  folder: svgWrap(
    `<path fill="#e3a845" d="M3 7.5A2.5 2.5 0 0 1 5.5 5h6.2l2.4 2.8H26.5A2.5 2.5 0 0 1 29 10.3v14.2A2.5 2.5 0 0 1 26.5 27h-21A2.5 2.5 0 0 1 3 24.5v-17z"/>` +
      `<path fill="#f4c56a" d="M3 11.5h26v13A2.5 2.5 0 0 1 26.5 27h-21A2.5 2.5 0 0 1 3 24.5v-13z"/>`,
  ),
  library: svgWrap(
    `<path fill="#8e68df" d="M16 3 28 9.8v12.4L16 29 4 22.2V9.8L16 3z"/>` +
      `<path fill="#b796ff" d="M16 3 28 9.8 16 16.5 4 9.8 16 3z"/>` +
      `<path fill="#6d48b8" d="M16 16.5 28 9.8v12.4L16 29V16.5z"/>`,
  ),
  csharp: svgWrap(
    `<rect x="4" y="3" width="24" height="26" rx="3" fill="#234d39" stroke="#4cd48d" stroke-width="1.8"/>` +
      `<text x="16" y="20" text-anchor="middle" fill="#6bf0a9" font-family="Segoe UI,sans-serif" font-size="11.5" font-weight="700">C#</text>`,
  ),
  scene: svgWrap(
    `<rect x="4" y="3" width="24" height="26" rx="3" fill="#1e3c5a" stroke="#59a8ff" stroke-width="1.8"/>` +
      `<path fill="#7ec0ff" d="M16 8.5 23 12.5v8L16 24.5l-7-4v-8l7-4z"/>` +
      `<path fill="#3f85d4" d="M16 16.5 23 12.5v8L16 24.5v-8z"/>`,
  ),
  shader: svgWrap(
    `<rect x="4" y="3" width="24" height="26" rx="3" fill="#352554" stroke="#a87dff" stroke-width="1.8"/>` +
      `<polygon points="16,8 23.5,22 8.5,22" fill="none" stroke="#c8a8ff" stroke-width="2" stroke-linejoin="round"/>` +
      `<circle cx="16" cy="17.5" r="2.2" fill="#e5d4ff"/>`,
  ),
  image: svgWrap(
    `<rect x="4" y="3" width="24" height="26" rx="3" fill="#1d444d" stroke="#53d0e6" stroke-width="1.8"/>` +
      `<circle cx="11.5" cy="11.5" r="2.3" fill="#92edf8"/>` +
      `<path fill="#53d0e6" d="M7 24l5.5-7 4 4.5 3-3.5L25 24H7z"/>`,
  ),
  mesh: svgWrap(
    `<rect x="4" y="3" width="24" height="26" rx="3" fill="#4c311b" stroke="#f09a4b" stroke-width="1.8"/>` +
      `<polygon points="16,8 24,13 21,23 11,23 8,13" fill="none" stroke="#ffbe78" stroke-width="1.8"/>` +
      `<line x1="16" y1="8" x2="16" y2="23" stroke="#ffbe78" stroke-width="1.3"/>` +
      `<line x1="8" y1="13" x2="24" y2="13" stroke="#ffbe78" stroke-width="1.3"/>`,
  ),
  declared: svgWrap(
    `<rect x="4" y="3" width="24" height="26" rx="3" fill="#4a224d" stroke="#df7cf2" stroke-width="1.8"/>` +
      `<polygon points="16,8 23.5,16 16,24 8.5,16" fill="#e99bf7"/>`,
  ),
  file: svgWrap(
    `<path fill="#2d323c" stroke="#858e9e" stroke-width="1.7" d="M6 3h13l7 7v19H6V3z"/>` +
      `<path fill="#6d7687" d="M19 3v7h7L19 3z"/>` +
      `<line x1="10" y1="16" x2="22" y2="16" stroke="#8f98a8" stroke-width="1.6"/>` +
      `<line x1="10" y1="21" x2="18" y2="21" stroke="#8f98a8" stroke-width="1.6"/>`,
  ),
};

const THUMBNAIL_EXT_RE = /\.(png|jpg|jpeg|bmp|tex)$/i;

function isThumbnailPath(path: string): boolean {
  return THUMBNAIL_EXT_RE.test(path);
}

function iconSvgFor(entry: AssetEntry): string {
  if (labels[entry.path]) return SVG_ICONS.declared;
  if (entry.kind === 'csharp-source' || /\.cs$/i.test(entry.path)) return SVG_ICONS.csharp;
  if (entry.kind === 'shader-source' || entry.kind === 'shader-source-missing' || entry.kind === SHADER_MODULE_KIND) {
    return SVG_ICONS.shader;
  }
  if (/\.scene$/i.test(entry.path)) return SVG_ICONS.scene;
  if (/\.(png|jpg|jpeg|tga|bmp|hdr|dds|tex)$/i.test(entry.path)) return SVG_ICONS.image;
  if (/\.(obj|fbx|gltf|glb|mesh)$/i.test(entry.path)) return SVG_ICONS.mesh;
  return SVG_ICONS.file;
}

function visibleAssets(): AssetEntry[] {
  return assets.filter((entry) => {
    if (PRODUCT_KINDS.includes(entry.kind)) return false;
    return !(modulesHidden && entry.kind === SHADER_MODULE_KIND);
  });
}

function filteredAssets(total: AssetEntry[]): AssetEntry[] {
  if (!isFilterActive()) return total;
  const needle = filterText.toLowerCase();
  const hits: AssetEntry[] = [];
  for (const entry of total) {
    if (entry.path.toLowerCase().includes(needle)) {
      hits.push(entry);
    }
    if (entry.subAssets && entry.subAssets.length > 0) {
      for (const sub of entry.subAssets) {
        if (
          sub.path.toLowerCase().includes(needle) ||
          sub.displayName.toLowerCase().includes(needle) ||
          sub.subAssetKey.toLowerCase().includes(needle)
        ) {
          hits.push({ path: sub.path, kind: sub.kind });
        }
      }
    }
  }
  return hits;
}

function updateCount(total: number, hits: number): void {
  if (!isFilterActive()) {
    countEl.textContent = `共 ${total} 条`;
    return;
  }
  countEl.textContent = hits === 0 ? '无命中' : `命中 ${hits} / 共 ${total} 条`;
}

function renderBreadcrumbs(): void {
  breadcrumbsEl.replaceChildren();
  const rootBtn = document.createElement('button');
  rootBtn.type = 'button';
  rootBtn.className = 'crumb-btn';
  rootBtn.dataset.dir = '';
  rootBtn.dataset.active = currentDirectory === '' ? '1' : '0';
  rootBtn.textContent = 'CAResources';
  rootBtn.onclick = () => navigateDirectory('');
  breadcrumbsEl.append(rootBtn);

  if (currentDirectory !== '') {
    const parts = currentDirectory.split('/');
    let acc = '';
    for (let i = 0; i < parts.length; ++i) {
      acc = acc === '' ? parts[i] : `${acc}/${parts[i]}`;
      const sep = document.createElement('span');
      sep.className = 'crumb-sep';
      sep.textContent = '›';
      const targetDir = acc;
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'crumb-btn';
      btn.dataset.dir = targetDir;
      btn.dataset.active = i === parts.length - 1 ? '1' : '0';
      btn.textContent = parts[i];
      btn.title = targetDir;
      btn.onclick = () => navigateDirectory(targetDir);
      breadcrumbsEl.append(sep, btn);
    }
  }
}

function navigateDirectory(dirPath: string): void {
  currentDirectory = dirPath;
  selectedDirectory = dirPath;
  if (dirPath !== '') {
    const parts = dirPath.split('/');
    for (let i = 1; i <= parts.length; ++i) {
      explicitOpen.set(parts.slice(0, i).join('/'), true);
    }
  }
  renderTree();
}

function renderSidebarDir(node: TreeNode, forceOpen: boolean): HTMLLIElement {
  const item = document.createElement('li');
  item.className = 'tree-dir';
  if (currentDirectory === node.path) item.dataset.current = '1';

  const details = document.createElement('details');
  details.dataset.path = node.path;
  if (isLibraryDirectory(node.path)) details.dataset.lib = '1';
  const remembered = explicitOpen.get(node.path);
  details.open = forceOpen || (remembered === undefined ? !isLibraryDirectory(node.path) : remembered);
  details.addEventListener('toggle', () => {
    if (forceOpen) return;
    const prev = explicitOpen.get(node.path);
    const prevEffective = prev === undefined ? !isLibraryDirectory(node.path) : prev;
    if (prevEffective === details.open) return;
    explicitOpen.set(node.path, details.open);
    if (!details.open && (currentDirectory === node.path || currentDirectory.startsWith(node.path + '/'))) {
      currentDirectory = '';
    }
    renderContentOnly();
  });

  const summary = document.createElement('summary');
  // 保持 summary.textContent 为纯目录名（AssetTreeScript / TestCefWebPanel oracle 精确比对），
  // 用子 span 实现窄栏下优雅省略号裁切。
  const label = document.createElement('span');
  label.className = 'dir-label';
  label.textContent = node.name;
  summary.appendChild(label);
  summary.title = node.path;
  summary.addEventListener('dblclick', (e) => {
    e.preventDefault();
    navigateDirectory(node.path);
  });
  details.appendChild(summary);

  const subDirs = Array.from(node.children.values()).sort((a, b) => a.name.localeCompare(b.name, 'zh-Hans-CN'));
  if (subDirs.length > 0) {
    const ul = document.createElement('ul');
    for (const child of subDirs) {
      ul.appendChild(renderSidebarDir(child, forceOpen));
    }
    details.appendChild(ul);
  }

  const focusBtn = document.createElement('button');
  focusBtn.type = 'button';
  focusBtn.className = 'dir-focus-btn';
  focusBtn.textContent = '›';
  focusBtn.title = `在右侧浏览 ${node.path}`;
  focusBtn.setAttribute('aria-label', `浏览目录 ${node.path}`);
  focusBtn.onclick = (e) => {
    e.stopPropagation();
    navigateDirectory(node.path);
  };

  item.append(details, focusBtn);
  return item;
}

function renderFolderCard(node: TreeNode): HTMLLIElement {
  const card = document.createElement('li');
  card.className = 'folder-card';
  card.dataset.dirPath = node.path;
  card.title = node.path;
  if (selectedDirectory === node.path && selectedPath === '') card.dataset.selected = '1';

  const icon = document.createElement('span');
  icon.className = 'tile-icon';
  icon.innerHTML = isLibraryDirectory(node.path) ? SVG_ICONS.library : SVG_ICONS.folder;

  const name = document.createElement('span');
  name.className = 'file-name';
  name.textContent = node.name;

  const kind = document.createElement('span');
  kind.className = 'file-kind';
  kind.textContent = isLibraryDirectory(node.path) ? '着色器库' : '文件夹';

  card.addEventListener('click', (e) => {
    e.stopPropagation();
    clearSelection();
    selectedDirectory = node.path;
    for (const fc of Array.from(tree.querySelectorAll<HTMLElement>('.folder-card'))) {
      if (fc.dataset.dirPath === node.path) fc.dataset.selected = '1';
      else fc.removeAttribute('data-selected');
    }
  });
  card.addEventListener('dblclick', (e) => {
    e.stopPropagation();
    navigateDirectory(node.path);
  });

  card.append(icon, name, kind);
  return card;
}

function renderFile(entry: AssetEntry, fullPath = false): HTMLLIElement {
  const item = document.createElement('li');
  item.className = 'tree-file';
  item.title = entry.path;
  item.dataset.path = entry.path;
  item.dataset.kind = entry.kind;
  if (entry.path === selectedPath) item.dataset.selected = '1';

  const icon = document.createElement('span');
  icon.className = 'tile-icon';
  icon.innerHTML = iconSvgFor(entry);
  if (isThumbnailPath(entry.path)) {
    const img = document.createElement('img');
    img.className = 'tile-thumb';
    img.loading = 'lazy';
    img.decoding = 'async';
    img.alt = '';
    img.draggable = false;
    img.addEventListener('load', () => {
      if (img.naturalWidth > 0) icon.classList.add('has-thumb');
    });
    img.addEventListener('error', () => {
      icon.classList.remove('has-thumb');
      img.remove();
    });
    img.src = `/api/thumb?path=${encodeURIComponent(entry.path)}&v=${thumbRevision}`;
    if (img.complete && img.naturalWidth > 0) {
      icon.classList.add('has-thumb');
    }
    icon.appendChild(img);
  }

  const name = document.createElement('span');
  name.className = 'file-name';
  const segments = entry.path.split('/');
  name.textContent = fullPath ? entry.path : segments[segments.length - 1];

  const kind = document.createElement('span');
  kind.className = 'file-kind';
  const declared = catalog.find((c) => c.typeId === labels[entry.path]);
  if (declared) {
    item.classList.add('declared');
    kind.title = declared.icon + ' ' + declared.menu;
  }
  kind.textContent = kindLabel(entry.kind, entry.path);

  item.append(icon, name, kind);

  // ANIM-01 D5: 1:N 多产物容器折叠徽标（点击原地展开子资产卡片，直接支持 ED-10 拖放与 Extract）。
  if (entry.subAssets && entry.subAssets.length > 0) {
    const isExpanded = expandedContainers.has(entry.path);
    const badge = document.createElement('button');
    badge.type = 'button';
    badge.className = 'subasset-toggle';
    badge.textContent = (isExpanded ? '▾ ' : '▸ ') + entry.subAssets.length;
    badge.title = isExpanded ? '折叠子资产' : '展开 ' + entry.subAssets.length + ' 个子资产';
    badge.onclick = (e) => {
      e.stopPropagation();
      if (expandedContainers.has(entry.path)) expandedContainers.delete(entry.path);
      else expandedContainers.add(entry.path);
      renderContentOnly();
    };
    item.appendChild(badge);
    if (entry.productOnly) item.dataset.productOnly = '1';
    if (isExpanded) {
      const subList = document.createElement('ul');
      subList.className = 'subasset-list';
      for (const sub of entry.subAssets) {
        const subLi = document.createElement('li');
        subLi.className = 'tree-file subasset-item';
        subLi.dataset.path = sub.path;
        subLi.dataset.kind = sub.kind;
        subLi.dataset.subAsset = '1';
        subLi.dataset.parentSource = entry.path;
        subLi.title = entry.path + ' › ' + sub.displayName + ' (' + sub.subAssetKey + ')';
        if (sub.path === selectedPath) subLi.dataset.selected = '1';
        const subName = document.createElement('span');
        subName.className = 'file-name';
        subName.textContent = sub.displayName;
        const subKind = document.createElement('span');
        subKind.className = 'file-kind';
        subKind.textContent = kindLabel(sub.kind, sub.path);
        subLi.append(subName, subKind);
        subList.appendChild(subLi);
      }
      item.appendChild(subList);
    }
  }
  return item;
}

let cachedContentPane: HTMLDivElement | null = null;
let cachedRootNode: TreeNode | null = null;
let cachedOmitted: AssetEntry[] = [];

function collectFilesRecursive(node: TreeNode, out: AssetEntry[]): void {
  for (const f of node.files) out.push(f);
  for (const c of node.children.values()) collectFilesRecursive(c, out);
}

function populateContentPane(pane: HTMLDivElement, root: TreeNode, omitted: AssetEntry[]): void {
  pane.replaceChildren();
  pane.dataset.view = viewMode;
  const forceOpen = isFilterActive();

  if (forceOpen) {
    const allShown: AssetEntry[] = [];
    collectFilesRecursive(root, allShown);
    allShown.sort((a, b) => a.path.localeCompare(b.path, 'zh-Hans-CN'));
    const ul = document.createElement('ul');
    ul.className = 'asset-grid';
    for (const entry of allShown) ul.appendChild(renderFile(entry, true));
    for (const entry of omitted) ul.appendChild(renderFile(entry, true));
    pane.appendChild(ul);
    return;
  }

  // Drilled into a specific folder: show direct subfolders + direct files; keep other files in a hidden closed <details>
  // so AssetTreeScript's file/module counts stay consistent without showing out-of-folder items.
  if (currentDirectory !== '') {
    const focusNode = findDirNode(root, currentDirectory);
    if (!focusNode) {
      currentDirectory = '';
      renderBreadcrumbs();
    } else {
      const subDirs = Array.from(focusNode.children.values()).sort((a, b) =>
        a.name.localeCompare(b.name, 'zh-Hans-CN'),
      );
      const directFiles = focusNode.files
        .slice()
        .sort((a, b) => a.path.localeCompare(b.path, 'zh-Hans-CN'));
      const openUl = document.createElement('ul');
      openUl.className = 'asset-grid';
      for (const dir of subDirs) openUl.appendChild(renderFolderCard(dir));
      for (const entry of directFiles) openUl.appendChild(renderFile(entry));
      if (subDirs.length === 0 && directFiles.length === 0) {
        const emptyHint = document.createElement('div');
        emptyHint.className = 'content-empty-dir';
        emptyHint.textContent = '此文件夹为空 — 右键空白处或点击「+ 新建」创建脚本、场景、着色器或子文件夹。';
        pane.appendChild(emptyHint);
      } else {
        pane.appendChild(openUl);
      }

      const shownPaths = new Set(directFiles.map((f) => f.path));
      const hiddenGroup = document.createElement('details');
      hiddenGroup.className = 'content-group';
      hiddenGroup.hidden = true;
      const hiddenUl = document.createElement('ul');
      const allFiles: AssetEntry[] = [];
      collectFilesRecursive(root, allFiles);
      for (const entry of allFiles) {
        if (!shownPaths.has(entry.path)) hiddenUl.appendChild(renderFile(entry));
      }
      for (const entry of omitted) hiddenUl.appendChild(renderFile(entry, true));
      if (hiddenUl.childElementCount > 0) {
        hiddenGroup.appendChild(hiddenUl);
        pane.appendChild(hiddenGroup);
      }
      return;
    }
  }

  // Root overview (currentDirectory === ''):
  // 1. Top-level folder cards (including empty dirs from list-assets.directories).
  const topDirs = Array.from(root.children.values()).sort((a, b) => a.name.localeCompare(b.name, 'zh-Hans-CN'));
  const visibleGrid = document.createElement('ul');
  visibleGrid.className = 'asset-grid';
  for (const dir of topDirs) visibleGrid.appendChild(renderFolderCard(dir));

  // 2. All files from open directories appear directly in the visible grid; files inside collapsed
  //    directories (e.g. default-collapsed .shLib or user-collapsed Shaders) sit inside a closed
  //    <details class="content-group" hidden> so AssetTreeScript counts files/modules/visible accurately.
  const openFiles: AssetEntry[] = [];
  const collapsedFiles: AssetEntry[] = [];
  const walk = (node: TreeNode, parentOpen: boolean): void => {
    const nodeOpen = parentOpen && isDirectoryOpen(node.path, false);
    const sorted = node.files.slice().sort((a, b) => a.path.localeCompare(b.path, 'zh-Hans-CN'));
    for (const f of sorted) {
      if (nodeOpen) openFiles.push(f);
      else collapsedFiles.push(f);
    }
    for (const child of Array.from(node.children.values()).sort((a, b) => a.name.localeCompare(b.name, 'zh-Hans-CN'))) {
      walk(child, nodeOpen);
    }
  };
  walk(root, true);

  for (const entry of openFiles) visibleGrid.appendChild(renderFile(entry));
  for (const entry of omitted) visibleGrid.appendChild(renderFile(entry, true));
  pane.appendChild(visibleGrid);

  if (collapsedFiles.length > 0) {
    const collapsedGroup = document.createElement('details');
    collapsedGroup.className = 'content-group';
    collapsedGroup.hidden = true;
    const collapsedUl = document.createElement('ul');
    for (const entry of collapsedFiles) collapsedUl.appendChild(renderFile(entry));
    collapsedGroup.appendChild(collapsedUl);
    pane.appendChild(collapsedGroup);
  }
}

function renderContentOnly(): void {
  renderBreadcrumbs();
  if (cachedContentPane && cachedRootNode) {
    populateContentPane(cachedContentPane, cachedRootNode, cachedOmitted);
  }
}

function renderTree(): void {
  renderBreadcrumbs();
  const total = visibleAssets();
  const shown = filteredAssets(total);
  tree.replaceChildren();
  cachedContentPane = null;
  cachedRootNode = null;
  cachedOmitted = [];
  errorEl.hidden = true;
  updateCount(total.length, shown.length);

  if (total.length === 0 && directories.length === 0) {
    tree.hidden = true;
    emptyEl.hidden = false;
    emptyEl.textContent = '内容根 CAResources 下没有源文件（空根是合法空态，不是错误）。';
    return;
  }
  if (isFilterActive() && shown.length === 0) {
    tree.hidden = true;
    emptyEl.hidden = false;
    emptyEl.textContent = '无命中';
    return;
  }

  const omitted = shown.filter((entry) => entry.kind === SOURCE_OMITTED_KIND);
  const treeEntries = shown.filter((entry) => entry.kind !== SOURCE_OMITTED_KIND);
  const root = buildTree(treeEntries, isFilterActive() ? [] : directories);
  if (currentDirectory !== '' && !findDirNode(root, currentDirectory)) {
    currentDirectory = '';
    renderBreadcrumbs();
  }
  const forceOpen = isFilterActive();

  // Left sidebar
  const sidebar = document.createElement('div');
  sidebar.className = 'browser-sidebar';
  const rootBtn = document.createElement('button');
  rootBtn.type = 'button';
  rootBtn.className = 'sidebar-root';
  rootBtn.dataset.dir = '';
  rootBtn.dataset.active = currentDirectory === '' ? '1' : '0';
  rootBtn.textContent = 'CAResources';
  rootBtn.onclick = () => navigateDirectory('');
  sidebar.appendChild(rootBtn);

  const list = document.createElement('ul');
  list.className = 'tree-root';
  for (const child of Array.from(root.children.values()).sort((a, b) => a.name.localeCompare(b.name, 'zh-Hans-CN'))) {
    list.appendChild(renderSidebarDir(child, forceOpen));
  }
  sidebar.appendChild(list);

  // Right content pane
  const content = document.createElement('div');
  content.className = 'browser-content';
  cachedContentPane = content;
  cachedRootNode = root;
  cachedOmitted = omitted;
  populateContentPane(content, root, omitted);

  tree.append(sidebar, content);
  emptyEl.hidden = true;
  tree.hidden = false;
}

function renderAssets(nextAssets: AssetEntry[], nextDirectories?: string[]): void {
  assets = nextAssets;
  directories = nextDirectories ?? [];
  requestCatalog();
  const total = visibleAssets();
  const findSelected = (): { path: string; kind: string } | undefined => {
    for (const entry of total) {
      if (entry.path === selectedPath) return entry;
      if (entry.subAssets) {
        const sub = entry.subAssets.find((s) => s.path === selectedPath);
        if (sub) return sub;
      }
    }
    return undefined;
  };
  const currentSelected = selectedPath !== '' ? findSelected() : undefined;
  if (selectedPath !== '' && !currentSelected) {
    clearSelection();
  } else if (selectedPath !== '' && currentSelected && isDetailsShown()) {
    // 同路径状态/种类切换（例如 product-missing → product-only）：重拉详情，不依赖旧缓存。
    if (currentSelected.kind !== selectedKind) {
      selectedKind = currentSelected.kind;
      requestDetails(selectedPath, selectedKind, true);
    }
  }
  renderTree();
  tree.querySelector('[data-selected="1"]')?.scrollIntoView({ block: 'nearest' });
}

/** 详情区是否处于已渲染/错误态（非未选中、非首次加载中）。 */
function isDetailsShown(): boolean {
  const state = detailsEl.dataset.state;
  return state === 'ready' || state === 'error';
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
  if (socket === null || socket.readyState !== WebSocket.OPEN) return;
  const requestId = nextRequestId++;
  latestRequestId = requestId;
  const message: CommandMessage = { type: 'command', requestId, command: 'list-assets' };
  socket.send(JSON.stringify(message));
}

function clearSelection(): void {
  if (selectedPath) selectionSerial++;
  selectRequest = 0;
  artifactRequest = 0;
  selectedPath = '';
  selectedKind = '';
  latestDetailsRequestId = 0;
  updateSelectionDom();
  detailsEl.removeAttribute('data-path');
  detailsEl.dataset.state = 'empty';
  detailsEl.textContent = '未选中条目。';
}

function updateSelectionDom(): void {
  for (const row of Array.from(tree.querySelectorAll<HTMLElement>('.tree-file'))) {
    if (row.dataset.path === selectedPath) row.dataset.selected = '1';
    else row.removeAttribute('data-selected');
  }
}

function selectEntry(path: string, kind: string): void {
  if (selectionDisabled || path.length === 0) return;
  const editable = extensions.some((suffix) => path.toLowerCase().endsWith(suffix.toLowerCase()));
  if (path === selectedPath && !notice.textContent && !editable) return;
  selectedPath = path;
  selectedKind = kind;
  selectionSerial++;
  selectRequest = 0;
  notice.textContent = '';
  if (editable) {
    selectRequest = author({ action: 'select', generation, path, sequence: selectionSerial });
  }
  updateSelectionDom();
  requestDetails(path, kind);
}

function requestDetails(path: string, kind: string, soft = false): void {
  detailsEl.dataset.path = path;
  if (!soft) detailsEl.dataset.state = 'loading';
  if (socket === null || socket.readyState !== WebSocket.OPEN) {
    latestDetailsRequestId = 0;
    detailsEl.dataset.state = 'error';
    detailsEl.textContent = '连接已断开';
    return;
  }
  const requestId = nextRequestId++;
  latestDetailsRequestId = requestId;
  // soft（assets-changed 驱动的同路径刷新）：保留现有 DOM，不重置为「加载中…」，避免详情闪烁。
  if (!soft) detailsEl.textContent = '加载中…';
  const message: CommandMessage = {
    type: 'command',
    requestId,
    command: 'asset-details',
    args: { path, kind },
  };
  socket.send(JSON.stringify(message));
}

function author(args: CommandMessage['args']): number {
  if (!enabled || socket?.readyState !== WebSocket.OPEN) return 0;
  const requestId = nextRequestId++;
  socket.send(JSON.stringify({ type: 'command', command: 'asset-authoring', requestId, args }));
  return requestId;
}

function openSceneAsset(path: string, explicitAction?: 'open' | 'add-mesh' | 'instantiate-scene'): void {
  if (!sceneEditing || !path || socket?.readyState !== WebSocket.OPEN || sceneRequest) return;
  sceneRequest = nextRequestId++;
  sceneActionPath = path;
  const action = explicitAction ?? (/\.scene$/i.test(path) ? 'open' : 'add-mesh');
  const command: CommandMessage = {
    type: 'command',
    requestId: sceneRequest,
    command: 'scene-asset-action',
    args: { action, path },
  };
  socket.send(JSON.stringify(command));
}

// ---- Drag to Inspector (ReferenceDrag preserved 100%) ----
let serial = 0;
let suppressClick = false;
let press: {
  x: number;
  y: number;
  path: string;
  gesture: string;
  request: number;
  version: string;
  ticket?: string;
  moved: boolean;
  sent: boolean;
} | null = null;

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
  // .scene / .mesh (incl. sourceless mesh-artifact) / .obj and reference assets all share the
  // ticket-confirmed drag channel so ImGuiEditorShell can route releases to ReferenceFields, Hierarchy, or SceneView.
  const gesture = String(++serial);
  press = {
    x: e.clientX,
    y: e.clientY,
    path,
    gesture,
    version: generation,
    moved: false,
    sent: false,
    request: author({ action: 'drag', generation, path, gesture }),
  };
});
tree.addEventListener('dragstart', (e) => e.preventDefault());
tree.addEventListener('dblclick', (e) => {
  const row = (e.target as Element)?.closest<HTMLElement>('.tree-file');
  const path = row?.dataset.path;
  if (!sceneEditing || !path || !/\.scene$/i.test(path)) return;
  openSceneAsset(path);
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
  if (e.key === 'Escape') {
    if (press) { press = null; suppressClick = true; }
    dismissMenu();
    return;
  }
  const activeTag = (document.activeElement as HTMLElement | null)?.tagName;
  if (activeTag === 'INPUT' || activeTag === 'TEXTAREA') return;
  const actionTarget = selectedPath || selectedDirectory;
  if (enabled && actionTarget && !isVirtualPath(actionTarget)) {
    if (e.key === 'F2') {
      e.preventDefault();
      showRenameDialog(actionTarget, Math.round(innerWidth * 0.4), Math.round(innerHeight * 0.35));
    } else if (e.key === 'Delete') {
      e.preventDefault();
      showDeleteDialog(actionTarget, Math.round(innerWidth * 0.4), Math.round(innerHeight * 0.35));
    }
  }
});

function requestCatalog(): void {
  catalogRequest = author({ action: 'catalog', paths: assets.filter((a) => a.kind === 'file').map((a) => a.path) });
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
    extensions = message.value.extensions ?? catalog.filter((i) => i.source === 'declared').map((i) => i.extension);
    labels = message.value.labels!;
    const label = detailsEl.querySelector<HTMLElement>('[data-asset-kind]');
    if (label) label.textContent = kindLabel(label.dataset.assetKind!, selectedPath);
    rootNew.hidden = !enabled || catalog.length === 0;
    renderTree();
    if (openAt) {
      showContextMenu(openAt);
      openAt = null;
    }
    return true;
  }
  if (createRequest && message.requestId === createRequest) {
    createRequest = 0;
    if (!message.ok) {
      notice.textContent = message.error.message;
      requestCatalog();
      return true;
    }
    const createdPath = message.value.path!;
    notice.textContent = `已创建：${createdPath}`;
    if (selectionSerial === beforeCreate) {
      filterInput.value = filterText = '';
      const parts = createdPath.split('/');
      for (let i = 1; i < parts.length; ++i) explicitOpen.set(parts.slice(0, i).join('/'), true);
      if (!lastCreateIsDirectory) {
        const kind = /\.cs$/i.test(createdPath) ? 'csharp-source' : /\.slang$/i.test(createdPath) ? 'shader-source' : 'file';
        selectEntry(createdPath, kind);
      } else {
        explicitOpen.set(createdPath, true);
      }
    }
    requestAssets();
    return true;
  }
  if (renameRequest && message.requestId === renameRequest) {
    renameRequest = 0;
    const oldTarget = renameTargetPath;
    renameTargetPath = '';
    if (!message.ok) {
      notice.textContent = message.error.message;
      return true;
    }
    const newPath = message.value.path!;
    notice.textContent = `已重命名为：${newPath}`;
    const rewritePath = (p: string): string => {
      if (!oldTarget || !p) return p;
      if (p === oldTarget) return newPath;
      if (p.startsWith(oldTarget + '/')) return newPath + p.slice(oldTarget.length);
      return p;
    };
    selectedPath = rewritePath(selectedPath);
    currentDirectory = rewritePath(currentDirectory);
    selectedDirectory = rewritePath(selectedDirectory);
    if (oldTarget) {
      const updatedOpen = new Map<string, boolean>();
      for (const [k, v] of explicitOpen.entries()) {
        updatedOpen.set(rewritePath(k), v);
      }
      explicitOpen.clear();
      for (const [k, v] of updatedOpen.entries()) explicitOpen.set(k, v);
    }
    requestAssets();
    return true;
  }
  if (moveRequest && message.requestId === moveRequest) {
    moveRequest = 0;
    const oldTarget = moveTargetPath;
    moveTargetPath = '';
    if (!message.ok) {
      notice.textContent = message.error.message;
      return true;
    }
    const newPath = message.value.path!;
    notice.textContent = `已移动到：${newPath}`;
    const rewritePath = (p: string): string => {
      if (!oldTarget || !p) return p;
      if (p === oldTarget) return newPath;
      if (p.startsWith(oldTarget + '/')) return newPath + p.slice(oldTarget.length);
      return p;
    };
    selectedPath = rewritePath(selectedPath);
    currentDirectory = rewritePath(currentDirectory);
    selectedDirectory = rewritePath(selectedDirectory);
    if (oldTarget) {
      const updatedOpen = new Map<string, boolean>();
      for (const [k, v] of explicitOpen.entries()) updatedOpen.set(rewritePath(k), v);
      explicitOpen.clear();
      for (const [k, v] of updatedOpen.entries()) explicitOpen.set(k, v);
    }
    requestAssets();
    return true;
  }
  if (deleteRequest && message.requestId === deleteRequest) {
    deleteRequest = 0;
    if (!message.ok) {
      notice.textContent = message.error.message;
      return true;
    }
    const deleted = message.value.path ?? '';
    notice.textContent = `已删除：${deleted}`;
    if (selectedPath === deleted || selectedPath.startsWith(deleted + '/')) clearSelection();
    if (currentDirectory === deleted || currentDirectory.startsWith(deleted + '/')) currentDirectory = '';
    requestAssets();
    return true;
  }
  if (revealRequest && message.requestId === revealRequest) {
    revealRequest = 0;
    if (!message.ok) {
      notice.textContent = message.error.message;
      return true;
    }
    notice.textContent = message.value.revealed
      ? `已在资源管理器中显示：${message.value.path}`
      : `目标路径：${message.value.path}`;
    return true;
  }
  if (artifactRequest && message.requestId === artifactRequest) {
    artifactRequest = 0;
    // reimport-artifact / sync-artifact（design.md D5）：受理或拒绝都只回显文本；
    // 受理后的真实完成由后端在主线程帧边界推 assets-changed 再触发本区重拉。
    const text = message.ok ? message.value.message ?? '已受理' : message.error.message;
    notice.textContent = text;
    for (const btn of Array.from(detailsEl.querySelectorAll<HTMLButtonElement>('button[data-artifact-action]'))) {
      btn.disabled = false;
    }
    if (selectedPath === artifactActionPath) showDetailsOutput(text);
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

// ---- Non-blocking DOM Context Menu & Inline Create / Rename / Delete Dialogs ----
function positionMenu(x: number, y: number): void {
  menu.style.left = '0px';
  menu.style.top = '0px';
  const rect = menu.getBoundingClientRect();
  const maxX = Math.max(4, innerWidth - rect.width - 6);
  const maxY = Math.max(4, innerHeight - rect.height - 6);
  const clampedX = Math.max(4, Math.min(x, maxX));
  const clampedY = y + rect.height + 6 > innerHeight ? Math.max(4, Math.min(y - rect.height, maxY)) : Math.max(4, y);
  menu.style.left = clampedX + 'px';
  menu.style.top = clampedY + 'px';
}

function dismissMenu(): void {
  menu.hidden = true;
  openAt = null;
}

function showCreateNameDialog(item: AssetMenuItem, directory: string, version: string, x: number, y: number): void {
  menu.replaceChildren();
  menu.hidden = false;
  const box = document.createElement('div');
  box.className = 'dialog-box';

  const title = document.createElement('div');
  title.className = 'dialog-path';
  title.textContent = `新建 ${item.menu}：${directory || 'CAResources'} /`;

  const row = document.createElement('div');
  row.className = 'dialog-row';
  const input = document.createElement('input');
  input.required = true;
  input.value = item.defaultName || 'NewAsset';
  input.placeholder = item.isDirectory ? '文件夹名' : '文件名';
  input.setAttribute('aria-label', '新资产名称');
  row.append(input);
  if (item.extension) {
    const ext = document.createElement('span');
    ext.className = 'menu-item-ext';
    ext.textContent = item.extension;
    row.append(ext);
  }

  const actions = document.createElement('div');
  actions.className = 'dialog-actions';
  const cancelBtn = document.createElement('button');
  cancelBtn.type = 'button';
  cancelBtn.textContent = '取消';
  cancelBtn.onclick = dismissMenu;
  const submitBtn = document.createElement('button');
  submitBtn.type = 'submit';
  submitBtn.className = 'primary';
  submitBtn.textContent = '创建';
  actions.append(cancelBtn, submitBtn);

  box.append(title, row, actions);
  menu.append(box);
  menu.onsubmit = (e) => {
    e.preventDefault();
    if (createRequest) return;
    beforeCreate = selectionSerial;
    lastCreateIsDirectory = item.isDirectory === true;
    createRequest = author({
      action: 'create',
      generation: version,
      directory,
      typeId: item.typeId,
      name: input.value.trim(),
    });
    dismissMenu();
  };
  positionMenu(x, y);
  input.focus();
  input.select();
}

function showRenameDialog(targetPath: string, x: number, y: number): void {
  menu.replaceChildren();
  menu.hidden = false;
  const segments = targetPath.split('/');
  const leaf = segments[segments.length - 1];
  const dot = leaf.lastIndexOf('.');
  const isFolder = directories.includes(targetPath);
  const stem = !isFolder && dot > 0 ? leaf.slice(0, dot) : leaf;
  const extText = !isFolder && dot > 0 ? leaf.slice(dot) : '';

  const box = document.createElement('div');
  box.className = 'dialog-box';
  const title = document.createElement('div');
  title.className = 'dialog-path';
  title.textContent = `重命名：${targetPath}`;

  const row = document.createElement('div');
  row.className = 'dialog-row';
  const input = document.createElement('input');
  input.required = true;
  input.value = stem;
  input.setAttribute('aria-label', '新名称');
  row.append(input);
  if (extText) {
    const ext = document.createElement('span');
    ext.className = 'menu-item-ext';
    ext.textContent = extText;
    row.append(ext);
  }

  const actions = document.createElement('div');
  actions.className = 'dialog-actions';
  const cancelBtn = document.createElement('button');
  cancelBtn.type = 'button';
  cancelBtn.textContent = '取消';
  cancelBtn.onclick = dismissMenu;
  const submitBtn = document.createElement('button');
  submitBtn.type = 'submit';
  submitBtn.className = 'primary';
  submitBtn.textContent = '重命名';
  actions.append(cancelBtn, submitBtn);

  box.append(title, row, actions);
  menu.append(box);
  menu.onsubmit = (e) => {
    e.preventDefault();
    if (renameRequest) return;
    const trimmed = input.value.trim();
    if (!trimmed) return;
    const submittedName =
      !isFolder && extText && !trimmed.toLowerCase().endsWith(extText.toLowerCase())
        ? trimmed + extText
        : trimmed;
    renameTargetPath = targetPath;
    renameRequest = author({ action: 'rename', path: targetPath, newName: submittedName });
    dismissMenu();
  };
  positionMenu(x, y);
  input.focus();
  input.select();
}

function showMoveDialog(targetPath: string, x: number, y: number): void {
  menu.replaceChildren();
  menu.hidden = false;
  const box = document.createElement('div');
  box.className = 'dialog-box';
  const title = document.createElement('div');
  title.className = 'dialog-path';
  title.textContent = `移动：${targetPath}`;

  const row = document.createElement('div');
  row.className = 'dialog-row';
  const input = document.createElement('input');
  input.placeholder = '目标目录（留空为 CAResources 根）';
  input.setAttribute('aria-label', '目标目录');
  const slash = targetPath.lastIndexOf('/');
  input.value = slash >= 0 ? targetPath.slice(0, slash) : '';
  const listId = 'move-dir-list';
  input.setAttribute('list', listId);
  const datalist = document.createElement('datalist');
  datalist.id = listId;
  const rootOpt = document.createElement('option');
  rootOpt.value = '';
  rootOpt.label = 'CAResources（根目录）';
  datalist.append(rootOpt);
  for (const dir of directories) {
    if (dir === targetPath || dir.startsWith(targetPath + '/')) continue;
    const opt = document.createElement('option');
    opt.value = dir;
    datalist.append(opt);
  }
  row.append(input, datalist);

  const actions = document.createElement('div');
  actions.className = 'dialog-actions';
  const cancelBtn = document.createElement('button');
  cancelBtn.type = 'button';
  cancelBtn.textContent = '取消';
  cancelBtn.onclick = dismissMenu;
  const submitBtn = document.createElement('button');
  submitBtn.type = 'submit';
  submitBtn.className = 'primary';
  submitBtn.textContent = '移动';
  actions.append(cancelBtn, submitBtn);

  box.append(title, row, actions);
  menu.append(box);
  menu.onsubmit = (e) => {
    e.preventDefault();
    if (moveRequest) return;
    moveTargetPath = targetPath;
    moveRequest = author({ action: 'move', path: targetPath, directory: input.value.trim() });
    dismissMenu();
  };
  positionMenu(x, y);
  input.focus();
  input.select();
}

function showDeleteDialog(targetPath: string, x: number, y: number): void {
  menu.replaceChildren();
  menu.hidden = false;
  const box = document.createElement('div');
  box.className = 'dialog-box';
  const warn = document.createElement('div');
  warn.className = 'dialog-warn';
  warn.textContent = `确定删除 "${targetPath}"？（将从磁盘移除）`;

  const actions = document.createElement('div');
  actions.className = 'dialog-actions';
  const cancelBtn = document.createElement('button');
  cancelBtn.type = 'button';
  cancelBtn.textContent = '取消';
  cancelBtn.onclick = dismissMenu;
  const confirmBtn = document.createElement('button');
  confirmBtn.type = 'submit';
  confirmBtn.className = 'danger';
  confirmBtn.textContent = '确认删除';
  actions.append(cancelBtn, confirmBtn);

  box.append(warn, actions);
  menu.append(box);
  menu.onsubmit = (e) => {
    e.preventDefault();
    if (deleteRequest) return;
    deleteRequest = author({ action: 'delete', path: targetPath });
    dismissMenu();
  };
  positionMenu(x, y);
  confirmBtn.focus();
}

function showContextMenu(target: MenuTarget): void {
  menu.replaceChildren();
  menu.onsubmit = (e) => e.preventDefault();
  menu.hidden = false;
  const version = generation;

  const addAction = (label: string, onClick: () => void, danger = false): void => {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = danger ? 'menu-item danger-item' : 'menu-item';
    btn.textContent = label;
    btn.onclick = onClick;
    menu.append(btn);
  };

  const canMutateTarget =
    target.targetPath !== '' &&
    !isVirtualPath(target.targetPath, target.targetFileKind) &&
    // 无源只读产物（artifact-* 种类）：编辑器侧禁写，前端不提供改名/移动/删除入口。
    !(target.targetFileKind !== undefined && isArtifactKind(target.targetFileKind));

  if (target.targetKind === 'file' && target.targetPath) {
    if (sceneEditing && /\.scene$/i.test(target.targetPath)) {
      addAction('打开场景', () => { dismissMenu(); openSceneAsset(target.targetPath, 'open'); });
      addAction('实例化到当前场景', () => { dismissMenu(); openSceneAsset(target.targetPath, 'instantiate-scene'); });
    } else if (sceneEditing && (/\.(obj|mesh)$/i.test(target.targetPath) || target.targetFileKind === 'mesh-artifact')) {
      addAction('添加到场景', () => { dismissMenu(); openSceneAsset(target.targetPath, 'add-mesh'); });
    }
    if (enabled && target.targetFileKind !== undefined && isArtifactKind(target.targetFileKind)) {
      addAction('提取独立副本 (Extract)', () => {
        dismissMenu();
        artifactActionPath = target.targetPath;
        artifactRequest = author({ action: 'extract-subasset', path: target.targetPath });
      });
    }
    if (enabled && canMutateTarget) {
      addAction('重命名 (F2)', () => showRenameDialog(target.targetPath, target.x, target.y));
      addAction('移动到目录…', () => showMoveDialog(target.targetPath, target.x, target.y));
      addAction('在资源管理器中显示', () => {
        dismissMenu();
        revealRequest = author({ action: 'reveal', path: target.targetPath });
      });
      addAction('删除 (Delete)', () => showDeleteDialog(target.targetPath, target.x, target.y), true);
    }
  } else if (target.targetKind === 'folder' && target.targetPath) {
    addAction('在右侧浏览此目录', () => { dismissMenu(); navigateDirectory(target.targetPath); });
    if (enabled && canMutateTarget) {
      addAction('重命名', () => showRenameDialog(target.targetPath, target.x, target.y));
      addAction('移动到目录…', () => showMoveDialog(target.targetPath, target.x, target.y));
      addAction('在资源管理器中显示', () => {
        dismissMenu();
        revealRequest = author({ action: 'reveal', path: target.targetPath });
      });
      addAction('删除文件夹', () => showDeleteDialog(target.targetPath, target.x, target.y), true);
    }
  }

  // Create catalog section (always accessible when assetAuthoring is enabled & directory isn't virtual)
  if (enabled && catalog.length > 0 && !target.directory.split('/').some(isLibraryDirectory)) {
    if (menu.childElementCount > 0) menu.append(document.createElement('hr'));
    let previous = '';
    for (const item of catalog) {
      const parts = item.menu.split('/');
      const title = parts.pop()!;
      const group = item.category || parts.join(' / ') || '创建';
      if (previous !== group) {
        const header = document.createElement('strong');
        header.textContent = `创建 · ${group}`;
        menu.append(header);
        previous = group;
      }
      const pick = document.createElement('button');
      pick.type = 'button';
      pick.dataset.typeId = item.typeId;
      const labelSpan = document.createElement('span');
      labelSpan.textContent = title;
      const extSpan = document.createElement('span');
      extSpan.className = 'menu-item-ext';
      extSpan.textContent = item.extension || '目录';
      pick.append(labelSpan, extSpan);
      pick.onclick = () => showCreateNameDialog(item, target.directory, version, target.x, target.y);
      menu.append(pick);
    }
  }

  if (menu.childElementCount > 0) menu.append(document.createElement('hr'));
  addAction('刷新', () => { dismissMenu(); requestAssets(); });

  positionMenu(target.x, target.y);
}

function askContextMenu(e: MouseEvent, target: Omit<MenuTarget, 'x' | 'y'>): void {
  if (createRequest || renameRequest || moveRequest || deleteRequest) return;
  if (!enabled && target.targetKind === 'blank') return;
  if (target.directory.split('/').some(isLibraryDirectory) && target.targetKind === 'blank') return;
  e.preventDefault();
  const fullTarget: MenuTarget = { ...target, x: e.clientX, y: e.clientY };
  if (enabled) {
    openAt = fullTarget;
    requestCatalog();
  } else {
    showContextMenu(fullTarget);
  }
}

rootNew.onclick = (e) => {
  e.stopPropagation();
  const rect = rootNew.getBoundingClientRect();
  askContextMenu(
    new MouseEvent('contextmenu', { clientX: rect.left, clientY: rect.bottom + 4 }),
    { directory: currentDirectory, targetKind: 'blank', targetPath: '' },
  );
};

tree.addEventListener('contextmenu', (e) => {
  const el = e.target as Element;
  const fileEl = el.closest<HTMLElement>('.tree-file');
  if (fileEl && fileEl.dataset.path) {
    const filePath = fileEl.dataset.path;
    const slash = filePath.lastIndexOf('/');
    const parentDir = slash >= 0 ? filePath.slice(0, slash) : '';
    askContextMenu(e, {
      directory: parentDir,
      targetKind: 'file',
      targetPath: filePath,
      targetFileKind: fileEl.dataset.kind,
    });
    return;
  }
  const folderCard = el.closest<HTMLElement>('.folder-card');
  if (folderCard && folderCard.dataset.dirPath) {
    askContextMenu(e, {
      directory: folderCard.dataset.dirPath,
      targetKind: 'folder',
      targetPath: folderCard.dataset.dirPath,
    });
    return;
  }
  const detailsNode = el.closest<HTMLElement>('.tree-dir > details');
  if (detailsNode && detailsNode.dataset.path) {
    askContextMenu(e, {
      directory: detailsNode.dataset.path,
      targetKind: 'folder',
      targetPath: detailsNode.dataset.path,
    });
    return;
  }
  askContextMenu(e, {
    directory: currentDirectory,
    targetKind: 'blank',
    targetPath: '',
  });
});

emptyEl.oncontextmenu = (e) => askContextMenu(e, { directory: '', targetKind: 'blank', targetPath: '' });
document.addEventListener('pointerdown', (e) => {
  const target = e.target as Node;
  if (!menu.contains(target) && target !== rootNew) dismissMenu();
});

// ---- Details Pane ----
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
  // 第一项 <dd> 必须为 details.path（TestCefWebPanel 过期丢弃测试直接读取 dl dd）。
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
  // ASSET-06（design.md D5）：导入产物的源-产状态 / GUID / 导入哈希 / 缓存状态（仅后端给了才显示，普通工程零变化）。
  if (details.sourceState !== undefined) {
    field('源-产状态', SOURCE_STATE_LABELS[details.sourceState] ?? details.sourceState);
  }
  if (details.assetGuid !== undefined && details.assetGuid !== '') {
    field('GUID', details.assetGuid);
  }
  if (details.productPath !== undefined && details.productPath !== '') {
    field('产物路径', details.productPath);
  }
  if (details.productExists !== undefined) {
    field('产物已水合', details.productExists ? '是' : '否');
  }
  if (details.importerId !== undefined && details.importerId !== '') {
    field('导入器', details.importerId);
  }
  if (details.importHash !== undefined && details.importHash !== '') {
    field('导入哈希', details.importHash, details.importHash);
  }
  if (details.cacheStatus !== undefined) {
    field('缓存状态', CACHE_STATUS_LABELS[details.cacheStatus] ?? details.cacheStatus);
  }
  if (details.readOnlyHint !== undefined && details.readOnlyHint !== '') {
    field('只读提示', details.readOnlyHint);
  }
  return list;
}

/** 详情区底部的操作回显（场景操作与异步产物动作共用；保持单一 <output>）。 */
function showDetailsOutput(text: string): void {
  let output = detailsEl.querySelector('output');
  if (!output) {
    output = document.createElement('output');
    detailsEl.append(output);
  }
  output.textContent = text;
}

function handleDetailsResult(message: ResultMessage): void {
  if (message.requestId !== latestDetailsRequestId) return;
  if (!message.ok) {
    detailsEl.dataset.state = 'error';
    detailsEl.textContent = `获取详情失败：${message.error.code} ${message.error.message}`;
    return;
  }
  const details = message.value as AssetDetails;
  if (details.path === undefined || details.path !== selectedPath) return;
  detailsEl.dataset.path = details.path;
  detailsEl.dataset.state = 'ready';
  detailsEl.replaceChildren(renderDetails(details));

  const path = details.path;
  const actionsBar = document.createElement('div');
  actionsBar.className = 'details-actions';
  const isArtifactEntry =
    details.sourceState !== undefined || details.importHash !== undefined || isArtifactKind(details.kind);
  // .scene/.obj 既有行为不变（第一按钮仍为「打开场景」/「添加网格」）；ASSET-06 新增无源 .mesh
  //（稀疏工程里只读网格产物，走有效资产根 add-mesh，产物未水合时不出入口）。
  const meshArtifact = /\.mesh$/i.test(path) && details.sourceState !== 'product-missing';
  if (sceneEditing && (/\.(scene|obj)$/i.test(path) || meshArtifact)) {
    const isScene = /\.scene$/i.test(path);
    const button = document.createElement('button');
    button.type = 'button';
    button.className = 'primary';
    button.textContent = isScene ? '打开场景' : /\.obj$/i.test(path) ? '添加网格' : '添加到场景';
    button.onclick = () => {
      if (socket?.readyState !== WebSocket.OPEN || sceneRequest) return;
      button.disabled = true;
      openSceneAsset(path, isScene ? 'open' : 'add-mesh');
    };
    actionsBar.append(button);
    if (isScene) {
      const instantiateBtn = document.createElement('button');
      instantiateBtn.type = 'button';
      instantiateBtn.dataset.sceneAction = 'instantiate-scene';
      instantiateBtn.textContent = '实例化到当前场景';
      instantiateBtn.onclick = () => {
        if (socket?.readyState !== WebSocket.OPEN || sceneRequest) return;
        instantiateBtn.disabled = true;
        openSceneAsset(path, 'instantiate-scene');
      };
      actionsBar.append(instantiateBtn);
    }
  }
  if (enabled && isArtifactEntry) {
    // 异步产物动作（design.md D5）：reimport-artifact 无源时后端零写盘返拉源指引；
    // sync-artifact 后台拉取验签水合，完成后后端推 assets-changed 重拉本区。
    const queueArtifactAction = (btn: HTMLButtonElement, action: 'reimport-artifact' | 'sync-artifact'): void => {
      if (socket?.readyState !== WebSocket.OPEN || artifactRequest) return;
      btn.disabled = true;
      artifactActionPath = path;
      artifactRequest = author({ action, path });
      if (!artifactRequest) btn.disabled = false;
    };
    if (details.sourceState !== 'product-missing') {
      const reimportBtn = document.createElement('button');
      reimportBtn.type = 'button';
      reimportBtn.dataset.artifactAction = 'reimport-artifact';
      reimportBtn.textContent = '重新导入';
      reimportBtn.title =
        details.sourceState === 'product-only' ? '无源只读产物：需先拉源后才能重新导入' : '后台重新导入该资产产物';
      reimportBtn.onclick = () => queueArtifactAction(reimportBtn, 'reimport-artifact');
      actionsBar.append(reimportBtn);
    }
    if (details.sourceState === 'product-missing' || details.productExists === false || details.cacheStatus === 'miss') {
      const syncBtn = document.createElement('button');
      syncBtn.type = 'button';
      syncBtn.dataset.artifactAction = 'sync-artifact';
      syncBtn.textContent = '从缓存拉取';
      syncBtn.title = '后台从缓存拉取该产物并验签水合';
      syncBtn.onclick = () => queueArtifactAction(syncBtn, 'sync-artifact');
      actionsBar.append(syncBtn);
    }
  }
  // 无源只读产物（稀疏工程）禁用改名/定位以外的写入口（后端也会拒写）。
  const readOnlyArtifact = isArtifactEntry && details.sourceState !== undefined && details.sourceState !== 'with-source';
  if (enabled && !isVirtualPath(path, details.kind) && !readOnlyArtifact) {
    const renameBtn = document.createElement('button');
    renameBtn.type = 'button';
    renameBtn.textContent = '重命名';
    renameBtn.onclick = (e) => {
      const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
      showRenameDialog(path, r.left, r.bottom + 4);
    };
    const revealBtn = document.createElement('button');
    revealBtn.type = 'button';
    revealBtn.textContent = '定位';
    revealBtn.onclick = () => {
      revealRequest = author({ action: 'reveal', path });
    };
    actionsBar.append(renameBtn, revealBtn);
  }
  if (actionsBar.childElementCount > 0) {
    detailsEl.prepend(actionsBar);
  }
}

function handleResult(message: ResultMessage): void {
  if (handleAuthoring(message)) return;
  if (sceneRequest && message.requestId === sceneRequest) {
    sceneRequest = 0;
    const text = message.ok ? message.value.message ?? '' : message.error.message;
    notice.textContent = text;
    if (selectedPath === sceneActionPath) {
      for (const btn of Array.from(detailsEl.querySelectorAll<HTMLButtonElement>('button'))) {
        btn.disabled = false;
      }
      showDetailsOutput(text);
    }
    return;
  }
  if (latestDetailsRequestId !== 0 && message.requestId === latestDetailsRequestId) {
    handleDetailsResult(message);
    return;
  }
  if (message.requestId !== latestRequestId) return;
  if (!message.ok) {
    renderAssetError(message.error.code, message.error.message);
    return;
  }
  if (message.value.assets !== undefined) {
    renderAssets(message.value.assets, message.value.directories);
  }
}

function handleEvent(message: EventMessage): void {
  if (message.event !== 'assets-changed') return;
  thumbRevision++;
  const fields = message.fields as AssetChangedFields;
  countEl.textContent = `资产变化：新增 ${fields.added}、移除 ${fields.removed} 条，重拉中…`;
  if (fields.added === 0 && fields.removed === 0) {
    dismissMenu();
    press = null;
  }
  // ASSET-06（design.md D5）：同路径状态切换（如 sync-artifact 水合后 product-missing → product-only）
  // 后端也会推 assets-changed；此时若详情区正打开，必须自动重拉详情（缩略图版本号已在上方递增）。
  if (selectedPath !== '' && isDetailsShown() && socket?.readyState === WebSocket.OPEN) {
    requestDetails(selectedPath, selectedKind, true);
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
  catalogRequest = selectRequest = createRequest = renameRequest = moveRequest = deleteRequest = revealRequest = 0;
  artifactRequest = 0;
  artifactActionPath = '';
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
  directories = [];
  currentDirectory = '';
  selectedDirectory = '';
  clearSelection();
  tree.replaceChildren();
  tree.hidden = true;
  errorEl.hidden = true;
  emptyEl.hidden = false;
  emptyEl.textContent = '尚未加载资产列表。';
  countEl.textContent = '';
  renderBreadcrumbs();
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
  ws.onerror = () => setStatus('连接错误', 'error');
  ws.onclose = (event: CloseEvent) => {
    setStatus(`已断开（code=${event.code}）`, 'warn');
    if (latestDetailsRequestId !== 0 && detailsEl.textContent === '加载中…') {
      detailsEl.dataset.state = 'error';
      detailsEl.textContent = '连接已断开';
    }
  };
}

function setViewMode(next: 'grid' | 'list'): void {
  viewMode = next;
  viewGridBtn.dataset.active = next === 'grid' ? '1' : '0';
  viewListBtn.dataset.active = next === 'list' ? '1' : '0';
  if (cachedContentPane) cachedContentPane.dataset.view = next;
}

viewGridBtn.addEventListener('click', () => setViewMode('grid'));
viewListBtn.addEventListener('click', () => setViewMode('list'));
tileScaleInput.addEventListener('input', () => {
  const px = Number(tileScaleInput.value);
  document.documentElement.style.setProperty('--tile-size', `${px}px`);
  setViewMode(px <= 52 ? 'list' : 'grid');
});

refreshButton.addEventListener('click', () => {
  thumbRevision++;
  requestAssets();
});
filterInput.addEventListener('input', () => {
  filterText = filterInput.value;
  renderTree();
});

tree.addEventListener('click', (event) => {
  if (suppressClick && event.detail !== 0) {
    suppressClick = false;
    return;
  }
  const target = event.target as Element | null;
  const row = target === null ? null : target.closest('.tree-file');
  if (row === null) return;
  selectEntry(row.getAttribute('data-path') ?? '', row.getAttribute('data-kind') ?? '');
});

connect();
