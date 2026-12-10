using UnrealBuildTool;

public class HurlingGame : ModuleRules
{
	public HurlingGame(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicIncludePaths.Add(ModuleDirectory);
		PublicDependencyModuleNames.AddRange(new[]
		{
			"Core", "CoreUObject", "Engine", "InputCore", "DeveloperSettings", "Niagara", "CinematicCamera",
			"PoseSearch", "Chooser", "BlendStack", "AnimGraphRuntime", "AnimationWarpingRuntime",
			"MotionWarping", "ControlRig", "IKRig", "AnimationLocomotionLibraryRuntime",
			"MotionTrajectory", "AnimationBudgetAllocator"
		});
		PrivateDependencyModuleNames.AddRange(new[] { "PhysicsCore", "Json", "RHI", "RenderCore", "Slate", "SlateCore", "UMG" });

		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new[]
			{
				"UnrealEd", "Kismet", "BlueprintGraph", "AnimGraph",
				"PoseSearchEditor", "AnimationWarpingEditor", "BlendStackEditor", "ChooserEditor",
				"IKRigDeveloper"
			});
		}
	}
}
