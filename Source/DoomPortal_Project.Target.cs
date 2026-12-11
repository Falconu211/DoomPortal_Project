using UnrealBuildTool;
using System.Collections.Generic;

public class DoomPortal_ProjectTarget : TargetRules
{
	public DoomPortal_ProjectTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("DoomPortal_Project");
	}
}
