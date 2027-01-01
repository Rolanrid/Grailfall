#include "Core/HexContent.h"

// =============================================================================
// 内容表实现：所有数据在首次查询时由 Build* 函数构建。
// 纯数据；效果由 lead 的结算代码解释（EHexEffectType）。
// =============================================================================

namespace HexContentInternal
{
	// ------------------------------------------------------------------ helpers

	/**
	 * 通用效果构造。字段顺序：IntA/IntB/IntC 然后 ValueA/ValueB/ValueC，最后可选 RefId。
	 * 各效果类型的字段语义见 HexContent.h 的 EHexEffectType 注释。
	 */
	FHexEffectDef MakeEffect(EHexEffectType Type, int32 InIntA = 0, int32 InIntB = 0, int32 InIntC = 0,
		float InValueA = 0.f, float InValueB = 0.f, float InValueC = 0.f, FName InRefId = NAME_None)
	{
		FHexEffectDef E;
		E.Type = Type;
		E.IntA = InIntA;
		E.IntB = InIntB;
		E.IntC = InIntC;
		E.ValueA = InValueA;
		E.ValueB = InValueB;
		E.ValueC = InValueC;
		E.RefId = InRefId;
		return E;
	}

	FHexEffectDef MakeStatEffect(EHexStat Stat, EHexStatMode Mode, EHexStatScope Scope, float Value)
	{
		FHexEffectDef E;
		E.Type = EHexEffectType::AddStat;
		E.Stat = Stat;
		E.StatMode = Mode;
		E.Scope = Scope;
		E.ValueA = Value;
		return E;
	}

	FHexEffectDef MakeSkillModEffect(EHexSkillMod Mod, FName SkillId, float Value = 0.f, int32 IntValue = 0)
	{
		FHexEffectDef E;
		E.Type = EHexEffectType::ModifySkill;
		E.SkillMod = Mod;
		E.RefId = SkillId;
		E.ValueA = Value;
		E.IntA = IntValue;
		return E;
	}

	void AddQuestCommonRewards(TArray<FHexEffectDef>& Out)
	{
		Out.Add(MakeEffect(EHexEffectType::SetServantLoyalty, 100));
		Out.Add(MakeEffect(EHexEffectType::GainCharm, 5));
		Out.Add(MakeEffect(EHexEffectType::GainExp, 5));
	}

	FHexSkillDef MakeSkill(FName Id, const TCHAR* InName, const TCHAR* InDesc, EHexPhase Phase, bool bPassive,
		int32 Cooldown, int32 Range, EHexSkillTarget Target, bool bRequiresVision, bool bTriggersPassiveExposure)
	{
		FHexSkillDef S;
		S.Id = Id;
		S.Name = InName;
		S.Desc = InDesc;
		S.Phase = Phase;
		S.bPassive = bPassive;
		S.Cooldown = Cooldown;
		S.RangeCells = Range;
		S.Target = Target;
		S.bRequiresVision = bRequiresVision;
		S.bTriggersPassiveExposure = bTriggersPassiveExposure;
		return S;
	}

	FHexQuestDef MakeQuest(FName Id, const TCHAR* InName, const TCHAR* InDesc, EHexQuestTracker Tracker, int32 Target)
	{
		FHexQuestDef Q;
		Q.Id = Id;
		Q.Name = InName;
		Q.Desc = InDesc;
		Q.Tracker = Tracker;
		Q.TargetValue = Target;
		return Q;
	}

	FHexEventOptionDef MakeOption(FName Id, const TCHAR* InText, const TCHAR* InDesc, bool bDefault)
	{
		FHexEventOptionDef O;
		O.Id = Id;
		O.Text = InText;
		O.Desc = InDesc;
		O.bDefault = bDefault;
		return O;
	}

	// ------------------------------------------------------------------ servants

