#pragma once

#include "CoreMinimal.h"
#include "HexCombatTypes.h"

/**
 * 三阶段自动战斗结算入口。
 *
 * 纯函数式：输入单位快照与玩家指令，返回结果；不访问世界、不修改输入。
 * 同输入 + 同设置 + 同种子（RandomSeed）得到逐字节一致的事件与统计。
 *
 * 规则摘要：
 *  - 时间上限内纯自动；到点全部停止，不拼死活。
 *  - 除御主外、且未灵体化的单位会主动索敌：视野内选目标，满足射程就攻击，
 *    否则按移动速度沿直线靠近到射程边缘。
 *  - 目标优先级：玩家二阶段指定的优先阵营 > 棋子类型（从者先打从者、非从者先打非从者）
 *    > 距离近 > UnitId 小。
 *  - 低打高：每差一层视野 -1 格、射程 ×0.9；看不见的敌人不能选为目标。
 *  - 御主不自动普攻/移动，只在战斗开始时按 MasterActions 各施放一次。
 *  - 存活、灵体化的单位结算后回到 StartPosition；常规单位/御主 HP 归零即 Dead，
 *    从者 HP 归零转入 SpiritForm（永久死亡则由灵体化状态下的再死触发）。
 */
namespace HexCombat
{
	/** 完整输入。 */
	FHexCombatResult ExecuteBattle(const FHexCombatInput& Input);

	/** 便捷重载：显式给出单位、指令、设置与种子。 */
	FHexCombatResult ExecuteBattle(
		const TArray<FHexCombatUnit>& Units,
		const TArray<FHexCombatSideCommand>& Commands,
		const FHexCombatSettings& Settings,
		int32 RandomSeed);

	/** 便捷重载：无玩家指令（全部纯自动）时使用默认设置或传入设置。 */
	FHexCombatResult ExecuteBattle(
		const TArray<FHexCombatUnit>& Units,
		const FHexCombatSettings& Settings,
		int32 RandomSeed);
}
