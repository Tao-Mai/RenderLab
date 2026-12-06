# Image-Space Control Variates

从仓库根目录运行 `python main.py --pipeline ImageSpaceControlVariates`。算法调度见 [pipeline.py](pipeline.py)，专用 Slang 源码位于 `*.slang`。

`GradientDomain` 模式对相关路径采样，分别维护独立样本组的矩统计，再按选定方法重建。`ReRendering` 模式先采集参考材质与矩统计，再用相同随机数测量材质编辑带来的差值。参考样本采满后，可在编辑器调整基础色、粗糙度和折射率。材质编辑仅作用于本次会话。

## 验证记录

Cornell Box，Vulkan，48 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线性 RGB 均值依次为 0.177243、0.173421、0.167950，HDR 和显示纹理的回读均为有限值，并有非零像素。

验证使用每帧 4 个样本、4 次重建迭代。`ReRendering` 的独立检查把 `controlSamples` 设为 4，捕获参考后同时修改基础色、粗糙度和折射率，编辑后首帧的线性 RGB 均值为 0.161728。

## 材质重渲染实验

在仓库根目录运行 `python -m experiment --pipeline ImageSpaceControlVariates`。通过 `--settings` 提供材质 ID、新粗糙度、重建方法和各阶段 spp。留空 ID 时选择场景中首个粗糙度可编辑的非发光材质。配方先为编辑后的材质生成路径追踪参考，然后用原材质采集控制图，在同一 Control Variates 实例上应用编辑并继续采样。报告分别记录控制图和编辑阶段的 GPU 时间、样本数及材质变化。 [实验配方](../../../experiment/control_variates.py)

Cornell Box，Vulkan，48 × 32。一次 smoke 将粗糙度从 1.0 改为 0.35。控制图在 4 spp 完成，编辑后在 8 spp 完成，以 4 spp 图像为参考的相对 RMSE 为 0.330。检查确认运行使用了独立材质副本，场景材质仍为 1.0。