	TArray<FHexServantDef> BuildServants()
	{
		TArray<FHexServantDef> Out;

		// ============================================================ Saber
		{
			FHexServantDef S;
			S.Id = FName(TEXT("Servant_Saber"));
			S.Name = TEXT("银誓·莉娅");
			S.Desc = TEXT("剑士：近战重装，高生命与减伤；任务偏正面作战。");
			S.ServantClass = EHexServantClass::Saber;
			S.InitialLoyalty = 70;
			S.HP = 220.f;
			S.ATK = 32.f;
			S.RangeCells = 1;
			S.MoveSpeed = 0.9f;
			S.Vision = 4;
			S.AttackInterval = 1.f;
			S.P1Move = 3;
			S.SummonCostMagic = 3;
			S.SummonRange = 2;

			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Saber_Dash")), TEXT("疾风步"),
					TEXT("P1 主动：立即移动到 3 格内一个可见格；不占本回合移动力；目标不可为毁灭/预告毁灭/精英格；本回合新召唤的该从者不能使用。"),
					EHexPhase::P1, false, 2, 3, EHexSkillTarget::Cell, true, false);
				Sk.Effects.Add(MakeEffect(EHexEffectType::MoveSelfToVisibleCell, 3));
				S.Skills.Add(Sk);
			}
			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Saber_Strike")), TEXT("白银斩击"),
					TEXT("P2 主动：2 格内一个可见敌方单位，造成当前攻击力×1.5 的伤害（基础 32×1.5=48）。"),
					EHexPhase::P2, false, 3, 2, EHexSkillTarget::EnemyUnit, true, true);
				Sk.Effects.Add(MakeEffect(EHexEffectType::DamageSingle, 0, 0, 0, 1.5f));
				S.Skills.Add(Sk);
			}
			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Saber_ManaBurst")), TEXT("魔力放出"),
					TEXT("被动（P3）：每个三阶段第一次受到伤害时该次伤害 −30%。"),
					EHexPhase::P3, true, 0, 0, EHexSkillTarget::Self, false, false);
				Sk.Effects.Add(MakeEffect(EHexEffectType::PassiveFirstHitDamageReduction, 0, 0, 0, 0.30f));
				S.Skills.Add(Sk);
			}

			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Saber_Kills")), TEXT("百战之剑"),
					TEXT("本从者累计击败 6 个敌方弈子（常规/从者，不含御主、精英、无主）；奖励：最大生命 +60、攻击 +8，白银斩击系数 1.5→2.0。"),
					EHexQuestTracker::KillsByServant, 6);
				Q.Rewards.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 60.f));
				Q.Rewards.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 8.f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::DamageCoefSet, FName(TEXT("Skill_Saber_Strike")), 2.0f));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}
			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Saber_Escort")), TEXT("护主之盾"),
					TEXT("累计 6 个回合结束时，己方御主位于本从者 2 格内且本从者为实体态；奖励：最大生命 +40，守护光环（三阶段御主在 2 格内受伤 −20%）。"),
					EHexQuestTracker::EscortRounds, 6);
				Q.Rewards.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 40.f));
				Q.Rewards.Add(MakeEffect(EHexEffectType::GrantMasterAuraDamageReduction, 2, 0, 0, 0.20f));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}
			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Saber_S2Damage")), TEXT("断魔之刃"),
					TEXT("用白银斩击累计造成 120 点实际伤害；奖励：攻击 +6，白银斩击射程 +1、冷却 −1、对从者伤害 +25%。"),
					EHexQuestTracker::S2Damage, 120);
				Q.Rewards.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 6.f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::RangeAdd, FName(TEXT("Skill_Saber_Strike")), 0.f, 1));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::CooldownAdd, FName(TEXT("Skill_Saber_Strike")), 0.f, -1));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::VsServantDamagePercentAdd, FName(TEXT("Skill_Saber_Strike")), 0.25f));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}

			Out.Add(S);
		}

		// ============================================================ Lancer
		{
			FHexServantDef S;
			S.Id = FName(TEXT("Servant_Lancer"));
			S.Name = TEXT("赤枪·库兰");
			S.Desc = TEXT("枪兵：高机动中距；P1 加速、P2 主副目标、P3 首击爆发。");
			S.ServantClass = EHexServantClass::Lancer;
			S.InitialLoyalty = 75;
			S.HP = 190.f;
			S.ATK = 28.f;
			S.RangeCells = 2;
			S.MoveSpeed = 1.0f;
			S.Vision = 4;
			S.AttackInterval = 1.f;
			S.P1Move = 3;
			S.SummonCostMagic = 3;
			S.SummonRange = 2;

			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Lancer_Sprint")), TEXT("疾驰"),
					TEXT("P1 主动：本回合自身 P1 移动力 +3（可与区域/其它移动力加成叠加）。"),
					EHexPhase::P1, false, 2, 0, EHexSkillTarget::Self, false, false);
				Sk.Effects.Add(MakeEffect(EHexEffectType::AddP1MoveThisRound, 3));
				S.Skills.Add(Sk);
			}
			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Lancer_Pierce")), TEXT("贯穿之枪"),
					TEXT("P2 主动：3 格内一个可见敌方单位为主目标，受当前攻击力×1.5（基础 42）；主目标 1 格内优先一名副目标受当前攻击力×0.6（基础 17）。副目标优先级：从者>常规>御主>精英，同级 HP 低者优先。"),
					EHexPhase::P2, false, 3, 3, EHexSkillTarget::EnemyUnit, true, true);
				Sk.Effects.Add(MakeEffect(EHexEffectType::DamagePrimaryPlusSplash, 1, 1, 0, 1.5f, 0.6f));
				S.Skills.Add(Sk);
			}
			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Lancer_Shadow")), TEXT("疾影"),
					TEXT("被动（P3）：每个三阶段第一次攻击的伤害 ×1.5。"),
					EHexPhase::P3, true, 0, 0, EHexSkillTarget::Self, false, false);
				Sk.Effects.Add(MakeEffect(EHexEffectType::PassiveFirstAttackMultiplier, 0, 0, 0, 1.5f));
				S.Skills.Add(Sk);
			}

			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Lancer_Move")), TEXT("一骑千里"),
					TEXT("本从者累计 P1 格子移动 24 格（含疾驰提供的移动、技能位移；被强制位移不计）；奖励：移速 +0.2、P1 移动力 +1、视野 +1。"),
					EHexQuestTracker::MovedCells, 24);
				Q.Rewards.Add(MakeStatEffect(EHexStat::MoveSpeedFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 0.2f));
				Q.Rewards.Add(MakeStatEffect(EHexStat::P1MoveFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 1.f));
				Q.Rewards.Add(MakeStatEffect(EHexStat::VisionFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 1.f));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}
			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Lancer_Hits")), TEXT("连突"),
					TEXT("用贯穿之枪累计命中 6 个敌方单位（主目标与溅射各计 1）；奖励：攻击 +8，贯穿之枪冷却 −1、射程 +1。"),
					EHexQuestTracker::S2Hits, 6);
				Q.Rewards.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 8.f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::CooldownAdd, FName(TEXT("Skill_Lancer_Pierce")), 0.f, -1));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::RangeAdd, FName(TEXT("Skill_Lancer_Pierce")), 0.f, 1));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}
			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Lancer_MultiHit")), TEXT("破阵"),
					TEXT("贯穿之枪单次命中 ≥2 个敌方单位累计 2 次；奖励：攻击 +4，主目标系数 1.5→1.75、溅射 0.6→0.9、溅射目标数 +1。"),
					EHexQuestTracker::S2MultiHitCasts, 2);
				Q.Rewards.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 4.f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::DamageCoefSet, FName(TEXT("Skill_Lancer_Pierce")), 1.75f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::SplashCoefSet, FName(TEXT("Skill_Lancer_Pierce")), 0.9f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::SplashCountAdd, FName(TEXT("Skill_Lancer_Pierce")), 0.f, 1));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}

			Out.Add(S);
		}

		// ============================================================ Caster
		{
			FHexServantDef S;
			S.Id = FName(TEXT("Servant_Caster"));
			S.Name = TEXT("星读·薇尔");
			S.Desc = TEXT("魔术师：远程/侦查/护盾；初始忠诚最高、最耐夺。");
			S.ServantClass = EHexServantClass::Caster;
			S.InitialLoyalty = 80;
			S.HP = 160.f;
			S.ATK = 24.f;
			S.RangeCells = 3;
			S.MoveSpeed = 0.8f;
			S.Vision = 5;
			S.AttackInterval = 1.f;
			S.P1Move = 3;
			S.SummonCostMagic = 3;
			S.SummonRange = 2;

			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Caster_StarChart")), TEXT("星图"),
					TEXT("P1 主动：指定 6 格内一格（不要求该格当前可见），该格及 1 环（至多 7 格）对己方可见直到回合结束；其中若有未知名暗棋御主则己方知悉。"),
					EHexPhase::P1, false, 3, 6, EHexSkillTarget::Cell, false, false);
				Sk.Effects.Add(MakeEffect(EHexEffectType::RevealArea, 1, 1));
				S.Skills.Add(Sk);
			}
			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Caster_Starfall")), TEXT("星辰坠落"),
					TEXT("P2 主动：3 格内至多 2 个可见敌方单位各受当前攻击力×0.9（基础 24×0.9=21.6）；非御主且在三阶段存活的目标本回合 P3 攻击 −15%。"),
					EHexPhase::P2, false, 3, 3, EHexSkillTarget::EnemyUnits, true, true);
				Sk.Effects.Add(MakeEffect(EHexEffectType::DamageMultipleAtk, 2, 0, 0, 0.9f, 0.15f));
				S.Skills.Add(Sk);
			}
			{
				FHexSkillDef Sk = MakeSkill(FName(TEXT("Skill_Caster_StarWall")), TEXT("星之壁"),
					TEXT("被动（P3）：三阶段开始时，若己方御主在 3 格内，御主获得 8 护盾直到回合结束。"),
					EHexPhase::P3, true, 0, 3, EHexSkillTarget::Self, false, false);
				Sk.Effects.Add(MakeEffect(EHexEffectType::PassiveShieldMasterAtP3, 3, 8));
				S.Skills.Add(Sk);
			}

			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Caster_Resources")), TEXT("拾遗"),
					TEXT("己方（所属御主一方）累计触发 5 个资源格（普通/高级均计）；奖励：最大生命 +40、视野 +1，星图冷却 −1。"),
					EHexQuestTracker::ResourcesTriggeredByOwner, 5);
				Q.Rewards.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 40.f));
				Q.Rewards.Add(MakeStatEffect(EHexStat::VisionFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 1.f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::CooldownAdd, FName(TEXT("Skill_Caster_StarChart")), 0.f, -1));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}
			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Caster_Events")), TEXT("博识"),
					TEXT("己方累计触发 6 个事件格；奖励：最大生命 +30，星之壁护盾 8→20、范围 3→5 格。"),
					EHexQuestTracker::EventsTriggeredByOwner, 6);
				Q.Rewards.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 30.f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::ShieldAmountSet, FName(TEXT("Skill_Caster_StarWall")), 0.f, 20));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::ShieldRangeSet, FName(TEXT("Skill_Caster_StarWall")), 0.f, 5));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}
			{
				FHexQuestDef Q = MakeQuest(FName(TEXT("Quest_Caster_Skills")), TEXT("研习"),
					TEXT("本从者累计使用主动技能（星图/星辰坠落）10 次；奖励：攻击 +6，星图与星辰坠落冷却各 −1。"),
					EHexQuestTracker::SkillsUsed, 10);
				Q.Rewards.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::ThisServant, 6.f));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::CooldownAdd, FName(TEXT("Skill_Caster_StarChart")), 0.f, -1));
				Q.Rewards.Add(MakeSkillModEffect(EHexSkillMod::CooldownAdd, FName(TEXT("Skill_Caster_Starfall")), 0.f, -1));
				AddQuestCommonRewards(Q.Rewards);
				S.Quests.Add(Q);
			}

			Out.Add(S);
		}

		return Out;
	}

	// ------------------------------------------------------------------ units

	TArray<FHexUnitDef> BuildUnits()
	{
		TArray<FHexUnitDef> Out;

		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_Lamp"));
			U.Name = TEXT("巷灯灵");
			U.Desc = TEXT("巷口的灯灵；低费、弱但阵亡还能补贴魔力。");
			U.CostTier = 1;
			U.Price = 2;
			U.HP = 45.f;
			U.ATK = 7.f;
			U.RangeCells = 1;
			U.MoveSpeed = 0.8f;
			U.Vision = 2;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("微光");
			U.TraitDesc = TEXT("阵亡时，己方御主获得 1 魔力。");
			U.Trait = MakeEffect(EHexEffectType::DeathGrantMagic, 1);
			Out.Add(U);
		}
		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_Talisman"));
			U.Name = TEXT("咒符兵");
			U.Desc = TEXT("贴在墙上的护符兵；便宜、远程、死亡时小爆炸。");
			U.CostTier = 1;
			U.Price = 2;
			U.HP = 40.f;
			U.ATK = 8.f;
			U.RangeCells = 2;
			U.MoveSpeed = 0.8f;
			U.Vision = 2;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("符爆");
			U.TraitDesc = TEXT("阵亡时，对 1 格内最近的敌方单位造成 6 伤害。");
			U.Trait = MakeEffect(EHexEffectType::DeathExplodeNearest, 6, 1);
			Out.Add(U);
		}
		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_Clerk"));
			U.Name = TEXT("便利店员");
			U.Desc = TEXT("夜班店员；一条命硬。");
			U.CostTier = 2;
			U.Price = 4;
			U.HP = 80.f;
			U.ATK = 10.f;
			U.RangeCells = 1;
			U.MoveSpeed = 0.8f;
			U.Vision = 3;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("夜班");
			U.TraitDesc = TEXT("每局第一次受到致命伤害时，以 1 HP 存活。");
			U.Trait = MakeEffect(EHexEffectType::SurviveLethalOncePerGame);
			Out.Add(U);
		}
		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_Graffiti"));
			U.Name = TEXT("涂鸦灵");
			U.Desc = TEXT("会呼吸的涂鸦；命中后越打越疼。");
			U.CostTier = 2;
			U.Price = 4;
			U.HP = 65.f;
			U.ATK = 12.f;
			U.RangeCells = 2;
			U.MoveSpeed = 0.9f;
			U.Vision = 3;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("漆印");
			U.TraitDesc = TEXT("攻击命中后，使目标本回合受到的伤害 +8%，最多 3 层（同目标所有涂鸦灵共享上限，回合结束清空）。");
			U.Trait = MakeEffect(EHexEffectType::OnHitIncreaseDamageTaken, 3, 0, 0, 0.08f);
			Out.Add(U);
		}
		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_Gate"));
			U.Name = TEXT("闸机灵");
			U.Desc = TEXT("地铁闸机里的灵；在枢纽内更凶。");
			U.CostTier = 3;
			U.Price = 6;
			U.HP = 110.f;
			U.ATK = 15.f;
			U.RangeCells = 1;
			U.MoveSpeed = 0.8f;
			U.Vision = 3;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("闸门");
			U.TraitDesc = TEXT("位于地铁枢纽区域时，射程 +1、移速 +20%（P1 按当前格；P3 按原位所在区域）。");
			U.Trait = MakeEffect(EHexEffectType::RegionConditionalRangeSpeed, 1, 0, 0, 0.20f, 0.f, 0.f, FName(TEXT("Region_Subway")));
			Out.Add(U);
		}
		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_StreetLight"));
			U.Name = TEXT("路灯神使");
			U.Desc = TEXT("路灯里的神使；越远越亮。");
			U.CostTier = 3;
			U.Price = 6;
			U.HP = 95.f;
			U.ATK = 18.f;
			U.RangeCells = 3;
			U.MoveSpeed = 0.7f;
			U.Vision = 4;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("远光");
			U.TraitDesc = TEXT("对 3 格及更远的敌人造成伤害 +20%。");
			U.Trait = MakeEffect(EHexEffectType::FarDamageBonus, 3, 0, 0, 0.20f);
			Out.Add(U);
		}
		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_Crystal"));
			U.Name = TEXT("结晶兽");
			U.Desc = TEXT("从冰柜旁长出来的结晶兽；击杀回血。");
			U.CostTier = 4;
			U.Price = 8;
			U.HP = 170.f;
			U.ATK = 26.f;
			U.RangeCells = 1;
			U.MoveSpeed = 0.8f;
			U.Vision = 3;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("结晶");
			U.TraitDesc = TEXT("每次击杀敌人后，回复 15% 最大生命。");
			U.Trait = MakeEffect(EHexEffectType::HealOnKillPercent, 0, 0, 0, 0.15f);
			Out.Add(U);
		}
		{
			FHexUnitDef U;
			U.Id = FName(TEXT("Unit_Faceless"));
			U.Name = TEXT("都市传说·无面");
			U.Desc = TEXT("都市传说本身；三阶段第一次致命伤会被它笑纳。");
			U.CostTier = 5;
			U.Price = 10;
			U.HP = 200.f;
			U.ATK = 34.f;
			U.RangeCells = 2;
			U.MoveSpeed = 0.9f;
			U.Vision = 4;
			U.AttackInterval = 1.f;
			U.P1Move = 2;
			U.TraitName = TEXT("传说");
			U.TraitDesc = TEXT("每个三阶段第一次受到致命伤害时，免疫该次伤害并回复 20% 最大生命（每回合一次）。");
			U.Trait = MakeEffect(EHexEffectType::LethalImmuneOncePerP3, 0, 0, 0, 0.20f);
			Out.Add(U);
		}

		return Out;
	}

	// ------------------------------------------------------------------ shop items

	TArray<FHexShopItemDef> BuildShopItems()
	{
		TArray<FHexShopItemDef> Out;

		// -------- 强化 --------
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_StreetLamp"));
			I.Name = TEXT("熄灭的街灯");
			I.Desc = TEXT("御主视野 +1；回合结束时若本回合御主未移动，利息额外 +1（不占封顶）。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 1;
			I.Price = 2;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::VisionFlat, EHexStatMode::AddFlat, EHexStatScope::Master, 1.f));
			I.Effects.Add(MakeStatEffect(EHexStat::InterestBonusFlat, EHexStatMode::AddFlat, EHexStatScope::Master, 1.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_HexCorridor"));
			I.Name = TEXT("六角回廊");
			I.Desc = TEXT("部署范围 3→4 格；本回合新部署的常规弈子可移动 1 格（从者召唤仍不可移动）。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 2;
			I.Price = 4;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::DeployRangeAdd, EHexStatMode::AddFlat, EHexStatScope::Master, 1.f));
			I.Effects.Add(MakeStatEffect(EHexStat::NewDeployMoveBudget, EHexStatMode::AddFlat, EHexStatScope::Master, 1.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_IronWall"));
			I.Name = TEXT("铁壁");
			I.Desc = TEXT("己方所有常规弈子最大生命 +15%（当前与之后；当前 HP 同幅增加并夹到新上限）。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 2;
			I.Price = 4;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::MaxHPPercent, EHexStatMode::AddPercent, EHexStatScope::OwnRegularUnits, 0.15f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_Zeal"));
			I.Name = TEXT("狂热");
			I.Desc = TEXT("己方所有非御主单位（从者+常规弈子）攻击力 +12%。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 3;
			I.Price = 6;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::AttackPercent, EHexStatMode::AddPercent, EHexStatScope::OwnNonMasterUnits, 0.12f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_ManaReflux"));
			I.Name = TEXT("魔力回流");
			I.Desc = TEXT("利息封顶 5→7。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 3;
			I.Price = 6;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::InterestCapAdd, EHexStatMode::AddFlat, EHexStatScope::Master, 2.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_RelicResonance"));
			I.Name = TEXT("圣遗物共鸣");
			I.Desc = TEXT("己方从者所有技能冷却 −1（最低 1；对之后的使用生效，已在冷却中的数值不变）。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 4;
			I.Price = 8;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::ServantSkillCooldownReduction, EHexStatMode::AddFlat, EHexStatScope::OwnServants, 1.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_GrailScholar"));
			I.Name = TEXT("圣杯学者");
			I.Desc = TEXT("获得的经验 +20%；完成专属任务时额外 +3 经验。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 4;
			I.Price = 8;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::ExperienceGainPercent, EHexStatMode::AddPercent, EHexStatScope::Master, 0.20f));
			I.Effects.Add(MakeStatEffect(EHexStat::QuestBonusExpFlat, EHexStatMode::AddFlat, EHexStatScope::Master, 3.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Aug_HoundNose"));
			I.Name = TEXT("猎犬之鼻");
			I.Desc = TEXT("己方所有单位视野 +1；侦查半径 1→2 格。");
			I.Category = EHexShopCategory::Augment;
			I.Tier = 5;
			I.Price = 10;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::VisionFlat, EHexStatMode::AddFlat, EHexStatScope::OwnAllUnits, 1.f));
			I.Effects.Add(MakeStatEffect(EHexStat::DetectionRadiusAdd, EHexStatMode::AddFlat, EHexStatScope::Master, 1.f));
			Out.Add(I);
		}

		// -------- 武装 --------
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Arm_ExorcistBlade"));
			I.Name = TEXT("退魔之刃");
			I.Desc = TEXT("攻击 +3；对从者伤害 +15%。");
			I.Category = EHexShopCategory::Armament;
			I.Tier = 1;
			I.Price = 2;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 3.f));
			I.Effects.Add(MakeStatEffect(EHexStat::DamageVsServantPercent, EHexStatMode::AddPercent, EHexStatScope::EquippedUnit, 0.15f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Arm_NightCloak"));
			I.Name = TEXT("夜行披风");
			I.Desc = TEXT("最大生命 +15；视野 +1。");
			I.Category = EHexShopCategory::Armament;
			I.Tier = 1;
			I.Price = 2;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 15.f));
			I.Effects.Add(MakeStatEffect(EHexStat::VisionFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 1.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Arm_WatchShield"));
			I.Name = TEXT("守夜之盾");
			I.Desc = TEXT("最大生命 +30；受到伤害 −10%。");
			I.Category = EHexShopCategory::Armament;
			I.Tier = 2;
			I.Price = 4;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 30.f));
			I.Effects.Add(MakeStatEffect(EHexStat::DamageReductionPercent, EHexStatMode::AddPercent, EHexStatScope::EquippedUnit, 0.10f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Arm_SwiftBoots"));
			I.Name = TEXT("迅捷之靴");
			I.Desc = TEXT("移速 +0.2；该弈子 P1 移动力 +1。");
			I.Category = EHexShopCategory::Armament;
			I.Tier = 2;
			I.Price = 4;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::MoveSpeedFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 0.2f));
			I.Effects.Add(MakeStatEffect(EHexStat::P1MoveFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 1.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Arm_ManaConduit"));
			I.Name = TEXT("魔力导管");
			I.Desc = TEXT("最大生命 +20；该弈子每次击败敌人（含御主/精英怪），己方御主获得 1 魔力。");
			I.Category = EHexShopCategory::Armament;
			I.Tier = 3;
			I.Price = 6;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 20.f));
			I.Effects.Add(MakeEffect(EHexEffectType::OnKillGainMagic, 1));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Arm_GrailShard"));
			I.Name = TEXT("圣杯碎片");
			I.Desc = TEXT("攻击 +6；最大生命 +40；视野 +1。");
			I.Category = EHexShopCategory::Armament;
			I.Tier = 4;
			I.Price = 8;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 6.f));
			I.Effects.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 40.f));
			I.Effects.Add(MakeStatEffect(EHexStat::VisionFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 1.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Arm_KingRegalia"));
			I.Name = TEXT("王之武具");
			I.Desc = TEXT("攻击 +10；最大生命 +60；受到伤害 −10%。");
			I.Category = EHexShopCategory::Armament;
			I.Tier = 5;
			I.Price = 10;
			I.UsePhase = EHexPhase::P1;
			I.Effects.Add(MakeStatEffect(EHexStat::AttackFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 10.f));
			I.Effects.Add(MakeStatEffect(EHexStat::MaxHPFlat, EHexStatMode::AddFlat, EHexStatScope::EquippedUnit, 60.f));
			I.Effects.Add(MakeStatEffect(EHexStat::DamageReductionPercent, EHexStatMode::AddPercent, EHexStatScope::EquippedUnit, 0.10f));
			Out.Add(I);
		}

		// -------- 特殊魔法 --------
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Spell_Flare"));
			I.Name = TEXT("照明弹");
			I.Desc = TEXT("P1：8 格内一格及 1 环（至多 7 格）对己方可见直到回合结束；若其中有未知名敌方御主则己方知悉。目标格不要求当前可见。");
			I.Category = EHexShopCategory::Spell;
			I.Tier = 1;
			I.Price = 2;
			I.UsePhase = EHexPhase::P1;
			I.RangeCells = 8;
			I.Target = EHexSkillTarget::Cell;
			I.bRequiresVision = false;
			I.Effects.Add(MakeEffect(EHexEffectType::RevealArea, 1, 1));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Spell_Blink"));
			I.Name = TEXT("缩地成寸");
			I.Desc = TEXT("P1：己方御主立即移动到 4 格内一个可见格；计为本回合已移动（失去利息判定）；落点不可为毁灭/预告毁灭/精英格；落在资源/事件格触发。");
			I.Category = EHexShopCategory::Spell;
			I.Tier = 2;
			I.Price = 4;
			I.UsePhase = EHexPhase::P1;
			I.RangeCells = 4;
			I.Target = EHexSkillTarget::Cell;
			I.bRequiresVision = true;
			I.Effects.Add(MakeEffect(EHexEffectType::MoveMasterToVisibleCell, 4));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Spell_MassShield"));
			I.Name = TEXT("群体护盾");
			I.Desc = TEXT("P2：己方所有存活单位（御主、实体从者、常规弈子）获得 15 护盾直到回合结束。");
			I.Category = EHexShopCategory::Spell;
			I.Tier = 2;
			I.Price = 4;
			I.UsePhase = EHexPhase::P2;
			I.Effects.Add(MakeEffect(EHexEffectType::GrantShieldAllOwnUnits, 15));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Spell_SunderSpirit"));
			I.Name = TEXT("破灵符");
			I.Desc = TEXT("P2：5 格内一个可见灵体化从者立即永久死亡（被效果指定击杀，不进入恢复）；施法者 +2 经验。");
			I.Category = EHexShopCategory::Spell;
			I.Tier = 3;
			I.Price = 6;
			I.UsePhase = EHexPhase::P2;
			I.RangeCells = 5;
			I.Target = EHexSkillTarget::EnemyUnit;
			I.bRequiresVision = true;
			I.Effects.Add(MakeEffect(EHexEffectType::KillSpiritServant));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Spell_LifeDrain"));
			I.Name = TEXT("生命汲取");
			I.Desc = TEXT("P2：3 格内一个可见敌方单位受到 20 伤害；己方御主回复等量 HP（不超过 100）。");
			I.Category = EHexShopCategory::Spell;
			I.Tier = 3;
			I.Price = 6;
			I.UsePhase = EHexPhase::P2;
			I.RangeCells = 3;
			I.Target = EHexSkillTarget::EnemyUnit;
			I.bRequiresVision = true;
			I.Effects.Add(MakeEffect(EHexEffectType::DamageSingleHealMaster, 0, 0, 0, 20.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Spell_Starfire"));
			I.Name = TEXT("星火");
			I.Desc = TEXT("P2：5 格内至多 3 个可见敌方单位各造成 20 伤害。");
			I.Category = EHexShopCategory::Spell;
			I.Tier = 4;
			I.Price = 8;
			I.UsePhase = EHexPhase::P2;
			I.RangeCells = 5;
			I.Target = EHexSkillTarget::EnemyUnits;
			I.bRequiresVision = true;
			I.Effects.Add(MakeEffect(EHexEffectType::DamageMultipleFlat, 3, 0, 0, 20.f));
			Out.Add(I);
		}
		{
			FHexShopItemDef I;
			I.Id = FName(TEXT("Spell_Judgment"));
			I.Name = TEXT("圣裁之光");
			I.Desc = TEXT("P2：6 格内至多 3 个可见敌方单位各造成 30 伤害。");
			I.Category = EHexShopCategory::Spell;
			I.Tier = 5;
			I.Price = 10;
			I.UsePhase = EHexPhase::P2;
			I.RangeCells = 6;
			I.Target = EHexSkillTarget::EnemyUnits;
			I.bRequiresVision = true;
			I.Effects.Add(MakeEffect(EHexEffectType::DamageMultipleFlat, 3, 0, 0, 30.f));
			Out.Add(I);
		}

		return Out;
	}

	// ------------------------------------------------------------------ events

	TArray<FHexEventDef> BuildEvents()
	{
		TArray<FHexEventDef> Out;

		// ---------------- E1 深夜自动贩卖机（机遇）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_Vending"));
			E.Name = TEXT("深夜自动贩卖机");
			E.Desc = TEXT("便利店旁的自动贩卖机自己亮了起来。");
			E.Type = EHexContentEventType::Opportunity;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_Vending_1")), TEXT("拾取退币口的硬币"), TEXT("+2 魔力。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 2));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_Vending_2")), TEXT("投入 2 魔力"), TEXT("支付 2 魔力，获得 6 魔力（净 +4）。"), false);
				O.Costs.Add(MakeEffect(EHexEffectType::SpendMagic, 2));
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 6));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_Vending_3")), TEXT("用令咒强行打开"), TEXT("消耗 1 令咒，将 1 个随机 2 费常规弈子放入备战栏（需空位）。"), false);
				O.Costs.Add(MakeEffect(EHexEffectType::SpendCommandSpell, 1));
				O.Costs.Add(MakeEffect(EHexEffectType::RequireBenchSlot));
				O.Effects.Add(MakeEffect(EHexEffectType::GainRandomUnitToBench, 2));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		// ---------------- E2 末班地铁的失物招领（机遇）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_LostAndFound"));
			E.Name = TEXT("末班地铁的失物招领");
			E.Desc = TEXT("失物招领架上摆着一些被魔法浸过的东西。");
			E.Type = EHexContentEventType::Opportunity;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_LostAndFound_1")), TEXT("领取无人认领的零钱"), TEXT("+3 魔力。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 3));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_LostAndFound_2")), TEXT("领取一件失物"), TEXT("获得 1 个随机 1 阶武装（退魔之刃/夜行披风）放入备战栏（需空位）。"), false);
				O.Costs.Add(MakeEffect(EHexEffectType::RequireBenchSlot));
				O.Effects.Add(MakeEffect(EHexEffectType::GainRandomArmamentToBench, 1));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_LostAndFound_3")), TEXT("登记失主信息"), TEXT("魅力 +4。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::GainCharm, 4));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		// ---------------- E3 魔力结晶雨（机遇）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_CrystalRain"));
			E.Name = TEXT("魔力结晶雨");
			E.Desc = TEXT("冰柜旁的结晶正一滴滴落在地上。");
			E.Type = EHexContentEventType::Opportunity;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_CrystalRain_1")), TEXT("收集散落的结晶"), TEXT("+4 魔力。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 4));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_CrystalRain_2")), TEXT("用身体吸收"), TEXT("失去 8 HP（至少留 1）；+8 魔力、+2 经验。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseHP, 8));
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 8));
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 2));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_CrystalRain_3")), TEXT("向从者献上结晶"), TEXT("支付 3 魔力；若有实体从者其忠诚 +6，否则魅力 +4。"), false);
				O.Costs.Add(MakeEffect(EHexEffectType::SpendMagic, 3));
				O.Effects.Add(MakeEffect(EHexEffectType::GainLoyaltyOrCharm, 6, 4));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		// ---------------- E4 骤然熄灭的街灯（灾厄）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_StreetLightOut"));
			E.Name = TEXT("骤然熄灭的街灯");
			E.Desc = TEXT("整条街的路灯同时黑了，暗处有什么在呼吸。");
			E.Type = EHexContentEventType::Calamity;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_StreetLightOut_1")), TEXT("绕路"), TEXT("本回合御主剩余移动力 −1（最低 0）。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseRemainingMove, 1));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_StreetLightOut_2")), TEXT("摸黑穿过"), TEXT("失去 10 HP（至少留 1）。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseHP, 10));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_StreetLightOut_3")), TEXT("以令咒点亮"), TEXT("消耗 1 令咒，+2 经验。"), false);
				O.Costs.Add(MakeEffect(EHexEffectType::SpendCommandSpell, 1));
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 2));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		// ---------------- E5 魔力暴走（灾厄）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_ManaRampage"));
			E.Name = TEXT("魔力暴走");
			E.Desc = TEXT("脚下的魔力管线突然反冲。");
			E.Type = EHexContentEventType::Calamity;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_ManaRampage_1")), TEXT("以身体承受冲击"), TEXT("失去 6 HP（至少留 1）。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseHP, 6));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_ManaRampage_2")), TEXT("强行压制"), TEXT("失去至多 4 魔力（不足则全部失去）。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseMagicUpTo, 4));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_ManaRampage_3")), TEXT("把暴走引向从者"), TEXT("若有实体从者：该从者失去 20 生命（可因此进入灵体化）；否则御主失去 12 HP（至少留 1）。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::DamageOwnedServantOrMaster, 20, 12));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		// ---------------- E6 都市传说的低语（灾厄）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_UrbanLegendWhisper"));
			E.Name = TEXT("都市传说的低语");
			E.Desc = TEXT("墙上的涂鸦里传出一段很轻的邀请。");
			E.Type = EHexContentEventType::Calamity;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_UrbanLegendWhisper_1")), TEXT("快步走开"), TEXT("失去 3 HP（至少留 1）。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseHP, 3));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_UrbanLegendWhisper_2")), TEXT("驻足倾听"), TEXT("失去 8 HP（至少留 1）；魅力 +5。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseHP, 8));
				O.Effects.Add(MakeEffect(EHexEffectType::GainCharm, 5));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_UrbanLegendWhisper_3")), TEXT("献祭"), TEXT("永久杀死己方 1 名从者（实体/灵体皆可）；+12 魔力、+4 经验、魅力 +4。"), false);
				O.Costs.Add(MakeEffect(EHexEffectType::SacrificeOwnedServant, 1));
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 12));
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 4));
				O.Effects.Add(MakeEffect(EHexEffectType::GainCharm, 4));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		// ---------------- E7 旧书摊的残页（神秘）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_OldBookPages"));
			E.Name = TEXT("旧书摊的残页");
			E.Desc = TEXT("旧书摊的残页上画着看不懂的召唤阵。");
			E.Type = EHexContentEventType::Mystery;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_OldBookPages_1")), TEXT("就地读一页"), TEXT("+2 经验。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 2));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_OldBookPages_2")), TEXT("买下残页"), TEXT("支付 3 魔力，+3 经验，并将 1 个随机 1 阶特殊魔法（照明弹）放入备战栏（需空位）。"), false);
				O.Costs.Add(MakeEffect(EHexEffectType::SpendMagic, 3));
				O.Costs.Add(MakeEffect(EHexEffectType::RequireBenchSlot));
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 3));
				O.Effects.Add(MakeEffect(EHexEffectType::GainRandomSpellToBench, 1));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_OldBookPages_3")), TEXT("与残页共鸣"), TEXT("失去 6 HP（至少留 1）；+5 魔力、+1 经验。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseHP, 6));
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 5));
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 1));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		// ---------------- E8 圣遗物的残片（神秘）
		{
			FHexEventDef E;
			E.Id = FName(TEXT("Event_RelicFragment"));
			E.Name = TEXT("圣遗物的残片");
			E.Desc = TEXT("路边的发光碎片看着像圣遗物的一部分。");
			E.Type = EHexContentEventType::Mystery;
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_RelicFragment_1")), TEXT("鉴定残片"), TEXT("+3 魔力、+1 经验。"), true);
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 3));
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 1));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_RelicFragment_2")), TEXT("卖给收藏家"), TEXT("+5 魔力。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::GainMagic, 5));
				E.Options.Add(O);
			}
			{
				FHexEventOptionDef O = MakeOption(FName(TEXT("Event_RelicFragment_3")), TEXT("吸收残片"), TEXT("失去 6 HP（至少留 1）；+2 经验、魅力 +3。"), false);
				O.Effects.Add(MakeEffect(EHexEffectType::LoseHP, 6));
				O.Effects.Add(MakeEffect(EHexEffectType::GainExp, 2));
				O.Effects.Add(MakeEffect(EHexEffectType::GainCharm, 3));
				E.Options.Add(O);
			}
			Out.Add(E);
		}

		return Out;
	}

	// ------------------------------------------------------------------ regions

	TArray<FHexRegionDef> BuildRegions()
	{
		TArray<FHexRegionDef> Out;

		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_Downtown"));
			R.Name = TEXT("市中心");
			R.BonusDesc = TEXT("己方所有单位在市中心内时，P1 移动力 +1。");
			R.CellCount = 160;
			R.PoolMagic = 10;
			R.HeightPct[0] = 60; R.HeightPct[1] = 30; R.HeightPct[2] = 10;
			R.InitialResourceCells = 8;
			R.InitialEventCells = 6;
			R.DestroyQuota = 64;
			R.Bonus = EHexRegionBonus::UnitMovePlus;
			R.BonusValue1 = 1;
			Out.Add(R);
		}
		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_Commercial"));
			R.Name = TEXT("商业街");
			R.BonusDesc = TEXT("御主在商业街内时，商店刷新费用 −1（最低 1）。");
			R.CellCount = 140;
			R.PoolMagic = 9;
			R.HeightPct[0] = 80; R.HeightPct[1] = 20; R.HeightPct[2] = 0;
			R.InitialResourceCells = 8;
			R.InitialEventCells = 6;
			R.DestroyQuota = 56;
			R.Bonus = EHexRegionBonus::RefreshDiscount;
			R.BonusValue1 = 1;
			R.BonusValue2 = 1;
			Out.Add(R);
		}
		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_Campus"));
			R.Name = TEXT("校园");
			R.BonusDesc = TEXT("御主在校园内时，获得的经验 +25%。");
			R.CellCount = 140;
			R.PoolMagic = 7;
			R.HeightPct[0] = 80; R.HeightPct[1] = 20; R.HeightPct[2] = 0;
			R.InitialResourceCells = 8;
			R.InitialEventCells = 6;
			R.DestroyQuota = 56;
			R.Bonus = EHexRegionBonus::ExpGainPercent;
			R.BonusValue1 = 25;
			Out.Add(R);
		}
		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_Park"));
			R.Name = TEXT("中央公园");
			R.BonusDesc = TEXT("区域内己方单位视野 +1；御主在此区域结束回合 +4 HP。");
			R.CellCount = 130;
			R.PoolMagic = 7;
			R.HeightPct[0] = 50; R.HeightPct[1] = 40; R.HeightPct[2] = 10;
			R.InitialResourceCells = 8;
			R.InitialEventCells = 6;
			R.DestroyQuota = 52;
			R.Bonus = EHexRegionBonus::VisionPlusMasterHeal;
			R.BonusValue1 = 1;
			R.BonusValue2 = 4;
			Out.Add(R);
		}
		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_Harbor"));
			R.Name = TEXT("港区");
			R.BonusDesc = TEXT("生成时资源格 +50%；己方单位触发港区内的资源格时额外 +2 魔力。");
			R.CellCount = 130;
			R.PoolMagic = 11;
			R.HeightPct[0] = 90; R.HeightPct[1] = 10; R.HeightPct[2] = 0;
			R.InitialResourceCells = 12;
			R.InitialEventCells = 6;
			R.DestroyQuota = 52;
			R.Bonus = EHexRegionBonus::ResourceGenAndExtraMagic;
			R.BonusValue1 = 50;
			R.BonusValue2 = 2;
			Out.Add(R);
		}
		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_OldTown"));
			R.Name = TEXT("旧城区");
			R.BonusDesc = TEXT("生成时事件格 +50%；御主在旧城区触发事件可花 2 魔力重掷为同类型另一个事件一次。");
			R.CellCount = 140;
			R.PoolMagic = 8;
			R.HeightPct[0] = 70; R.HeightPct[1] = 25; R.HeightPct[2] = 5;
			R.InitialResourceCells = 8;
			R.InitialEventCells = 9;
			R.DestroyQuota = 56;
			R.Bonus = EHexRegionBonus::EventGenAndReroll;
			R.BonusValue1 = 50;
			R.BonusValue2 = 2;
			Out.Add(R);
		}
		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_Subway"));
			R.Name = TEXT("地铁枢纽");
			R.BonusDesc = TEXT("御主在枢纽内时 P1 移动力 +1；每回合 1 次换乘：2 魔力瞬移到本区域任一当前可见、未毁灭、未预告毁灭、无精英怪的格。");
			R.CellCount = 130;
			R.PoolMagic = 10;
			R.HeightPct[0] = 100; R.HeightPct[1] = 0; R.HeightPct[2] = 0;
			R.InitialResourceCells = 8;
			R.InitialEventCells = 6;
			R.DestroyQuota = 52;
			R.Bonus = EHexRegionBonus::MasterMovePlusAndTeleport;
			R.BonusValue1 = 1;
			R.BonusValue2 = 2;
			Out.Add(R);
		}
		{
			FHexRegionDef R;
			R.Id = FName(TEXT("Region_Grail"));
			R.Name = TEXT("圣杯区");
			R.BonusDesc = TEXT("区域内己方单位视野 +1；御主在此区域结束回合 +3 HP。永不毁灭。");
			R.CellCount = 30;
			R.PoolMagic = 6;
			R.HeightPct[0] = 0; R.HeightPct[1] = 100; R.HeightPct[2] = 0;
			R.InitialResourceCells = 4;
			R.InitialEventCells = 2;
			R.DestroyQuota = 0;
			R.Bonus = EHexRegionBonus::GrailVisionPlusMasterHeal;
			R.BonusValue1 = 1;
			R.BonusValue2 = 3;
			Out.Add(R);
		}

		return Out;
	}

	// ------------------------------------------------------------------ airdrops

	void AddAirdrop(TArray<FHexAirdropDef>& Out, int32 Round, int32 EliteNormal, int32 EliteStrong,
		int32 NewResource, int32 NewHighResource, int32 NewEvent)
	{
		FHexAirdropDef A;
		A.Round = Round;
		A.EliteNormal = EliteNormal;
		A.EliteStrong = EliteStrong;
		A.NewResourceCells = NewResource;
		A.NewHighResourceCells = NewHighResource;
		A.NewEventCells = NewEvent;
		Out.Add(A);
	}

	TArray<FHexAirdropDef> BuildAirdrops()
	{
		TArray<FHexAirdropDef> Out;
		AddAirdrop(Out, 2, 0, 0, 6, 0, 2);
		AddAirdrop(Out, 3, 1, 0, 0, 0, 1);
		AddAirdrop(Out, 5, 0, 0, 0, 2, 1);
		AddAirdrop(Out, 7, 0, 0, 8, 0, 2);
		AddAirdrop(Out, 9, 2, 0, 0, 0, 1);
		AddAirdrop(Out, 11, 0, 0, 0, 3, 1);
		AddAirdrop(Out, 13, 2, 0, 0, 0, 2);
		AddAirdrop(Out, 15, 0, 0, 0, 3, 1);
		AddAirdrop(Out, 17, 0, 0, 10, 0, 2);
		AddAirdrop(Out, 19, 0, 0, 0, 4, 1);
		AddAirdrop(Out, 21, 1, 2, 0, 0, 2);
		AddAirdrop(Out, 23, 0, 0, 12, 0, 2);
		AddAirdrop(Out, 25, 0, 0, 0, 4, 1);
		AddAirdrop(Out, 27, 0, 4, 0, 0, 2);
		AddAirdrop(Out, 29, 0, 0, 0, 5, 1);
		return Out;
	}

	TArray<FHexEliteDef> BuildElites()
	{
		TArray<FHexEliteDef> Out;

		{
			FHexEliteDef E;
			E.Id = FName(TEXT("Elite_NightWatch"));
			E.Name = TEXT("夜巡");
			E.Desc = TEXT("空投普通精英；原地攻击视野内最近的玩家单位。");
			E.Kind = EHexEliteKind::Normal;
			E.HP = 90.f;
			E.ATK = 12.f;
			E.RangeCells = 2;
			E.Vision = 2;
			E.MoveSpeed = 0.f;
			E.AttackInterval = 1.f;
			E.RewardMagic = 4;
			E.RewardExp = 2;
			Out.Add(E);
		}
		{
			FHexEliteDef E;
			E.Id = FName(TEXT("Elite_CrystalColossus"));
			E.Name = TEXT("结晶巨像");
			E.Desc = TEXT("空投强化精英；更硬、视野更远。");
			E.Kind = EHexEliteKind::Strong;
			E.HP = 160.f;
			E.ATK = 18.f;
			E.RangeCells = 2;
			E.Vision = 3;
			E.MoveSpeed = 0.f;
			E.AttackInterval = 1.f;
			E.RewardMagic = 6;
			E.RewardExp = 3;
			Out.Add(E);
		}

		return Out;
	}

	// ------------------------------------------------------------------ master levels

	void AddMasterLevel(TArray<FHexMasterLevelDef>& Out, int32 Level, int32 CumulativeExp, int32 ExpToNext, int32 DeployCap)
	{
		FHexMasterLevelDef L;
		L.Level = Level;
		L.CumulativeExp = CumulativeExp;
		L.ExpToNext = ExpToNext;
		L.DeployCap = DeployCap;
		Out.Add(L);
	}

	TArray<FHexMasterLevelDef> BuildMasterLevels()
	{
		TArray<FHexMasterLevelDef> Out;
		AddMasterLevel(Out, 1, 0, 6, 3);
		AddMasterLevel(Out, 2, 6, 8, 4);
		AddMasterLevel(Out, 3, 14, 10, 4);
		AddMasterLevel(Out, 4, 24, 12, 5);
		AddMasterLevel(Out, 5, 36, 14, 5);
		AddMasterLevel(Out, 6, 50, 16, 6);
		AddMasterLevel(Out, 7, 66, 18, 7);
		AddMasterLevel(Out, 8, 84, 20, 8);
		AddMasterLevel(Out, 9, 104, 0, 9);
		return Out;
	}

	// ------------------------------------------------------------------ shop probabilities

	FHexShopProbRow MakeProbRow(int32 Level, int32 UnitChance, int32 AugChance, int32 ArmChance, int32 SpellChance,
		int32 Tier1, int32 Tier2, int32 Tier3, int32 Tier4, int32 Tier5)
	{
		FHexShopProbRow R;
		R.Level = Level;
		R.CategoryChance[0] = UnitChance;
		R.CategoryChance[1] = AugChance;
		R.CategoryChance[2] = ArmChance;
		R.CategoryChance[3] = SpellChance;
		R.TierChance[0] = Tier1;
		R.TierChance[1] = Tier2;
		R.TierChance[2] = Tier3;
		R.TierChance[3] = Tier4;
		R.TierChance[4] = Tier5;
		return R;
	}

	TArray<FHexShopProbRow> BuildShopProbRows()
	{
		TArray<FHexShopProbRow> Out;
		Out.Add(MakeProbRow(1, 85, 5, 5, 5, 100, 0, 0, 0, 0));
		Out.Add(MakeProbRow(2, 80, 6, 7, 7, 80, 20, 0, 0, 0));
		Out.Add(MakeProbRow(3, 75, 8, 8, 9, 65, 30, 5, 0, 0));
		Out.Add(MakeProbRow(4, 70, 9, 10, 11, 55, 30, 13, 2, 0));
		Out.Add(MakeProbRow(5, 65, 11, 11, 13, 45, 30, 18, 6, 1));
		Out.Add(MakeProbRow(6, 60, 13, 12, 15, 35, 30, 22, 10, 3));
		Out.Add(MakeProbRow(7, 55, 15, 13, 17, 28, 28, 24, 14, 6));
		Out.Add(MakeProbRow(8, 50, 17, 15, 18, 22, 25, 25, 18, 10));
		Out.Add(MakeProbRow(9, 45, 19, 16, 20, 15, 22, 26, 22, 15));
		return Out;
	}

	// ------------------------------------------------------------------ destruction cadence

	void AddDestructionRound(TArray<FHexDestructionRoundDef>& Out, int32 Round,
		int32 City, int32 Shopping, int32 Campus, int32 Park, int32 Harbor, int32 OldTown, int32 Metro)
	{
		FHexDestructionRoundDef R;
		R.Round = Round;
		R.CellsByRegion[0] = City;
		R.CellsByRegion[1] = Shopping;
		R.CellsByRegion[2] = Campus;
		R.CellsByRegion[3] = Park;
		R.CellsByRegion[4] = Harbor;
		R.CellsByRegion[5] = OldTown;
		R.CellsByRegion[6] = Metro;
		R.CellsByRegion[7] = 0; // 圣杯区永不毁灭
		R.TotalCells = City + Shopping + Campus + Park + Harbor + OldTown + Metro;
		Out.Add(R);
	}

	TArray<FHexDestructionRoundDef> BuildDestructionRounds()
	{
		// 20:40 修订：R1-R3 无毁灭（不建条目）；R4-R14 为逐区逐回合表；R15+ 无条目。
		// 区域顺序：市中心、商业街、校园、中央公园、港区、旧城区、地铁枢纽。
		// 合计：144/126/126/117/117/126/117 → 873；R14 末各非圣杯区恰好剩 10%。
		TArray<FHexDestructionRoundDef> Out;
		AddDestructionRound(Out, 4, 13, 11, 11, 10, 10, 11, 10);
		AddDestructionRound(Out, 5, 13, 11, 11, 10, 10, 11, 10);
		AddDestructionRound(Out, 6, 13, 11, 11, 10, 10, 11, 10);
		AddDestructionRound(Out, 7, 13, 11, 11, 10, 10, 11, 10);
		AddDestructionRound(Out, 8, 13, 11, 11, 11, 11, 11, 11);
		AddDestructionRound(Out, 9, 13, 11, 11, 11, 11, 11, 11);
		AddDestructionRound(Out, 10, 13, 12, 12, 11, 11, 12, 11);
		AddDestructionRound(Out, 11, 13, 12, 12, 11, 11, 12, 11);
		AddDestructionRound(Out, 12, 13, 12, 12, 11, 11, 12, 11);
		AddDestructionRound(Out, 13, 13, 12, 12, 11, 11, 12, 11);
		AddDestructionRound(Out, 14, 14, 12, 12, 11, 11, 12, 11);
		return Out;
	}

} // namespace HexContentInternal

