# Primary Sample Space MLT

从仓库根目录运行 `python src/main.py --pipeline PSSMLT`。算法调度见 [pipeline.py](pipeline.py)，专�?Slang 源码位于 [shaders/](shaders/)�?
先对独立样本的权重做前缀和并初始化链，再执行主样本空间的大步和小步扰动。每帧使用当时的归一化估计累加辐射度，更新估计供下一帧使用，同时输出样本密度�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.175810�?.163988�?.174482，HDR 和显示纹理的回读均为有限值，并有非零像素�?
验证使用 512 个引导样本�?28 条链，每链每�?8 次突变。combineLargeSteps 控制与独立大步提议的 MIS�?