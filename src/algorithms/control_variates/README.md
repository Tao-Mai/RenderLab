# Image-Space Control Variates

从仓库根目录运行 `python src/main.py --pipeline ImageSpaceControlVariates`。算法调度见 [pipeline.py](pipeline.py)，专�?Slang 源码位于 [shaders/](shaders/)�?
GradientDomain 模式对相关路径采样，分别维护独立样本组的矩统计，再按选定方法重建。ReRendering 模式先采集参考材质与矩统计，再用相同随机数测量材质编辑带来的差值。参考样本采满后，可在编辑器调整基础色、粗糙度和折射率。材质编辑仅作用于本次会话�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.177243�?.173421�?.167950，HDR 和显示纹理的回读均为有限值，并有非零像素�?
验证使用每帧 4 个样本�? 次重建迭代。ReRendering 的独立检查把 controlSamples 设为 4，捕获参考后同时修改基础色、粗糙度和折射率，编辑后首帧的线�?RGB 均值为 0.161728�?