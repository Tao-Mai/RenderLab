# Path Reuse

实现 Bekaert、Sbert、Halton 的 *Accelerating Path Tracing by Re-Using Paths*（EGWR 2002），
以本地论文 PDF 的式 (11)、(12)、第 3.4 节和第 3.7 节为依据。
同时参考相邻 Falcor 仓库 `Source/MyRenderPasses/PathReuse` 的路径记录、两阶段执行、
组内归约、本地光源 MIS 和 N-rooks 排列。实验数据来自本次 RenderLab 实现，没有沿用 Falcor 的测量结果。

## 使用

在 `Render graph` 选择 **Path Reuse**，或将 `config/config.json` 的 `renderer.graph` 设为 `PathReuse`。
算法参数保存在 `renderer.graphs.PathReuse.passes.pathReuse`。Graph 为
`VBufferPass -> PathReusePass -> Accumulate -> 后处理/Debug`，沿用现有 HDR 与后处理配置。

| 参数 | 默认值 | 含义 |
| --- | --- | --- |
| `maxBounces` | 6 | 间接反弹数，0 到 20；0 仅计算直接光，与 Minimal 的深度语义一致。 |
| `lightSamples` | 1 | 第二顶点的显式光源样本数，1 到 16；每条连接共用这些样本的可见性。 |
| `grouping` | `NRooks` | `Tiles` 为 4×4 连续像素；`NRooks` 将 16×16 块分成 16 组，每组每行、每列各一个像素。 |
| `reusePaths` | `true` | 关闭时执行独立路径追踪，不派发重连阶段，可用于对照。 |
| `shiftGroups` | `true` | 每帧将分组网格沿两个轴平移一个像素。 |

参数、相机、场景或尺寸变化后重新累积。改变 `lightSamples` 会重建图内样本缓冲。
所有 JSON 字段必须存在，未添加旧配置回退。

## 实现过程

1. `trace_paths.slang` 读取 vbuffer 的主顶点 x，每像素追踪一条路径。主表面 emission、NEE、
   x 的 BSDF 射线直接命中光源的贡献保存在 `localRadiance`。记录第二顶点 y、y 的散射方向、
   第三顶点 z 的自发光和后续入射辐亮度；另存 y 的可见光源样本。
2. `reuse_paths.slang` 用 8×8 个线程处理一组 16 条路径的 256 对连接。连接 x_i 到 y_j，
   重新求值两端材质，并测试可见性。每对连接仅做一次可见性查询，其结果同时用于 BSDF、NEE 的贡献与 PDF。
3. 按源路径 j 归约组内提议密度，再为接收像素 i 累加贡献。使用 groupshared 矩阵和两次组同步，
   无浮点原子累加，也没有逐目标重复计算所有连接的三重遍历。越界成员写零，边缘组不额外除以成员数量。

设 J_i = |n_y · w_yx| / |x_i-y|²，V_i 为连接可见性，则连续散射后缀的联合密度为

```text
q_i(y, w) = V_i * p_bsdf(x_i, w_xy) * J_i * p_bsdf(y, view=x_i, w)
L_i += F_i(y_j, w_j) / sum_k q_k(y_j, w_j)
```

这对应论文的 balance heuristic；必须保留第二顶点随入射方向变化的 PDF。
材质 `eval()` 已含散射方向的着色余弦，转换面积密度的 J 则使用几何法线。
StandardMaterial 的连续采样报告混合 PDF，因此分子使用完整连续 BSDF，不能将选中单个 lobe 的权重直接用于该 MIS。

NEE 使用已有的均匀发光三角形、解析光源和环境采样。它们在同一个 y 的采样分布不随入射方向改变，
所以灯光 PDF 在组内 balance 比值中抵消，NEE 分母只需归约 `V_i * p_bsdf(x_i,w_xy) * J_i`。
灯光 PDF 仍参与 y 处的本地 MIS：K 个光源样本对一个 BSDF 样本，使用 `K*p_light` 与 `p_bsdf` 的 balance 权重。
z 的 emission 单独保存，从而能按每个重连方向重新计算其本地权重；后续辐亮度正常复用。
解析光源没有可被 BSDF 命中的几何，因此不参加本地 BSDF/光源竞争。

