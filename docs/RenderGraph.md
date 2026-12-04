# RenderGraph 实现

[渲染模块](Render.md) · [项目架构](Architecture.md)

`RenderGraph` 持有 Pass 实例、依赖 DAG、外部输入和有序的输出标记。编译器把这份图定义转换为 `RenderGraphExe`，执行器持有拓扑排序后的 Pass、输出槽位和本次编译的 `ResourceCache`。`Renderer` 决定何时装载、编译和执行图，并负责帧提交与呈现。

## 组图与图结构

`buildGdMltGraph()` 创建 Gradient-Domain MLT 构图，在 `GdMltPass` 内累积粗图像、梯度和独立直接光，
再由 `GradientReconstructionPass` 重建。它复用公共输出链的 HDR 与后处理，但不再叠加 `AccumulatePass`。
参见 [实现与实验](../csrc/algorithms/gdmlt/README.md)。

每个算法的 `*Graph.cpp` 定义自己的 Pass、连线和输出。`AlgorithmRegistry` 登记配置 ID、编辑器名称和构图函数。编辑器按注册表列出算法，选中的 ID 保存在 `renderer.graph`。每张图通过 `bindSettings<T>()` 读取自己的参数类型，由该类型的 `renderUI()` 绘制图级设置。配置中的空对象 `parameters: {}` 表示使用该图的默认值。

输出逐帧样本的图通过 `addSampleOutput()` 接入可选的 `AccumulatePass`。这些图绑定 `SampleOutputSettings`，其中 `accumulate` 决定是否连接通用累积，`display` 保存后处理设置。GDPT、GDMLT、PSSMLT 和 Image-Space Control Variates 在各自的 Pass 设置中提供累积开关。各图通过 `addDisplayOutput()` 连接后处理与调试输出。 [算法注册](../csrc/algorithms/AlgorithmRegistry.cpp) · [公共构图](../csrc/algorithms/shared/AlgorithmGraph.h) · [Pass 实现](../csrc/render/graph/RenderPass.cpp)

`DirectedGraph` 存储节点 ID、边 ID 及入边和出边。`RenderGraph` 另存实例名到节点 ID 的索引、节点上的 Pass 和属性、边两端的端口名。输出用 `(nodeId, field)` 表示并保留标记顺序，Renderer 将索引 `0` 作为呈现输出。 [图结构](../csrc/core/ds/DirectedGraph.h) · [RenderGraph](../csrc/render/graph/RenderGraph.h)

| 边 | 存储和编译语义 |
| --- | --- |
| 资源边 | 两端均为 `实例.端口`。生产者先于消费者执行，编译时将两端的端口名映射到同一个资源槽位。 |
| 执行边 | 两端均为 Pass 实例名，端口名为空。源节点先于目标节点执行。 |

`addEdge()` 在插入前检查端点、自环和输入端口的单一连线约束，再沿目标节点的出边搜索源节点，阻止成环。端口是否存在、方向和资源描述由编译期的反射结果校验。 [连线实现](../csrc/render/graph/RenderGraph.cpp) · [图遍历](../csrc/core/ds/DirectedGraphTraversal.h)

## 依赖编译与资源分配

1. **确定活跃 Pass。** `preparePasses()` 要求图至少有一个标记输出，再以所有标记输出的生产者和执行边的两端为根，沿入边做深度优先遍历。编译器对完整 DAG 做拓扑排序后筛出活跃节点。 [RenderGraphCompiler.cpp](../csrc/render/graph/RenderGraphCompiler.cpp)
2. **取得端口描述。** 对活跃节点调用 `reflect(defaults)`。每个 `Field` 包含名称、原生 `rhi::TextureDesc` 或 `rhi::BufferDesc`、可见性和可选标记。输入、输出和内部资源由可见性标志表示，原地读写端口同时具有 `Input` 和 `Output`。指定 `TextureMatch` 且 `matchInput` 为空的字段在此时取图的默认尺寸或格式。编译器记录的 `usedOutputs` 包含标记输出和连到活跃消费者的输出。 [RenderPassReflection](../csrc/render/graph/RenderPassReflection.h)
3. **登记槽位并校验绑定。** `registerResources()` 按拓扑顺序登记资源。输入从上游槽位建立别名，或登记外部 RHI 对象。原地读写沿用输入槽位。必需的纯输出端口和内部资源各自创建槽位，可选输出在有活跃消费者或被标记为图输出时创建槽位。未绑定的可选输入没有槽位。登记和校验阶段检查端口方向、资源描述冲突、缺失的必需输入、非法的输出标记以及同时绑定边和外部对象的输入。
4. **解析纹理规格。** 连线合并完成后，编译器对指定 `matchInput` 的字段按执行顺序匹配同一 Pass 输入纹理的宽高或格式。剩余未指定的宽度、高度和格式取自图默认值。随后给图自身创建的输出纹理补上 `ShaderResource` usage。
5. **编译 Pass 并创建资源。** 编译器为每个 Pass 整理局部端口名与槽位索引，再调用 `compile()`。此时 `CompileData::getTextureDesc()` 已能读取解析后的描述，`addInternalTexture()` 可以追加描述完整的内部纹理。Bloom 在这一阶段根据输入尺寸计算金字塔各层的纹理描述。所有活跃 Pass 编译成功后，`ResourceCache::allocateResources()` 才创建图槽位的 RHI 资源，执行器按输出标记顺序记录对应的槽位索引。 [CompileData](../csrc/render/graph/RenderPass.cpp) · [Bloom](../csrc/render/impl/postprocess/bloom/Bloom.cpp)

