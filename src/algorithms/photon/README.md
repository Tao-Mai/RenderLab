# Photon Mapping

在 `Render graph` 中选择 `Photon Mapping`。配置枚举为 `PhotonMapping`，参数保存在
`renderer.graphs.PhotonMapping.passes.photonMapping`：

| 参数 | 默认值 | 含义 |
| --- | --- | --- |
| `maxPathLength` | 8 | 完整光源到相机路径的最大边数，范围 2–20；2 只计算直接光与可见发光体。 |
| `photonsPerFrame` | 65536 | 每帧发射的光源路径数，范围 1–262144；包含未命中或被吸收的路径。 |
| `gatherRadius` | 0.01 | 收集半径相对于场景包围球半径的比例，范围 0.0001–1。 |

`PhotonMappingPass` 每帧先发射光子，再追踪相机路径。两个阶段都通过现有
`RayTracingProgram` 执行，复用场景加速结构、StandardMaterial 和 alpha test。
发光三角形、点光源（含聚光）、矩形光、方向光和环境均可发射光子；
方向光与环境从场景包围球的投影圆盘发射。光源条目均匀选择，通量包含
光源选择、位置和方向的采样 PDF。光子散射使用 importance transport，
处理折射的 eta 平方因子与几何/着色法线修正。

光子仅在经历过至少一次散射后存入连续 BSDF 表面，保留入射通量、方向、
位置、几何法线、实例和光源路径长度。首个交点的直接光由相机阶段的 NEE 计算，
避免重复计亮。相机路径在连续表面收集光子，并继续采样 delta 反射/折射；
混合材质的连续贡献与 delta 贡献分别累加。光子与相机路径长度之和受到
`maxPathLength` 限制。

光子使用单元边长等于收集半径的空间哈希。每条路径的每个可存储深度有独立槽位，
通过原子交换插入桶链表，不存在容量溢出后静默丢弃光子的情况。
相机查询相邻 27 个单元，并校验真实单元坐标，哈希碰撞不会重复计数。
两个阶段分别以 UAV 写入和 SRV 读取光子缓冲，由 RHI 管理阶段间资源屏障。

收集使用二维 Epanechnikov 核：

```text
L_indirect = Σ power_i · f(wi_i, wo) · 2(1 - distance_i² / radius²)
             / (π · radius² · photonsPerFrame),    distance_i < radius
```

材质 `eval()` 包含入射余弦，因此收集时先去掉该因子。
只接收同实例、几何法线接近且位于局部切平面附近的光子，减少薄壁和相邻物体的漏光。
这是有限半径下的表面过滤：实例接缝、表面边界和曲率较大的区域仍可能偏暗。
收集半径也会平滑焦散与高光细节，减小半径时应增加光子数或累积帧数。

这是固定半径的两阶段 Photon Mapping。每帧重新采样光子，现有 Accumulate pass
降低随机噪声，但不会消除固定半径的密度估计偏差，也不执行 SPPM 的逐像素半径递推。
Graph 复用 HDR、Bloom、后处理与 Debug 输出。相机使用当前针孔模型和裁剪范围，
在像素内随机采样。场景、相机、尺寸或算法参数变化后重新累积。

每个光子记录 64 字节，最多预留 `photonsPerFrame × (maxPathLength - 2)` 个记录，
另有向上取 2 的幂个哈希桶，每桶 4 字节。默认约 26 MiB。
调整光子数或路径长度会重新编译图并分配缓冲；调整半径只更新 uniform。

算法与密度估计参考 [PBRT 第三版 Photon Mapping](https://pbr-book.org/3ed-2018/Light_Transport_III_Bidirectional_Methods/Stochastic_Progressive_Photon_Mapping)。
