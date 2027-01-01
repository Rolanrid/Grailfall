#include "UI/HexMatchUI.h"

#include "Core/HexContent.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "GameFramework/HUD.h"
#include "HexGrid.h"

// ============================================================================
// 内部：调色板、矩形、缩放、文本/绘制辅助
// ============================================================================

namespace
{
	FLinearColor MakeSRGB(uint8 R, uint8 G, uint8 B, float A = 1.f)
	{
		FLinearColor C = FLinearColor::FromSRGBColor(FColor(R, G, B, 255));
		C.A = A;
		return C;
	}

	FLinearColor MixColor(const FLinearColor& A, const FLinearColor& B, float T)
	{
		const float K = FMath::Clamp(T, 0.f, 1.f);
		return FLinearColor(
			FMath::Lerp(A.R, B.R, K),
			FMath::Lerp(A.G, B.G, K),
			FMath::Lerp(A.B, B.B, K),
			FMath::Lerp(A.A, B.A, K));
	}

	// Doc/美术设定.md 2.1 / 2.3 的配色（sRGB 写、线性用）
	const FLinearColor ColPanelBg = MakeSRGB(11, 19, 34, 0.93f);
	const FLinearColor ColPanelBorder = MakeSRGB(42, 74, 110, 0.85f);
	const FLinearColor ColCardBg = MakeSRGB(14, 25, 42, 0.96f);
	const FLinearColor ColCardHoverBg = MakeSRGB(22, 40, 64, 0.98f);
	const FLinearColor ColCardSoldBg = MakeSRGB(10, 15, 24, 0.92f);
	const FLinearColor ColText = MakeSRGB(232, 241, 255);
	const FLinearColor ColTextDim = MakeSRGB(159, 179, 200);
	const FLinearColor ColDisabled = MakeSRGB(96, 110, 130);
	const FLinearColor ColMana = MakeSRGB(255, 200, 87);
	const FLinearColor ColDanger = MakeSRGB(255, 68, 94);
	const FLinearColor ColResource = MakeSRGB(55, 224, 255);
	const FLinearColor ColEvent = MakeSRGB(176, 107, 255);
	const FLinearColor ColOpportunity = MakeSRGB(87, 227, 154);
	const FLinearColor ColBtnNormal = MakeSRGB(20, 38, 62, 0.96f);
	const FLinearColor ColBtnHover = MakeSRGB(30, 58, 90, 0.98f);
	const FLinearColor ColBtnDisabled = MakeSRGB(16, 24, 38, 0.90f);
	const FLinearColor ColBtnBorder = MakeSRGB(70, 120, 175, 0.85f);
	const FLinearColor ColBtnBorderDisabled = MakeSRGB(52, 64, 82, 0.85f);

	struct FRect
	{
		float X;
		float Y;
		float W;
		float H;

		bool Contains(const FVector2D& P) const
		{
			return P.X >= X && P.X < X + W && P.Y >= Y && P.Y < Y + H;
		}
	};

	// 1920×1080 虚拟坐标（与 Doc/UI布局.md 一致）；Draw 与 HitTest 共用
	namespace HexL
	{
		constexpr float VW = 1920.f;
		constexpr float VH = 1080.f;

		const FRect TopBar{0.f, 0.f, 1920.f, 72.f};
		const FRect HelpButton{1856.f, 16.f, 44.f, 40.f};
		const FRect RegionCard{16.f, 84.f, 304.f, 152.f};
		const FRect MinimapPanel{1632.f, 80.f, 272.f, 192.f};
		const FRect MinimapViewport{1640.f, 104.f, 256.f, 156.f};
		const FRect ShopPanel{1560.f, 288.f, 344.f, 752.f};
		const FRect ShopRefresh{1568.f, 936.f, 328.f, 44.f};
		const FRect CombatLog{16.f, 688.f, 392.f, 248.f};
		const FRect BottomPanel{16.f, 952.f, 1528.f, 112.f};
		const FRect DeployBtn{1344.f, 1000.f, 84.f, 38.f};
		const FRect SellBtn{1436.f, 1000.f, 84.f, 38.f};
		const FRect EventPanel{410.f, 230.f, 1100.f, 600.f};
		const FRect PhaseBanner{660.f, 84.f, 600.f, 56.f};
		const FRect HelpPanel{560.f, 170.f, 800.f, 740.f};
		const FRect HelpClose{1280.f, 846.f, 60.f, 40.f};

		inline FRect ShopCard(int32 I)
		{
			return FRect{1568.f, 340.f + 116.f * static_cast<float>(I), 328.f, 108.f};
		}
		inline FRect ShopBuy(int32 I)
		{
			const FRect C = ShopCard(I);
			return FRect{C.X + 186.f, C.Y + 64.f, 132.f, 34.f};
		}
		inline FRect BenchSlot(int32 I)
		{
			return FRect{200.f + 80.f * static_cast<float>(I), 982.f, 72.f, 72.f};
		}
		inline FRect EventCard(int32 I)
		{
			return FRect{456.f + 344.f * static_cast<float>(I), 352.f, 320.f, 400.f};
		}
		inline FRect EventPick(int32 I)
		{
			const FRect C = EventCard(I);
			return FRect{C.X + 20.f, C.Y + 336.f, 280.f, 44.f};
		}
	}

	struct FHexUIView
	{
		float S = 1.f;
		float OX = 0.f;
		float OY = 0.f;

		float SX(float X) const { return OX + X * S; }
		float SY(float Y) const { return OY + Y * S; }
		float SW(float W) const { return W * S; }
		float SH(float H) const { return H * S; }
		FVector2D ToVirtual(const FVector2D& P) const
		{
			return FVector2D((P.X - OX) / S, (P.Y - OY) / S);
		}
	};

	FHexUIView MakeUIView(int32 ViewW, int32 ViewH)
	{
		FHexUIView V;
		V.S = FMath::Min(static_cast<float>(ViewW) / HexL::VW, static_cast<float>(ViewH) / HexL::VH);
		if (V.S <= KINDA_SMALL_NUMBER)
		{
			V.S = 1.f;
		}
		V.OX = (static_cast<float>(ViewW) - HexL::VW * V.S) * 0.5f;
		V.OY = (static_cast<float>(ViewH) - HexL::VH * V.S) * 0.5f;
		return V;
	}

	// ========================================================================
	// 枚举显示名 / 颜色
	// ========================================================================

	const TCHAR* PhaseLabel(EHexMatchPhase Phase)
	{
		switch (Phase)
		{
		case EHexMatchPhase::Lobby: return TEXT("大厅");
		case EHexMatchPhase::P1: return TEXT("一阶段 · 运营");
		case EHexMatchPhase::P2: return TEXT("二阶段 · 决策");
		case EHexMatchPhase::P3: return TEXT("三阶段 · 战斗");
		case EHexMatchPhase::Resolution: return TEXT("战后结算");
		case EHexMatchPhase::GameOver: return TEXT("终局");
		default: return TEXT("—");
		}
	}

	const TCHAR* PhaseShortLabel(EHexMatchPhase Phase)
	{
		switch (Phase)
		{
		case EHexMatchPhase::Lobby: return TEXT("等待开始");
		case EHexMatchPhase::P1: return TEXT("运营");
		case EHexMatchPhase::P2: return TEXT("决策");
		case EHexMatchPhase::P3: return TEXT("自动战斗");
		case EHexMatchPhase::Resolution: return TEXT("战后结算");
		case EHexMatchPhase::GameOver: return TEXT("对局结束");
		default: return TEXT("—");
		}
	}

	FLinearColor PhaseColor(EHexMatchPhase Phase)
	{
		switch (Phase)
		{
		case EHexMatchPhase::P1: return ColResource;
		case EHexMatchPhase::P2: return ColEvent;
		case EHexMatchPhase::P3: return MakeSRGB(255, 106, 61);
		case EHexMatchPhase::Resolution: return ColMana;
		case EHexMatchPhase::GameOver: return ColMana;
		default: return ColTextDim;
		}
	}

	const TCHAR* SeatColorName(int32 Seat)
	{
		static const TCHAR* const Names[6] = {
			TEXT("青蓝"), TEXT("橙"), TEXT("绿"), TEXT("红"), TEXT("紫"), TEXT("黄")
		};
		const int32 Idx = ((Seat - 1) % 6 + 6) % 6;
		return Names[Idx];
	}

	FLinearColor RegionColor(EHexRegionType Type)
	{
		switch (Type)
		{
		case EHexRegionType::City: return MakeSRGB(62, 123, 255);
		case EHexRegionType::Shopping: return MakeSRGB(255, 92, 168);
		case EHexRegionType::Campus: return MakeSRGB(87, 227, 154);
		case EHexRegionType::Park: return MakeSRGB(63, 164, 90);
		case EHexRegionType::Harbor: return MakeSRGB(255, 138, 61);
		case EHexRegionType::OldTown: return MakeSRGB(122, 79, 181);
		case EHexRegionType::Metro: return MakeSRGB(55, 224, 255);
		case EHexRegionType::Grail: return MakeSRGB(255, 200, 87);
		default: return ColTextDim;
		}
	}

	const TCHAR* RegionDefId(EHexRegionType Type)
	{
		switch (Type)
		{
		case EHexRegionType::City: return TEXT("Region_Downtown");
		case EHexRegionType::Shopping: return TEXT("Region_Commercial");
		case EHexRegionType::Campus: return TEXT("Region_Campus");
		case EHexRegionType::Park: return TEXT("Region_Park");
		case EHexRegionType::Harbor: return TEXT("Region_Harbor");
		case EHexRegionType::OldTown: return TEXT("Region_OldTown");
		case EHexRegionType::Metro: return TEXT("Region_Subway");
		case EHexRegionType::Grail: return TEXT("Region_Grail");
		default: return TEXT("Region_Downtown");
		}
	}

	const FHexRegionDef* FindRegionDefByType(EHexRegionType Type)
	{
		return HexContent::FindRegion(FName(RegionDefId(Type)));
	}

	EHexRegionType RegionTypeAt(const FHexMatch& Match, int32 RegionId)
	{
		if (Match.MapData.Regions.IsValidIndex(RegionId))
		{
			return Match.MapData.Regions[RegionId].Type;
		}
		return EHexRegionType::City;
	}

	EHexShopCategory BenchKindToCategory(EHexMatchBenchKind Kind)
	{
		switch (Kind)
		{
		case EHexMatchBenchKind::Augment: return EHexShopCategory::Augment;
		case EHexMatchBenchKind::Armament: return EHexShopCategory::Armament;
		case EHexMatchBenchKind::Spell: return EHexShopCategory::Spell;
		default: return EHexShopCategory::Unit;
		}
	}

