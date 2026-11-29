# 渲染模块

[项目首页](../README.md) · [架构](Architecture.md) · [RenderGraph](RenderGraph.md) · [Shader 参数与管线](RenderLayout.md)

渲染模块接收场景快照和编辑器输入。C++ 代码创建 Pass 并连接资源端口，Renderer 准备 GPU 数据并交由 RenderGraph 调度。

`RenderLabCore` 编译 GPU 资源、RenderGraph 和内置 Pass。各 Pass 的 C++ 与 Slang 源码按照职责放在 [src/render](../src/render/) 对应目录。
MinimalPathTracer 渲染场景，内置渲染图将其 HDR 颜色接入后处理。窗口呈现渲染图的首个输出，编辑器 UI 叠加在场景颜色上。 [路径追踪](MinimalPathTracer.md) · [组图实现](../src/render/impl/graphs/minimal/MinimalPathTracerGraph.cpp)

Renderer 每帧提交 Scene。GpuScene 比较场景对象和资产版本，按子网格更新 GPU 实例和材质绑定。网格与子网格范围对应的 BLAS 可复用，实例几何或变换变化时重建 TLAS。相机、光源和材质数据通过具名绑定传给 Slang。 [场景更新](../src/render/GpuScene.cpp)

## 帧与资源

下述曝光流程对应 `Post process = RenderLab`；`Falcor` 选项使用独立的 [Falcor 后处理](PostProcess.md)。


[ExposurePass](../src/render/impl/postprocess/ExposurePass/ExposurePass.h) 在 Bloom 之前读取场景 HDR 颜色。自动模式每隔两个像素测光，将线性 HDR 亮度映射到 256 档对数直方图，按配置裁掉两端百分位后计算代表亮度，并换算为目标 EV100。目标值限制在 EV 范围内，依据帧时间和明暗适应速度进行指数平滑；首次有效测光、切换场景和图重建时直接初始化。全黑画面保留已有曝光，等待首次有效测光。手动模式直接使用配置值。

曝光状态保存在 GPU 缓冲中，由 ToneMappingPass 直接读取并作用于线性 HDR 结果。两个 Pass 共用 [ExposureState](../src/render/impl/postprocess/exposure_state.slang) 的布局。曝光补偿同时适用于两种模式，曝光调整保留离线光照累计。

- 默认两帧在途，离线光追使用一个槽位；FrameContext 以 RHI Fence 等待槽位完成。
- GpuResources 保留图像、缓冲的稳定 handle、容量与历史版本，Pass 通过 getImage / getBuffer 访问。
- CPU 上传数据由 RHI encoder 复制，原生 staging 分配、资源状态和读写同步由 slang-rhi 管理。
- Renderer 直接获取和呈现 Surface 返回的原生纹理。
- Pass 使用原生 ShaderCursor 按名称设置资源与常量，RHI 在录制时保存 shader object 的参数快照。
- Pass 直接持有原生 GPU 管线；材质变体和离线光追管线使用业务缓存，底层布局由 Slang 反射和 RHI 创建。

## 相机 Motion Vector

参考 Falcor `d3739467a97c6e4ef0f0d42f8e8e722a5a97f658` 的
`Source/RenderPasses/GBuffer/VBuffer/VBufferRT.slang` 和 `Utils/Math/MathHelpers.slang::calcMotionVector`，
[VBufferPass](../src/render/impl/passes/vbuffer/VBufferPass.cpp) 输出 `vbuffer.mvec`，格式为 `RG32Float`，分辨率与 `vbuffer.hit` 相同。
向量为 **上一帧 UV − 当前帧 UV**，使用左上角原点、X 向右、Y 向下的归一化 UV；不是像素单位。

当前仅计算相机运动：表面命中保持世界位置不变，用 `gScene.camera.data.prevViewProjMat` 投影；
背景以齐次方向 `float4(ray.Direction, 0)` 投影，忽略相机平移但保留旋转。当前相机没有 jitter。
GpuScene 每帧推进上一帧矩阵，包括相机停止后的帧；首次加载、切换场景和分辨率变化时以当前矩阵初始化历史，运动向量约为零。
物体运动、变形和环境贴图旋转不在计算范围内。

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

ReSTIR 已连接 `vbuffer.mvec`，在同一个 `RestirPathTracer` Pass 中执行两次 dispatch：

1. 上一帧 `historyReservoirs` → 本帧 `temporalReservoirs`：生成 5 个新候选并进行时域复用。
2. 本帧 `temporalReservoirs` → `historyReservoirs`：空间复用、最终着色，结果同时作为下一帧历史。

