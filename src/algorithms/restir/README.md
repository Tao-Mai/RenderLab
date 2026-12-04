# ReSTIR DI

从仓库根目录运行 `python src/main.py --pipeline Restir`。[管线](pipeline.py) 使用 [直接光照 pass](path_tracer_pass.py)，专�?Slang 源码位于 [DI/](DI/)�?
VBuffer 和保留的上一帧命中用于重投影。时间阶段将本地直接光样本与历史 reservoir 合并，空间阶段重用邻近候选并写出直接光和下一帧历史。相机移动时保留重投影历史�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.116423�?.116271�?.106393，HDR 和显示纹理的回读均为有限值，并有非零像素�?
parameters.accumulate 单独控制最终颜色的逐帧平均�?