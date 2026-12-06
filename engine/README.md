# RenderLab Python

在仓库根目录运行 Python 编辑器。SlangPy 创建窗口、接收键鼠事件并通过 Vulkan 渲染。启动算法由 `config/config.json` 的 `renderer.pipeline` 决定。

```powershell
python main.py
```

用 `python main.py --pipeline RestirPT` 指定启动算法。编辑器的 **Pipeline** 菜单可在运行时切换，手动选择会随配置保存。使用 `--config` 可指定配置文件，资产路径相对于配置文件解析。

## 渲染算法

| 配置 ID | 管线 |
| --- | --- |
| `Minimal` | [单向路径追踪](algorithms/minimal/README.md) |
| `Restir` | [ReSTIR 直接光照](algorithms/restir/DI/README.md) |
| `RestirPT` | [ReSTIR 路径追踪](algorithms/restir/PT/README.md) |
| `Bdpt` | [双向路径追踪](algorithms/bdpt/README.md) |
| `PhotonMapping` | [光子映射](algorithms/photon/README.md) |
| `PathReuse` | [像素间路径复用](algorithms/path_reuse/README.md) |
| `PSSMLT` | [主样本空间 Metropolis](algorithms/pssmlt/README.md) |
| `GdMlt` | [梯度域 Metropolis](algorithms/gdmlt/README.md) |
| `Gdpt` | [梯度域路径追踪](algorithms/gdpt/README.md) |
| `ImageSpaceControlVariates` | [图像空间控制变量](algorithms/control_variates/README.md) |

各管线从 `renderer.pipelines.<ID>` 读取参数，编辑器可以调整当前算法的采样、复用或重建设置。所有算法输出线性 HDR，Python 窗口沿用现有的 Reinhard 色调映射。

## 资产导入

在当前 Python 环境安装依赖。MikkTSpace 的 Python 绑定在 Windows 上需要 MSVC 编译工具，构建依赖使用 Cython 0.29。

```powershell
python -m pip install --build-constraint build-constraints.txt pymikktspace==0.3.0
python -m pip install -r requirements.txt
```

在仓库根目录运行导入命令。源路径相对于当前工作目录解析，输出写入配置的资产目录。

```powershell
python import_assets.py scene resource/triangle.gltf --id triangle_demo
python import_assets.py scene resource/rtpm/Scenes/veach-bidir/veachBiDir.pyscene
python import_assets.py mesh resource/triangle.gltf --longest-side 2
python import_assets.py texture test/standard-material/pixel.png --color-space srgb
python import_assets.py environmentmap resource/newport_loft.hdr
```

重新打开编辑器即可在场景列表选择新导入的 Environment 场景。同名资产按数字后缀分配新 ID，命令结束时打印实际 ID。`scene` 支持 `--kind environment|model-preview` 和 `--scale`。`mesh` 支持 `--scale` 或 `--longest-side`。使用其他配置时，将 `--config 文件路径` 放在子命令前。

## 目录

| 位置 | 职责 |
| --- | --- |
| [../main.py](../main.py) | 窗口、交换链、帧循环和管线选择 |
| [common.py](common.py) / [config.py](config.py) | 工程路径、SlangPy 设备与缓存、JSON/模型序列化与配置读写 |
| [scene/](scene/) | 资产仓库、场景与场景层管理、相机、材质与变换 |
| [gpu/](gpu/) | GPU 场景、资源与材质绑定、光线追踪加速结构和色调映射（`tone_map.slang`） |
| [ui/](ui/) | ImGui 面板、相机输入与窗口管理 |
| [importer/](importer/) | 资产导入管线（批量发布、场景/纹理处理与 `formats/` 格式解析器） |
| [algorithms/shared/](algorithms/shared/) | 算法共用的管线、VBuffer、累积、MLT 引导采样、梯度重建和公共 Slang 函数 |
| [algorithms/minimal/](algorithms/minimal/README.md) | VBuffer、路径追踪和累积的执行顺序与设置 |
| [shaders/](shaders/) | 公共 Slang 基础库（`Rendering/`、`Scene/`、`Utils/`） |

## 编辑器

- 右侧面板可切换场景、场景层和渲染管线。
- 按住鼠标右键或按 V 进入自由漫游。W/S 前后移动，A/D 左右移动，Q/E 上下移动，Shift 加速，滚轮调整视野。
- **Camera → Capture** 将当前机位保存到基础场景并设为启动机位。**Load** 可以恢复此前保存的机位。
- `editor.width` 和 `editor.height` 设置主窗口尺寸。`renderer.width` 和 `renderer.height` 设置渲染分辨率，使用 `--config` 时也须提供这两个字段。两组尺寸均在启动时读取。
- **Minimal Path Tracer → Max bounces** 控制间接弹射次数。**Accumulate** 启用线性 HDR 逐帧平均。Esc 退出时保存渲染设置和场景选择。
- **Experiment** 显示当前管线提供的实验。开始时记录当前机位和渲染分辨率，完成后可切换阶段图像、与参考图比较。点击 **Save experiment** 将报告和图像保存到仓库根目录的 `results/`，每次导出创建独立目录。
