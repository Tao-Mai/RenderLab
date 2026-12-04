# Image-space Control Variates

实现 Rousselle、Jarosz、Novák 的 *Image-space Control Variates for Rendering*，TOG 35(6), 2016。
[作者页面](https://jannovak.info/publications/CVRendering/index.html)，DOI: 10.1145/2980179.2982443。

## 使用

在 Render Graph 中选择 **Image-space Control Variates**。配置位于
`renderer.graphs.ImageSpaceControlVariates.passes.controlVariates`，该 Pass 的 `accumulate` 控制采样统计累积。
该 pass 自己累积并重建，graph 不再对已重建图像做第二次时间平均。

```json
{
    "mode": "GradientDomain",
    "reconstruction": "Weighted",
    "maxBounces": 6,
    "samplesPerFrame": 4,
    "iterations": 100,
    "seed": 1,
    "controlSamples": 256,
    "varianceEpsilon": 0.01,
    "poissonAlpha": 0.2,
    "prefilter": true
}
```

- `GradientDomain`：采样颜色及右、下有限差分，选择 `Weighted`、`Uniform`、`CrossWeighted`、`Primal` 或 `WeightedPoisson`。
- `ReRendering`：先累积 `controlSamples` 个控制图样本，显示 “Control ready” 后编辑场景材质。保留原材质快照和控制图，重新采样编辑后的图像及差分。支持前三种组合及 `Primal`；`Uniform` 在这里表示原始估计与 CV 估计等权组合。
- `samplesPerFrame` 为至少 4 的偶数；`controlSamples` 为至少 4 的偶数。UI 用样本对设置，保证两个独立半缓冲各至少有两个样本。
- 重渲染可改变普通 BSDF 参数，包括颜色、粗糙度和折射率。相机、几何、材质重新绑定、解析灯光、环境、发光或 alpha 遮罩变化会废弃控制图并重新捕获；未捕获完成时编辑材质也会重新开始。
- 关闭 `accumulate` 时，每帧使用新的随机数并仅重建该帧样本；重渲染的控制图仍单独捕获、保留。

## 实现过程

1. `sample.slang` 使用相同随机数分别追踪中心、右邻居和下邻居，构造
   `F`、`X = F_right - F`、`Y = F_down - F`。这是论文 §5.1 的 primary sample space 配对方案。
   相机在每个像素内随机采样，复用现有材质、直接光照、MIS、alpha test 和俄罗斯轮盘接口。
2. `moments.slang` 将完整样本组按奇偶分入两个半缓冲，用 Welford 记录 RGB 均值及 M2。
   重建使用均值方差 `M2 / (n * (n - 1))`；合并两半时包含均值差的平方修正项。
3. `reconstruct.slang` 实现 Eq.22 的五点迭代。颜色使用上一轮结果，梯度始终固定。
   `Weighted` 按 Eq.10/23 使用中心方差及“中心方差 + 边梯度方差”的逆方差权重，初始中心方差取五点中值；
   每轮按 Eq.24 乘以 `1 / (1 + varianceEpsilon + 4 * 0.5^iteration)`。
   图像边界用中心自环补齐缺失邻居，均匀迭代保持有限图像总能量。
4. `CrossWeighted` 用 A 的统计量重建 B，再用 B 的统计量重建 A，最后平均。
   权重和颜色不共享样本；重渲染时控制图也拆成独立两半。HDR 输出与协方差权重保留负值。
5. 重渲染冻结独立的材质 GPU buffer、纹理和 sampler 引用。配对追踪当前材质的 `F1`、旧材质的 `H1`，
   构造 `D = F1 - H1` 和 `CV = D + H0`。按 Eq.14–16 求两估计器协方差，再用 Eq.11 组合。
   实现 3×3 搜索 / 3×3 patch 的颜色引导 NLM 方差预滤波、非 PSD 协方差的独立权重处理，以及零方差时的采样数权重。
6. `WeightedPoisson` 用单位 primal 权重、对称梯度置信权重及 Jacobi 迭代解加权 screened Poisson 系统。
   `iterations` 是求解迭代次数，`poissonAlpha` 是 screening 强度。

论文 Eq.32 的印刷方差比与同段“相对权重”解释及 Eq.10 方向相反。本实现使用从 Eq.10 推导的精度比：
`min(v_p / (v_p + v_edge), v_q / (v_q + v_edge))`，避免给更嘈杂的梯度更高权重；shader 中也标明了这一选择。

## 实现范围

没有实现 Kettunen 的路径移位算子；相邻像素使用完整 PSS 配对路径，相关性通常较弱，每个梯度域样本最多追踪三条路径。
重渲染也使用两条相同随机数的完整路径，各自保留自己的 BSDF PDF，支持粗糙度和 delta 路径分岔；
没有采用论文 §4 在同一条几何路径、当前材质 PDF 下双重求值的成本优化。
因此这里实现了论文的控制变量估计和重建方法，但不声称复现其移位路径性能或原论文全部场景数据。

`Weighted` 和估计权重的 `WeightedPoisson` 会有统计相关导致的偏差；`CrossWeighted` 消除这种权重偏差，
不消除有限路径深度等基础积分器的限制。`Primal` 是同一组采样的原始颜色缓冲，切换重建方法不会丢弃已有梯度。
内存随像素数线性增长：每个像素的两半统计共 144 字节；重渲染另需 144 字节的控制图统计，外加重建纹理。

## 简单实验（2026-12-02）

Windows Release / Vulkan，无窗口命令行测试，关闭后处理，检查线性 RGB。
主程序构建成功；采样 shader 的全光源/无光源变体以及五个重建入口通过 Slang → SPIR-V 编译。
GPU 上验证 `SampleMoments` 在项目 scalar layout 下 stride 为 72 字节。

Cornell Box，37×29，6 次间接反弹，32 spp，100 次重建迭代；参考为独立 seed 的 128 spp 原始颜色估计：

| 方法 | RGB 均值 | RGB MSE |
|---|---:|---:|
| Primal | 0.194708 | 0.0166835 |
| Uniform | 0.194708 | 0.0140342 |
| Weighted | 0.195714 | 0.00808835 |
| CrossWeighted | 0.195989 | 0.00847320 |
| WeightedPoisson | 0.194586 | 0.0112772 |
| 128 spp 参考 | 0.192885 | — |

该次 Weighted 的 MSE 比同组 Primal 低约 51.5%。这是单 seed、小图、同 primal spp 的健全性实验，
参考本身仍有噪声，不能解释为等时间加速比或论文质量复现。Uniform 的负像素保持原值，以免截断引入额外偏差。

另外验证了：相机移动后首帧与新建 graph 最大差值为 0；尺寸从 37×29 改为 39×31 后同样为 0。
独立临时 point-light fixture 上捕获 8 spp 控制图，修改材质 RGB 后重渲染 16 spp；
输出均值 0.02622497，独立 64 spp 参考均值 0.02622326，RGB MSE 为 `1.37e-8`。
同样设置的交叉加权重渲染均值为 0.02622616，RGB MSE 为 `1.34e-8`。所有输出有限。

测试工具位于本地 `test/control-variates/`，沿用仓库忽略该目录的规则，不提交测试二进制或临时资产。
在已配置 MSVC 的终端中构建主程序，再执行：

```powershell
cmake --build build/release --target RenderLab --parallel 8
cmd /c test\control-variates\build-smoke.cmd
$env:PATH = (Resolve-Path build/release).Path + ';' + $env:PATH
test/control-variates/ControlVariatesSmoke.exe assets cornell_box 8 37x29 all test/control-variates/cornell
```

重渲染测试的 `rerender` / `rerender-cross` 模式会编辑传入的材质文件，应使用临时 fixture 副本。
