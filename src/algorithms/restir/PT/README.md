# ReSTIR PT

从仓库根目录运行 `python src/main.py --pipeline RestirPT`。[管线](pipeline.py) 依次执行 [直接光照 pass](../DI/pipeline.py) 与路径追踪阶段，专用 Slang 源码位于 `*.slang`。

DI pass 产生直接光。PT pass 在当前像素采样间接路径，把历史候选重投影到当前帧，再做空间重连。最终合成直接光与间接光，间接光专用模式可独立观察路径贡献。

## 验证记录

Cornell Box，Vulkan，48 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线性 RGB 均值依次为 0.132735、0.133188、0.125033，HDR 和显示纹理的回读均为有限值，并有非零像素。

`temporalReuse`、`spatialReuse` 可独立开关。`minRoughness`、`minDistance` 限定可重连顶点。
