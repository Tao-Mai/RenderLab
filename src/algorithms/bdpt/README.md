# BDPT

在 `Render graph` 中选择 `BDPT`。配置枚举为 `Bdpt`，参数位于
`renderer.graphs.bdpt.passes.bdpt`：

- `maxPathLength`：连接后的完整光源到相机路径的最大边数，默认 8，范围 1–20。
  1 只包含直接可见的发光表面和环境，2 加入一次表面散射的直接光。
  通过 uniform 传入，调整时不重新编译 shader；
  上限在 `BdptSettings` 中定义，shader 的固定路径数组容量与之对应。
- `lightTracing`：是否将光源子路径直接连接到相机，默认开启。
  关闭后，MIS 同时移除对应策略。

`BdptPass` 使用 compute shader 和 inline ray query，每像素每帧生成一条相机子路径
和一条光源子路径，枚举允许长度内的
`(s, t)` 连接，其中 `s`、`t` 为两侧顶点数，完整路径满足 `s + t - 1 <= maxPathLength`。
包含相机路径命中光源、独立直接光采样、表面间连接和相机回写；
使用面积测度下的前向/反向 PDF 和 power heuristic。离散事件不参与端点连接，
镜面链在 MIS 中保留。路径按最大长度截断，不额外使用俄罗斯轮盘。

散射与可见性查询直接在 compute shader 中完成，不使用 hit/miss shader 管线，
避免两条完整的局部路径数组跨 `TraceRay` 调用保存和恢复。设备需要支持 `RayQuery`。
TLAS 根据材质的 alpha 模式标记不透明实例，仅遮罩材质进入候选交点的 alpha test；
材质模式改变时更新 TLAS。遮挡射线在第一个有效交点结束。

每个相机顶点的着色数据与材质实例在连接循环中复用，光源端的反向材质同时用于
贡献和反向 PDF 评估。随机游走也复用当前交点的着色数据，不重复加载几何。
MIS 保留相邻顶点的前向/反向 PDF 缓存，仅计算受新连接影响的 PDF。
`pdfFwd` / `pdfRev` 都表示当前顶点处的密度，分别由子路径中的前一个 / 后一个顶点采样。
连接阶段按 `s = 0`、`s = 1`、`t = 1` 和两端均为表面顶点分别处理；
每种策略在自身作用域内准备材质和连接 PDF，不传递部分初始化的材质缓存。
PDF 评估根据所需入射方向建立材质实例，因为入射方向会影响折射率比和着色法线调整。

继续使用现有 StandardMaterial 和 alpha test。连续 BSDF 使用完整混合分布的
`eval / pdf`；光源路径使用反向辐射算子的伴随形式，处理折射及几何/着色法线
之间的转换。Delta 折射单独移除 radiance 模式的 eta 平方因子。

光源按三角形/解析光源/环境各条目均匀选择。支持发光三角形、点光源（含聚光）、
矩形光、方向光和环境贴图；无限光源从场景包围球投影圆盘发射。
解析光源不作为可被散射光线命中的几何体，保持当前场景光源语义。

相机沿用当前渲染器的针孔模型和裁剪范围，并在像素内随机采样。
Light tracing 通过 uint CAS 累加浮点 RGB，再由 compute resolve 合并到线性 HDR
输出。每帧的光源子路径数等于像素数，因此 resolve 无需再次除以像素数。
Graph 接入现有 Accumulate、HDR 后处理和 Debug pass；调试用 VBuffer 独立生成。

路径策略与 PDF 递推参考
[PBRT 第三版 BDPT](https://www.pbr-book.org/3ed-2018/Light_Transport_III_Bidirectional_Methods/Bidirectional_Path_Tracing)，
材质与场景数据仍使用 RenderLab 当前接口。