	const TCHAR* CategoryName(EHexShopCategory Category)
	{
		switch (Category)
		{
		case EHexShopCategory::Unit: return TEXT("弈子");
		case EHexShopCategory::Augment: return TEXT("强化");
		case EHexShopCategory::Armament: return TEXT("武装");
		case EHexShopCategory::Spell: return TEXT("特殊魔法");
		default: return TEXT("—");
		}
	}

	const TCHAR* CategoryGlyph(EHexShopCategory Category)
	{
		switch (Category)
		{
		case EHexShopCategory::Unit: return TEXT("弈");
		case EHexShopCategory::Augment: return TEXT("强");
		case EHexShopCategory::Armament: return TEXT("武");
		case EHexShopCategory::Spell: return TEXT("魔");
		default: return TEXT("?");
		}
	}

	FLinearColor CategoryColor(EHexShopCategory Category)
	{
		switch (Category)
		{
		case EHexShopCategory::Unit: return ColResource;
		case EHexShopCategory::Augment: return ColEvent;
		case EHexShopCategory::Armament: return MakeSRGB(255, 138, 61);
		case EHexShopCategory::Spell: return MakeSRGB(255, 92, 168);
		default: return ColTextDim;
		}
	}

	const TCHAR* ContentEventTypeLabel(EHexContentEventType Type)
	{
		switch (Type)
		{
		case EHexContentEventType::Opportunity: return TEXT("机遇");
		case EHexContentEventType::Calamity: return TEXT("灾厄");
		case EHexContentEventType::Mystery: return TEXT("神秘");
		default: return TEXT("未知");
		}
	}

	const TCHAR* ContentEventTypeGlyph(EHexContentEventType Type)
	{
		switch (Type)
		{
		case EHexContentEventType::Opportunity: return TEXT("机");
		case EHexContentEventType::Calamity: return TEXT("灾");
		case EHexContentEventType::Mystery: return TEXT("秘");
		default: return TEXT("?");
		}
	}

	FLinearColor ContentEventTypeColor(EHexContentEventType Type)
	{
		switch (Type)
		{
		case EHexContentEventType::Opportunity: return ColOpportunity;
		case EHexContentEventType::Calamity: return ColDanger;
		case EHexContentEventType::Mystery: return ColEvent;
		default: return ColTextDim;
		}
	}

	// ========================================================================
	// 名称 / 状态查询（只读 HexMatch + HexContent）
	// ========================================================================

	const FHexMatchUnit* FindPlayerUnit(const FHexMatchPlayer& P, int32 Uid)
	{
		if (Uid == INDEX_NONE)
		{
			return nullptr;
		}
		for (const FHexMatchUnit& U : P.Units)
		{
			if (U.Uid == Uid)
			{
				return &U;
			}
		}
		return nullptr;
	}

	FString UnitName(FName DefId)
	{
		if (const FHexUnitDef* Def = HexContent::FindUnit(DefId))
		{
			return Def->Name;
		}
		return DefId.IsNone() ? FString(TEXT("弈子")) : DefId.ToString();
	}

	FString ShopSlotName(const FHexMatchShopSlot& Slot)
	{
		if (Slot.Category == EHexShopCategory::Unit)
		{
			return UnitName(Slot.Id);
		}
		if (const FHexShopItemDef* Def = HexContent::FindShopItem(Slot.Id))
		{
			return Def->Name;
		}
		return Slot.Id.IsNone() ? FString(TEXT("道具")) : Slot.Id.ToString();
	}

	FString BenchItemName(const FHexMatchPlayer& P, const FHexMatchBenchItem& Item)
	{
		if (Item.Kind == EHexMatchBenchKind::Unit)
		{
			if (const FHexMatchUnit* U = FindPlayerUnit(P, Item.Uid))
			{
				return UnitName(U->DefId);
			}
			return UnitName(Item.Id);
		}
		if (const FHexShopItemDef* Def = HexContent::FindShopItem(Item.Id))
		{
			return Def->Name;
		}
		return Item.Id.IsNone() ? FString(TEXT("道具")) : Item.Id.ToString();
	}

	FString JoinParts(const TArray<FString>& Parts, const TCHAR* Sep)
	{
		FString Out;
		for (int32 i = 0; i < Parts.Num(); ++i)
		{
			if (i > 0)
			{
				Out += Sep;
			}
			Out += Parts[i];
		}
		return Out;
	}

	FString BuildHoverFlags(const FHexHoverTileInfo& H)
	{
		TArray<FString> Flags;
		if (H.bGrailCell) { Flags.Add(TEXT("圣杯格")); }
		if (H.bGrailRevealed) { Flags.Add(TEXT("圣杯已揭示")); }
		if (H.bPreviewDestroyed) { Flags.Add(TEXT("预告毁灭")); }
		if (H.bDestroyed) { Flags.Add(TEXT("已毁灭")); }
		if (H.bHighResource) { Flags.Add(TEXT("高级资源")); }
		if (H.bElite) { Flags.Add(TEXT("精英怪")); }
		if (H.bSpawnCell) { Flags.Add(TEXT("出生点")); }
		return JoinParts(Flags, TEXT(" · "));
	}

	// ---- 商店/备战 可用性（与 HexMatch.cpp 的校验保持一致，仅用于显示与命中开关）----

	FString GetBuyDisabledReason(const FHexMatch& M, const FHexMatchPlayer& P, int32 SlotIndex)
	{
		if (!M.Rules.bEnableShop)
		{
			return TEXT("商店已关闭");
		}
		if (M.Phase != EHexMatchPhase::P1 && M.Phase != EHexMatchPhase::P2 && M.Phase != EHexMatchPhase::P3)
		{
			return TEXT("当前阶段");
		}
		if (P.bEliminated)
		{
			return TEXT("已出局");
		}
		if (P.bHasPendingEvent)
		{
			return TEXT("待选事件");
		}
		if (!P.Shop.IsValidIndex(SlotIndex))
		{
			return TEXT("无商品");
		}
		const FHexMatchShopSlot& Slot = P.Shop[SlotIndex];
		if (Slot.bPurchased)
		{
			return TEXT("已售出");
		}
		if (P.Bench.Num() >= M.Rules.BenchSize)
		{
			return TEXT("备战已满");
		}
		if (Slot.Category == EHexShopCategory::Augment && P.Augments.Contains(Slot.Id))
		{
			return TEXT("已拥有");
		}
		if (P.Mana < Slot.Price)
		{
			return TEXT("魔力不足");
		}
		return FString();
	}

	int32 ComputeRefreshCost(const FHexMatch& M, const FHexMatchPlayer& P)
	{
		int32 Cost = FMath::Max(0, M.Rules.RefreshCostBase);
		if (M.Rules.bEnableRegionBuff)
		{
			const FHexRegion* Region = M.MapData.FindRegion(P.MasterCoord);
			if (Region && Region->Type == EHexRegionType::Shopping)
			{
				const FHexRegionDef* Def = FindRegionDefByType(Region->Type);
				const int32 Discount = Def ? FMath::Max(0, Def->BonusValue1) : 1;
				Cost = FMath::Max(FMath::Max(0, M.Rules.RefreshCostMin), Cost - Discount);
			}
		}
		return Cost;
	}

	FString GetRefreshDisabledReason(const FHexMatch& M, const FHexMatchPlayer& P, int32& OutCost)
	{
		OutCost = ComputeRefreshCost(M, P);
		if (!M.Rules.bEnableShop)
		{
			return TEXT("商店已关闭");
		}
		if (M.Phase != EHexMatchPhase::P1 && M.Phase != EHexMatchPhase::P2 && M.Phase != EHexMatchPhase::P3)
		{
			return TEXT("当前阶段");
		}
		if (P.bEliminated)
		{
			return TEXT("已出局");
		}
		if (P.bHasPendingEvent)
		{
			return TEXT("待选事件");
		}
		if (P.Mana < OutCost)
		{
			return TEXT("魔力不足");
		}
		return FString();
	}

	FString GetDeployDisabledReason(const FHexMatch& M, const FHexMatchPlayer& P, int32 BenchIndex)
	{
		if (!P.Bench.IsValidIndex(BenchIndex))
		{
			return TEXT("未选中");
		}
		const FHexMatchBenchItem& Item = P.Bench[BenchIndex];
		if (Item.Kind != EHexMatchBenchKind::Unit)
		{
			return TEXT("不是弈子");
		}
		if (P.bEliminated)
		{
			return TEXT("已出局");
		}
		if (P.bHasPendingEvent)
		{
			return TEXT("待选事件");
		}
		if (M.Phase != EHexMatchPhase::P1)
		{
			return TEXT("仅 P1 可部署");
		}
		int32 Deployed = 0;
		for (const FHexMatchUnit& U : P.Units)
		{
			if (U.bDeployed)
			{
				++Deployed;
			}
		}
		if (Deployed >= M.GetDeployCap(P.Seat))
		{
			return TEXT("魔法储量已满");
		}
		if (FindPlayerUnit(P, Item.Uid) == nullptr)
		{
			return TEXT("单位状态异常");
		}
		return FString();
	}

	FString GetSellDisabledReason(const FHexMatch& M, const FHexMatchPlayer& P, int32 BenchIndex)
	{
		if (!P.Bench.IsValidIndex(BenchIndex))
		{
			return TEXT("未选中");
		}
		if (P.bEliminated)
		{
			return TEXT("已出局");
		}
		if (P.bHasPendingEvent)
		{
			return TEXT("待选事件");
		}
		if (M.Phase != EHexMatchPhase::P1 && M.Phase != EHexMatchPhase::P2 && M.Phase != EHexMatchPhase::P3)
		{
			return TEXT("当前阶段");
		}
		const FHexMatchBenchItem& Item = P.Bench[BenchIndex];
		if (Item.Kind == EHexMatchBenchKind::Unit)
		{
			if (M.Phase != EHexMatchPhase::P1)
			{
				return TEXT("弈子仅 P1 可卖");
			}
			const FHexMatchUnit* U = FindPlayerUnit(P, Item.Uid);
			if (U == nullptr || U->bDeployed)
			{
				return TEXT("单位状态异常");
			}
		}
		return FString();
	}

