# ReSTIR PT

ReSTIR PT 图用 DI pass 计算背景、主表面自发光和直接光，PT pass 计算间接光。PT 按 local、temporal、spatial 三次射线 dispatch 执行，最终着色在 spatial 中完成。Local 保存每像素的蓄水池和随机数状态，temporal 接续随机序列并原位更新该像素的蓄水池。首帧、关闭 temporal 或间接跳数为 0 时跳过 temporal dispatch。**Indirect only** 可单独查看间接光，**Temporal reuse** 和 **Spatial reuse** 可独立切换。

## Local 候选

每个有效像素每帧从主表面出发采一条 BSDF 随机游走。**Max indirect bounces** 默认 3，设为 0 时只输出 DI。从第一个次表面起，每个顶点尝试两种候选光路：

- 显式采灯（NEE），评估可见性、BSDF 和光源贡献。
- 使用该顶点的 BSDF 散射射线，评估命中发光表面或逃逸到环境的贡献。同一条射线也用于继续随机游走。

两种技术按各自 PDF 做 balance MIS，delta 散射命中光源时使用完整权重。每个候选的 RGB 估计为前缀吞吐量乘以该顶点的光照估计。Local 以亮度为权重流式选样，所选 RGB 乘以“累计亮度 / 所选亮度”后，在期望上恢复各候选贡献之和。一次初始游走记为一个 M，包括整条游走贡献为零的情况。

## Temporal 和 spatial 复用

Local 记录随机种子、所选光路的深度和端点采样方式。在通往该深度的路径上，取第一条满足以下条件的边，将其终点记为重连顶点：

- 两端粗糙度都达到 **Min reconnection roughness**，且两端材质均没有 delta 波瓣。
- 边长大于 **Min reconnection distance**，单位为场景世界坐标。默认粗糙度阈值为 0.2，距离阈值为 0.01。

两个复用阶段共用同一套 shift。新像素用相同的每跳随机数重放前缀，到记录深度时向原重连点追踪可见性射线。若新路径提前遇到可重连边，或指定边不再满足条件，则此映射的贡献为零。没有记录重连点的路径会重放到所选深度，并重新评估同种端点采样。

若重连点就是端点采样所在的顶点，使用新入射方向和原随机数重新采样该顶点的光照。若其后还有子路径，则保留重连点的出射方向和缓存的后缀入射光，重新评估重连边两端的 BSDF。

## Target 与 Jacobian

蓄水池保存当前像素采样域中的 RGB 路径估计，以其亮度作为标量 target。对固定重连点 y，令 qA 为前一顶点采到 y 的面积密度，即方向 PDF 乘以 y 处几何余弦并除以边长平方。若还固定了 y 的出射方向，再乘上该方向在 y 的 BSDF PDF，记结果为 q。重连映射的 Jacobian 为 q新 / q旧，全路径随机数重放的 Jacobian 为 1。

合并时，来源蓄水池的候选权重为新 target × Jacobian × 来源归一化权重 × 来源 M。两来源的 balance 归一化将反向 target 也换到同一采样域。若选中了来源路径，保存新 RGB 和新 q，供下一次复用。

这里使用粗糙度和距离判据。反弹数由深度上限控制，几何、材质和灯光更新会清空历史。

## GPU 实验

Vulkan，固定相机，32 × 32，累积 128 帧，关闭 HDR 后处理。下表为全图线性间接光的 RGB 均值，默认重连阈值为 0.2 和 0.01。

| 场景 | 间接跳数 | 复用 | 均值 |
|---|---:|---|---:|
| Cornell Box | 0 | Temporal + Spatial | 0 |
| Cornell Box | 1 | Local | 0.017233 |
| Cornell Box | 3 | Local | 0.025553 |
| Cornell Box | 3 | Temporal | 0.025553 |
| Cornell Box | 3 | Temporal + Spatial | 0.025103 |
| Caustic Glass | 3 | Local | 0.011570 |
| Caustic Glass | 3 | Temporal + Spatial | 0.011553 |

在 Cornell Box 的 3 跳 local 测试中，最后一帧选中了 627 个 NEE 端点和 5 个 BSDF 命中端点，其中 281 条路径的端点深度大于 1。读回的非零 local 蓄水池均为 M = 1。

将 Cornell Box 的最短重连距离调到 1 后，最后一帧的 1023 个有效历史样本中，599 个记录了第一跳重连，89 个记录了更深的重连点，335 个记录了全路径重放。距离设为 10000 时，1023 个样本全部使用全路径重放。Caustic Glass 在默认阈值下的 145 个有效历史样本也全部使用全路径重放。各组图像均有限、非负。Cornell Box 中，DI + PT 合成结果与分别输出再相加的最大通道差为 3.93 × 10⁻⁶。测试范围为静态相机和 128 帧累积。

## 拆分 dispatch 后的帧耗时

在 RTX 2070 上用 Vulkan 渲染 veach_bidir，分辨率 1280 × 720，间接反弹上限 3，开启 temporal 和 spatial。下表为预热后的 GPU 时间戳中位数。拆分后 local 为 10.34 ms，temporal 为 5.12 ms。两阶段通过每像素 16 字节的随机数状态接续同一条选样序列。

| 版本 | Local + temporal | Spatial + 最终着色 | 整张渲染图 |
|---|---:|---:|---:|
| 合并 dispatch | 55.29 ms | 8.90 ms | 68.99 ms |
| 独立 dispatch | 15.46 ms | 9.27 ms | 29.89 ms |
