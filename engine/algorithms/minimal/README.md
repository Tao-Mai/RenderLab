# Minimal Path Tracer

从仓库根目录运行 `python main.py --pipeline Minimal`。Python 准备场景与 GPU 资源，依次派发 VBuffer、路径积分和累积。[管线实现](pipeline.py) · [路径积分](minimal_path_tracer.slang)

## 实现

1. 加载场景时，每个子网格构建一个 BLAS，使用局部顶点和索引，保留原有三角形顺序。同一网格的多个对象复用 BLAS。每个 TLAS 实例关联自己的变换、材质和全局几何范围。[几何上传](../../gpu/raytracing.py) · [实例和场景绑定](../../gpu/scene.py)
2. VBuffer 为每个像素发射一条针孔相机主射线。通过材质 alpha 测试后，记录实例、图元和重心坐标，同时输出运动矢量。[VBuffer](../shared/vbuffer.slang)
3. 路径积分从首个命中恢复材质和着色数据。每次散射采样一次光源并追踪阴影，再按 BSDF 采样下一条射线。积分支持解析光源、发光三角形和环境贴图，使用 MIS 和俄罗斯轮盘。每帧每像素产生一个 RGBA32F 样本。[共享光照逻辑](../shared/path_tracer_lighting.slang)
4. 开启累积时，按样本数在线性 HDR 空间取平均。场景、相机、分辨率或追踪设置改变后，下一帧重新开始。关闭累积时直接显示本帧样本。Python 窗口对最终 HDR 做 Reinhard 色调映射。[累积 shader](../shared/accumulate.slang) · [显示 shader](../../gpu/tone_map.slang)

配置位于 `renderer.pipelines.Minimal`。其中 `maxBounces` 表示最大间接弹射次数，设为 0 时仍计算直接光；`accumulate` 控制帧间累积。编辑器可直接修改两项设置。

## 验证记录

使用 RTX 2070，在色调映射前回读浮点像素。

| 检查 | 结果 |
| --- | --- |
| Cornell Box，128 × 96，32 样本，Vulkan | 0 次和 4 次间接弹射的 RGB 通道均值分别为 0.149359 和 0.169761。 |
| 与 C++ Minimal 对照，相同机位、分辨率、4 次间接弹射和 32 样本 | C++ 的 RGB 均值为 0.169903，两幅图的逐通道平均绝对误差为 0.000145。 |
| Vulkan 与 D3D12，80 × 60 | 两个后端都命中了 Cornell Box 的全部六个子网格，完成了带贴图的 Sponza、preview 场景和仅含 cubemap 的场景渲染。 |
| 连续采样与历史重置 | 第二帧 HDR 与两帧样本的算术平均一致。改变相机、尺寸或弹射次数后，首帧 HDR 等于本帧样本。关闭再开启累积会从一个样本重新计数。 |

## 收敛实验

在仓库根目录运行 `python -m experiment --pipeline Minimal`。用 `--settings` 指定包含 `referenceSpp` 和 `targetSpp` 的 JSON 文件。两阶段使用同一机位、分辨率和最大间接弹射次数，参考图从独立的采样序列开始。结果包含累计 GPU 时间、线性 HDR 误差及逐阶段 EXR。 [实验配方](../../../experiment/minimal.py)

Cornell Box，Vulkan，48 × 32，参考 4 spp，被测 8 spp。两张图分别与独立渲染的目标帧吻合，并明显区别于上一帧。读回导出的 EXR 后重新计算 RMSE，结果与报告一致。