	// 事件选项代价预检（HexMatch.cpp ValidateEventCosts 的显示镜像）
	FString GetEventOptionDeniedReason(const FHexMatch& M, const FHexMatchPlayer& P, const FHexEventOptionDef& Opt)
	{
		for (const FHexEffectDef& Cost : Opt.Costs)
		{
			switch (Cost.Type)
			{
			case EHexEffectType::SpendMagic:
				if (P.Mana < Cost.IntA)
				{
					return TEXT("魔力不足");
				}
				break;
			case EHexEffectType::SpendCommandSpell:
				if (!M.Rules.bEnableCommandSpell || P.CommandSpells < Cost.IntA)
				{
					return TEXT("令咒不足");
				}
				break;
			case EHexEffectType::RequireBenchSlot:
				if (P.Bench.Num() >= M.Rules.BenchSize)
				{
					return TEXT("备战栏已满");
				}
				break;
			case EHexEffectType::SacrificeOwnedServant:
			case EHexEffectType::RequireOwnedServant:
				if (!P.bHasServant)
				{
					return TEXT("没有从者");
				}
				break;
			default:
				break;
			}
		}
		return FString();
	}

	// ========================================================================
	// 小地图：地图世界范围 → 虚拟视口投影（Draw / HitTest / MinimapViewToWorld 共用）
	// ========================================================================

	FVector2D HexWorldPos(const FHexMatch& M, const FHexCoord& C)
	{
		const float R = FMath::Max(1.f, M.Rules.HexRadius);
		const float S3 = FMath::Sqrt(3.f);
		return FVector2D(R * S3 * (static_cast<float>(C.Q) + static_cast<float>(C.R) * 0.5f), R * 1.5f * static_cast<float>(C.R));
	}

	/**
	 * 小地图平面投影：按当前棋盘相机（FRotator(-90, 0, 0)，Pitch -90 / Yaw 0）的屏幕方向，
	 * 屏幕右 = 世界 +Y，屏幕上 = 世界 +X，所以 (u, v) = (WorldY, -WorldX)。
	 * 若 lead 以后改了相机朝向，改这里一处即可（MinimapViewToWorld 会跟着一致）。
	 */
	FVector2D MapPlanePos(const FHexMatch& M, const FHexCoord& C)
	{
		const FVector2D W = HexWorldPos(M, C);
		return FVector2D(W.Y, -W.X);
	}

	bool ComputeMapBounds(const FHexMatch& M, float& OutMinU, float& OutMaxU, float& OutMinV, float& OutMaxV)
	{
		if (M.MapData.Tiles.Num() == 0)
		{
			return false;
		}
		const FVector2D First = MapPlanePos(M, M.MapData.Tiles[0].Coord);
		OutMinU = OutMaxU = First.X;
		OutMinV = OutMaxV = First.Y;
		for (int32 i = 1; i < M.MapData.Tiles.Num(); ++i)
		{
			const FVector2D P = MapPlanePos(M, M.MapData.Tiles[i].Coord);
			OutMinU = FMath::Min(OutMinU, P.X);
			OutMaxU = FMath::Max(OutMaxU, P.X);
			OutMinV = FMath::Min(OutMinV, P.Y);
			OutMaxV = FMath::Max(OutMaxV, P.Y);
		}
		const float Pad = FMath::Max(1.f, M.Rules.HexRadius);
		OutMinU -= Pad;
		OutMaxU += Pad;
		OutMinV -= Pad;
		OutMaxV += Pad;
		return true;
	}

	struct FMinimapXform
	{
		bool bValid = false;
		float Scale = 1.f;
		float OriginX = 0.f;
		float OriginY = 0.f;
		float MinX = 0.f;
		float MaxX = 0.f;
		float MinY = 0.f;
		float MaxY = 0.f;

		FVector2D WorldToVirtual(float WX, float WY) const
		{
			return FVector2D(OriginX + WX * Scale, OriginY + WY * Scale);
		}
		FVector2D VirtualToWorld(float VX, float VY) const
		{
			return FVector2D((VX - OriginX) / Scale, (VY - OriginY) / Scale);
		}
	};

	FMinimapXform MakeMinimapXform(const FHexMatch& M, const FRect& VP)
	{
		FMinimapXform X;
		float MinX = 0.f, MaxX = 0.f, MinY = 0.f, MaxY = 0.f;
		if (!ComputeMapBounds(M, MinX, MaxX, MinY, MaxY))
		{
			return X;
		}
		const float MapW = MaxX - MinX;
		const float MapH = MaxY - MinY;
		if (MapW <= KINDA_SMALL_NUMBER || MapH <= KINDA_SMALL_NUMBER)
		{
			return X;
		}
		X.Scale = FMath::Min(VP.W / MapW, VP.H / MapH);
		X.OriginX = VP.X + (VP.W - MapW * X.Scale) * 0.5f - MinX * X.Scale;
		X.OriginY = VP.Y + (VP.H - MapH * X.Scale) * 0.5f - MinY * X.Scale;
		X.MinX = MinX;
		X.MaxX = MaxX;
		X.MinY = MinY;
		X.MaxY = MaxY;
		X.bValid = true;
		return X;
	}

	// ========================================================================
	// 绘制器（每帧临时对象，不持有跨帧状态）
	// ========================================================================

	struct FHexUIDrawer
	{
		AHUD* Hud = nullptr;
		const FHexMatch& Match;
		int32 Seat = 1;
		const HexUI::FHexUIState& State;
		FHexUIView View;
		UFont* Font = nullptr;
		float BaseFontHeight = 12.f;
		FVector2D MouseVirtual = FVector2D::ZeroVector;

		FHexUIDrawer(AHUD* InHud, const FHexMatch& InMatch, int32 InSeat, const HexUI::FHexUIState& InState)
			: Hud(InHud), Match(InMatch), Seat(InSeat), State(InState)
		{
		}

		void InitFontAndView(int32 ViewW, int32 ViewH)
		{
			View = MakeUIView(ViewW, ViewH);
			Font = GEngine ? GEngine->GetMediumFont() : nullptr;
			if (Font)
			{
				const float MaxH = Font->GetMaxCharHeight();
				if (MaxH > 1.f)
				{
					BaseFontHeight = MaxH;
				}
			}
		}

		float FontScale(float SizePx) const
		{
			return FMath::Max(0.01f, SizePx * View.S / BaseFontHeight);
		}

		// ---------------- 基础图元 ----------------

		void RectV(const FRect& R, const FLinearColor& C)
		{
			if (!Hud || R.W <= 0.f || R.H <= 0.f)
			{
				return;
			}
			Hud->DrawRect(C, View.SX(R.X), View.SY(R.Y), View.SW(R.W), View.SH(R.H));
		}

		void BorderV(const FRect& R, const FLinearColor& C, float T = 1.f)
		{
			RectV(FRect{R.X, R.Y, R.W, T}, C);
			RectV(FRect{R.X, R.Y + R.H - T, R.W, T}, C);
			RectV(FRect{R.X, R.Y, T, R.H}, C);
			RectV(FRect{R.X + R.W - T, R.Y, T, R.H}, C);
		}

		void Panel(const FRect& R, const FLinearColor* Accent = nullptr)
		{
			RectV(R, ColPanelBg);
			BorderV(R, ColPanelBorder);
			if (Accent)
			{
				RectV(FRect{R.X, R.Y, 4.f, R.H}, *Accent);
			}
		}

		FVector2D Measure(const FString& Str, float SizePx) const
		{
			if (!Hud || !Font || Str.IsEmpty())
			{
				return FVector2D::ZeroVector;
			}
			float W = 0.f;
			float H = 0.f;
			Hud->GetTextSize(Str, W, H, Font, FontScale(SizePx));
			return FVector2D(W / View.S, H / View.S);
		}

		void Text(const FString& Str, const FRect& Box, float SizePx, const FLinearColor& Color, float AlignX = 0.f, bool bCenterY = true)
		{
			if (!Hud || !Font || Str.IsEmpty())
			{
				return;
			}
			const FVector2D Sz = Measure(Str, SizePx);
			const float TextW = static_cast<float>(Sz.X);
			const float TextH = static_cast<float>(Sz.Y);
			const float VX = Box.X + (Box.W - TextW) * AlignX;
			const float VY = bCenterY ? (Box.Y + (Box.H - TextH) * 0.5f) : Box.Y;
			Hud->DrawText(Str, Color, View.SX(VX), View.SY(VY), Font, FontScale(SizePx), false);
		}

		FString Fit(const FString& In, float MaxWidthV, float SizePx) const
		{
			if (In.IsEmpty() || Measure(In, SizePx).X <= MaxWidthV)
			{
				return In;
			}
			FString Cut = In;
			while (Cut.Len() > 1 && Measure(Cut + TEXT("…"), SizePx).X > MaxWidthV)
			{
				Cut = Cut.LeftChop(1);
			}
			return Cut + TEXT("…");
		}

		void Wrap(const FString& In, float MaxWidthV, float SizePx, int32 MaxLines, TArray<FString>& OutLines) const
		{
			OutLines.Reset();
			if (In.IsEmpty() || MaxLines <= 0)
			{
				return;
			}
			TArray<FString> Paragraphs;
			In.ParseIntoArray(Paragraphs, TEXT("\n"), false);
			TArray<FString> All;
			for (const FString& Para : Paragraphs)
			{
				FString Cur;
				for (int32 i = 0; i < Para.Len(); ++i)
				{
					const FString Ch = Para.Mid(i, 1);
					if (!Cur.IsEmpty() && Measure(Cur + Ch, SizePx).X > MaxWidthV)
					{
						All.Add(Cur);
						Cur = Ch;
					}
					else
					{
						Cur += Ch;
					}
				}
				if (!Cur.IsEmpty())
				{
					All.Add(Cur);
				}
			}
			if (All.Num() <= MaxLines)
			{
				OutLines = All;
				return;
			}
			for (int32 i = 0; i < MaxLines; ++i)
			{
				OutLines.Add(All[i]);
			}
			OutLines[MaxLines - 1] = Fit(OutLines[MaxLines - 1] + TEXT("…"), MaxWidthV, SizePx);
		}

		void Bar(const FRect& R, float Fraction, const FLinearColor& Fill)
		{
			RectV(R, MakeSRGB(8, 14, 26, 0.9f));
			const float F = FMath::Clamp(Fraction, 0.f, 1.f);
			if (F > 0.f)
			{
				RectV(FRect{R.X, R.Y, R.W * F, R.H}, Fill);
			}
			BorderV(R, MakeSRGB(50, 74, 104, 0.7f));
		}

		void Button(const FRect& R, const FString& Label, bool bEnabled, bool bHovered, const FLinearColor& Accent, float TextSize = 15.f)
		{
			const bool bHot = bEnabled && bHovered;
			RectV(R, bEnabled ? (bHot ? ColBtnHover : ColBtnNormal) : ColBtnDisabled);
			BorderV(R, bEnabled ? (bHot ? Accent : ColBtnBorder) : ColBtnBorderDisabled);
			Text(Fit(Label, R.W - 14.f, TextSize), R, TextSize, bEnabled ? ColText : ColDisabled, 0.5f, true);
		}

