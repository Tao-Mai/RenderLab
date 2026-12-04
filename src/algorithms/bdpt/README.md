# BDPT

从仓库根目录运行 `python src/main.py --pipeline Bdpt`。算法调度见 [pipeline.py](pipeline.py)，专�?Slang 源码位于 [shaders/](shaders/)�?
每像素构造相机子路径和光源子路径，连接有效顶点并�?MIS 加权。启�?lightTracing 时，把投影到其他像素的贡献原子累加到 splat 缓冲，再与相机辐射度合成�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.169249�?.175509�?.188923，HDR 和显示纹理的回读均为有限值，并有非零像素�?
maxPathLength 控制完整路径长度，lightTracing 控制光源路径向相机的投射�?