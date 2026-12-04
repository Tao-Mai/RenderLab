# Photon Mapping

从仓库根目录运行 `python src/main.py --pipeline PhotonMapping`。算法调度见 [pipeline.py](pipeline.py)，专�?Slang 源码位于 [shaders/](shaders/)�?
先从光源发射光子并插入空间哈希表，再从相机射线的命中点查询邻近光子。搜索半径按场景包围球半径缩放。maxPathLength �?2 时直接执行相机阶段�?
## 验证记录

Cornell Box，Vulkan�?8 × 32。连续渲染两帧，第三帧将相机 yaw 增加 1°。三帧的线�?RGB 均值依次为 0.182984�?.157704�?.182327，HDR 和显示纹理的回读均为有限值，并有非零像素�?
photonsPerFrame 控制发射数量，gatherRadius 是场景半径的比例。此验证使用每帧 4096 个光子�?