		// ---------------- 顶栏 ----------------

		void DrawTopBar(const FHexMatchPlayer* P)
		{
			RectV(HexL::TopBar, ColPanelBg);
			RectV(FRect{0.f, 70.f, HexL::VW, 2.f}, MakeSRGB(42, 74, 110, 0.55f));

			int32 Alive = 0;
			for (const FHexMatchPlayer& Pl : Match.Players)
			{
				if (!Pl.bEliminated)
				{
					++Alive;
				}
			}
			const int32 TotalSeats = Match.Players.Num() > 0 ? Match.Players.Num() : Match.PlayerCount;

			// 回合
			Text(FString::Printf(TEXT("第 %02d 回合"), Match.Round), FRect{24.f, 10.f, 140.f, 28.f}, 21.f, ColText, 0.f, true);
			Text(FString::Printf(TEXT("存活 %d/%d"), Alive, TotalSeats), FRect{24.f, 40.f, 140.f, 16.f}, 11.f, ColTextDim, 0.f, true);

			// 阶段
			const FLinearColor PhaseCol = PhaseColor(Match.Phase);
			RectV(FRect{176.f, 26.f, 10.f, 10.f}, PhaseCol);
			Text(PhaseLabel(Match.Phase), FRect{194.f, 10.f, 172.f, 28.f}, 18.f, ColText, 0.f, true);
			const float Dur = Match.GetPhaseDuration(Match.Phase, Match.Round);
			FString PhaseSub;
			if (Dur > 0.f)
			{
				PhaseSub = FString::Printf(TEXT("上限 %d 秒"), FMath::RoundToInt(Dur));
			}
			else if (Match.Phase == EHexMatchPhase::Lobby)
			{
				PhaseSub = TEXT("等待开始");
			}
			else if (Match.Phase == EHexMatchPhase::GameOver)
			{
				PhaseSub = TEXT("对局结束");
			}
			else
			{
				PhaseSub = TEXT("—");
			}
			Text(PhaseSub, FRect{194.f, 40.f, 172.f, 16.f}, 11.f, ColTextDim, 0.f, true);

			// 倒计时 + 进度条
			const bool bHasTimer = Dur > 0.f;
			const int32 Sec = FMath::Max(0, FMath::CeilToInt(Match.RemainingSeconds));
			const bool bLow = bHasTimer && Match.RemainingSeconds <= 10.f;
			const FString TimerText = bHasTimer ? FString::Printf(TEXT("%02d:%02d"), Sec / 60, Sec % 60) : FString(TEXT("--:--"));
			Text(TimerText, FRect{380.f, 8.f, 140.f, 38.f}, 28.f, bLow ? ColDanger : ColText, 0.f, true);
			Bar(FRect{380.f, 52.f, 130.f, 7.f}, bHasTimer ? (Match.RemainingSeconds / FMath::Max(1.f, Dur)) : 0.f, bLow ? ColDanger : PhaseCol);

			// 魔力
			RectV(FRect{596.f, 20.f, 32.f, 32.f}, MakeSRGB(36, 32, 18, 0.95f));
			BorderV(FRect{596.f, 20.f, 32.f, 32.f}, ColMana);
			Text(TEXT("魔"), FRect{596.f, 20.f, 32.f, 32.f}, 16.f, ColMana, 0.5f, true);
			Text(TEXT("魔力"), FRect{636.f, 6.f, 80.f, 16.f}, 11.f, ColTextDim, 0.f, true);
			Text(FString::Printf(TEXT("%d"), P ? P->Mana : 0), FRect{636.f, 20.f, 80.f, 36.f}, 26.f, ColMana, 0.f, true);

			// 等级 + 经验条 + 魔法储量
			const int32 MaxLevel = FMath::Max(1, Match.Rules.MasterMaxLevel);
			const int32 CurLevel = P ? FMath::Clamp(P->Level, 1, MaxLevel) : 1;
			float ExpFrac = 0.f;
			FString ExpText = TEXT("MAX");
			if (P && CurLevel < MaxLevel && CurLevel + 1 <= 9)
			{
				const int32 CurBase = Match.Rules.ExpCumulativeByLevel[FMath::Clamp(CurLevel, 1, 9)];
				const int32 NextBase = Match.Rules.ExpCumulativeByLevel[FMath::Clamp(CurLevel + 1, 1, 9)];
				const int32 Need = FMath::Max(1, NextBase - CurBase);
				const int32 Have = FMath::Clamp(P->Exp - CurBase, 0, Need);
				ExpFrac = static_cast<float>(Have) / static_cast<float>(Need);
				ExpText = FString::Printf(TEXT("%d/%d"), Have, Need);
			}
			else if (P == nullptr)
			{
				ExpText = TEXT("—");
			}
			else
			{
				ExpFrac = 1.f;
				ExpText = TEXT("MAX");
			}
			Text(FString::Printf(TEXT("Lv.%d"), CurLevel), FRect{796.f, 6.f, 64.f, 28.f}, 20.f, ColText, 0.f, true);
			Text(FString::Printf(TEXT("储量 %d"), Match.GetDeployCap(Seat)), FRect{856.f, 10.f, 84.f, 18.f}, 11.f, ColResource, 0.f, true);
			Bar(FRect{796.f, 38.f, 150.f, 8.f}, ExpFrac, ColResource);
			Text(ExpText, FRect{952.f, 30.f, 72.f, 18.f}, 11.f, ColTextDim, 1.f, true);

			// 魅力
			const int32 Charm = P ? P->Charm : 0;
			Text(TEXT("魅力"), FRect{1036.f, 6.f, 60.f, 16.f}, 11.f, ColTextDim, 0.f, true);
			Text(FString::Printf(TEXT("%d"), Charm), FRect{1036.f, 20.f, 60.f, 36.f}, 26.f, ColText, 0.f, true);
			Bar(FRect{1100.f, 40.f, 84.f, 8.f}, static_cast<float>(Charm) / 100.f, MakeSRGB(255, 150, 200, 0.95f));

			// 令咒（3 枚）
			const int32 CommandSpells = P ? P->CommandSpells : 0;
			const FLinearColor PC = P ? P->Color : HexPlayerColor(Seat - 1);
			Text(TEXT("令咒"), FRect{1204.f, 6.f, 60.f, 16.f}, 11.f, ColTextDim, 0.f, true);
			for (int32 i = 0; i < 3; ++i)
			{
				const FRect Pip{1204.f + 30.f * static_cast<float>(i), 26.f, 26.f, 26.f};
				const bool bHasPip = i < CommandSpells;
				RectV(Pip, bHasPip ? PC : MakeSRGB(18, 26, 40, 0.9f));
				BorderV(Pip, bHasPip ? ColText : MakeSRGB(70, 86, 110, 0.8f));
			}
			Text(FString::Printf(TEXT("剩余 %d"), CommandSpells), FRect{1300.f, 30.f, 96.f, 20.f}, 11.f, ColTextDim, 0.f, true);

			// 圣杯状态 / 下一回合预告毁灭
			FString GrailText;
			FLinearColor GrailColor = ColTextDim;
			if (Match.Phase == EHexMatchPhase::GameOver)
			{
				GrailText = Match.WinnerSeat > 0 ? FString::Printf(TEXT("终局 · 座位%d 胜"), Match.WinnerSeat) : FString(TEXT("终局"));
				GrailColor = ColMana;
			}
			else if (!Match.Rules.bEnableGrail)
			{
				GrailText = TEXT("圣杯 关闭");
			}
			else if (Match.bGrailRevealed)
			{
				GrailText = TEXT("圣杯 已揭示");
				GrailColor = ColMana;
			}
			else
			{
				GrailText = FString::Printf(TEXT("圣杯 未揭示 · R%d"), Match.Rules.GrailRevealRound);
			}
			Text(Fit(GrailText, 142.f, 12.f), FRect{1412.f, 10.f, 144.f, 22.f}, 12.f, GrailColor, 0.f, true);
			const FString PreviewText = Match.Rules.bEnableCellDestruction
				? FString::Printf(TEXT("预告毁灭 %d 格"), Match.PreviewCells.Num())
				: FString(TEXT("毁灭 关闭"));
			Text(PreviewText, FRect{1412.f, 34.f, 144.f, 18.f}, 11.f, ColTextDim, 0.f, true);

			// 座位标识
			RectV(FRect{1564.f, 16.f, 8.f, 40.f}, PC);
			FString DisplayName;
			if (P && !P->Name.IsEmpty())
			{
				DisplayName = P->Name;
			}
			else
			{
				DisplayName = FString::Printf(TEXT("玩家 %d"), Seat);
			}
			Text(Fit(FString::Printf(TEXT("%s · %s"), *DisplayName, SeatColorName(Seat)), 250.f, 14.f), FRect{1582.f, 6.f, 250.f, 26.f}, 14.f, ColText, 0.f, true);
			FString SeatSub;
			if (P == nullptr)
			{
				SeatSub = FString::Printf(TEXT("座位 %d · 无此席位"), Seat);
			}
			else if (P->bEliminated)
			{
				SeatSub = FString::Printf(TEXT("座位 %d · 已出局"), Seat);
			}
			else
			{
				SeatSub = FString::Printf(TEXT("座位 %d · 御主%s%s"), Seat, P->bActivelyExposed ? TEXT("已暴露") : TEXT("未暴露"), P->bBot ? TEXT(" · AI") : TEXT(""));
			}
			Text(Fit(SeatSub, 250.f, 11.f), FRect{1582.f, 34.f, 250.f, 18.f}, 11.f, ColTextDim, 0.f, true);

			// 帮助按钮
			Button(HexL::HelpButton, TEXT("?"), true, HexL::HelpButton.Contains(MouseVirtual), ColResource, 18.f);
		}

		// ---------------- 小地图 ----------------

