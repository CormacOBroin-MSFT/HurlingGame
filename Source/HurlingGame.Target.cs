using UnrealBuildTool;

public class HurlingGameTarget : TargetRules
{
	public HurlingGameTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V6;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_7;
		ExtraModuleNames.Add("HurlingGame");
	}
}
