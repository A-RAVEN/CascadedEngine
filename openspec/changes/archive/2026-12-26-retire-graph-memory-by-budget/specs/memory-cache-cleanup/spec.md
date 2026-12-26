## MODIFIED Requirements

### Requirement: Swapchain 重建时清除依赖缓存

窗口重建或释放交换链时，后端 SHALL 在销毁每个旧 imageView 前解除所有引用它的缓存条目，包括依赖它的 framebuffer。其他仍存活且不依赖旧 view 的条目 SHALL 继续有效。整后端退出时可统一释放其缓存。

#### Scenario: 多次 resize 不累积缓存

- **WHEN** 用户多次 resize 窗口并重新呈现
- **THEN** 每代实际废弃 view 的依赖在 view 销毁前清除，缓存中不随 resize 次数累计旧代 framebuffer

#### Scenario: 无关附件仍可绘制

- **WHEN** 释放或重建窗口时同一后端还持有不依赖该窗口的外部附件组合
- **THEN** 无关组合仍可命中原有缓存并正确绘制