		void DrawMinimap(const FHexMatchPlayer* P)
		{
			Panel(HexL::MinimapPanel);
			Text(TEXT("地图 · 点击移动镜头"), FRect{1640.f, 84.f, 256.f, 16.f}, 11.f, ColTextDim, 0.f, true);
			const FRect VP = HexL::MinimapViewport;
			RectV(VP, MakeSRGB(6, 10, 18, 0.96f));

			const FMinimapXform XF = MakeMinimapXform(Match, VP);
			if (!XF.bValid)
			{
				Text(TEXT("地图尚未生成"), VP, 12.f, ColTextDim, 0.5f, true);
			}
			else
			{
				// 每个格子一个 2×2 点（1000 格）
				for (const FHexTile& T : Match.MapData.Tiles)
				{
					FLinearColor TC = RegionColor(RegionTypeAt(Match, T.RegionId));
					if (Match.DestroyedCells.Contains(T.Coord))
					{
						TC = MakeSRGB(56, 62, 78);
						TC.A = 0.55f;
					}
					else if (Match.PreviewCells.Contains(T.Coord))
					{
						TC = MixColor(TC, ColDanger, 0.65f);
						TC.A = 0.95f;
					}
					else
					{
						TC.A = 0.82f;
					}
					const FVector2D PM = MapPlanePos(Match, T.Coord);
					const FVector2D PV = XF.WorldToVirtual(PM.X, PM.Y);
					const float PX = static_cast<float>(PV.X);
					const float PY = static_cast<float>(PV.Y);
					RectV(FRect{PX - 1.f, PY - 1.f, 2.f, 2.f}, TC);
				}

				auto MarkWorld = [this, &XF](const FVector2D& W, float HalfSize, const FLinearColor& Color, bool bOutline)
				{
					const FVector2D PV = XF.WorldToVirtual(W.X, W.Y);
					// FVector2D 在 UE5 里是 double；FRect 是 float，必须显式收窄
					const float PX = static_cast<float>(PV.X);
					const float PY = static_cast<float>(PV.Y);
					if (bOutline)
					{
						RectV(FRect{PX - HalfSize - 1.f, PY - HalfSize - 1.f, HalfSize * 2.f + 2.f, HalfSize * 2.f + 2.f}, ColText);
					}
					RectV(FRect{PX - HalfSize, PY - HalfSize, HalfSize * 2.f, HalfSize * 2.f}, Color);
				};

				// 圣杯
				if (Match.bGrailRevealed && Match.MapData.HasGrailTile())
				{
					const FVector2D GW = MapPlanePos(Match, Match.MapData.GetGrailCoord());
					MarkWorld(GW, 3.f, ColMana, true);
					MarkWorld(GW, 1.2f, FLinearColor::White, false);
				}

				// 己方：御主、从者、已部署常规弈子
				if (P && !P->bEliminated)
				{
					const FLinearColor PC = P->Color;
					if (Match.MapData.FindTile(P->MasterCoord))
					{
						MarkWorld(MapPlanePos(Match, P->MasterCoord), 2.5f, PC, true);
					}
					if (P->bHasServant && Match.MapData.FindTile(P->Servant.Coord))
					{
						MarkWorld(MapPlanePos(Match, P->Servant.Coord), 2.f, PC, true);
					}
					for (const FHexMatchUnit& U : P->Units)
					{
						if (U.bDeployed && Match.MapData.FindTile(U.Coord))
						{
							MarkWorld(MapPlanePos(Match, U.Coord), 1.5f, PC, false);
						}
					}
				}
			}

			BorderV(VP, ColPanelBorder);
		}

		// ---------------- 区域卡 ----------------

		void DrawRegionCard(const FHexHoverTileInfo& Hover, const FHexMatchPlayer* P)
		{
			Panel(HexL::RegionCard);

			bool bHasRegion = false;
			EHexRegionType RegionType = EHexRegionType::City;
			if (Hover.bOnMap)
			{
				bHasRegion = true;
				RegionType = Hover.RegionType;
			}
			else if (P)
			{
				if (const FHexRegion* Region = Match.MapData.FindRegion(P->MasterCoord))
				{
					bHasRegion = true;
					RegionType = Region->Type;
				}
			}

			const FLinearColor Accent = RegionColor(RegionType);
			RectV(FRect{16.f, 84.f, 4.f, 152.f}, Accent);

			const FHexRegionDef* RegionDef = bHasRegion ? FindRegionDefByType(RegionType) : nullptr;
			FString RegionName;
			if (!bHasRegion)
			{
				RegionName = TEXT("未知区域");
			}
			else if (RegionDef)
			{
				RegionName = RegionDef->Name;
			}
			else
			{
				RegionName = HexMapText::RegionTypeName(RegionType);
			}
			Text(Fit(RegionName, 220.f, 18.f), FRect{28.f, 90.f, 220.f, 26.f}, 18.f, ColText, 0.f, true);
			Text(Hover.bOnMap ? TEXT("悬停格") : (P ? TEXT("御主所在") : TEXT("—")), FRect{248.f, 92.f, 64.f, 18.f}, 10.f, ColTextDim, 1.f, true);

			// 区域加成（查 HexContent 区域表）
			const FString Bonus = RegionDef ? FString::Printf(TEXT("加成：%s"), *RegionDef->BonusDesc) : FString(TEXT("加成：—"));
			TArray<FString> BonusLines;
			Wrap(Bonus, 280.f, 11.f, 3, BonusLines);
			for (int32 i = 0; i < BonusLines.Num(); ++i)
			{
				Text(BonusLines[i], FRect{28.f, 116.f + 15.f * static_cast<float>(i), 280.f, 15.f}, 11.f, ColTextDim, 0.f, true);
			}

			FString TileLine;
			FString FlagLine;
			FString FootLine;
			if (Hover.bOnMap)
			{
				TileLine = FString::Printf(TEXT("格型：%s"), HexMapText::TileKindName(Hover.Kind));
				if (Hover.Kind == EHexTileKind::Event && Hover.EventType != EHexEventType::None)
				{
					TileLine += FString::Printf(TEXT("（%s）"), HexMapText::EventTypeName(Hover.EventType));
				}
				TileLine += FString::Printf(TEXT(" · 高度 %d"), Hover.Height);
				const FString Flags = BuildHoverFlags(Hover);
				FlagLine = Flags.IsEmpty() ? FString(TEXT("标记：无")) : FString::Printf(TEXT("标记：%s"), *Flags);
				FootLine = FString::Printf(TEXT("坐标 (%d,%d) · 占用 %d"), Hover.Coord.Q, Hover.Coord.R, Hover.OccupantUids.Num());
			}
			else
			{
				TileLine = TEXT("悬停地图格查看格型 / 高度");
				FlagLine = TEXT("—");
				FootLine = P ? FString::Printf(TEXT("御主坐标 (%d,%d)"), P->MasterCoord.Q, P->MasterCoord.R) : FString();
			}
			Text(Fit(TileLine, 280.f, 11.5f), FRect{28.f, 166.f, 280.f, 18.f}, 11.5f, ColText, 0.f, true);
			Text(Fit(FlagLine, 280.f, 10.5f), FRect{28.f, 186.f, 280.f, 16.f}, 10.5f, ColTextDim, 0.f, true);
			Text(Fit(FootLine, 280.f, 10.5f), FRect{28.f, 204.f, 280.f, 16.f}, 10.5f, ColTextDim, 0.f, true);
		}

		// ---------------- 商店 ----------------

		void DrawShop(const FHexMatchPlayer* P)
		{
			Panel(HexL::ShopPanel);
			Text(TEXT("商店"), FRect{1572.f, 294.f, 72.f, 28.f}, 20.f, ColText, 0.f, true);
			if (P)
			{
				Text(FString::Printf(TEXT("Lv.%d 货架"), P->Level), FRect{1648.f, 300.f, 120.f, 18.f}, 11.f, ColTextDim, 0.f, true);
			}
			Text(TEXT("D 刷新"), FRect{1824.f, 300.f, 64.f, 18.f}, 11.f, ColTextDim, 1.f, true);

			for (int32 i = 0; i < 5; ++i)
			{
				const FRect Card = HexL::ShopCard(i);
				const FHexMatchShopSlot* Slot = (P && P->Shop.IsValidIndex(i)) ? &P->Shop[i] : nullptr;
				const bool bHoverCard = Card.Contains(MouseVirtual);
				const EHexShopCategory Cat = Slot ? Slot->Category : EHexShopCategory::Unit;
				const FLinearColor TypeCol = CategoryColor(Cat);
				const bool bPurchased = Slot && Slot->bPurchased;
				const FString Deny = (P && Slot) ? GetBuyDisabledReason(Match, *P, i) : FString(TEXT("无商品"));
				const bool bCanBuy = Deny.IsEmpty();
				const FString Name = Slot ? ShopSlotName(*Slot) : FString(TEXT("—"));
				const FString TypeLabel = Slot ? FString::Printf(TEXT("%s · T%d"), CategoryName(Cat), Slot->Tier) : FString();

				RectV(Card, bPurchased ? ColCardSoldBg : (bHoverCard ? ColCardHoverBg : ColCardBg));
				BorderV(Card, (bHoverCard && Slot) ? TypeCol : ColPanelBorder);
				RectV(FRect{Card.X, Card.Y, 4.f, Card.H}, TypeCol);

				// 图标（占位：类型底色 + 名字首字）
				const FRect Icon{Card.X + 10.f, Card.Y + 14.f, 56.f, 56.f};
				RectV(Icon, MixColor(MakeSRGB(8, 14, 24, 0.95f), TypeCol, 0.2f));
				BorderV(Icon, MixColor(ColPanelBorder, TypeCol, 0.5f));
				Text(Slot ? Fit(Name, 46.f, 22.f) : FString(TEXT("—")), Icon, 22.f, bPurchased ? ColDisabled : ColText, 0.5f, true);

				// 名称
				Text(Fit(Name, 158.f, 16.f), FRect{Card.X + 78.f, Card.Y + 8.f, 160.f, 26.f}, 16.f, bPurchased ? ColDisabled : ColText, 0.f, true);

				// 类型标签
				const FRect Tag{Card.X + 78.f, Card.Y + 44.f, 88.f, 20.f};
				RectV(Tag, MixColor(MakeSRGB(10, 18, 30, 0.95f), TypeCol, 0.2f));
				Text(Fit(TypeLabel, 80.f, 10.5f), Tag, 10.5f, TypeCol, 0.5f, true);

				// 费用
				if (Slot)
				{
					RectV(FRect{Card.X + 246.f, Card.Y + 13.f, 16.f, 16.f}, ColMana);
					Text(FString::Printf(TEXT("%d"), Slot->Price), FRect{Card.X + 266.f, Card.Y + 4.f, 54.f, 30.f}, 19.f, bPurchased ? ColDisabled : ColMana, 1.f, true);
				}

				// 购买按钮
				const bool bHoverBtn = bCanBuy && HexL::ShopBuy(i).Contains(MouseVirtual);
				FString BtnLabel = TEXT("购买");
				if (!Slot)
				{
					BtnLabel = TEXT("—");
				}
				else if (!Deny.IsEmpty())
				{
					BtnLabel = Deny;
				}
				Button(HexL::ShopBuy(i), BtnLabel, bCanBuy, bHoverBtn, TypeCol, 14.f);
			}

			// 刷新按钮
			int32 RefreshCost = 0;
			const FString RefreshDeny = P ? GetRefreshDisabledReason(Match, *P, RefreshCost) : FString(TEXT("无席位"));
			const bool bCanRefresh = RefreshDeny.IsEmpty();
			const FString RefreshLabel = FString::Printf(TEXT("刷新商店 · %d 魔力  [D]"), RefreshCost);
			Button(HexL::ShopRefresh, RefreshLabel, bCanRefresh, bCanRefresh && HexL::ShopRefresh.Contains(MouseVirtual), ColMana, 15.f);

			Text(TEXT("右键备战栏单位＝出售"), FRect{1568.f, 990.f, 328.f, 16.f}, 10.5f, ColTextDim, 0.f, true);
			Text(TEXT("悬停卡片查看详情 · D 刷新"), FRect{1568.f, 1008.f, 328.f, 16.f}, 10.5f, ColTextDim, 0.f, true);
		}

