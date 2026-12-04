# Gradient-Domain Metropolis Light Transport

实现 Lehtinen 等人的 *Gradient-Domain Metropolis Light Transport*（SIGGRAPH 2013）的
成对路径积分、梯度驱动 Metropolis 和 screened Poisson 重建。
依据用户提供的论文第 4 节、5.2 节的非镜面特例与第 6 节。
[论文项目页](https://mediatech.aalto.fi/publications/graphics/GMLT/)

这是基于 RenderLab 材质和 Vulkan ray query 的 GPU 版本。突变器采用 primary sample space，
并非论文的 Veach 路径空间突变器；没有实现 manifold exploration 或镜面链 manifold shift。
连续表面使用确定性重连，不能重连的路径使用双向单边梯度估计。
因此实现了论文的主要估计与重建流程，但不能据此声称复现论文在复杂镜面传输中的性能。

## 使用与配置

在 `Render graph` 选择 **Gradient-Domain MLT**，或将 `config/config.json` 中的
`renderer.graph` 设为 `GdMlt`。参数保存在 `renderer.graphs.GdMlt.passes.gdMlt`。

图结构为：

```text
GdMltPass -- primal / gradientX / gradientY / direct --> GradientReconstructionPass
                                                     --> 后处理 --> Debug
VBufferPass -------------------------------------------------------> Debug
```

`sampleDensity` 也可作为 graph 输出，记录接受概率加权后的样本数。
`primal` 与两个梯度属于 MLT 处理的光路集合；默认开启直接光分离时，它们只含间接照明。
`direct` 是独立累积的直接照明与主射线自发光。`reconstruct.color` 为重建结果加上 `direct`。
这些都是线性 RGB 浮点结果，梯度有符号，重建结果不做非负截断。

| 参数 | 默认值 | 含义 |
| --- | --- | --- |
| `maxPathLength` | 8 | 相机到光源的最大边数，1 到 20；不同于 Minimal 的间接反弹数。 |
| `accumulate` | true | 在重建前跨帧累积采样结果。 |
| `chainCount` | 4096 | GPU 并行链数，1 到 65536。 |
| `bootstrapSamples` | 65536 | 初始化的独立路径样本数，支持非二次幂。 |
| `mutationsPerFrame` | 16 | 每条链每帧的突变次数，1 到 256。 |
| `seed` | 1 | bootstrap、链突变和直接光的随机种子。 |
| `separateDirect` | true | 每像素每帧独立采样直接光；MLT 只处理长度至少为 3 的路径。 |
| `largeStepProbability` | 0.3 | 全维重新采样的概率，必须大于 0。 |
| `minStep` / `maxStep` | 1/1024 / 1/16 | 归一化 primary sample 坐标中的对称小步范围。 |
| `alpha` | 0.2 | 同时用于采样目标和重建的粗图像权重，范围 0.01 到 4。 |
| `reconstruction` | `L1` | `L2`、正则化 `L1` IRLS，或直接查看 `Primal`。 |
| `solverIterations` | 128 | 每次线性求解的红黑 SOR 扫描次数，每次包含两种颜色。 |
| `irlsIterations` | 4 | L1 外层重加权次数。 |
| `irlsEpsilon` | 0.001 | L1 残差权重的正则化尺度。 |

所有 JSON 字段均为必填，缺失字段明确报错。已同步所有现有 graph 的配置，未增加旧配置读取分支。
相机、场景、尺寸和采样参数变化会重新 bootstrap 并清除累积；链数、路径长度和 bootstrap 数变化还会重建缓冲。
只修改重建模式、求解次数和 IRLS 参数时保留采样历史，可以比较同一组观测的重建结果。
关闭 `gdMlt` Pass 的 **Accumulate samples** 后，链继续演化，但只显示当前帧的样本。
Graph 不再额外添加 `AccumulatePass`，避免反复累积已经包含历史的估计。

## 实现过程

### 路径与确定性平移

`path_pair.slang` 每次选择连续光栅坐标、四种偏移方向之一、路径长度，以及 BSDF 命中或 NEE
终结策略，产生一条具体光路。路径长度和策略概率均计入吞吐量。终结策略使用 balance MIS，
连续材质使用完整 BSDF 与边缘混合 PDF；delta 事件使用已有材质的离散权重。
发光三角形、解析光源、环境、alpha test 与材质求值复用现有接口。

对连续首顶点 x 和下一顶点 y，将相机射线平移一个像素得到 x'，再连接 x' 到原来的 y。
保持 y 后的路径不变，重新求值 x' 和 y 的 BSDF，并检查连接可见性。
用原路径的采样密度作分母，不能换成偏移路径的采样密度：

```text
C' = lengthAndStrategyWeight
   * BSDF(x', directionToY) / p_bsdf(x, directionToY)
   * [ |n_y dot directionToX'| / |x'-y|² ] / [ |n_y dot directionToX| / |x-y|² ]
   * BSDF(y, view=x', outgoing) / p_bsdf(y, view=x, outgoing)
   * suffix
```

材质 `eval()` 已包含散射方向的着色余弦，面积转换使用几何法线。
论文 5.2 节的相机面积 Jacobian 与相机响应比值在光栅参数化下抵消，剩余的连接几何比值不能省略。
直接 NEE 使用相同的光源随机坐标，光源位置固定；其角度 PDF 中的几何转换已包含相应比值。
末端 emission 的 MIS 随新入射方向重新计算。

两个方向均可承载贡献时，梯度使用 `0.5 * sign * (C' - C)`；偏移失败或被遮挡时使用
`-sign * C`，由反方向的基路径估计补齐另一个像素。负偏移写入左侧或上侧边的位置。
图像边界没有跨边连接。原路径不承载光时不进入目标函数的支持域，对应论文 4.2.2 节的处理。
首、次散射为 delta 时不尝试连续重连，它们仍通过单边估计保留能量。

### Metropolis 与归一化

`primary_samples.slang` 为每个顶点保留固定维度块。全维大步独立采样；小步在 24 位环形格点上
采用随机符号与对数均匀步长。整数格点上的正负步幅完全对称，避免浮点取整改变 MH 转移比值。
拒绝提议不写回 primary vector；接受后重放同一个提议种子提交整组坐标。

以 `g = n * sign * (C' - C)`、`p = C / 4` 定义

```text
target = luminance(abs(g)) + alpha * luminance(p)
acceptance = min(1, proposedTarget / currentTarget)
```

当前状态为零密度时接受新提议，不除以零。bootstrap 用独立样本估计归一化常数，再以目标权重的
CDF 初始化各条链。大步提议（包括零贡献提议）持续修正归一化常数；每帧先归约再更新运行均值，
避免逐样本累积巨大浮点总和。全黑场景可正常得到零图像，bootstrap 不会无限重试。

`mutate.slang` 对旧、新状态分别 splat `(1-a)/targetOld` 和 `a/targetNew`，不丢弃拒绝样本。
用 uint CAS 实现有符号浮点累加，无需硬件 float atomic add。最终乘以
`4 * pixelCount * normalizer / mutationCount`；四倍来自偏移方向的均匀选择，粗图像已有 1/4 因子。
bootstrap 与突变的布局由 Slang reflection 检查。

### 重建

`GradientReconstructionPass` 求解论文式 (16)：

```text
min ||Dx I - gx||² + ||Dy I - gy||² + alpha² ||I - primal||²
```

使用自由边界和 GPU 红黑 SOR。L2 的系数固定；L1 对 RGB 各通道的梯度残差与
`alpha * (I - primal)` 残差做 IRLS，权重为 `1 / max(abs(residual), epsilon)`。
每次从 primal 初始化，最后叠加独立直接光，不在后处理中混入求解器职责。
有限迭代会影响对带噪方程的求解精度，L1 还是非线性的正则化近似，不能称为无偏重建。
MLT 的有限 bootstrap、有限链长和估计归一化常数同样不构成有限样本无偏性保证。

## 实验报告（2026-12-02）

Windows Release、Vulkan、RTX 2070，通过命令行和 RHI validation 无窗口执行。
以下均为本实现实测，不使用桌面截图或界面自动化，也不沿用论文的计时或 PSNR。

Cornell Box，32×32，最大路径长度 4，2048 条链，每帧每链 16 次突变，bootstrap 65536，
alpha=0.2，seed=1，直接光分离。为隔离重建效果，比较的是同一组样本的**间接 RGB** MSE。
参考为 BDPT 的 16384 spp 全图减去同分辨率、同采样数的直接光图。
实验求解器使用 256 次 SOR 和 4 次 IRLS；长测仅在采样结束时重建一次。

| 平均突变次数/像素 | Primal MSE | L2 MSE | L1 MSE |
| ---: | ---: | ---: | ---: |
| 2048 | 6.70693e-6 | 3.65724e-6 | 2.62434e-6 |
| 32768 | 7.05484e-7 | 5.30596e-7 | 4.46902e-7 |
| 131072 | 3.59338e-7 | 4.05514e-7 | 3.02368e-7 |

32768 突变/像素这组中，L2 和 L1 的间接误差分别比粗图像降低约 24.8% 和 36.7%；
更长采样时 L2 没有继续优于粗图像。
MLT 间接均值为 0.02409158，参考为 0.02397386；更长的 131072 突变/像素实验均值为 0.02404526。
这些是有限样本收敛检查，不能当作无偏性证明。直接光每帧只有 1 spp，低分辨率下可见光源边缘的
抗锯齿噪声主导全图误差：32768 突变/像素这组的完整 RGB MSE，Primal/L1 分别为
9.84556e-4 / 9.84128e-4，不能把间接部分的改善解释为全图同等改善。

长测采样 GPU 时间约 1.85 到 1.96 ms/帧，排除前四帧；32×32 下单次 256 扫描的 L2 约
1.25 ms，4 轮 L1 约 5.2 到 5.7 ms。计时依赖 GPU 时钟和同时运行的负载，仅作开销记录。
这次小规模实验没有验证论文的等时间优势，也没有复现其 Sibenik、Door、Torus 实验。

其他针对性检查：

- 17×11 合成 Poisson 问题，包含非零 direct 和边界哨兵值：L2 与独立 CPU 稠密方程解的
  最大绝对误差 9.997e-6。加入一个幅度 4 的梯度离群值后，L2/L1 相对真值 MSE 分别为
  1.69785e-2 / 7.20153e-5。
- 17×11 到 9×7 resize、非二次幂 bootstrap、非整工作组链数、参数/缓冲重建、相机变化、
  空场景、null 场景和场景替换通过；两套 HDR 后处理及关闭 accumulation 通过。
- 混合解析光源与 alpha cutout 场景，33×19；混合光源还以 `separateDirect=false` 运行，
  验证实际 MLT 样本与梯度输出。玻璃焦散场景 32×32、路径长度 8，输出有限且有非零间接能量。
- Graph 配置保存、恢复、重置通过；删除必填 `separateDirect` 后明确拒绝读取。
- `RenderLab` 构建通过。共用光源采样函数只将随机数生成器参数泛型化，未替换原 pass 的算法。

复现工具、日志、PFM 和 `results.json` 在本地 `test/gdmlt/`，遵守仓库的 test 忽略规则：

```powershell
cmake --build build/release --target RenderLab --parallel 8
cmd /c test\gdmlt\build-smoke.cmd
$env:PATH = (Resolve-Path build/release).Path + ';' + $env:PATH
test/gdmlt/GdMltSmoke.exe assets cornell_box test/gdmlt/evaluate.json 1024 32 test/gdmlt/result
```

参数依次是资产目录、场景 ID、完整 GdMltSettings JSON、帧数、尺寸（如 `33x19`）、输出前缀。
`build-lifecycle.cmd` 和 `build-poisson.cmd` 分别构建生命周期与独立 Poisson 检查工具。

## 范围与代价

- 没有实现镜面眼链传播、第二镜面链的 manifold shift、near-specular manifold 约束，以及论文使用的
  路径空间双向/镜头/流形突变。连续重连之外的单边估计方差可能很高；玻璃测试通过只说明没有丢弃这些路径。
- 路径以相机追踪和 NEE 生成，有限深度，不使用 Russian roulette；针孔相机、表面传输，沿用当前引擎的范围。
- 默认每像素约 200 字节供 splats、五张采样结果、重建及权重纹理使用，1080p 约 396 MiB，
  另有链、bootstrap、VBuffer 和后处理。高分辨率的每帧完整 IRLS 重建仍较昂贵。
- float32 splats、有限迭代和有限链长均存在数值/统计误差。不得据这次测试宣称严格无偏或达到论文加速比。
