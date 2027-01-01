using UnrealBuildTool;
using System.Collections.Generic;

public class HexBrawlEditorTarget : TargetRules
{
	public HexBrawlEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V6;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_7;
		ExtraModuleNames.Add("HexBrawl");
	}
}