		// ---------------- 底部：部署 / 备战栏 / 选中信息 ----------------

		void DrawBottom(const FHexMatchPlayer* P)
		{
			Panel(HexL::BottomPanel);

			int32 Deployed = 0;
			if (P)
			{
				for (const FHexMatchUnit& U : P->Units)
				{
					if (U.bDeployed)
					{
						++Deployed;
					}
				}
			}
			const int32 Cap = Match.GetDeployCap(Seat);
			Text(TEXT("场上部署"), FRect{28.f, 958.f, 150.f, 16.f}, 11.f, ColTextDim, 0.f, true);
			Text(FString::Printf(TEXT("%d / %d"), Deployed, Cap), FRect{28.f, 976.f, 150.f, 34.f}, 24.f, Deployed >= Cap ? ColMana : ColText, 0.f, true);
			Text(TEXT("上限 = 魔法储量"), FRect{28.f, 1020.f, 160.f, 16.f}, 10.f, ColTextDim, 0.f, true);

			Text(TEXT("备战栏 8 格"), FRect{200.f, 958.f, 160.f, 16.f}, 11.f, ColTextDim, 0.f, true);
			for (int32 i = 0; i < 8; ++i)
			{
				const FRect SlotR = HexL::BenchSlot(i);
				const bool bSelected = State.SelectedBenchIndex == i;
				const bool bHover = SlotR.Contains(MouseVirtual);
				const bool bHas = P && P->Bench.IsValidIndex(i);
				RectV(SlotR, bHas ? ColCardBg : MakeSRGB(8, 13, 22, 0.9f));
				BorderV(SlotR, bSelected ? ColText : (bHover ? ColPanelBorder : MakeSRGB(40, 58, 84, 0.9f)), bSelected ? 2.f : 1.f);
				if (!bHas)
				{
					Text(TEXT("+"), SlotR, 22.f, MakeSRGB(80, 96, 120), 0.5f, true);
					continue;
				}
				const FHexMatchBenchItem& Item = P->Bench[i];
				const EHexShopCategory Cat = BenchKindToCategory(Item.Kind);
				const FLinearColor TypeCol = CategoryColor(Cat);
				const FString Name = BenchItemName(*P, Item);
				RectV(FRect{SlotR.X, SlotR.Y, 72.f, 3.f}, TypeCol);
				Text(CategoryGlyph(Cat), FRect{SlotR.X + 4.f, SlotR.Y + 4.f, 18.f, 14.f}, 9.f, TypeCol, 0.f, true);
				Text(Fit(Name, 62.f, 11.5f), FRect{SlotR.X + 4.f, SlotR.Y + 20.f, 64.f, 30.f}, 11.5f, ColText, 0.5f, true);
				Text(FString::Printf(TEXT("%d"), Item.PricePaid), FRect{SlotR.X + 36.f, SlotR.Y + 52.f, 32.f, 16.f}, 10.f, ColMana, 1.f, true);
			}

			const bool bValidSel = P && P->Bench.IsValidIndex(State.SelectedBenchIndex);
			if (bValidSel)
			{
				const FHexMatchBenchItem& Item = P->Bench[State.SelectedBenchIndex];
				const EHexShopCategory Cat = BenchKindToCategory(Item.Kind);
				const FString Name = BenchItemName(*P, Item);
				FString Title = Name + FString(TEXT(" · ")) + FString(CategoryName(Cat));
				if (Item.Tier > 0)
				{
					Title += FString::Printf(TEXT(" T%d"), Item.Tier);
				}
				const float RefundPct = (Item.Kind == EHexMatchBenchKind::Unit) ? Match.Rules.SellUnitRefundPercent : Match.Rules.SellItemRefundPercent;
				const int32 Refund = (Item.Kind == EHexMatchBenchKind::Unit)
					? FMath::RoundToInt(static_cast<float>(Item.PricePaid) * RefundPct / 100.f)
					: FMath::FloorToInt(static_cast<float>(Item.PricePaid) * RefundPct / 100.f);
				FString L2;
				FString L3;
				FString L4;
				if (Item.Kind == EHexMatchBenchKind::Unit)
				{
					const FHexMatchUnit* U = FindPlayerUnit(*P, Item.Uid);
					const FHexUnitDef* Def = U ? HexContent::FindUnit(U->DefId) : HexContent::FindUnit(Item.Id);
					if (U)
					{
						L2 = FString::Printf(TEXT("HP %.0f/%.0f · 攻 %.0f · 射程 %d · 视野 %d"), U->HP, U->MaxHP, U->ATK, U->RangeCells, U->VisionCells);
					}
					else if (Def)
					{
						L2 = FString::Printf(TEXT("HP %.0f · 攻 %.0f · 射程 %d · 视野 %d"), Def->HP, Def->ATK, Def->RangeCells, Def->Vision);
					}
					if (Def)
					{
						L3 = Def->TraitName.IsEmpty() ? Def->Desc : (Def->TraitName + FString(TEXT("：")) + Def->TraitDesc);
					}
					L4 = FString::Printf(TEXT("购入 %d · 出售 +%d 魔力"), Item.PricePaid, Refund);
				}
				else
				{
					L2 = FString::Printf(TEXT("费用 %d · 出售 +%d 魔力"), Item.PricePaid, Refund);
					if (const FHexShopItemDef* Def = HexContent::FindShopItem(Item.Id))
					{
						L3 = Def->Desc;
					}
					L4 = (Item.Kind == EHexMatchBenchKind::Spell)
						? FString(TEXT("特殊魔法：按内容表阶段使用"))
						: FString(TEXT("非弈子：不能部署，可在备战栏使用/装备"));
				}
				Text(Fit(Title, 468.f, 17.f), FRect{860.f, 960.f, 470.f, 24.f}, 17.f, ColText, 0.f, true);
				Text(Fit(L2, 468.f, 11.5f), FRect{860.f, 986.f, 470.f, 18.f}, 11.5f, ColTextDim, 0.f, true);
				Text(Fit(L3, 468.f, 11.5f), FRect{860.f, 1006.f, 470.f, 18.f}, 11.5f, ColTextDim, 0.f, true);
				Text(Fit(L4, 468.f, 10.5f), FRect{860.f, 1028.f, 470.f, 16.f}, 10.5f, ColTextDim, 0.f, true);

				const bool bCanDeploy = GetDeployDisabledReason(Match, *P, State.SelectedBenchIndex).IsEmpty();
				const bool bCanSell = GetSellDisabledReason(Match, *P, State.SelectedBenchIndex).IsEmpty();
				Button(HexL::DeployBtn, TEXT("部署 R"), bCanDeploy, bCanDeploy && HexL::DeployBtn.Contains(MouseVirtual), ColResource, 14.f);
				Button(HexL::SellBtn, TEXT("出售 X"), bCanSell, bCanSell && HexL::SellBtn.Contains(MouseVirtual), ColMana, 14.f);
			}
			else
			{
				Text(TEXT("左键备战栏单位/道具：查看详情与操作"), FRect{860.f, 974.f, 660.f, 22.f}, 12.f, ColTextDim, 0.f, true);
				Text(TEXT("右键备战栏单位＝出售"), FRect{860.f, 1000.f, 660.f, 20.f}, 11.f, ColTextDim, 0.f, true);
			}
		}

		// ---------------- 战斗日志 ----------------

		void DrawCombatLog()
		{
			Panel(HexL::CombatLog);
			Text(TEXT("战斗日志"), FRect{28.f, 694.f, 160.f, 20.f}, 14.f, ColText, 0.f, true);
			Text(TEXT("最近 6 条"), FRect{300.f, 696.f, 96.f, 16.f}, 10.f, ColTextDim, 1.f, true);
			const int32 Total = Match.EventLog.Num();
			const int32 Show = FMath::Min(6, Total);
			if (Show <= 0)
			{
				Text(TEXT("暂无日志"), FRect{28.f, 724.f, 360.f, 20.f}, 11.f, ColTextDim, 0.f, true);
				return;
			}
			const int32 Start = Total - Show;
			for (int32 i = 0; i < Show; ++i)
			{
				const FString& Line = Match.EventLog[Start + i];
				const bool bDeny = Line.Contains(TEXT("被拒绝"));
				const FLinearColor LineColor = bDeny ? MixColor(ColTextDim, ColDanger, 0.65f) : ColTextDim;
				Text(Fit(Line, 360.f, 11.f), FRect{28.f, 724.f + 23.f * static_cast<float>(i), 360.f, 21.f}, 11.f, LineColor, 0.f, true);
			}
		}

		// ---------------- 阶段横幅 ----------------

		void DrawPhaseBanner()
		{
			if (Match.Phase == EHexMatchPhase::GameOver)
			{
				return;
			}
			const FRect Banner = HexL::PhaseBanner;
			const FLinearColor PhaseCol = PhaseColor(Match.Phase);
			RectV(Banner, MixColor(MakeSRGB(8, 14, 24, 0.88f), PhaseCol, 0.18f));
			BorderV(Banner, MixColor(ColPanelBorder, PhaseCol, 0.6f));
			RectV(FRect{Banner.X, Banner.Y, 6.f, Banner.H}, PhaseCol);
			Text(PhaseLabel(Match.Phase), FRect{676.f, 88.f, 568.f, 30.f}, 22.f, ColText, 0.5f, true);
			const float Dur = Match.GetPhaseDuration(Match.Phase, Match.Round);
			FString Sub = FString(PhaseShortLabel(Match.Phase));
			if (Dur > 0.f)
			{
				Sub += FString::Printf(TEXT(" · 上限 %d 秒"), FMath::RoundToInt(Dur));
			}
			Text(Sub, FRect{676.f, 118.f, 568.f, 16.f}, 11.f, ColTextDim, 0.5f, true);
		}

