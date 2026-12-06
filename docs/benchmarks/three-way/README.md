# Falcor 基线、WickedEngine 与 SurfelPlus 三方案对照

该组由 Falcor 基线 \`05345fcc\`、WickedEngine 方案 \`710ec4a6\` 和 SurfelPlus 方案 \`6b962eab\` 组成。RTX 3070 Ti、Vulkan，Cornell Box 为 1600 × 1600，Sponza 为 1920 × 1080。每组预热 96 帧，记录 47 个有效 GPU 样本。三个方案的面元更新预算配置均为 16,384。SurfelPlus 的实际射线计数包含后续反弹，因此数量会随方案变化。

- [Cornell Box 三方案对照](cornell-comparison.png) · [暗部局部](cornell-shadow-detail.png) · [192 spp 路径追踪参考](cornell-path-tracer-final.png)
- [Sponza 三方案对照](sponza-comparison.png)
- [GPU 耗时、逐帧 Profiler 记录、射线计数与线性亮度指标](benchmark-data.json)
- [WickedEngine 验证记录](verification-wickedengine.txt) · [SurfelPlus 验证记录](verification-surfelplus.txt)

目录中的 \`*-final.png\` 和 \`*-indirect.png\` 是各方案的原始分辨率截图。
