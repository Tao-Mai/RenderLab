# Primary Sample Space Metropolis Light Transport

实现 Kelemen、Szirmay-Kalos、Antal、Csonka 的 *A Simple and Robust Mutation Strategy for the Metropolis Light Transport Algorithm*（Eurographics 2002）。选择 `PSSMLT` graph；算法参数位于 `renderer.graphs.PSSMLT.passes.pssMlt`。

## 实现过程

1. **采样映射**：把两个连续屏幕坐标与每次散射的 NEE、BSDF、俄罗斯轮盘随机数作为 primary sample vector。用现有材质、解析光、面光源、环境光和 ray query 构造路径；NEE 与 BSDF 命中光源采用项目的 balance MIS。一个向量输出一个像素的 RGB 路径追踪估计值 `F(u)`，目标函数 `I(u)` 为其亮度。
2. **Bootstrap**：独立均匀采样，前缀和构造亮度 CDF，以亮度为权重选择每条链的起点，同时估计 `b = integral I(u) du`。
3. **大小步扰动**：大步独立重采样整个向量；小步逐维选择随机正负号，位移 `maxStep * exp(log(minStep / maxStep) * U)`，在单位区间环绕。提议分布对称，接受率为 `min(1, I(proposal) / I(current))`。当前目标为零时接受提议；拒绝不改变链的向量。
4. **利用拒绝样本及大步样本**：按论文第 5 节，旧状态 splat 权重为 `(1-a)/(I(current)/b + pLarge)`，候选权重为 `(a+isLarge)/(I(proposal)/b + pLarge)`。这里独立大步候选在被拒绝时仍贡献 `isLarge` 那一项。关闭 `combineLargeSteps` 时退化为普通 MLT 的 `b*(1-a)/I(current)` 与 `b*a/I(proposal)`，用于消融比较。
5. **归一化和累积**：每帧清空 splat buffer，resolve 乘以 `width * height / (chainCount * mutationsPerFrame)`。独立大步（包括零贡献及被拒绝的候选）继续估计 `b`，供下一帧使用；逐帧平均已经完成加权的图像，不能用新的 `b` 重新缩放过去的 MIS splat。bootstrap 全零时，该帧使用仅大步贡献的独立估计器 `isLarge * F / pLarge`，找到有贡献路径后自然进入 MLT。

Graph 采用 `VBuffer → Debug` 与 `PssMlt → 后处理 → Debug` 两条支路。PSSMLT 自己追踪连续屏幕坐标的主光线；VBuffer 用于原有调试显示。累积在 pass 内完成，graph 不再接外部 AccumulatePass。场景、相机、分辨率与采样参数变化时重新 bootstrap。

## 配置

| 参数 | 含义 |
| --- | --- |
| `accumulate` | 跨帧平均归一化后的估计，默认开启。 |
| `maxBounces` | 最大间接反弹数，与 MinimalPathTracer 一致，0 仍计算主表面直接光 |
| `chainCount` | 并行 Markov 链数 |
| `bootstrapSamples` | 初始独立样本数 |
| `mutationsPerFrame` | 每链每帧提议数；提议数不等于接受数 |
| `largeStepProbability` | 大步概率，必须大于 0；设为 1 可检查纯独立提议 |
| `minStep`, `maxStep` | 小步幅度区间，默认采用论文的 1/1024 与 1/64 |
| `useRussianRoulette` | 是否启用俄罗斯轮盘 |
| `combineLargeSteps` | 是否启用论文的大步/Metropolis MIS |
| `seed` | 可复现的随机种子 |

`sampleDensity` 输出每像素每帧的预期 MCMC 访问数（接受与拒绝概率相加），用于观察采样集中位置。它不是亮度，也不作为颜色的逐像素分母。

## 与论文的范围差异

- 论文允许任意 random walk；本实现采用单向路径追踪与 NEE，不实现论文实验中的 BDPT 路径族，也不改变现有 BDPT/GDMLT。
- 使用有限最大深度，每次接受时提交整个 primary vector，替代第 4 节无限维空间的 lazy 时间戳/回滚栈。在当前有界维数下，其采样分布相同，但不具备 lazy 方法节省未访问维度工作的优势。每顶点预留 NEE 4 维、BSDF 4 维、轮盘 1 维，避免材质与路径长度分支复用不同语义的随机数。
- `b` 来自有限 bootstrap 和在线独立样本；有限样本有初始化和归一化误差，不声称严格无偏或复现论文的性能倍数。狭窄光路依旧需要足够大步发现，低采样图像可能出现链相关的斑块。

## 简要实验报告

验证日期：2026-12-03。等并行渲染框架修改完成后，使用当前接口构建和运行；没有使用窗口自动化。

- MSVC Release 构建 `RenderLab`、`PssMltSmoke` 成功。GPU smoke 通过 Vulkan 执行，实际编译/绑定 bootstrap、scan、initialize、mutate、normalize、resolve。
- `test/pssmlt/estimator_check.py` 以含零贡献和不同 RGB/亮度的 4 个离散状态精确枚举：普通 MLT、论文 MIS、零归一化独立估计共 9 组通过，同时通过 24 位环绕扰动可逆性检查。
- Cornell Box 的 37×29、4 帧 smoke 输出有限且非负，覆盖非线程组整数倍尺寸。17×13、4 帧无光空场景在 bootstrap 全零时保持精确黑色，无 NaN。
- 数值对照：32×32，`maxBounces=4`、1024 链、8192 bootstrap 样本、每链每帧 16 次扰动、64 帧，即每像素平均 1024 次提议。参考图采用 Minimal 的 256×256、256 spp，再以 8×8 box filter 缩为 32×32。

| 模式 | 全图 RGB 均值 | 相对参考均值差 | 对参考 MSE |
| --- | ---: | ---: | ---: |
| PSSMLT，论文 MIS | 0.247618 | +2.55% | 0.002490 |
| 全部使用大步提议 | 0.250082 | +3.57% | 0.006284 |
| 关闭大步 MIS | 0.249705 | +3.41% | 0.002595 |
| 下采样 Minimal 参考 | 0.241467 | — | — |

直接用 32×32 的 Minimal 比较，会在灯面边缘产生明显的像素覆盖差异：Minimal 使用固定像素中心，PSSMLT 积分整个像素面积。提高参考分辨率后差异显著缩小。上述参考本身仍有离散覆盖与蒙特卡洛误差；这次小实验验证通路和权重，没有测量跨场景收敛率或宣称论文级加速。GPU 输出与日志保存在 `tmp/paper-implementation/`。

本地验证命令（`test/` 沿用仓库现有忽略规则）：

```powershell
cmake -S . -B build/release -DBUILD_TESTING=ON
cmake --build build/release --target RenderLab PssMltSmoke -j 8
python test/pssmlt/estimator_check.py
build/release/PssMltSmoke.exe assets cornell_box test/pssmlt/smoke.json 64 32 32 mlt tmp/paper-implementation/mlt.pfm
```
