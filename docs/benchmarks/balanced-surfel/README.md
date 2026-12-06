# 综合版的预分桶与间接光滤波对照

这组对比以基线 \`05345fcc\` 和综合版初始实现 \`e4c710ee\` 为准。综合版分别测量附加间接光滤波开启和关闭的结果。各组使用同一 GPU、Vulkan、机位和曝光，面元射线预算上限为 16,384。Cornell Box 的亮度误差用 192 spp 路径追踪作为参考。

- [Cornell Box 对照，1600 × 1600](cornell-comparison.png)
- [Sponza 对照，1920 × 1080](sponza-comparison.png)
- [暗部噪点原像素裁切](noise-detail.png)
- [原始 GPU 计时、采样计数与画质数据](benchmark-data.json)
- [Vulkan 验证](verification.txt) · [D3D12 验证](verification-d3d12.txt)

目录中另有原始分辨率的最终画面和间接光截图。新增切比雪夫可见性后的结果收录在独立的薄墙对照中。
