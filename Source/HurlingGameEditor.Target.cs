using UnrealBuildTool;

public class HurlingGameEditorTarget : TargetRules
{
	public HurlingGameEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("HurlingGame");
		ExtraModuleNames.Add("HurlingGameEditor");
	}
}