		// ---------------- 事件三选一（模态） ----------------

		void DrawEventModal(const FHexMatchPlayer& P)
		{
			RectV(FRect{0.f, 0.f, HexL::VW, HexL::VH}, FLinearColor(0.f, 0.f, 0.f, 0.55f));
			Panel(HexL::EventPanel);

			const FHexEventDef* Event = HexContent::FindEvent(P.PendingEvent.EventId);
			const FLinearColor TypeCol = Event ? ContentEventTypeColor(Event->Type) : ColEvent;
			const FString TypeLabel = Event ? FString(ContentEventTypeLabel(Event->Type)) : FString(TEXT("未知"));
			const FString Title = Event
				? FString::Printf(TEXT("事件 · %s · %s"), *TypeLabel, *Event->Name)
				: FString(TEXT("待选事件（内容缺失）"));
			Text(Fit(Title, 640.f, 23.f), FRect{446.f, 242.f, 640.f, 36.f}, 23.f, ColText, 0.f, true);
			const FString Desc = Event ? Event->Desc : P.PendingEvent.EventId.ToString();
			Text(Fit(Desc, 1028.f, 13.f), FRect{446.f, 284.f, 1028.f, 46.f}, 13.f, ColTextDim, 0.f, true);

			const int32 Remain = FMath::Clamp(FMath::CeilToInt(P.PendingEvent.TimeRemaining), 0, 99);
			Text(FString::Printf(TEXT("自动选择默认项 %02d 秒"), Remain), FRect{1080.f, 244.f, 394.f, 30.f}, 12.f, Remain <= 3 ? ColDanger : ColTextDim, 1.f, true);

			for (int32 i = 0; i < 3; ++i)
			{
				const FRect Card = HexL::EventCard(i);
				const bool bHas = Event && Event->Options.IsValidIndex(i);
				const bool bHover = bHas && Card.Contains(MouseVirtual);
				RectV(Card, bHover ? ColCardHoverBg : ColCardBg);
				BorderV(Card, bHover ? TypeCol : ColPanelBorder);
				RectV(FRect{Card.X, Card.Y, 4.f, Card.H}, TypeCol);
				if (!bHas)
				{
					Text(TEXT("—"), Card, 16.f, ColDisabled, 0.5f, true);
					continue;
				}
				const FHexEventOptionDef& Opt = Event->Options[i];
				const FString Deny = GetEventOptionDeniedReason(Match, P, Opt);
				const bool bOk = Deny.IsEmpty();

				const FRect Icon{Card.X + 16.f, Card.Y + 16.f, 64.f, 64.f};
				RectV(Icon, MixColor(MakeSRGB(8, 14, 24, 0.95f), TypeCol, 0.25f));
				BorderV(Icon, TypeCol);
				Text(ContentEventTypeGlyph(Event->Type), Icon, 26.f, TypeCol, 0.5f, true);
				Text(FString::Printf(TEXT("%s%s"), *TypeLabel, Opt.bDefault ? TEXT(" · 默认") : TEXT("")), FRect{Card.X + 92.f, Card.Y + 22.f, 212.f, 22.f}, 12.f, TypeCol, 0.f, true);

				Text(Fit(Opt.Text, 288.f, 17.f), FRect{Card.X + 16.f, Card.Y + 96.f, 288.f, 30.f}, 17.f, bOk ? ColText : ColDisabled, 0.f, true);
				TArray<FString> DescLines;
				Wrap(Opt.Desc, 288.f, 12.f, 8, DescLines);
				float DY = Card.Y + 134.f;
				for (const FString& Line : DescLines)
				{
					Text(Line, FRect{Card.X + 16.f, DY, 288.f, 20.f}, 12.f, bOk ? ColTextDim : ColDisabled, 0.f, true);
					DY += 20.f;
				}

				const bool bHoverBtn = bOk && HexL::EventPick(i).Contains(MouseVirtual);
				const FString BtnLabel = bOk ? FString(TEXT("选择")) : FString::Printf(TEXT("不可选：%s"), *Deny);
				Button(HexL::EventPick(i), BtnLabel, bOk, bHoverBtn, TypeCol, 15.f);
			}

			Text(TEXT("选择一项后不可撤销 · 超时将自动选择默认项"), FRect{446.f, 776.f, 1028.f, 22.f}, 11.f, ColTextDim, 0.f, true);
		}

		// ---------------- 帮助遮罩 ----------------

		void DrawHelpOverlay()
		{
			RectV(FRect{0.f, 0.f, HexL::VW, HexL::VH}, FLinearColor(0.f, 0.f, 0.f, 0.68f));
			Panel(HexL::HelpPanel);
			Text(TEXT("帮助 · 操作与规则"), FRect{588.f, 186.f, 744.f, 34.f}, 22.f, ColText, 0.f, true);

			TArray<FString> Lines;
			Lines.Add(TEXT("通用"));
			Lines.Add(TEXT("左键：选择 / 部署 / 购买 / 选择事件；右键：出售备战单位"));
			Lines.Add(TEXT("D 刷新商店   R 部署/收回   X 出售   Esc 取消/关闭   F1 帮助"));
			Lines.Add(TEXT("1-6 选择单位；方向键 / Q E 单步移动；滚轮缩放；拖拽小地图移动镜头"));
			Lines.Add(TEXT("阶段"));
			Lines.Add(TEXT("一阶段·运营：跑图、部署、强化/武装/魔法、事件三选一"));
			Lines.Add(TEXT("二阶段·决策：进攻优先级、令咒·强制、猎杀灵体、夺取"));
			Lines.Add(TEXT("三阶段·自动战斗：自动结算，时间到全部停止"));
			Lines.Add(TEXT("规则"));
			Lines.Add(TEXT("御主是暗棋，被击杀立即出局；从者败北进入灵体化"));
			Lines.Add(TEXT("抵达圣杯格或仅剩最后一名御主即获胜"));
			Lines.Add(TEXT("区域加成"));

			float Y = 232.f;
			for (const FString& Line : Lines)
			{
				Text(Fit(Line, 744.f, 12.f), FRect{588.f, Y, 744.f, 20.f}, 12.f, ColTextDim, 0.f, true);
				Y += 22.f;
			}
			for (const FHexRegionDef& Region : HexContent::GetAllRegions())
			{
				Text(Fit(FString::Printf(TEXT("%s：%s"), *Region.Name, *Region.BonusDesc), 744.f, 11.f), FRect{588.f, Y, 744.f, 18.f}, 11.f, ColTextDim, 0.f, true);
				Y += 18.f;
			}

			Button(HexL::HelpClose, TEXT("关闭"), true, HexL::HelpClose.Contains(MouseVirtual), ColResource, 13.f);
			Text(TEXT("Esc / F1 关闭"), FRect{588.f, 852.f, 400.f, 22.f}, 11.f, ColTextDim, 0.f, true);
		}

		// ---------------- Tooltip ----------------

		void DrawInfoBox(const FString& Title, const TArray<FString>& Rows, float X, float Y, float W, const FLinearColor& Accent)
		{
			const float H = 12.f + 24.f + static_cast<float>(Rows.Num()) * 18.f + 10.f;
			X = FMath::Clamp(X, 8.f, HexL::VW - W - 8.f);
			Y = FMath::Clamp(Y, 8.f, HexL::VH - H - 8.f);
			RectV(FRect{X, Y, W, H}, MakeSRGB(11, 19, 34, 0.97f));
			BorderV(FRect{X, Y, W, H}, ColPanelBorder);
			RectV(FRect{X, Y, 4.f, H}, Accent);
			Text(Fit(Title, W - 24.f, 14.5f), FRect{X + 12.f, Y + 10.f, W - 24.f, 24.f}, 14.5f, ColText, 0.f, true);
			float RY = Y + 38.f;
			for (const FString& Row : Rows)
			{
				Text(Row, FRect{X + 12.f, RY, W - 24.f, 18.f}, 11.5f, ColTextDim, 0.f, true);
				RY += 18.f;
			}
		}

		void DrawTooltips(const FHexHoverTileInfo& Hover, const FVector2D& MouseView)
		{
			MouseVirtual = View.ToVirtual(MouseView);
			const FHexMatchPlayer* P = Match.GetPlayer(Seat);
			if (P && P->bHasPendingEvent)
			{
				return;
			}

			// 商店卡片详情（优先于格子 tooltip）
			if (P)
			{
				for (int32 i = 0; i < 5; ++i)
				{
					if (!P->Shop.IsValidIndex(i))
					{
						continue;
					}
					const FRect Card = HexL::ShopCard(i);
					if (!Card.Contains(MouseVirtual))
					{
						continue;
					}
					const FHexMatchShopSlot& Slot = P->Shop[i];
					const EHexShopCategory Cat = Slot.Category;
					TArray<FString> Rows;
					Rows.Add(FString::Printf(TEXT("类型：%s · T%d"), CategoryName(Cat), Slot.Tier));
					Rows.Add(FString::Printf(TEXT("费用：%d 魔力"), Slot.Price));

					FString Desc;
					if (Cat == EHexShopCategory::Unit)
					{
						if (const FHexUnitDef* Def = HexContent::FindUnit(Slot.Id))
						{
							Desc = FString::Printf(TEXT("HP %.0f · 攻 %.0f · 射程 %d · 视野 %d"), Def->HP, Def->ATK, Def->RangeCells, Def->Vision);
							if (!Def->Desc.IsEmpty())
							{
								Desc += FString::Printf(TEXT(" · %s"), *Def->Desc);
							}
						}
					}
					else if (const FHexShopItemDef* Def = HexContent::FindShopItem(Slot.Id))
					{
						Desc = Def->Desc;
					}
					if (!Desc.IsEmpty())
					{
						TArray<FString> DescLines;
						Wrap(Desc, 336.f, 11.5f, 5, DescLines);
						for (const FString& Line : DescLines)
						{
							Rows.Add(Line);
						}
					}
					const FString Deny = GetBuyDisabledReason(Match, *P, i);
					if (!Deny.IsEmpty())
					{
						Rows.Add(FString::Printf(TEXT("状态：%s"), *Deny));
					}
					DrawInfoBox(ShopSlotName(Slot), Rows, 1180.f, Card.Y, 360.f, CategoryColor(Cat));
					return;
				}
			}

			if (!Hover.bOnMap)
			{
				return;
			}

			// 悬停格子 tooltip
			const FHexRegionDef* RegionDef = FindRegionDefByType(Hover.RegionType);
			const FString RegionName = RegionDef ? RegionDef->Name : FString(HexMapText::RegionTypeName(Hover.RegionType));
			TArray<FString> Rows;
			if (RegionDef)
			{
				TArray<FString> BonusLines;
				Wrap(FString::Printf(TEXT("加成：%s"), *RegionDef->BonusDesc), 312.f, 11.5f, 2, BonusLines);
				for (const FString& Line : BonusLines)
				{
					Rows.Add(Line);
				}
			}
			Rows.Add(FString::Printf(TEXT("高度 %d · 坐标 (%d,%d)"), Hover.Height, Hover.Coord.Q, Hover.Coord.R));
			const FString Flags = BuildHoverFlags(Hover);
			if (!Flags.IsEmpty())
			{
				Rows.Add(Flags);
			}
			if (Hover.OccupantUids.Num() > 0)
			{
				Rows.Add(FString::Printf(TEXT("占用 %d 个单位"), Hover.OccupantUids.Num()));
			}
			FString Title = FString::Printf(TEXT("%s · %s"), *RegionName, HexMapText::TileKindName(Hover.Kind));
			if (Hover.Kind == EHexTileKind::Event && Hover.EventType != EHexEventType::None)
			{
				Title += FString::Printf(TEXT("（%s）"), HexMapText::EventTypeName(Hover.EventType));
			}
			DrawInfoBox(Title, Rows, static_cast<float>(MouseVirtual.X) + 20.f, static_cast<float>(MouseVirtual.Y) + 20.f, 336.f, RegionColor(Hover.RegionType));
		}

