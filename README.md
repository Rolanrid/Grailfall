# Grailfall · 圣杯蚀界

魔法入侵的现实世界 · 6 人同步回合制混战自走棋（UE 5.7，纯 C++，无蓝图）。
仓库与游戏英文名：Grailfall；中文名：圣杯蚀界（UE 工程/模块代码名仍为 HexBrawl，作内部代号）。

- [设计框架](Doc/设计框架.md)
- [原型说明](Doc/原型说明.md)
- [协作规约](Doc/协作规约.md)

## 当前进度

- M0：纯 C++ 六边形棋盘（91 格演示盘）俯视相机、六枚棋子、点击寻路移动。
- 后续里程碑见设计框架第 12 节。

## 构建（本机）

```
"E:\UE5\UE_5.7\Engine\Build\BatchFiles\Build.bat" HexBrawlEditor Win64 Development ^
  -Project="E:\UE5_project\HexBrawl\HexBrawl.uproject" -WindowsSDKVersion=10.0.22621.0 -MaxParallelActions=2
```

`TestData/` 为本地测试统计目录，不入库。EngineWire 通过 `.uproject` 的 `AdditionalPluginDirectories` 引用 `E:/UE5_project/ShenBi/Plugins`。

## 许可

MIT（见 LICENSE）。
