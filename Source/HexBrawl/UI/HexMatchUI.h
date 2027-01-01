#pragma once

#include "CoreMinimal.h"
#include "Game/HexMatch.h"

class AHUD;

/**
 * HexBrawl 对局 HUD（AHUD Canvas，纯 C++、无 UObject、无蓝图）
 *
 * 归属：绘（UI 层）。本文件只读 FHexMatch / Core/HexContent 的内容，不修改对局状态；
 * 所有操作都由调用方（AHexPlayerController / AHexHUD）按 HitTest 结果去调 Match 的意图 API。
 *
 * 用法（AHexHUD::DrawHUD 里）：
 *   HexUI::Draw(this, Match, Seat, HoverInfo, MouseViewPos, ViewW, ViewH, State);
 *   // MouseViewPos = 鼠标在视口里的像素坐标；ViewW/ViewH = 实际视口尺寸（如 Canvas->SizeX/SizeY）
 *   // 内部按 1920×1080 虚拟坐标等比缩放，绘制与 HitTest 共用同一套映射。
 *
 * PlayerController 里：
 *   const HexUI::FHexUIHit Hit = HexUI::HitTest(MouseViewPos, ViewW, ViewH, Match, Seat, State);
 *   if (Hit.Kind != HexUI::EHexUIHitKind::None) { ... 处理 UI 命中，不要再落到棋盘格 ... }
 *   else { ... 现有的 CursorToGround + HandleTileClick ... }
 *
 * 说明：HitTest 只处理"鼠标左键"。右键出售、D/R/X 热键、Esc/F1 由调用方自行处理。
 * 本文件不编译/不依赖任何尚未存在的接口。
 */
namespace HexUI
{
	/** HitTest 返回的命中类型。Index 的含义见各枚举注释。 */
	enum class EHexUIHitKind : uint8
	{
		None = 0,     // 不在 UI 上：调用方可以落到棋盘格
		Blocked,      // UI 拦截区（面板空白、遮罩、禁用按钮等）：吞掉点击
		ShopBuy,      // Index = 货架 0..4（从 0 起，对应 Player.Shop）
		ShopRefresh,  // 刷新商店（费用 2，商业街 -1）
		BenchSlot,    // Index = 备战栏 0..7（空格也会返回，调用方可据此清空选中）
		Deploy,       // Index = 当前选中的备战栏下标；调用方需选择落点后调 Match.DeployUnit
		Sell,         // Index = 当前选中的备战栏下标；调用方调 Match.SellBenchItem
		EventOption,  // Index = 事件选项 0..2（整张卡被点）
		EventConfirm, // Index = 事件选项 0..2（"选择"按钮被点）
		Help,         // 顶栏 ? 按钮：调用方切换 State.bShowHelp
		HelpClose,    // 帮助遮罩的"关闭"按钮
		Minimap       // 小地图视口内（调用方用 MinimapViewToWorld 换算镜头目标）
	};

	struct FHexUIHit
	{
		EHexUIHitKind Kind = EHexUIHitKind::None;
		int32 Index = INDEX_NONE;

		bool IsNone() const { return Kind == EHexUIHitKind::None; }
		bool IsBlocked() const { return Kind == EHexUIHitKind::Blocked; }
		bool IsAction() const { return Kind != EHexUIHitKind::None && Kind != EHexUIHitKind::Blocked; }
	};

	/**
	 * 调用方维护的 UI 侧状态（FHexMatch 里没有"当前选中项 / 帮助是否打开"的字段）。
	 * - SelectedBenchIndex：点击 BenchSlot 后由调用方写入；用于选中信息、部署/出售按钮的启用与 HitTest。
	 * - bShowHelp：点击 Help 后由调用方切换；为 true 时帮助遮罩盖住全屏。
	 * - bDrawTooltips：Draw 结束时是否自动画 tooltip（默认 true）。如自己管理层级可设 false 并单独调 DrawTooltip。
	 */
	struct FHexUIState
	{
		int32 SelectedBenchIndex = INDEX_NONE;
		bool bShowHelp = false;
		bool bDrawTooltips = true;
	};

	/** 绘制全部面板（含 tooltip）；推荐入口。 */
	void Draw(AHUD* Hud, const FHexMatch& Match, int32 Seat, const FHexHoverTileInfo& Hover,
		const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH);

	/** 带 UI 侧状态（选中备战格 / 帮助遮罩）的重载。 */
	void Draw(AHUD* Hud, const FHexMatch& Match, int32 Seat, const FHexHoverTileInfo& Hover,
		const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH, const FHexUIState& State);

	/** 左键命中检测（7 参数版本等价于传默认 FHexUIState）。 */
	FHexUIHit HitTest(const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH,
		const FHexMatch& Match, int32 Seat);

	/** 带 UI 侧状态的命中检测。优先级按 Doc/UI布局.md 第 6 节。 */
	FHexUIHit HitTest(const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH,
		const FHexMatch& Match, int32 Seat, const FHexUIState& State);

	/**
	 * 单独绘制 tooltip（跟随鼠标的格子提示 / 商店卡片详情）。
	 * Draw 默认已内置调用；仅当 State.bDrawTooltips=false 或想自己控制层级时调用。
	 * 注意：本函数不知道 State.bShowHelp（帮助打开时请勿调用）。
	 */
	void DrawTooltip(AHUD* Hud, const FHexMatch& Match, int32 Seat, const FHexHoverTileInfo& Hover,
		const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH);

	/**
	 * 可选辅助：当前席位的商店刷新费用（展示用）。
	 * 复现了 HexMatch.cpp 内部规则：基础 RefreshCostBase，御主在商业街时 −BonusValue1，最低 RefreshCostMin。
	 * 真实扣费仍以 Match.RefreshShop 为准；若刃以后改了刷新费用规则，请同步这里或改成读对局引擎的查询接口。
	 */
	int32 GetRefreshCost(const FHexMatch& Match, int32 Seat);

	/**
	 * 可选辅助：把鼠标位置（小地图区域内）换算成地图世界坐标（XY，Z=0），与 Draw 的小地图投影一致。
	 * 鼠标不在小地图的可绘制区域内时返回 false。
	 */
	bool MinimapViewToWorld(const FHexMatch& Match, const FVector2D& MouseViewPos,
		int32 ViewW, int32 ViewH, FVector& OutWorld);
}
