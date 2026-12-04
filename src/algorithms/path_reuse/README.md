# Path Reuse

从仓库根目录运行 `python src/main.py --pipeline PathReuse`。算法调度见 [pipeline.py](pipeline.py)，专�?Slang 源码位于 [shaders/](shaders/)�?
VBuffer 提供首个交点。追踪阶段记录次级交点、路径后缀和显式光源样本。复用阶段在像素组内重新连接并按 MIS 组合。关闭复用时，追踪阶段直接写最终图像�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.134409�?.133499�?.124868，HDR 和显示纹理的回读均为有限值，并有非零像素�?
grouping 支持 Tiles �?NRooks，shiftGroups 决定是否逐帧平移分组�?