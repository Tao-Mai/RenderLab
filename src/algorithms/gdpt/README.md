# Gradient-Domain Path Tracing

从仓库根目录运行 `python src/main.py --pipeline Gdpt`。算法调度见 [pipeline.py](pipeline.py)，专�?Slang 源码位于 [shaders/](shaders/)�?
计算基本路径及偏移路径，在相邻像素间组合有符号梯度。按样本数累积原始辐射度、梯度和直接光，最后使用共�?Poisson 求解器重建图像�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.167893�?.174490�?.186664，HDR 和显示纹理的回读均为有限值，并有非零像素�?
gradientReconstruction 可�?Primal、L2、L1。验证使�?4 次求解迭代�? �?IRLS 外迭代�?