`ResourceCache` 用哈希表将全名映射到槽位索引。槽位保存资源描述、RHI 资源引用、原始名称、外部资源标记和历史版本。连接时，消费者的描述约束合并到共享槽位。图内资源会补齐未指定的字段，并合并各消费者的 usage。外部槽位以对象的实际描述为准，要求尺寸、格式等明确约束相符，usage 覆盖所有声明的访问。分配时每个非外部槽位通过 `rhi::IDevice` 创建一个 RHI 对象，并补上复制源和复制目标的 usage。 [ResourceCache.h](../csrc/render/graph/ResourceCache.h) · [ResourceCache.cpp](../csrc/render/graph/ResourceCache.cpp)

### 原地读写与执行边

```mermaid
flowchart LR
    Trace["pathTracer.color"] --> Post["Post process"] --> Output["Graph output"]
    Trace -.-> Slot["纹理槽位"]
```

实线表示资源依赖，虚线表示端口对应的资源槽位。图的首个输出由 Renderer 呈现。

### 编译诊断

`RenderGraph::compile(context)` 在需要重编译时释放旧执行器。遇到图结构、资源匹配或 Pass 编译错误，检查在失败点报告诊断并终止。 [图编译入口](../csrc/render/graph/RenderGraph.cpp) · [图编译器](../csrc/render/graph/RenderGraphCompiler.cpp)

## 帧执行与历史

1. `Renderer::beginFrame()` 获取交换链图像，按在途帧上限等待时间线 Fence，再创建命令编码器。Engine 调用 `renderScene()`，Renderer 根据窗口颜色附件的像素尺寸更新场景与渲染图。在途帧上限由 Renderer 统一设为两帧。 [帧提交](../csrc/render/Renderer.cpp) · [帧上限](../csrc/render/Renderer.h)
2. `GpuScene::update()` 录制场景上传并返回 `SceneUpdateFlags`。Renderer 将标志交给图，图通知所有 Pass。Renderer 在更新前比较场景代次，切场景时先释放旧图和 GPU 资源。GPU 场景首次上传会发出 `Scene` 标志，图据此通知各 Pass 重置场景历史。光追资源由需要它的 Pass 向 `GpuScene` 请求，构建或上传命令录在同一个编码器中。 [场景更新](../csrc/render/GpuScene.cpp) · [图的场景通知](../csrc/render/graph/RenderGraph.cpp)
3. 成功获取交换链图像后，Renderer 调用 `RenderGraph::execute()`，图执行器以本帧的 `RenderPassRefreshFlags` 为初始刷新状态，依拓扑顺序把 `RenderContext` 和 `RenderData` 交给各 Pass。`RenderData` 用局部端口名查找槽位，返回图持有的原生纹理或缓冲指针，并通过刷新标志在 Pass 间传递选项变更。Pass 绑定实际对象并录制绘制、计算或光追命令，slang-rhi 根据录制的用法跟踪资源状态并处理屏障。 [执行器](../csrc/render/graph/RenderGraphExe.cpp) · [RenderData](../csrc/render/graph/RenderPass.cpp) · [RenderContext](../csrc/render/RenderContext.h)
4. Renderer 将第一个输出纹理绘制到交换链图像。EditorBackend 加载同一颜色附件并叠加 UI，Renderer 随后提交并呈现。 [呈现与提交](../csrc/render/Renderer.cpp)

图内槽位的 GPU 对象随执行器跨帧保留。`RenderData::invalidateHistory()` 递增槽位的 `historyRevision`，所有端口别名读取同一个版本。[槽位版本](../csrc/render/graph/ResourceCache.h)

## 图替换与重编译

构图选择或图级设置变化时，Renderer 创建候选图。`hasSameTopology()` 比较实例名及其 Pass 类型、边端点集合和有序输出。构图选择未变且拓扑相同时沿用原 Pass 实例。替换已有图时，`applyConfiguration()` 先等待 Graphics Queue 空闲，再把当前图换成候选图。 [图替换](../csrc/render/Renderer.cpp) · [拓扑比较](../csrc/render/graph/RenderGraph.cpp)

`RenderGraph::applyPassSettings()` 通过各 Pass 的设置绑定名称，从当前 graph 的覆盖表读取类型化设置；未配置的 Pass 使用自身 Settings 的默认值。覆盖项必须包含该设置类型的完整字段。编辑器只写入发生修改的设置，恢复默认值时删除覆盖项，新增 Pass 无需修改全局参数全集。设置变化时调用 Pass 的更新回调，Pass 可通过 `requestRecompile()` 让图重新编译。添加或移除节点、边、输出，以及 Surface 默认尺寸或格式变化也会使编译结果失效。 [设置应用](../csrc/render/graph/RenderGraph.cpp) · [Pass 设置](../csrc/render/graph/RenderPassSettings.h)

外部输入新增、移除或资源描述变化时同样使图失效。替换为同描述的对象时，如果现有执行结果有效，`RenderGraph::setInput()` 直接更新已编译槽位的 RHI 引用，经过该槽位的下游端口和图输出随之看到新对象。 [外部输入](../csrc/render/graph/RenderGraph.cpp) · [执行器槽位更新](../csrc/render/graph/RenderGraphExe.cpp)

`Renderer::compileGraph()` 在重编译已有执行器前等待 Graphics Queue 空闲。编译完成后，Renderer 校验首个输出可供呈现采样。图重新编译时创建新的执行器和缓存，重新登记槽位、分配图内资源并初始化槽位的历史版本。场景更新回调触发重编译时，Renderer 在本帧图执行前完成这一步。 [重新编译](../csrc/render/Renderer.cpp) · [执行结果替换](../csrc/render/graph/RenderGraph.cpp)
