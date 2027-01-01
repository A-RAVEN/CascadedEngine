// 编辑器命令协议 v1 的 TypeScript 镜像 —— 唯一事实源是
// Scripting/Managed/Editor/PROTOCOL.md；字段名与错误码必须逐字一致（改协议先改那份，再改本文件与 C# 记录）。
// 本文件只放类型与常量，不含 DOM / 网络逻辑。

export const PROTOCOL_VERSION = 1 as const;
export const DEFAULT_PORT = 18390;

/** 可编辑对象：服务创建的目标窗口登记为编号 1。 */
export interface EditorObject {
  id: number;
  title: string;
  width: number;
  height: number;
}

export type CommandName =
  | 'get-object'
  | 'list-objects'
  | 'set-title'
  | 'set-size'
  | 'undo'
  | 'list-assets'
  | 'asset-details'
  | 'scene-asset-action'
  | 'asset-authoring'
  // ANIM-03 / RENDER-02（PROTOCOL.md 2.3/2.4）：只读动画拓扑自省与单实例 CEF 面板模式切换（非对象作用域）。
  | 'anim-inspect'
  | 'set-cef-mode'
  // editor-agent-control（PROTOCOL.md 2.8）：agent 控制命令，非对象作用域，受门控 CASCADED_EDITOR_AGENT 约束。
  | 'ui-screenshot'
  | 'ui-action'
  | 'ui-query';

/** agent 命令门控（PROTOCOL.md 2.8）：进程环境变量，默认关（`1` = 开）。 */
export const AGENT_GATE_VARIABLE = 'CASCADED_EDITOR_AGENT';

/** ui-screenshot 的 target 前缀：`window` = 整帧，`panel:<ImGui 窗口名>` = 按窗矩形裁剪。 */
export const AGENT_TARGET_WINDOW = 'window';
export const AGENT_TARGET_PANEL_PREFIX = 'panel:';

/** ui-action 的 action 取值（由 args 里给 target 还是 expression 决定）。 */
export type AgentActionName = 'select-tab' | 'page-eval';

/** ui-query 的分组（三套来源格式各异，字段名保留来源原命名，见 PROTOCOL.md 2.8）。 */
export interface AgentQueryValue {
  tick: number;
  cpp: Record<string, string | number>;
  shell: Record<string, string | number>;
  page: Record<string, string | number>;
}

/** ui-screenshot 的 value（PNG 绝对路径 + 尺寸）。 */
export interface AgentScreenshotValue {
  path: string;
  width: number;
  height: number;
}

/** ui-action 的 value：select-tab 带 window/selected，page-eval 只带 result。 */
export interface AgentActionValue {
  action: AgentActionName;
  window?: string;
  selected?: string;
  result?: unknown;
}

/**
 * 资产条目（PROTOCOL.md 2.6）：**只有 path + kind 两个字段**（2026-11-25 用户裁定：条目不加强制的固定元数据，
 * 提供者决定显示什么、浏览器忠实渲染）。unified-content-resource-model D6：`path` 一律相对**内容根 CAResources**
 * （单一基准，删「数据型相对资源根 / 源型相对工程根」双基准）；`source-omitted` 例外 —— 它的 path 是取回目录
 * （相对工程根）。path 同时是条目的稳定标识。产物按 kind 隐藏（shader-library / script / texture / mesh）。
 */
/** 1:N 多产物源下的只读子资产条目（ANIM-01 D5）。 */
export interface AssetSubEntry {
  path: string;
  kind: string;
  subAssetKey: string;
  displayName: string;
  assetGuid: string;
  readOnly: boolean;
}

export interface AssetEntry {
  path: string;
  kind: string;
  subAssets?: AssetSubEntry[];
  productOnly?: boolean;
}

/**
 * `asset-details` 的响应值（PROTOCOL.md 2.7）：列表载荷不带详情，选中条目后才按需拉取。
 * 文件类给 `sizeBytes` / `modifiedUtc`；`shader-module` 给 `library` / `sourcePath` / `sourceExists`
 *（虚拟路径不对应磁盘文件）。`exists` 对虚拟模块 = 其源文件是否存在。
 */
export type AssetCreatorSource = 'builtin' | 'declared' | 'custom';

export interface AssetMenuItem {
  typeId: string;
  version: number;
  extension: string;
  menu: string;
  icon: string;
  category?: string;
  defaultName?: string;
  isDirectory?: boolean;
  source?: AssetCreatorSource;
}

