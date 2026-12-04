# Gradient-Domain Path Tracing

实现 Kettunen 等人 2015 年论文的 G-PT。编辑器中选择 `Gradient-Domain Path Tracing`，或将 `renderer.graph` 设为 `Gdpt`。采样参数位于 `renderer.graphs.Gdpt.passes.gdpt`，重建参数位于同一 graph 的 `passes.gradientReconstruction`。[论文和补充材料](https://mediatech.aalto.fi/publications/graphics/GPT/)

## 实现

1. `sample.slang` 在像素内均匀抖动，每条基础路径同时生成上下左右四条偏移路径。使用项目的材质与光源采样，按 `maxBounces` 限制间接反弹。相机直接看到的发光表面和环境写入独立的 `direct` 图。
2. `path_shift.slang` 在漫反射段重连到基础路径并共享后续路径，按几何项比值计算 Jacobian。遇到光泽反射和折射时复制局部半向量，使用论文公式 11 和 12。遮挡、全反射导致映射分支改变或材质分类不匹配时，按不对称路径计入基础侧的贡献。
3. `path_pair.slang` 按公式 10 对正反偏移做 balance MIS。光源采样与 BSDF 采样映射到同一发光端点时联合加权。光泽段的两种端点映射不同时，先在各自路径内做光源 MIS，再做双向梯度 MIS。
4. `resolve.slang` 合并每条边两个端点的贡献，得到 `gradientX = 右 - 左` 和 `gradientY = 下 - 上`。启用累积时，将每批样本加权到原始辐射、带符号的梯度和直接可见发光的均值。场景、相机、分辨率、最大反弹次数或粗糙度阈值改变后重新采样。
5. 共用的 `GradientReconstructionPass` 将原始辐射与梯度拟合到同一张图。`L2` 使用红黑 SOR 求解 screened Poisson，`L1` 使用 IRLS 重加权，`Primal` 直接显示原始估计。三个模式都在最后加上相机直接可见的发光。

默认每帧 1 spp、最多 6 次间接反弹，粗糙度阈值为 `0.2`。默认重建为 `L1`，原始图像权重 `alpha = 0.2`，每轮 32 次 SOR、共 3 轮 IRLS。

## 简单实验

在 RTX 2070 上使用 Vulkan 无窗口运行正式 graph。Cornell Box 使用 64×64、8 spp，比较线性 RGB 散射辐射的 RMSE。参考图由同一 pass 的 512 spp 原始估计生成。

| 模式 | 8 spp RMSE |
| --- | ---: |
| Primal | 0.02206 |
| L2 | 0.00696 |
| L1 | 0.00775 |

将 8 spp 分成 `4×2` 或 `2×4` 批次时，颜色最大绝对差为 `9.54e-7`，梯度最大绝对差为 `2.99e-8`。玻璃焦散场景 `rtpm_caustic_glass` 在 48×33、4 spp 下输出有限颜色和梯度。单列图的水平梯度为零，无光场景的五张输出均为零。少量低样本重建像素出现负值，保留在线性浮点输出中。等时性能和跨场景收敛率仍待测量。

实验日志和 PFM 位于 `tmp/gdpt/`。
