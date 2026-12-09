using UnrealBuildTool;

public class HurlingGameEditor : ModuleRules
{
	public HurlingGameEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[]
		{
			"Core", "CoreUObject", "Engine", "HurlingGame",
			"AnimGraph", "AnimGraphRuntime", "BlueprintGraph"
		});
		PrivateDependencyModuleNames.AddRange(new[] { "UnrealEd" });
	}
}
