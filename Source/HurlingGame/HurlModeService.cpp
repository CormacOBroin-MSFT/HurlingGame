#include "HurlModeService.h"

#include "HurlDrillDirector.h"
#include "HurlMatchDirector.h"
#include "HurlPlayResolver.h"
#include "HurlProDirector.h"
#include "HurlingGameState.h"

void UHurlModeService::Bind(AHurlingGameState& InState)
{
	AHurlingPracticeMode& Mode = GetMode();
	MatchState = &InState;
	Sliotar = Mode.Sliotar;
	Pitch = Mode.Pitch;
	DrillDirector = Mode.DrillDirector;
	MatchDirector = Mode.MatchDirector;
	ProDirector = Mode.ProDirector;
	PlayResolver = Mode.PlayResolver;
}

UWorld* UHurlModeService::GetWorld() const
{
	return IsTemplate() ? nullptr : GetMode().GetWorld();
}

bool UHurlModeService::IsSetup() const { return GetMode().IsSetup(); }
bool UHurlModeService::IsContactDrill() const { return GetMode().IsContactDrill(); }
bool UHurlModeService::IsFirstTouchDrill() const { return GetMode().IsFirstTouchDrill(); }
bool UHurlModeService::IsMatch() const { return GetMode().IsMatch(); }
AHurlingPlayer* UHurlModeService::GetCaptain() const { return GetMode().Captain; }
FRandomStream& UHurlModeService::AIRng() const { return GetMode().MatchAIRng; }
float UHurlModeService::GetStrikeSkillFactor() const { return GetMode().GetStrikeSkillFactor(); }
void UHurlModeService::NotifyPlayer(const TCHAR* Cue) const { GetMode().NotifyPlayer(Cue); }

AHurlingPlayer* UHurlModeService::SpawnHurler(const FTransform& Transform, EHurlerRole InRole, int32 ShirtNumber) const
{
	return GetMode().SpawnHurler(Transform, InRole, ShirtNumber);
}

bool UHurlModeService::IsPlannedRunActive(const AHurlingPlayer& Runner) const { return GetMode().IsPlannedRunActive(Runner); }
void UHurlModeService::TickPlannedRun(AHurlingPlayer& Runner, float DeltaSeconds) const { GetMode().TickPlannedRun(Runner, DeltaSeconds); }
const FVector& UHurlModeService::GetPassRunTarget() const { return GetMode().PassRunTarget; }
void UHurlModeService::ResetForRep() const { GetMode().ResetForRep(); }
