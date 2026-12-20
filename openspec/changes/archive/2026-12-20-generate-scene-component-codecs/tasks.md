## 1. 声明和生成

- [x] 1.1 [P] [US1] 在独立包和游戏夹具声明 BoxCollider 与刚体配置，准备乱序手写 JSON、非零默认值和逐字段修改期望，比较原值及其余字段。
- [x] 1.2 [P] [US2] 为非法 ID、版本、同程序集重复、只读及不支持成员、隐藏状态和非法枚举声明建立负例，核对诊断位置。
- [x] 1.3 [US1] 定义标记、生成清单与字段访问契约，复用 AssetGenerator 的类型分析并实现失败诊断。
- [x] 1.4 [US1] 生成五类字段的读写、默认构造、枚举描述和副本修改入口，验证无资产工厂或反射路径。
- [x] 1.5 [US1] 禁用反射序列化，独立验证编码与解码，覆盖非法枚举、向量类型与长度、超界整数、非有限数及字段缺失、重复或多余。运行 Tools/check_scene_components.py 核对具体字段和 ID、生成代码和独立读者。

## 2. 版本登记

- [x] 2.1 [US2] 接入游戏及包的显式清单汇总，允许不同 ID 的同短名类型，拒绝跨程序集重复 ID。
- [x] 2.2 [US2] 验证启动、失败候选回滚和成功重试，检查退休上下文可回收并复跑 python -B Tools/check_asset_codecs.py。Tools/check_game_modules.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo --components 在实际编辑器中单独触发两个包的 ID 冲突，检查双方诊断、旧版仍能读写和修正后激活、退休及失败候选均回收。原模块依赖失败和试玩检查保留。
- [x] 2.3 [US1] [US2] 编译验证与修复，运行 `build.bat`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
