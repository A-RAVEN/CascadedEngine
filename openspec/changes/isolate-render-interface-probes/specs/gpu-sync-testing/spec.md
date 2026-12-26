## ADDED Requirements

### Requirement: 公共接口头与普通构建不得暴露测试专用探针或故障注入

引擎公共接口目录（`Interface/` 与 `CACore/header/`）MUST NOT 包含测试专用探针声明、依赖追踪导出宏或故障注入开关（如 `CA_SHADER_LIFETIME_PROBES` 分支）。普通生产构建（`CA_SHADER_LIFETIME_PROBES=OFF`）的渲染后端 DLL MUST NOT 导出测试专用探针符号，后端生产源码 MUST NOT 通过相对路径反向包含 `Tools/` 目录中的测试头文件。

#### Scenario: 静态封装守卫拦截公共头与反向包含越界

- **WHEN** 对仓库运行接口封装守卫检查，并分别构造在 `Interface/` 公共头重新加入 `CA_SHADER_LIFETIME_PROBES` 或在后端源码重新加入 `Tools/` 相对路径包含的反例
- **THEN** 正常仓库状态退出码为 0；任一反例均以非零退出并点名违规文件与符号

#### Scenario: 普通生产构建不导出测试专用探针符号

- **WHEN** 在普通构建（`CA_SHADER_LIFETIME_PROBES=OFF`）下检查 `D3D12RenderBackend.dll` 与 `VulkanRenderBackend.dll` 的导出表
- **THEN** 两后端 DLL 均不含 `InstallGraphDependencyProbe` 及其他测试专用探针导出，且普通双后端静默 GPU 回归与绑定检查全部通过

#### Scenario: 探针构建保留完整同步与内存观测能力

- **WHEN** 显式开启 `CA_SHADER_LIFETIME_PROBES=ON` 构建并运行既有依赖探针与受控预算回归
- **THEN** 探针构建下的同步依赖、队列门控与预算压力测试均能正常采集轨迹并通过独立核验，无能力回退
