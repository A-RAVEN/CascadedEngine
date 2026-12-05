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
  | 'asset-details';

/**
 * 资产条目（PROTOCOL.md 2.6）：**只有 path + kind 两个字段**（2026-11-25 用户裁定：条目不加强制的固定元数据，
 * 提供者决定显示什么、浏览器忠实渲染）。unified-content-resource-model D6：`path` 一律相对**内容根 CAResources**
 * （单一基准，删「数据型相对资源根 / 源型相对工程根」双基准）；`source-omitted` 例外 —— 它的 path 是取回目录
 * （相对工程根）。path 同时是条目的稳定标识。产物按 kind 隐藏（shader-library / script / texture / mesh）。
 */
export interface AssetEntry {
  path: string;
  kind: string;
}

/**
 * `asset-details` 的响应值（PROTOCOL.md 2.7）：列表载荷不带详情，选中条目后才按需拉取。
 * 文件类给 `sizeBytes` / `modifiedUtc`；`shader-module` 给 `library` / `sourcePath` / `sourceExists`
 *（虚拟路径不对应磁盘文件）。`exists` 对虚拟模块 = 其源文件是否存在。
 */
export interface AssetDetails {
  path: string;
  kind: string;
  exists: boolean;
  sizeBytes?: number;
  modifiedUtc?: string;
  library?: string;
  sourcePath?: string;
  sourceExists?: boolean;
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
  };
}

/** S→C welcome：objects 是当前仍有效的对象快照（首切片 0 或 1 个）。 */
export interface WelcomeMessage {
  type: 'welcome';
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
  | 'E_ASSET_DETAILS';

export interface ResultOk {
  type: 'result';
  requestId: number;
  ok: true;
  /**
   * `asset-details` 的 `value` **本身就是详情对象**（PROTOCOL.md 2.4 / 2.7：`value = AssetDetails`）；
   * 其余命令的 `value` 各带自己的外壳键。两套形状按发起命令区分（客户端按 requestId 配对）。
   */
  value: {
    object?: EditorObject;
    objects?: EditorObject[];
    assets?: AssetEntry[];
    path?: string;
    kind?: string;
    exists?: boolean;
    sizeBytes?: number;
    modifiedUtc?: string;
    library?: string;
    sourcePath?: string;
    sourceExists?: boolean;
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
