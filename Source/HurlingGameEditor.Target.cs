using UnrealBuildTool;

public class HurlingGameEditorTarget : TargetRules
{
	public HurlingGameEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V6;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_7;
		ExtraModuleNames.Add("HurlingGame");
	}
}