每次 dispatch 的源和目标 buffer 独立，空间复用不会读到邻居正在更新的结果。
相机运动保留历史；场景、几何、材质、光源或环境变化，以及图重建、分辨率变化和渲染参数重置时丢弃历史。

时域查找参考 Falcor `Rendering/RTXDI/RTXDI.slang::doTemporalResampling` 和其 RTXDI SDK 默认路径：

- 随机舍入重投影像素，先检查该像素，不匹配时最多再尝试 8 个附近位置；使用 SDK 的 `4` 像素搜索直径。
- 历史坐标必须在图内，且历史像素有有效表面；背景每帧写入无效标记。
- 世界空间着色法线点积至少为 `0.5`。
- 深度差不超过 `0.1 * max(currentDepth, previousDepth)`。深度为各自帧中相机到表面的距离，沿用 Falcor RTXDI 的 motion.z = 0 约定。
- 历史最多贡献 `20 * kCandidateCount = 100` 个候选；加上本帧 5 个候选，时域输出最多为 105。

空间阶段在半径 30 像素的圆盘内随机尝试 1 个邻居，使用相同法线和深度条件，剔除背景、越界和当前像素。
只读取本帧时域结果。空间输出的候选量可达 210；下一帧进入时域阶段时仍将历史候选量截断到 100。
这些参数集中在 `restir.slang` 的具名常量中。

Reservoir 保存光源类型、光源/发光三角形索引和固定二维采样坐标，以及选中样本的目标值、归一化权重 `W`、候选量 `M`。
历史记录另存表面命中、视线方向、深度和法线，以便按原表面和原观察方向重新计算 BSDF。
复用时重新构造光源样本，并计算它在当前表面的 BSDF、几何项和可见性；最终着色为当前表面的 emission 加选中光照贡献乘 `W`。

所有光源使用统一的“离散光源 + 均匀二维坐标”采样域。矩形灯的 `Li` 已包含灯面面积、余弦和距离平方倒数；
发光三角形用 `Le / sample.pdf` 转到同一灯面采样域。因此在不同表面重新评估时，不会混用各表面的立体角 PDF。
环境贴图仍只用于背景，不参与这条直接光照复用路径。

合并与归一化参考 Falcor 随附 RTXDI `ResamplingFunctions.hlsli` 的 ray-traced bias correction 路径：

- 用 `targetCurrent(sample) * W * M` 将每个来源 reservoir 作为一个加权候选加入，累计权重和 `S` 和候选量。
- 选中最终样本后，重新计算它在每个已接受来源表面的目标值（含可见性），累计 `D = sum(M_j * target_j(sample))`。
- 设选中样本来自来源 `s`，最终 `W = S / targetCurrent(sample) * target_s(sample) / D`；零贡献时 `W = 0`。
- 当前保存的是归一化后的 `W`，截断历史只修改 `M`，保持 `W` 不变；合并权重中的 `W * M` 自动按截断比例减少。

这实现的是直接光照的 RIS、时域和空间重采样及偏差修正；重复复用仍可能产生样本相关性，不代表独立候选量等于 `M`。
算法背景见 [ReSTIR 原始论文](https://research.nvidia.com/publication/2020-07_spatiotemporal-reservoir-resampling-real-time-ray-tracing-dynamic-direct)。

## 代码导航

| 位置 | 内容 |
| --- | --- |
| [Renderer.cpp](../src/render/Renderer.cpp) | 图重建、全局帧准备和提交 |
| [MinimalPathTracerGraph.cpp](../src/render/impl/graphs/minimal/MinimalPathTracerGraph.cpp) | 路径追踪与后处理连接 |
| [graph/](../src/render/graph/) | RenderGraph、Pass 注册与最终出口 |
| [impl/passes/](../src/render/impl/passes/) · [impl/raytracing/](../src/render/impl/raytracing/) | 路径追踪 Pass 与光追 Shader |
| [impl/postprocess/](../src/render/impl/postprocess/) | 曝光、Bloom 和色调映射 |
| [SceneAccelerationStructures.cpp](../src/render/resources/SceneAccelerationStructures.cpp) | 场景 BLAS / TLAS 的构建与缓存 |
| [resources/](../src/render/resources/) | GPU 资源、缓存、材质表与 Shader 管理 |
| [RhiUtils.h](../src/render/RhiUtils.h) | RHI 调用检查和缓冲区扩容 |