/**
 * `asset-details` 的产物状态（ASSET-06 / design.md D5，纯加法可选字段；与 PROTOCOL.md 2.7 逐字一致）：
 * `with-source` = 源文件在 `CAResources/` 存在；`product-only` = 稀疏无源只读产物（源缺失、产物在盘）；
 * `product-missing` = 清单已登记但磁盘未水合（此时 `exists: false` 是合法例外，可「从缓存拉取」）。
 */
export type AssetSourceState = 'with-source' | 'product-only' | 'product-missing';
export const ASSET_SOURCE_STATES = ['with-source', 'product-only', 'product-missing'] as const;

/** `asset-details.cacheStatus`（ASSET-06 / design.md D5）：unknown=未探测，hit/miss=DDC 查得/未命中，unavailable=DDC 不可用。 */
export type AssetCacheStatus = 'unknown' | 'hit' | 'miss' | 'unavailable';
export const ASSET_CACHE_STATUSES = ['unknown', 'hit', 'miss', 'unavailable'] as const;

export interface AssetDetails {
  path: string;
  kind: string;
  exists: boolean;
  sizeBytes?: number;
  modifiedUtc?: string;
  library?: string;
  sourcePath?: string;
  sourceExists?: boolean;
  /**
   * ASSET-06（design.md D5）纯加法可选字段：导入产物条目的身份与源-产/缓存状态。
   * 无 `AssetArtifacts.json` 的普通工程不出现这些字段（前端按缺省渲染，零回归）。
   */
  assetGuid?: string;
  sourceState?: AssetSourceState;
  cacheStatus?: AssetCacheStatus;
  productPath?: string;
  productExists?: boolean;
  importHash?: string;
  importerId?: string;
  readOnlyHint?: string;
}

/**
 * 源种类（PROTOCOL.md 2.6，与 C# 的 EditorProtocol.AssetKindShaderSource / AssetKindCSharpSource /
 * AssetKindShaderSourceMissing 逐字一致）：**path 仍是相对内容根**（Unified 模型起不再有第二套基准）。
 */
export const SOURCE_KINDS = ['shader-source', 'csharp-source', 'shader-source-missing'] as const;

/**
 * 标记种类（PROTOCOL.md 2.6，与 C# 的 EditorProtocol.AssetKindShaderSourceMissing / AssetKindSourceOmitted
 * 逐字一致）：shader-source-missing = 历史上编译进库、现在找不到源文件的路径（仍产条目）；
 * source-omitted = 本批明示略去的生成绑定源目录（path 是取回目录，相对工程根）。
 */
export const SHADER_SOURCE_MISSING_KIND = 'shader-source-missing';
export const SOURCE_OMITTED_KIND = 'source-omitted';

/**
 * shLib 编译模块的虚拟条目种类（asset-browser-v2 / PROTOCOL.md 2.6）：`path` = 库文件名 + `/` +
 * 相对内容根的源路径（如 `VulkanShaderLibrary.shLib/Shaders/FinalBlit.slang`），仅作树分组与
 * `asset-details` 查询键，不对应磁盘文件。平铺的 shader-source 条目与它并存（重复是语义不是冗余）。
 */
export const SHADER_MODULE_KIND = 'shader-module';

/**
 * 稀疏无源工程中导入产物的只读投影种类（ASSET-06 editor-asset-browser / PROTOCOL.md 2.6，
 * 与 C# 侧逐字一致）：`.tex` → `texture-artifact`、`.mesh` → `mesh-artifact`、`.aud` → `audio-artifact`、
 * 其余已登记导入产物 → `artifact-readonly`。它们**不是**产物隐藏种类（PRODUCT_KINDS 只隐藏有源工程的
 * `texture`/`mesh`/`script`/`shader-library`），因此稀疏工程里可见、可选中并触发 `asset-details`。
 */
export const TEXTURE_ARTIFACT_KIND = 'texture-artifact';
export const MESH_ARTIFACT_KIND = 'mesh-artifact';
export const AUDIO_ARTIFACT_KIND = 'audio-artifact';
export const SKELETON_ARTIFACT_KIND = 'skeleton-artifact';
export const ANIMATION_ARTIFACT_KIND = 'animation-artifact';
export const ARTIFACT_READONLY_KIND = 'artifact-readonly';
export const ARTIFACT_KINDS = [
  TEXTURE_ARTIFACT_KIND,
  MESH_ARTIFACT_KIND,
  AUDIO_ARTIFACT_KIND,
  SKELETON_ARTIFACT_KIND,
  ANIMATION_ARTIFACT_KIND,
  ARTIFACT_READONLY_KIND,
] as const;

