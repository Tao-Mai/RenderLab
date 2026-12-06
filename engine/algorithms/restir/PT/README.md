# ReSTIR PT

从仓库根目录运行 `python main.py --pipeline RestirPT`。[管线](pipeline.py) 依次执行 [直接光照 pass](../DI/pipeline.py) 与路径追踪阶段，专用 Slang 源码位于 `*.slang`。

DI pass 产生直接光。PT pass 在当前像素采样间接路径，把历史候选重投影到当前帧，再做空间重连。最终合成直接光与间接光，间接光专用模式可独立观察路径贡献。

## 验证记录

Cornell Box，Vulkan，48 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线性 RGB 均值依次为 0.132735、0.133188、0.125033，HDR 和显示纹理的回读均为有限值，并有非零像素。

`temporalReuse`、`spatialReuse` 可独立开关。`minRoughness`、`minDistance` 限定可重连顶点。

## 时域复用消融

在仓库根目录运行 `python -m experiment --pipeline RestirPT`。用 `--settings` 指定包含 `referenceSpp` 和 `gpuSeconds` 的 JSON 文件。以配置中的完整光照设置生成独立路径追踪参考图，再分别从空历史运行两组 ReSTIR PT。两组参数仅在 `temporalReuse` 上有差异。预算在完整帧结束后检查，报告记录实际 GPU 时间、帧数和相对 RMSE。 [实验配方](../../../../experiment/restir_pt.py)

Cornell Box，Vulkan，48 × 32，4 spp 参考，每组 10 ms GPU 预算。一次 smoke 中两组各用 3 帧，关闭与开启复用分别用时 11.0 ms 和 10.7 ms，相对 RMSE 分别为 0.0267 和 0.0278。这组小预算数据用于检查流程和计量。
