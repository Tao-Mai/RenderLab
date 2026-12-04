# Gradient-Domain MLT

从仓库根目录运行 `python src/main.py --pipeline GdMlt`。算法调度见 [pipeline.py](pipeline.py)，专�?Slang 源码位于 [shaders/](shaders/)�?
用引导分布初始化 Metropolis 链，采样路径对并累加原始辐射度与有符号梯度。按突变次数和归一化估计恢复各图，使用共享 Poisson 求解器与直接光合成最�?HDR�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.173530�?.168041�?.169747，HDR 和显示纹理的回读均为有限值，并有非零像素�?
验证使用 512 个引导样本�?28 条链，每链每�?8 次突变。求解迭�?4 次，IRLS 外迭�?2 次�?