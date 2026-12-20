# 执行记录

基线 c1589d6，目标 12-20 23:45（北京时间）。本地证据目录 out/mat/3/。

## 前审

m3plan 指出原工程无资产生成器，隔离编译副本只复制原输入。选择独立工程和原 Shader 根，避免把可选依赖带给原工程。m3criteria 指出跨端相同或仅比较集合会漏掉一致错误和重复绘制。修订设计中的输入序列与任务 2.1～2.2，正反序核对每键次数和逐状态像素，复用现有帧与零尺寸断言，失效案例显式复建同路径。

两位审查者均同意冻结，openspec validate demonstrate-ecs-material-routing --strict 通过。独立阶段初始选择 2、3，仅增删 1。

## 实施与验收

独立 EcsMaterialGallery 工程编入 Samples/RenderGallery/Ecs 的收集和录图逻辑，保留原工程文件、CAResources 与输入清单。应用只调用公开 API，宿主执行提交。测试侧驱动同一个 World 变更，记录查询、绘制、独立候选、诊断及共享值。

- build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 退出 0，logs/build.log 含 BUILD SUCCESSFUL。任务 2.4 条件未触发。原 RenderGallery 工程与编译输入无变更，不声明执行了 --script-compiler。
- python -B Tools/check_render_gallery.py 退出 0，logs/gallery.log。原三例 12 次宿主运行、两端和两种视口各两种创建次序共 8 次新运行。输出 tmp/render-gallery/run-ryexp4yg，每次有唯一 result.json、host.log、test_output PNG，新工程另有 ecs.txt。每个顺序逐项校验 11 个非零尺寸状态和零尺寸无执行、跨后端通道差上限 1、同后端整图一致。
- 以 forward/vulkan-ecs-game 为例，实体 1 换类时切入 foliage，标记集合 2、3 → 2、3、1 → 2、3。登记替换后仅 1、2、4 绘制，3 报 stale-foliage，9 报 conflict。网页内可切换本次真实读回的五张 PNG，node --check docs/design/handbook.js 返回 0。

m3post 独立核对 20 份报告和 112 张 PNG、ECS 多重集合、实际绘制数、零尺寸、程序集与手册图片。ECS 跨端峰差 0，原 material 为 1，texture 和 triangle 为 0。支持归档，已清除 handbook.js 文件末空行。构建有 MSB3277、生成绑定 CS0162 警告。