本实现沿用 RenderLab 的本地 balance MIS；Falcor 参考版本在此使用 power heuristic。
两者的组内 MIS 都是论文的 balance heuristic。这里也复用解析光源、环境光和连续透射，
不局限于参考实现的发光网格与连续反射。delta 反射/折射事件的贡献留在原像素；
混合材质仍接收其他样本提供的连续贡献。路径后缀的 Russian roulette 仅依赖后缀自身的吞吐量。

两阶段均使用 Vulkan inline ray query，复用共享 alpha test、场景和材质接口。
公共 `path_tracer_lighting.slang` 把光源采样与 BSDF 求值分开，供原直接光估计和本 pass 使用；
现有 TraceRay 调用继续使用原后端。CPU 通过 Slang reflection 检查结构化缓冲步长。
默认每像素额外存储 64 字节路径记录、32 字节光源记录和 16 字节本地辐亮度，1080p 约 221.5 MiB，
不含 vbuffer、最终输出与累积纹理；每增加一个光源样本再增加 32 字节/像素。

此估计器针对当前针孔像素中心与有限路径长度；无空间滤波、时间路径复用或半径截断。
delta 路径不获得跨像素复用的加速。主表面的直接光仍独立采样，所以直接光噪声可能限制总体收益。

## 实验报告（2026-12-02）

Windows、Release、Vulkan，RTX 2070（驱动 610.88），通过命令行无窗口运行，开启 RHI validation。
先构建 `RenderLab`，再用 `test/path-reuse/PathReuseSmoke.cpp` 读取 GPU 线性 RGB 输出并检查有限值和非负值。
没有使用桌面截图或界面自动化。

Cornell Box，128×128，6 次间接反弹，第二顶点 1 个光源样本，关闭 HDR，固定像素中心。
参考图为同一 pass 关闭复用的 16,384 spp，以下为单组 128 spp 结果，对所有 RGB 像素求 MSE：

| 方法 | MSE | 相对独立追踪 |
| --- | ---: | ---: |
| 关闭复用 | 2.93036e-5 | 1.000 |
| N-rooks | 1.24741e-5 | 0.426 |
| Tiles | 1.16170e-5 | 0.396 |

N-rooks 的同采样数误差约降低 57.4%，Tiles 约降低 60.4%。4096 spp 时两种复用均值分别为
0.26932368、0.26932297，参考均值 0.26930835；其相对参考的 MSE 为 6.37e-7、6.20e-7。
这是有限样本一致性检查，不是统计学上的无偏性证明。

GPU 时间包含 VBuffer、追踪/重连、累积和 Debug，排除前 64 帧：长测独立追踪约 0.133 ms/帧，
N-rooks 约 0.530 ms/帧，Tiles 约 0.477 ms/帧。单次小分辨率实验中，重连开销高于该场景的
总体误差缩减收益，**没有复现论文的数量级加速**。短测计时还会受 GPU 时钟影响；不能把同 spp 的误差下降直接当作加速比。
原始图像、日志和数值在本地 `test/path-reuse/`，其中 `results.json` 保存逐项 MSE。

其他针对性验证：

- Veach bidir：96×64、2048 spp，关闭复用与 N-rooks 的平均 RGB 为 0.14733135 与 0.14733563。
- `lightSamples=4`：Cornell Box、4096 spp，独立/复用均值为 0.26930892 / 0.26932847，检查多样本 MIS。
- 现有混合光源与 alpha cutout 场景：33×19、128 spp、4 个光源样本，全部输出有限、非负；覆盖不完整边缘组。
- `PathReuseLifecycle.cpp`：17×11 到 9×7 的 resize、累积、参数变化、缓冲重建、相机变化、空场景、场景替换、两套 HDR 后处理均通过。
- `GraphSelectionCheck.cpp`：包含 PathReuse 的五种 graph 配置独立保存、恢复、重置；缺失字段拒绝读取。

复现示例（仓库根目录，测试工具使用当前 Release 库编译）：

```powershell
cmake --build build/release --target RenderLab --parallel 8
cmd /c test\path-reuse\build-smoke.cmd
$env:PATH = (Resolve-Path build/release).Path + ';' + $env:PATH
test/path-reuse/PathReuseSmoke.exe assets cornell_box 6 128 128 1 rooks test/path-reuse/rooks-128.pfm
```

测试工具依次接受资产根目录、场景 ID、间接反弹数、spp、尺寸（`128` 或 `128x96`）、
第二顶点光源样本数、模式（`independent` / `rooks` / `tiles` / `minimal`）、PFM 输出路径。
`test/` 保持仓库既有的忽略规则，属于本地轻量验证工具。