/** 是否属于导入产物的只读投影种类（无源只读条目：前端据此禁用改名/移动/删除等写菜单）。 */
export function isArtifactKind(kind: string): boolean {
  return (ARTIFACT_KINDS as readonly string[]).includes(kind);
}

/**
 * 资产页握手测试门控（PROTOCOL.md §5）：从 URL 查询参数 `assetV2` 读，仅测试用于构造红态
 *（off-selection / off-filter / off-modules 逐特性禁用前端行为）；生产前端不设时全部启用。
 */
export type AssetV2Gate = 'off-selection' | 'off-filter' | 'off-modules';
export const ASSET_V2_QUERY_KEY = 'assetV2';

/** 解析 URL 查询串里的资产页门控；不认识的取值按「未设置」处理（全部启用）。 */
export function readAssetV2Gate(search: string): AssetV2Gate | null {
  const value = new URLSearchParams(search).get(ASSET_V2_QUERY_KEY);
  return value === 'off-selection' || value === 'off-filter' || value === 'off-modules' ? value : null;
}

/** 判断条目是否属于「源种类」（种类名与中文显示用；path 基准已统一，不参与路径解读）。 */
export function isSourceKind(kind: string): boolean {
  return (SOURCE_KINDS as readonly string[]).includes(kind);
}

/** C→S hello：连接后第一条消息，收到 welcome 之前不能发 command。 */
export interface HelloMessage {
  type: 'hello';
  protocolVersion: typeof PROTOCOL_VERSION;
}

/** C→S command：requestId 由客户端分配（≥1），服务端原样回填。 */
export interface CommandMessage {
  type: 'command';
  requestId: number;
  command: CommandName;
  objectId?: number;
  args?: {
    title?: string;
    width?: number;
    height?: number;
    /** asset-details：条目在 list-assets 结果里的 path + kind（两者必带）。 */
    path?: string;
    kind?: string;
    action?:
      | 'open'
      | 'add-mesh'
      | 'instantiate-scene'
      | 'catalog'
      | 'create'
      | 'select'
      | 'drag'
      | 'rename'
      | 'move'
      | 'delete'
      | 'reveal'
      // ASSET-06（design.md D5）+ ANIM-01（D5）：异步产物与子资产提取动作。
      | 'reimport-artifact'
      | 'sync-artifact'
      | 'extract-subasset';
    /** sync-artifact 可选强制重拉（覆盖本地不符产物）。 */
    force?: boolean;
    generation?: string;
    paths?: string[];
    sequence?: number;
    typeId?: string;
    directory?: string;
    name?: string;
    newName?: string;
    gesture?: string;
    ticket?: string;
    /** anim-inspect（PROTOCOL.md 2.3）：可选目标实体 ID 与输出格式（json / mermaid）。 */
    entityId?: string;
    format?: 'json' | 'mermaid';
    /** set-cef-mode（PROTOCOL.md 2.3）：单实例 CEF 面板目标模式（assets / anim-graph）。 */
    mode?: 'assets' | 'anim-graph';
    /**
     * agent 命令（PROTOCOL.md 2.8）：`ui-screenshot` 的 target = `window` / `panel:<窗口名>`；
     * `ui-action` 的 target = 要切换到的页签所属 ImGui 窗口名（select-tab）。
     */
    target?: string;
    /** ui-action 的页面求值表达式（page-eval）；与 target 二选一。 */
    expression?: string;
    /** 仅测试用红态构造字段（wrong-src / no-inject / stale-query），生产客户端不设。 */
    selftest?: string;
  };
}

/** S→C welcome：objects 是当前仍有效的对象快照（首切片 0 或 1 个）。 */
export interface WelcomeMessage {
  type: 'welcome';
  sceneEditing?: boolean;
  assetAuthoring?: boolean;
  assetDrag?: boolean;
  protocolVersion: number;
  objects: EditorObject[];
}

