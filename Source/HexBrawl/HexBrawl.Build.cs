using UnrealBuildTool;

public class HexBrawl : ModuleRules
{
	public HexBrawl(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// 模块根目录加入 include 路径，子目录里的文件可以 #include "HexGrid.h" 等公共头
		PublicIncludePaths.Add(ModuleDirectory);

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "InputCore", "ProceduralMeshComponent" });
	}
}
