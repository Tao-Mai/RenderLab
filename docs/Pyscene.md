# 原生 Python 场景

`.pyscene` 接入 `ModelImport::open()`、`AssetImporter::loadScene()` 和 `SceneManager::loadSource()`。
程序嵌入 CPython，直接执行源脚本，Python 对象通过原生绑定修改正在构建的材质、网格实例、相机和灯光。
脚本可以使用循环、字典、函数、标准库和同目录 Python 模块。

直接打开并渲染原始文件：

```powershell
.\build\release\RenderLab.exe --scene resource/rtpm/Scenes/caustic-glass/caustic_glass.pyscene
```

此入口在内存中构建 Scene，Mesh 和材质复用现有资产管线，不生成 Scene JSON。
退出时保留原来配置的启动场景。相机捕获会显式保存当前场景快照。

需要加入编辑器的场景列表时，使用同一个原生执行入口导入并保存：

```powershell
.\build\release\RenderLab.exe --import-scene resource/rtpm/Scenes/veach-bidir/veachBiDir.pyscene --id rtpm_veach_bidir
```

## 场景 API

- 自动提供 `sceneBuilder` 与 `falcor` 模块中的场景类型，也可显式 `from falcor import *`。
- `sceneBuilder.importScene()` 加载 `.pyscene`、PBRT、glTF 或 Assimp 支持的模型。嵌套脚本共享同一个 Builder，各脚本的变量作用域独立；文件路径相对于当前脚本解析，并检查递归引用。
- `Material` / `StandardMaterial` 创建材质；`getMaterial(name)` 使用源文件中的材质名查找，`materials` 支持遍历并原地修改属性。
- 支持底色、镜面参数、粗糙度、金属度、发光颜色和倍率、透射颜色和强度、IOR、双面、薄表面及 Alpha 阈值。表面参数遵循 Falcor 的 FP16 精度约定。
- `TriangleMesh.createFromFile()` 复用 Assimp 几何导入，配合 `addTriangleMesh()`、`addNode()`、`addMeshInstance()` 创建和复用实例。
- `Transform` 提供平移、Euler 旋转（度）和缩放，`addNode()` 可指定父节点。
- `Camera` 支持位置、目标、上方向、焦距、传感器高度、裁剪面、光圈半径和焦平面距离。垂直 FOV 根据焦距和传感器高度计算，默认高度为 24 mm。
- `PointLight` 支持 RGB 辐射强度、位置、方向、锥形半角及半影；`DirectionalLight` 支持方向和 RGB 强度。
- `loadEnvMap()` 复用现有环境贴图导入。

当前执行静态场景，覆盖下面六份原始脚本所用的 API。相机 roll 和动画仍受现有相机实现限制，遇到时明确报错。
未知 API、未知属性、缺失文件和未定义材质会报错；Python 错误保留源文件名、行号和 traceback。
`nestedPriority`、`volumeAbsorption` 以及 PBRT 的体介质会记录明确警告：当前渲染器没有嵌套介质和体传输，相关玻璃效果只应用可支持的表面参数。

构建需要 Python 3.10+ 的解释器和嵌入开发库。CMake 通过 `find_package(Python3 ... Development.Embed)` 获取依赖，
将 `falcor.py` 部署至构建目录的 `python/`，在 Windows 复制 Python DLL。运行时使用配置时选定的 Python 标准库。

## RTPM 原始资产

来源为 [SirKero/RTProgressivePhotonMapper 的 Scenes](https://github.com/SirKero/RTProgressivePhotonMapper/tree/master/Scenes)，
固定在提交 `3398d9659df48fe57c65ce40950599bf094bf2ba`，保存于 `resource/rtpm/Scenes/`。
下载的 69 个原始文件共 145,908,360 字节，逐文件校验 Git blob SHA-1，所有 `.pyscene` 保留原始内容。
下载清单见 `resource/rtpm/downloads.json`，导入统计与引用记录见 `resource/rtpm/imports.json`。

| 源脚本 | 已导入的 Scene ID | 对象数 |
| --- | --- | ---: |
| `caustic-glass/caustic_glass.pyscene` | `rtpm_caustic_glass` | 2 |
| `veach-bidir/veachBiDir.pyscene` | `rtpm_veach_bidir` | 14 |
| `water-caustic/waterCaustic.pyscene` | `rtpm_water_caustic` | 9 |
| `living-room-3/livingRoom.pyscene` | `rtpm_living_room` | 36 |
| `Bistro_v5_2/RTPM_BistroInterior_Wine_PerformanceTestPosition.pyscene` | `rtpm_bistro_interior_wine` | 2,289 |
| `Bistro_v5_2/RTPM_BistroFull.pyscene` | `rtpm_bistro_full` | 3,880 |

六个场景共 6,230 个对象、6,462,750 个三角形实例。Bistro 的 FBX 与纹理按上游 README 要求补齐，
复用 `resource/orca/Bistro/Bistro_v5_2/` 中的 NVIDIA 原始资产：FBX 使用硬链接，`Textures` 使用目录联接。
上游和 ORCA 的许可证均保留在原目录内。所有资产继续遵守仓库原有的 gitignore。
