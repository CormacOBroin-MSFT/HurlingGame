using UnrealBuildTool;

public class HurlingGame : ModuleRules
{
	public HurlingGame(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[]
		{
			"Core", "CoreUObject", "Engine", "InputCore", "DeveloperSettings", "Niagara",
			"PoseSearch", "Chooser", "AnimGraphRuntime", "AnimationWarpingRuntime",
			"MotionWarping", "ControlRig", "IKRig", "AnimationLocomotionLibraryRuntime", "MotionTrajectory"
		});
		PrivateDependencyModuleNames.AddRange(new[] { "PhysicsCore", "Json", "RHI", "RenderCore", "Slate", "SlateCore", "UMG" });
	}
}
