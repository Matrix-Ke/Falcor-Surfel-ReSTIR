# 切比雪夫可见性、薄墙漏光与 GPU 耗时

使用综合分支 \`6ab2b8fe\` 对比切比雪夫可见性开启和关闭。薄墙测试使用 1280 × 960、\`cellSize=0.24\`、关闭输出滤波、200 帧预热，并以 192 spp 路径追踪核验遮光侧。遮光侧地面选区的面元缓存串光下降约 80%，最终间接光串光下降约 54%。

![薄墙最终画面与面元缓存对照](thin-wall-comparison.png)

- 原尺寸薄墙最终画面 · [关闭](thin-wall-off-final.png) · [开启](thin-wall-on-final.png) · [路径追踪参考](thin-wall-reference.png)
- 原尺寸薄墙缓存画面 · [关闭](thin-wall-off-cache.png) · [开启](thin-wall-on-cache.png)
- 原尺寸薄墙间接光 · [关闭](thin-wall-off-indirect.png) · [开启](thin-wall-on-indirect.png)
- [薄墙亮度统计与逐帧 GPU 数据](thin-wall-metrics.json) · [线性 EXR 原始帧与选区所需通道](linear/)
- [Cornell Box 与 Sponza 的逐帧 GPU 数据](regular-scene-performance.json) · [常规场景原尺寸截图](regular-scenes/)
- [Vulkan 验证](verification-vulkan.txt) · [D3D12 验证](verification-d3d12.txt)

线性目录包含两种模式的合成图、间接光、直接光、面元缓存和表面反照率，也包含路径追踪参考 EXR。薄墙复现场景和参数见综合分支的算法笔记。