export type ErrorCode =
  | 'E_PROTOCOL_VERSION'
  | 'E_UNKNOWN_OBJECT'
  | 'E_OBJECT_INVALIDATED'
  | 'E_INVALID_ARG'
  | 'E_UNDO_EMPTY'
  | 'E_BAD_MESSAGE'
  | 'E_ASSET_ROOT'
  | 'E_ASSET_DETAILS'
  | 'E_SCENE_EDIT'
  | 'E_ASSET_AUTHORING'
  // editor-agent-control（PROTOCOL.md 2.8 / 第 3 节）：agent 门控关（或 C++ agent 侧未就绪 / 应答超时）；
  // ui-screenshot 时目标窗口最小化（捕获无内容，不回空图或旧图）。
  | 'E_AGENT_DISABLED'
  | 'E_AGENT_MINIMIZED';

export interface ResultOk {
  type: 'result';
  requestId: number;
  ok: true;
  /**
   * `asset-details` 的 `value` **本身就是详情对象**（PROTOCOL.md 2.4 / 2.7：`value = AssetDetails`）；
   * 其余命令的 `value` 各带自己的外壳键。两套形状按发起命令区分（客户端按 requestId 配对）。
   */
  value: {
    message?: string;
    object?: EditorObject;
    objects?: EditorObject[];
    assets?: AssetEntry[];
    directories?: string[];
    revealed?: boolean;
    generation?: string;
    items?: AssetMenuItem[];
    ticket?: string;
    extensions?: string[];
    labels?: Record<string, string>;
    typeId?: string;
    sequence?: number;
    path?: string;
    kind?: string;
    exists?: boolean;
    sizeBytes?: number;
    modifiedUtc?: string;
    library?: string;
    sourcePath?: string;
    sourceExists?: boolean;
    /** ASSET-06 纯加法字段（asset-details 的 value 即详情对象，见 design.md D5）。 */
    assetGuid?: string;
    sourceState?: AssetSourceState;
    cacheStatus?: AssetCacheStatus;
    productPath?: string;
    productExists?: boolean;
    importHash?: string;
    importerId?: string;
    readOnlyHint?: string;
    /** ui-screenshot（PROTOCOL.md 2.8）：PNG 绝对路径与尺寸。 */
    width?: number;
    height?: number;
    /** ui-action：select-tab 的 window/selected，page-eval 的 result。 */
    action?: AgentActionName;
    window?: string;
    selected?: string;
    result?: unknown;
    /** set-cef-mode（PROTOCOL.md 2.4）：切换后的 CEF 面板模式真值。 */
    mode?: 'assets' | 'anim-graph';
    /** ui-query：壳帧号 + 三组聚合（字段名保留来源原命名）。 */
    tick?: number;
    cpp?: Record<string, string | number>;
    shell?: Record<string, string | number>;
    page?: Record<string, string | number>;
  };
}

export interface ResultError {
  type: 'result';
  requestId: number;
  ok: false;
  error: { code: ErrorCode | string; message: string };
}

export type ResultMessage = ResultOk | ResultError;

/** 对象事件的字段：只含本次变化的字段（title / width / height 的子集）。 */
export type ObjectChangedFields = Partial<Pick<EditorObject, 'title' | 'width' | 'height'>>;

/** assets-changed 的字段：本次枚举相对上次快照的条目增删数（不携带条目本体）。 */
export interface AssetChangedFields {
  added: number;
  removed: number;
}

/**
 * S→C event（PROTOCOL.md 2.5）：object-changed 的 fields 只含本次变化字段；object-invalidated 的
 * fields 为 {}；assets-changed 的 fields 是 { added, removed }。**objectId 只在对象事件上存在**
 *（assets-changed 不带，客户端不得因缺它而拒绝这条事件）。
 */
export interface EventMessage {
  type: 'event';
  event: 'object-changed' | 'object-invalidated' | 'assets-changed';
  objectId?: number;
  fields: ObjectChangedFields | AssetChangedFields;
}

export type ServerMessage = WelcomeMessage | ResultMessage | EventMessage;

/** 面板控件与协议命令的一一对应（PROTOCOL.md §5）。 */
export const UI_TO_COMMAND = {
  status: 'hello / welcome',
  title: 'set-title',
  size: 'set-size',
  undo: 'undo',
  log: 'event',
  invalidatedBanner: 'object-invalidated',
  assets: 'list-assets',
} as const;