		// ---------------- 主入口 ----------------

		void DrawAll(const FHexHoverTileInfo& Hover, const FVector2D& MouseView)
		{
			MouseVirtual = View.ToVirtual(MouseView);
			const FHexMatchPlayer* P = Match.GetPlayer(Seat);
			DrawTopBar(P);
			DrawMinimap(P);
			DrawRegionCard(Hover, P);
			DrawShop(P);
			DrawBottom(P);
			DrawCombatLog();
			DrawPhaseBanner();
			if (P && P->bHasPendingEvent)
			{
				DrawEventModal(*P);
			}
			if (State.bShowHelp)
			{
				DrawHelpOverlay();
			}
			if (State.bDrawTooltips && !State.bShowHelp && !(P && P->bHasPendingEvent))
			{
				DrawTooltips(Hover, MouseView);
			}
		}
	};
}

// ============================================================================
// 对外接口
// ============================================================================

namespace HexUI
{
	void Draw(AHUD* Hud, const FHexMatch& Match, int32 Seat, const FHexHoverTileInfo& Hover,
		const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH)
	{
		FHexUIState DefaultState;
		Draw(Hud, Match, Seat, Hover, MouseViewPos, ViewW, ViewH, DefaultState);
	}

	void Draw(AHUD* Hud, const FHexMatch& Match, int32 Seat, const FHexHoverTileInfo& Hover,
		const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH, const FHexUIState& State)
	{
		if (Hud == nullptr || ViewW <= 0 || ViewH <= 0)
		{
			return;
		}
		FHexUIDrawer Drawer(Hud, Match, Seat, State);
		Drawer.InitFontAndView(ViewW, ViewH);
		Drawer.DrawAll(Hover, MouseViewPos);
	}

	void DrawTooltip(AHUD* Hud, const FHexMatch& Match, int32 Seat, const FHexHoverTileInfo& Hover,
		const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH)
	{
		if (Hud == nullptr || ViewW <= 0 || ViewH <= 0)
		{
			return;
		}
		FHexUIState DefaultState;
		FHexUIDrawer Drawer(Hud, Match, Seat, DefaultState);
		Drawer.InitFontAndView(ViewW, ViewH);
		Drawer.DrawTooltips(Hover, MouseViewPos);
	}

	FHexUIHit HitTest(const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH,
		const FHexMatch& Match, int32 Seat)
	{
		FHexUIState DefaultState;
		return HitTest(MouseViewPos, ViewW, ViewH, Match, Seat, DefaultState);
	}

	FHexUIHit HitTest(const FVector2D& MouseViewPos, int32 ViewW, int32 ViewH,
		const FHexMatch& Match, int32 Seat, const FHexUIState& State)
	{
		FHexUIHit Result;
		if (ViewW <= 0 || ViewH <= 0)
		{
			return Result;
		}
		if (MouseViewPos.X < 0.f || MouseViewPos.Y < 0.f || MouseViewPos.X >= static_cast<float>(ViewW) || MouseViewPos.Y >= static_cast<float>(ViewH))
		{
			return Result;
		}
		const FHexUIView View = MakeUIView(ViewW, ViewH);
		const FVector2D M = View.ToVirtual(MouseViewPos);
		if (M.X < 0.f || M.Y < 0.f || M.X >= HexL::VW || M.Y >= HexL::VH)
		{
			return Result;
		}

		const FHexMatchPlayer* P = Match.GetPlayer(Seat);
		const bool bPendingEvent = P != nullptr && P->bHasPendingEvent;

		// 1. 帮助遮罩
		if (State.bShowHelp)
		{
			Result.Kind = HexL::HelpClose.Contains(M) ? EHexUIHitKind::HelpClose : EHexUIHitKind::Blocked;
			return Result;
		}

		// 2. 事件模态：只允许选择（按钮 / 整卡），其余全部吞掉
		if (bPendingEvent)
		{
			const FHexEventDef* Event = HexContent::FindEvent(P->PendingEvent.EventId);
			if (Event)
			{
				for (int32 i = 0; i < 3; ++i)
				{
					if (!Event->Options.IsValidIndex(i))
					{
						continue;
					}
					if (!GetEventOptionDeniedReason(Match, *P, Event->Options[i]).IsEmpty())
					{
						continue;
					}
					if (HexL::EventPick(i).Contains(M))
					{
						Result.Kind = EHexUIHitKind::EventConfirm;
						Result.Index = i;
						return Result;
					}
					if (HexL::EventCard(i).Contains(M))
					{
						Result.Kind = EHexUIHitKind::EventOption;
						Result.Index = i;
						return Result;
					}
				}
			}
			Result.Kind = EHexUIHitKind::Blocked;
			return Result;
		}

		// 3. 商店购买按钮
		if (P)
		{
			for (int32 i = 0; i < 5; ++i)
			{
				if (HexL::ShopBuy(i).Contains(M) && GetBuyDisabledReason(Match, *P, i).IsEmpty())
				{
					Result.Kind = EHexUIHitKind::ShopBuy;
					Result.Index = i;
					return Result;
				}
			}
		}

		// 4. 商店刷新
		if (P && HexL::ShopRefresh.Contains(M))
		{
			int32 Cost = 0;
			if (GetRefreshDisabledReason(Match, *P, Cost).IsEmpty())
			{
				Result.Kind = EHexUIHitKind::ShopRefresh;
				return Result;
			}
		}

		// 5. 备战栏 8 格（空格也命中，调用方可据此清空选中）
		if (P)
		{
			for (int32 i = 0; i < 8; ++i)
			{
				if (HexL::BenchSlot(i).Contains(M))
				{
					Result.Kind = EHexUIHitKind::BenchSlot;
					Result.Index = i;
					return Result;
				}
			}
		}

		// 6. 部署 / 出售（仅对当前选中的备战格启用）
		if (P)
		{
			if (HexL::DeployBtn.Contains(M) && GetDeployDisabledReason(Match, *P, State.SelectedBenchIndex).IsEmpty())
			{
				Result.Kind = EHexUIHitKind::Deploy;
				Result.Index = State.SelectedBenchIndex;
				return Result;
			}
			if (HexL::SellBtn.Contains(M) && GetSellDisabledReason(Match, *P, State.SelectedBenchIndex).IsEmpty())
			{
				Result.Kind = EHexUIHitKind::Sell;
				Result.Index = State.SelectedBenchIndex;
				return Result;
			}
		}

		// 7. 小地图
		if (HexL::MinimapViewport.Contains(M))
		{
			Result.Kind = EHexUIHitKind::Minimap;
			return Result;
		}

		// 8. 帮助按钮
		if (HexL::HelpButton.Contains(M))
		{
			Result.Kind = EHexUIHitKind::Help;
			return Result;
		}

		// 9. 拦截区（不是按钮，但吞点击）
		if (HexL::TopBar.Contains(M)
			|| HexL::RegionCard.Contains(M)
			|| HexL::CombatLog.Contains(M)
			|| HexL::ShopPanel.Contains(M)
			|| HexL::BottomPanel.Contains(M)
			|| HexL::MinimapPanel.Contains(M))
		{
			Result.Kind = EHexUIHitKind::Blocked;
			return Result;
		}

		// 10. 地图
		Result.Kind = EHexUIHitKind::None;
		return Result;
	}

	int32 GetRefreshCost(const FHexMatch& Match, int32 Seat)
	{
		const FHexMatchPlayer* P = Match.GetPlayer(Seat);
		return P ? ComputeRefreshCost(Match, *P) : FMath::Max(0, Match.Rules.RefreshCostBase);
	}

	bool MinimapViewToWorld(const FHexMatch& Match, const FVector2D& MouseViewPos,
		int32 ViewW, int32 ViewH, FVector& OutWorld)
	{
		if (ViewW <= 0 || ViewH <= 0)
		{
			return false;
		}
		const FHexUIView View = MakeUIView(ViewW, ViewH);
		const FVector2D M = View.ToVirtual(MouseViewPos);
		if (!HexL::MinimapViewport.Contains(M))
		{
			return false;
		}
		const FMinimapXform XF = MakeMinimapXform(Match, HexL::MinimapViewport);
		if (!XF.bValid)
		{
			return false;
		}
		const FVector2D VMin = XF.WorldToVirtual(XF.MinX, XF.MinY);
		const FVector2D VMax = XF.WorldToVirtual(XF.MaxX, XF.MaxY);
		if (M.X < VMin.X || M.X > VMax.X || M.Y < VMin.Y || M.Y > VMax.Y)
		{
			return false;
		}
		// Xform 工作在平面投影 (u, v) = (WorldY, -WorldX)；这里换回引擎世界坐标
		const FVector2D Plane = XF.VirtualToWorld(M.X, M.Y);
		OutWorld = FVector(-Plane.Y, Plane.X, 0.f);
		return true;
	}
}
