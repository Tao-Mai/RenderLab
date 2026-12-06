# RenderLab

RenderLab 使用 Python、SlangPy 和 Slang（Vulkan 光线追踪）实现十套光传输算法与交互式查看器。

## 快速开始

在仓库根目录运行：

```powershell
python main.py
python main.py --pipeline RestirPT
```

依赖安装、资产导入和编辑器用法见 [engine/README.md](engine/README.md)。应用配置见 [config/config.json](config/config.json)。

## 独立实验

在仓库根目录运行无窗口实验。

```powershell
python -m experiment --pipeline Minimal
```

实验读取配置中的初始场景、机位和渲染分辨率。用 `--config` 指定配置文件，`--settings` 指定实验参数的 JSON 文件，`--experiment` 选择实验。完成后输出 `results/` 下的结果目录，其中包含阶段图像和指标报告。 [实验代码](experiment/)

## 算法实现

全部算法位于 [engine/algorithms](engine/algorithms/)：

- [minimal](engine/algorithms/minimal/README.md)：单向路径追踪（MinimalPathTracer）
- [restir/DI](engine/algorithms/restir/DI/README.md)：ReSTIR 直接光照
- [restir/PT](engine/algorithms/restir/PT/README.md)：ReSTIR 路径追踪
- [bdpt](engine/algorithms/bdpt/README.md)：双向路径追踪（BDPT）
- [photon](engine/algorithms/photon/README.md)：光子映射（Photon Mapping）
- [path_reuse](engine/algorithms/path_reuse/README.md)：像素间路径复用（Path Reuse）
- [pssmlt](engine/algorithms/pssmlt/README.md)：主样本空间 Metropolis（PSSMLT）
- [gdmlt](engine/algorithms/gdmlt/README.md)：梯度域 Metropolis（GDMLT）
- [gdpt](engine/algorithms/gdpt/README.md)：梯度域路径追踪（GDPT）
- [control_variates](engine/algorithms/control_variates/README.md)：图像空间控制变量（Image-space Control Variates）

## 文档导航

| 主题 | 内容 |
| --- | --- |
| [Python 使用说明](engine/README.md) | 依赖安装、启动命令、资产导入与目录结构 |
| [功能清单](docs/Feature.md) | 路径追踪和编辑器功能 |
| [项目架构](docs/Architecture.md) | 场景、资产、渲染器与编辑器的职责 |
| [物理仿真](physics/README.md) | 刚体配置、固定步进与渲染同步 |
| [材质工作流](docs/Material.md) | MR / SG 材质求值、统一 BRDF |
| [原生 Python 场景](docs/Pyscene.md) | 导入 `.pyscene`、场景 API 与 RTPM 资产 |
