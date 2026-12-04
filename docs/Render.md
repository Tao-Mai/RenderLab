# 渲染模块

[项目首页](../README.md) · [架构](Architecture.md) · [RenderGraph](RenderGraph.md) · [Shader 参数与管线](RenderLayout.md)

渲染模块接收场景快照和编辑器输入。C++ 代码创建 Pass 并连接资源端口，Renderer 准备 GPU 数据并交由 RenderGraph 调度。

`RenderLabCore` 统一编译 GPU 资源、RenderGraph、公共 Pass 和算法，由根目录 `CMakeLists.txt` 管理。公共渲染代码位于 [csrc/render](../csrc/render/)，算法的 Graph、Pass、参数与 Slang 源码集中在 [csrc/algorithms](../csrc/algorithms/) 对应目录。
MinimalPathTracerPass 渲染场景，内置渲染图将其 HDR 颜色接入后处理。Renderer 将渲染图的首个输出绘制到整个主窗口，编辑器在场景上叠加 UI。 [路径追踪](../csrc/algorithms/minimal/README.md) · [算法注册](../csrc/algorithms/AlgorithmRegistry.cpp)

Renderer 每帧提交 Scene。GpuScene 比较场景对象和资产版本，按子网格更新 GPU 实例和材质绑定。网格与子网格范围对应的 BLAS 可复用，实例几何或变换变化时重建 TLAS。相机、光源和材质数据通过具名绑定传给 Slang。 [场景更新](../csrc/render/GpuScene.cpp)

## 帧与资源

下述曝光流程对应 `Post process = RenderLab`；`Falcor` 选项使用独立的 [Falcor 后处理](PostProcess.md)。


[ExposurePass](../csrc/render/impl/postprocess/ExposurePass/ExposurePass.h) 在 Bloom 之前读取场景 HDR 颜色。自动模式每隔两个像素测光，将线性 HDR 亮度映射到 256 档对数直方图，按配置裁掉两端百分位后计算代表亮度，并换算为目标 EV100。目标值限制在 EV 范围内，依据帧时间和明暗适应速度进行指数平滑；首次有效测光、切换场景和图重建时直接初始化。全黑画面保留已有曝光，等待首次有效测光。手动模式直接使用配置值。

曝光状态保存在 GPU 缓冲中，由 ToneMappingPass 直接读取并作用于线性 HDR 结果。两个 Pass 共用 [ExposureState](../shaders/postprocess/exposure_state.slang) 的布局。曝光补偿同时适用于两种模式，曝光调整保留离线光照累计。

- Renderer 允许最多两帧在途，复用帧槽位前等待该槽位上一次提交的 Fence。
- GpuResources 保留图像、缓冲的稳定 handle、容量与历史版本，Pass 通过 getImage / getBuffer 访问。
- CPU 上传数据由 RHI encoder 复制，原生 staging 分配、资源状态和读写同步由 slang-rhi 管理。
- Renderer 直接获取和呈现 Surface 返回的原生纹理。
- Pass 使用原生 ShaderCursor 按名称设置资源与常量，RHI 在录制时保存 shader object 的参数快照。
- Pass 直接持有原生 GPU 管线；材质变体和离线光追管线使用业务缓存，底层布局由 Slang 反射和 RHI 创建。

## 相机 Motion Vector

参考 Falcor `d3739467a97c6e4ef0f0d42f8e8e722a5a97f658` 的
`Source/RenderPasses/GBuffer/VBuffer/VBufferRT.slang` 和 `Utils/Math/MathHelpers.slang::calcMotionVector`，
[VBufferPass](../csrc/render/impl/passes/vbuffer/VBufferPass.cpp) 按相机近远裁剪面追踪主射线，由 closest-hit 和 miss 直接写入
`vbuffer.hit` 和 `vbuffer.mvec`。运动矢量格式为 `RG32Float`，分辨率与 `vbuffer.hit` 相同。
向量为 **上一帧 UV − 当前帧 UV**，使用左上角原点、X 向右、Y 向下的归一化 UV；不是像素单位。

表面命中用重心坐标重建局部位置，经上一帧实例变换得到世界位置，再用 `gScene.camera.data.prevViewProjMat` 投影。
背景以齐次方向 `float4(ray.Direction, 0)` 投影，仅反映相机旋转。
GpuScene 每帧推进上一帧相机矩阵，包括相机停止后的帧。首次加载、切换场景和分辨率变化时以当前矩阵初始化相机历史。
场景或网格布局变化时，以当前实例变换初始化物体运动历史。

使用时在消费 Pass 声明 `mvec` 输入，要求 `RG32Float` 和 `ShaderResource`，在 graph 中连接：

```cpp
graph->addEdge("vbuffer.mvec", "pathTracer.mvec");
```

消费 Pass 的 `execute()` 将 `renderData.getTexture("mvec")` 绑定到 shader 的 `Texture2D<float2> mvec`。
shader 中计算历史坐标：

```slang
float2 currentUv = (float2(pixel) + 0.5f) / float2(frameDim);
float2 previousUv = currentUv + mvec.Load(int3(pixel, 0));
// 先检查 previousUv 有限且位于 [0, 1)，再转换为历史像素坐标。
int2 previousPixel = int2(floor(previousUv * float2(frameDim)));
```

浮点像素中心坐标则为 `previousUv * frameDim - 0.5`。历史分辨率必须匹配；首帧、切换场景、
图重建或分辨率变化时由消费 Pass 丢弃历史。运动向量只提供重投影位置，不保证历史可见性：
仍需根据深度、法线或命中信息拒绝遮挡变化；投影位于上一帧相机背后或裁剪面外时也应拒绝。

当前 ReSTIR 使用原始实现，不消费 `vbuffer.mvec`。

## 代码导航

| 位置 | 内容 |
| --- | --- |
| [Renderer.cpp](../csrc/render/Renderer.cpp) | 图重建、全局帧准备和提交 |
| [AlgorithmRegistry.cpp](../csrc/algorithms/AlgorithmRegistry.cpp) | 算法渲染图注册与路径追踪后处理连接 |
| [graph/](../csrc/render/graph/) | RenderGraph、Pass 注册与最终出口 |
| [algorithms/](../csrc/algorithms/) | 按算法组织的 Graph、Pass、参数、Shader 与实现报告 |
| [algorithms/shared/](../csrc/algorithms/shared/) | 算法共用的组图函数与 Slang 辅助函数 |
| [impl/passes/](../csrc/render/impl/passes/) | VBuffer、累积与 Debug 等公共 Pass |
| [impl/postprocess/](../csrc/render/impl/postprocess/) | 曝光、Bloom 和色调映射 |
| [SceneAccelerationStructures.cpp](../csrc/render/resources/SceneAccelerationStructures.cpp) | 场景 BLAS / TLAS 的构建与缓存 |
| [resources/](../csrc/render/resources/) | GPU 资源、缓存、材质表与 Shader 管理 |
| [RhiUtils.h](../csrc/render/RhiUtils.h) | RHI 调用检查和缓冲区扩容 |
