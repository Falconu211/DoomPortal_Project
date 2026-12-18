using UnrealBuildTool;

public class DoomPortal_Project : ModuleRules
{
	public DoomPortal_Project(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"PhysicsCore",
			"Chaos",
			"EnhancedInput"
		});

		PublicIncludePaths.AddRange(new string[] {
			"DoomPortal_Project",
			"DoomPortal_Project/Portal"
		});
	}
}
