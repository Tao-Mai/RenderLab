# PBRT v4 导入

`.pbrt` 接入现有 `AssetImporter::importScene` / `importMesh`，运行时仍使用 StandardMaterial。
参考本地 Falcor `d3739467a97c6e4ef0f0d42f8e8e722a5a97f658` 的
`Source/plugins/importers/PBRTImporter/{Builder.cpp,PBRTImporter.cpp}`，对应默认 `PBRTImporter:usePBRTMaterials=false`。

```powershell
.\build\release\RenderLab.exe --import-scene resource/veach_bidir/scene-v4.pbrt --id veach_bidir
```

## 材质映射

| PBRT 类型 | StandardMaterial |
| --- | --- |
| `diffuse` | MR，底色取 RGB `reflectance`（默认 0.5），粗糙度 1，金属度 0，双面 |
| `coateddiffuse` | MR，底色取 RGB 或 imagemap `reflectance`，粗糙度使用同一套 PBRT 映射，金属度 0，双面 |
| `conductor` | MR，金属度 1，底色为 RGB `eta/k` 的法向 Fresnel 反射率，双面；也支持 RGB `reflectance` 输入 |
| `dielectric` | MR，金属度 0，镜面透射 1，白色透射，厚表面，双面；IOR 默认 1.5，RGB eta 取三通道均值 |

粗糙度缺省为 0，`uroughness` / `vroughness` 分别覆盖 `roughness`，`remaproughness` 缺省为 true。
保留参考版本 `getRoughness()` 将 **u + v** 广播到两个分量的行为：先相加，启用 remap 时开平方，
再开平方转换为 StandardMaterial 的感知粗糙度。这与直接解释 PBRT 原始粗糙度不同。
例如 veach-bidir 的灯罩先得到 `sqrt(0.25 + 0.25)`。

Falcor 的底色、镜面参数和 IOR 使用 FP16 存储，导入时按同样精度舍入，再保存到本项目的浮点字段。
因此灯罩最终粗糙度为 `0.70703125`，底色约为 `(0.52490234, 0.39257813, 0.31054688)`。
发光辐亮度保持 FP32，不限制到 [0,1]。

`AreaLightSource "diffuse"` 为每个发光形状复制当前表面材质，并设置 `emissiveColor=L`、`emissiveFactor=1`；
不修改共享的非发光材质。未指定表面材质的面光源使用黑底色、粗糙度 0。
发光只在正面发生。参考 Falcor 的行为，`scale` 被读取但不乘入面光源辐亮度，
`twosided`、`power`、`filename` 和材质/PLY 的 displacement 参数记录警告后忽略。

## 几何与相机

- PLY 复用 Assimp 的几何准备阶段，包括 UV 翻转、缺失法线生成和 MikkTSpace 切线；不导入 PLY 自带材质。
- `sphere` 按 Falcor 的默认 32 × 16 分段生成三角网格，去除极点退化三角形；`zmin`、`zmax`、`phimax` 与 Falcor 一样记录警告后忽略。
- 内嵌三角网格使用 `P`、`N`、`uv`、`indices`，保留源 UV；要求每个顶点提供有效的 N，不自动修复缺失法线。
- `ReverseOrientation` 改变正面绕序，不反转源顶点法线；网格合并时同步处理负行列式变换。
- 相机按 Falcor 的 `inverse(cameraFromWorld) * invertZ` 约定取位置和方向，FOV 作为垂直视场。
  保留 `lensradius` 和 `focaldistance`；`--scale` 同时缩放几何、相机位置及镜头距离。
- PBRT 的 Film、Sampler、Integrator、PixelFilter、Accelerator 不改变应用渲染设置，与 Falcor 导入器相同。

## 支持范围

当前覆盖 RTPM 的 veach-bidir、water-caustic 和 living-room-3 所需的静态 PBRT v4 子集。
`reflectance` 支持 RGB 常量或命名的 `spectrum imagemap`，图像按 sRGB 导入，使用 UV 和 repeat wrap，支持 bilinear / trilinear filter。
文件引用相对于定义所在文件解析，包括 Include 中的几何与贴图。
`MakeNamedMedium` / `MediumInterface` 校验 homogeneous 定义及引用，并明确警告当前渲染器不计算体传输。
光谱值、默认铜光谱、其他材质/形状、解析/环境光源、对象实例和动画尚未接入，遇到时明确报错。
导入的表面参数须符合 StandardMaterial 的取值范围。相机受现有 yaw/pitch 表示限制，不接受带 roll 的相机。
缺失必需几何参数、未定义材质、错误参数类型、Include 循环等在文件入口使用 CHECK 报错。

验证使用命令行与资产数据对照，不执行界面自动化。Falcor 可通过 `--headless --device-type vulkan`
导入同一个 PBRT 文件，并导出材质、相机和场景统计用于比较。

`.pyscene` 可以在导入 PBRT 后继续修改具名材质和添加灯光，见 [原生 Python 场景](Pyscene.md)。
