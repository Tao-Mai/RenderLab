# RenderLab

RenderLab 使用 Python、SlangPy 和 Slang（Vulkan 光线追踪）实现十套光传输算法与交互式查看器。

## 快速开始

在仓库根目录运行：

```powershell
python src/main.py
python src/main.py --pipeline RestirPT
```

依赖安装、资产导入和编辑器用法见 [src/README.md](src/README.md)。应用配置见 [config/config.json](config/config.json)。

## 算法实现

全部算法位于 [src/algorithms](src/algorithms/)：

- [minimal](src/algorithms/minimal/README.md)：单向路径追踪（MinimalPathTracer）
- [restir](src/algorithms/restir/README.md)：ReSTIR 直接光照
- [restir/PT](src/algorithms/restir/PT/README.md)：ReSTIR 路径追踪
- [bdpt](src/algorithms/bdpt/README.md)：双向路径追踪（BDPT）
- [photon](src/algorithms/photon/README.md)：光子映射（Photon Mapping）
- [path_reuse](src/algorithms/path_reuse/README.md)：像素间路径复用（Path Reuse）
- [pssmlt](src/algorithms/pssmlt/README.md)：主样本空间 Metropolis（PSSMLT）
- [gdmlt](src/algorithms/gdmlt/README.md)：梯度域 Metropolis（GDMLT）
- [gdpt](src/algorithms/gdpt/README.md)：梯度域路径追踪（GDPT）
- [control_variates](src/algorithms/control_variates/README.md)：图像空间控制变量（Image-space Control Variates）

## 文档导航

| 主题 | 内容 |
| --- | --- |
| [Python 使用说明](src/README.md) | 依赖安装、启动命令、资产导入与目录结构 |
| [功能清单](docs/Feature.md) | 路径追踪和编辑器功能 |
| [项目架构](docs/Architecture.md) | 场景、资产、渲染器与编辑器的职责 |
| [渲染模块](docs/Render.md) / [RenderGraph](docs/RenderGraph.md) | 渲染路线、资源与帧同步 |
| [材质工作流](docs/Material.md) | MR / SG 材质求值、统一 BRDF |
| [原生 Python 场景](docs/Pyscene.md) | 导入 `.pyscene`、场景 API 与 RTPM 资产 |