namespace HexContent
{
	// ------------------------------------------------------------------ servants

	const TArray<FHexServantDef>& GetAllServants()
	{
		static const TArray<FHexServantDef> Data = HexContentInternal::BuildServants();
		return Data;
	}

	const FHexServantDef* FindServant(FName Id)
	{
		for (const FHexServantDef& D : GetAllServants())
		{
			if (D.Id == Id)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ units

	const TArray<FHexUnitDef>& GetAllUnits()
	{
		static const TArray<FHexUnitDef> Data = HexContentInternal::BuildUnits();
		return Data;
	}

	const FHexUnitDef* FindUnit(FName Id)
	{
		for (const FHexUnitDef& D : GetAllUnits())
		{
			if (D.Id == Id)
			{
				return &D;
			}
		}
		return nullptr;
	}

	const TArray<FHexUnitDef>& GetUnitsByCost(int32 CostTier)
	{
		static TArray<FHexUnitDef> ByCost[6];
		static bool bBuilt = false;
		if (!bBuilt)
		{
			for (const FHexUnitDef& U : GetAllUnits())
			{
				if (U.CostTier >= 1 && U.CostTier <= 5)
				{
					ByCost[U.CostTier].Add(U);
				}
			}
			bBuilt = true;
		}
		static const TArray<FHexUnitDef> Empty;
		if (CostTier < 1 || CostTier > 5)
		{
			return Empty;
		}
		return ByCost[CostTier];
	}

	// ------------------------------------------------------------------ shop items

	const TArray<FHexShopItemDef>& GetAllShopItems()
	{
		static const TArray<FHexShopItemDef> Data = HexContentInternal::BuildShopItems();
		return Data;
	}

	const TArray<FHexShopItemDef>& GetShopPool()
	{
		return GetAllShopItems();
	}

	const FHexShopItemDef* FindShopItem(FName Id)
	{
		for (const FHexShopItemDef& D : GetAllShopItems())
		{
			if (D.Id == Id)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ events

	const TArray<FHexEventDef>& GetAllEvents()
	{
		static const TArray<FHexEventDef> Data = HexContentInternal::BuildEvents();
		return Data;
	}

	const FHexEventDef* FindEvent(FName Id)
	{
		for (const FHexEventDef& D : GetAllEvents())
		{
			if (D.Id == Id)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ regions

	const TArray<FHexRegionDef>& GetAllRegions()
	{
		static const TArray<FHexRegionDef> Data = HexContentInternal::BuildRegions();
		return Data;
	}

	const FHexRegionDef* FindRegion(FName Id)
	{
		for (const FHexRegionDef& D : GetAllRegions())
		{
			if (D.Id == Id)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ airdrops

	const TArray<FHexAirdropDef>& GetAllAirdrops()
	{
		static const TArray<FHexAirdropDef> Data = HexContentInternal::BuildAirdrops();
		return Data;
	}

	const FHexAirdropDef* FindAirdrop(int32 Round)
	{
		for (const FHexAirdropDef& D : GetAllAirdrops())
		{
			if (D.Round == Round)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ elites

	const TArray<FHexEliteDef>& GetAllElites()
	{
		static const TArray<FHexEliteDef> Data = HexContentInternal::BuildElites();
		return Data;
	}

	const FHexEliteDef* FindElite(FName Id)
	{
		for (const FHexEliteDef& D : GetAllElites())
		{
			if (D.Id == Id)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ master levels

	const TArray<FHexMasterLevelDef>& GetAllMasterLevels()
	{
		static const TArray<FHexMasterLevelDef> Data = HexContentInternal::BuildMasterLevels();
		return Data;
	}

	const FHexMasterLevelDef* FindMasterLevel(int32 Level)
	{
		for (const FHexMasterLevelDef& D : GetAllMasterLevels())
		{
			if (D.Level == Level)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ shop probabilities

	const TArray<FHexShopProbRow>& GetAllShopProbRows()
	{
		static const TArray<FHexShopProbRow> Data = HexContentInternal::BuildShopProbRows();
		return Data;
	}

	const FHexShopProbRow* FindShopProbRow(int32 Level)
	{
		for (const FHexShopProbRow& D : GetAllShopProbRows())
		{
			if (D.Level == Level)
			{
				return &D;
			}
		}
		return nullptr;
	}

	// ------------------------------------------------------------------ destruction cadence

	const TArray<FHexDestructionRoundDef>& GetAllDestructionRounds()
	{
		static const TArray<FHexDestructionRoundDef> Data = HexContentInternal::BuildDestructionRounds();
		return Data;
	}

	const FHexDestructionRoundDef* FindDestructionRound(int32 Round)
	{
		for (const FHexDestructionRoundDef& D : GetAllDestructionRounds())
		{
			if (D.Round == Round)
			{
				return &D;
			}
		}
		return nullptr;
	}
}
