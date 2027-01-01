# Grailfall · 圣杯蚀界

魔法入侵的现实世界 · 6 人同步回合制混战自走棋（UE 5.7，纯 C++，无蓝图）。
仓库与游戏英文名：Grailfall；中文名：圣杯蚀界（UE 工程/模块代码名仍为 HexBrawl，作内部代号）。

- [设计框架](Doc/设计框架.md)
- [规则细则](Doc/规则细则.md)
- [内容表](Doc/内容表.md)
- [地图设计](Doc/地图设计.md)
- [战斗设计](Doc/战斗设计.md)
- [对局引擎](Doc/对局引擎.md)
- [UI 布局](Doc/UI布局.md) · [美术设定](Doc/美术设定.md)
- [测试计划](Doc/测试计划.md) · [协作规约](Doc/协作规约.md) · [原型说明](Doc/原型说明.md)

## 当前进度（2027-01-01）

- 纯 C++ 千格六边形地图（8 区、圣杯区居中、约 1000 格，区域/高度/资源/事件/圣杯格；毁灭 R4–R14 逐区削到每区剩 10%，外边界向圣杯推进）。
- 6 人同步三阶段回合机（P1 运营 / P2 决策 / P3 自动战斗 / 结算）：御主暗棋与暴露、侦查、从者召唤/技能/任务/灵体化/令咒、8 种常规弈子、8 强化、7 武装、7 特殊魔法、8 事件、区域加成、商店/魔力/等级/备战、夺取、圣杯揭示/靠近/压迫、格子毁灭、空投。
- 纯 C++ AHUD 界面：顶栏、商店、备战栏、事件三选一、区域卡、战斗日志、小地图；座位 1 可手动操作，其余 5 席 bot；斜俯视相机、滚轮缩放、边缘平移。
- 自动对局入口：控制台 `HexAutoGames <局数> <种子>` / `HexAutoGamesDesign <局数> <种子> <baseline|servant-rotate|seat-mirror>`，输出 JSONL 到 TestData/。
- 32 个调试开关（HexRules）。
- 待办：美术/音乐打磨、人类席位的进阶操作（从者技能/魔法/召唤/夺舍等 UI 入口）、任务 1/2 的自动对局覆盖。

## 正式 100 局与数值平衡（2027-01-01）

- 六席由 6 个 agent 代表（座位 1–6：阿誊 / 烛 / 罗盘 / 刃 / 绘 / 秤），`design=servant-rotate`（每局每名从者各 2 席、逐局轮换），种子 20270101..20270200。
- 调值前（commit 50756e4）：夺杯 Caster 53/200、Saber 25/200、Lancer 22/200；从者 χ²=17.540，p=0.0002。
- 第一轮数值调整（commit 78b7f73）：Caster 拾遗任务 3→5、星辰坠落 ×0.9 / 减攻 15%、星之壁 8/范围 3；Saber 百战 8→6；Lancer 一骑 30→24。
- 调值后（同 100 种子，clean）：夺杯 Saber 34/200、Lancer 31/200、Caster 35/200（17.0% / 15.5% / 17.5%，每席 CI 均覆盖 16.67%）；从者 χ²=0.260，p=0.878；席位/agent χ²=1.640，p=0.896。80 局只剩一位御主、20 局圣杯抵达。
- 数据与报告在本地 `TestData/`（不入库）：`results_20270101_221732-4784.jsonl`、`results_20270101_222823-19584.jsonl`、`reports/compare_50756e4_78b7f73/`（before/after/comparison）。100 局属筛查级，300 局确认见测试计划。

## 构建（本机）

```
"E:\UE5\UE_5.7\Engine\Build\BatchFiles\Build.bat" HexBrawlEditor Win64 Development ^
  -Project="E:\UE5_project\HexBrawl\HexBrawl.uproject" -WindowsSDKVersion=10.0.22621.0 -MaxParallelActions=2
```

`TestData/` 为本地测试统计目录，不入库。EngineWire 通过 `.uproject` 的 `AdditionalPluginDirectories` 引用 `E:/UE5_project/ShenBi/Plugins`。

## 许可

MIT（见 LICENSE）。
