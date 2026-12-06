# Falcor 原版路径追踪、后端和早期 GI 诊断对照

本目录归档早期实验。截图对比了 Falcor 原版的直接光、一次反弹、八次反弹，以及关闭面元缓存的 ReSTIR GI。噪声图保存了第 1 帧与第 256 帧。后端 JSON 保存了 D3D12 和 Vulkan 的首次提交、分块平均帧时与 Falcor Profiler 逐帧记录。这里的早期运行设置与后续高分辨率实验不同。

- [原版与 ReSTIR GI 画面对照](cornell-comparison.png)
- [累积前后噪声对照](cornell-noise-comparison.png) · [原始快照](noise/)
- [D3D12 / Vulkan 原始测量](backend-benchmark/)
- [Surfel 缓存及复用诊断对照](surfel-diagnostics/cornell-diagnostics.png) · [诊断序列与线性 EXR](surfel-diagnostics/)
