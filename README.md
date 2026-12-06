# Falcor Surfel + ReSTIR GI

基于 Falcor 9.0 的实时漫反射全局光照实验。这个项目把世界空间 **Surfel 辐照度缓存**接入 **ReSTIR GI**，用于观察多次反弹和时空复用各自如何影响间接光。

![使用 Surfel 和 ReSTIR GI 渲染的 Cornell Box](docs/images/surfel-restir-cornell.png)

## 算法

每个像素从可见表面发射一条漫反射候选射线。在射线命中的二次表面，程序用 NEE 估计直接光，并查询 Surfel 缓存补充更高阶的反弹。两部分亮度一起进入 ReSTIR 的选样权重和最终间接光。

以阴影里的地板为例，**太阳 → 石柱 → 地板 → 相机** 是一次间接反弹。Surfel 缓存还可以补充 **太阳 → 红墙 → 石柱 → 地板 → 相机** 这类路径的贡献。

- [算法学习笔记](docs/restir-gi-surfel-notes.md) 包含射线示意图、NEE 与 Surfel 的分工和 Mogwai 对照实验。
- [C++ 和 Slang 实现](Source/RenderPasses/SurfelReSTIRGI) 包含渲染 Pass、缓存更新和蓄水池重采样。
- [学习版渲染图](scripts/SurfelReSTIRGI_Study.py) 提供 12 个阶段输出，包括面元圆片、初始候选、时间复用、空间复用和最终合成。

## SurfelPlus 面元缓存

本分支在二次命中点查询按 SurfelPlus 方式构建的缓存。相机周围使用中央立方体和六个外部方向区域，外部格子随距离变粗。面元半径按屏幕投影缩放，再登记到相交的格子。生成阶段按半分辨率覆盖率选点，生命周期考虑可见性、覆盖过剩和空闲池压力。每个面元按方差、年龄和可见性最多请求 64 条射线。方向图积累每面元 6×6 个半球方向区间，更新时用方向引导与余弦采样的混合 PDF。射线可显式追踪多次反弹，末端读取上一帧缓存。用分批 MSME 和邻近面元辐照度共享更新缓存。

本实现使用 Falcor 的内联光线查询和 150,000 个面元槽。格宽默认按场景尺度计算，可用 `cellSize` 覆盖。`surfelRayBudget` 默认最多发射 16,384 条起始面元射线，统计中的 `Surfel update rays` 还包含其后续反弹射线。方向区间按等立体角划分，主表面相关的反射和后处理仍由原渲染图决定。 [SurfelPlus 项目说明](https://wangruipeng.com/SurfelPlus/)

[实验截图与性能数据](docs/benchmarks/README.md)

## 在 Windows 上运行

从仓库根目录运行以下命令，使用 Visual Studio 2022 和 Vulkan。通过 `git clone --recurse-submodules` 获取仓库可以同时拉取 Falcor 的 Git 子模块。

```powershell
.\setup_vs2022.bat
cmake --build .\build\windows-vs2022 --config Release --target Mogwai --parallel 6
.\build\windows-vs2022\bin\Release\Mogwai.exe -d vulkan -s scripts/SurfelReSTIRGI_Study.py -S scripts/SurfelReSTIRGI_Cornell.pyscene --width 960 --height 540 -v 2
```

在 Mogwai 的 **Output** 下拉框依次选 `GI.surfelDiscs`、`SurfelOnly.dst`、`CandidateIndirect.dst`、`TemporalIndirect.dst` 和 `SpatialIndirect.dst`。在 **GI** 面板可以分别切换缓存、时间复用和空间复用。Cornell Box 由场景脚本生成。

要观察 Sponza，把 `FALCOR_SPONZA_GLTF` 设为本地 `Sponza.gltf` 的绝对路径，再用 [Sponza 场景脚本](scripts/SurfelReSTIRGI_Sponza.pyscene) 启动。glTF 引用的缓冲文件和纹理应放在其预期位置。

## 上游 Falcor

本项目是 [NVIDIA Falcor](https://github.com/NVIDIAGameWorks/Falcor) 的 fork，基于 [Falcor 9.0 的 `759aad0` 提交](https://github.com/NVIDIAGameWorks/Falcor/commit/759aad033ff610fb0d82c74f7e0a508d0096d5f2)。`master` 用于跟踪上游，`codex/surfel-restir-gi` 包含本项目的实现。

[上游安装与依赖说明](https://github.com/NVIDIAGameWorks/Falcor/blob/759aad033ff610fb0d82c74f7e0a508d0096d5f2/README.md) · [Falcor 许可](LICENSE.md)
