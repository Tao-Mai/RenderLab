# ReSTIR DI

从仓库根目录运行 `python src/main.py --pipeline Restir`。算法调度见 [pipeline.py](pipeline.py)，专用 Slang 源码位于 `*.slang`。

VBuffer 和保留的上一帧命中用于重投影。时间阶段将本地直接光样本与历史 reservoir 合并，空间阶段重用邻近候选并写出直接光和下一帧历史。相机移动时保留重投影历史。

## 验证记录

Cornell Box，Vulkan，48 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线性 RGB 均值依次为 0.116423、0.116271、0.106393，HDR 和显示纹理的回读均为有限值，并有非零像素。

`accumulate` 单独控制最终颜色的逐帧平均。
