using UnrealBuildTool;

public class HurlingGame : ModuleRules
{
	public HurlingGame(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore", "DeveloperSettings", "Niagara" });
		PrivateDependencyModuleNames.AddRange(new[] { "PhysicsCore", "Json", "RHI", "RenderCore", "Slate", "SlateCore", "UMG" });
	}
}
