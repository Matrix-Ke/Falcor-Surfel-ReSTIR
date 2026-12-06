# WickedEngine 与相机中心非均匀网格的同预算对照

同 GPU、机位与曝光对比 WickedEngine 方案 \`710ec4a6\` 和采用相机中心非均匀网格的 \`19f8909e\`。面元更新预算同为 8,192。Cornell Box 两边实际发出 8,192 条，Sponza 分别约为 8,095 和 8,088 条。计数还覆盖二次命中点的缓存命中率、单次查询扫描的列表项和外层格占比。

- [Cornell Box 对照，1600 × 1600](cornell-hybrid-grid-comparison.png)
- [Sponza 对照，1920 × 1080](sponza-hybrid-grid-comparison.png)
- [逐帧性能与覆盖数据](benchmark-data.json) · [相机移动和冻结验证](verification-motion.txt)

两场景都保留了两个方案的最终画面与间接光原图。
