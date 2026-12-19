#include "HurlModeService.h"

#include "HurlDrillDirector.h"
#include "HurlMatchDirector.h"
#include "HurlPlayResolver.h"
#include "HurlProDirector.h"
#include "HurlTeamBrain.h"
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
	HomeBrain = Mode.HomeBrain;
	AwayBrain = Mode.AwayBrain;
}

UHurlTeamBrain* UHurlModeService::GetTeamBrain(bool bHome) const
{
	return bHome ? HomeBrain.Get() : AwayBrain.Get();
}

UWorld* UHurlModeService::GetWorld() const
{
	return IsTemplate() ? nullptr : GetMode().GetWorld();
}

bool UHurlModeService::IsSetup() const { return GetMode().IsSetup(); }
bool UHurlModeService::IsContactDrill() const { return GetMode().IsContactDrill(); }
bool UHurlModeService::IsFirstTouchDrill() const { return GetMode().IsFirstTouchDrill(); }
bool UHurlModeService::IsMatch() const { return GetMode().IsMatch(); }
bool UHurlModeService::IsBeAPro() const { return GetMode().IsBeAPro(); }
bool UHurlModeService::IsPlayStopped() const { return GetMode().IsPlayStopped(); }
double UHurlModeService::AttackEnd(bool bHome) const { return GetMode().AttackEnd(bHome); }
const TArray<TObjectPtr<AHurlingPlayer>>& UHurlModeService::GetMatchTeam(bool bHome) const { return GetMode().GetMatchTeam(bHome); }
const HurlingMatch::FScore& UHurlModeService::GetMatchScore(bool bHome) const { return GetMode().GetMatchScore(bHome); }
HurlingMatch::ERestart UHurlModeService::GetReadySetPiece() const { return GetMode().GetReadySetPiece(); }
bool UHurlModeService::IsSetPieceTaker(const AHurlingPlayer& Player) const { return GetMode().IsSetPieceTaker(Player); }
bool UHurlModeService::CanPlayPuckOut(const AHurlingPlayer& Player, const FVector& At) const { return GetMode().CanPlayPuckOut(Player, At); }
AHurlingPlayer* UHurlModeService::GetCaptain() const { return GetMode().Captain; }
FRandomStream& UHurlModeService::AIRng() const { return GetMode().MatchAIRng; }
float UHurlModeService::GetStrikeSkillFactor() const { return GetMode().GetStrikeSkillFactor(); }
void UHurlModeService::NotifyPlayer(const TCHAR* Cue) const { GetMode().NotifyPlayer(Cue); }

AHurlingPlayer* UHurlModeService::SpawnHurler(const FTransform& Transform, EHurlerRole InRole, int32 ShirtNumber) const
{
	return GetMode().SpawnHurler(Transform, InRole, ShirtNumber);
}

FVector UHurlModeService::GetBallWindAcceleration() const { return GetMode().GetBallWindAcceleration(); }
USoundBase* UHurlModeService::GetWhistleSound() const { return GetMode().WhistleSound; }
void UHurlModeService::DestroyOtherPlayers() const { GetMode().DestroyOtherPlayers(); }
int32 UHurlModeService::MatchSeed() const { return GetMode().MatchSeedValue; }
void UHurlModeService::SetMatchSeed(int32 Seed) const { GetMode().MatchSeedValue = Seed; }

void UHurlModeService::BeginMatchCarry(AHurlingPlayer* Carrier, EHurlPossessionStart Start) const
{
	MatchDirector->BeginMatchCarry(Carrier, Start);
}

void UHurlModeService::AwardMatchFoul(const AHurlingPlayer& Offender, const FVector& At, const TCHAR* Reason, bool bAggressive) const
{
	MatchDirector->AwardMatchFoul(Offender, At, Reason, bAggressive);
}

bool UHurlModeService::IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const
{
	return ProDirector->IsHearingProCall(Passer, Candidate);
}

void UHurlModeService::RecordProTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Opponent, EHurlTackleOutcome Outcome) const
{
	ProDirector->RecordProTackle(Initiator, Opponent, Outcome);
}

FHurlProState& UHurlModeService::ProLedger() const { return ProDirector->MutableLedger(); }
AHurlingPlayer* UHurlModeService::GetProHurler() const { return ProDirector->GetProHurler(); }
bool UHurlModeService::IsProHurler(const AHurlingPlayer& Player) const { return GetMode().IsProHurler(Player); }

bool UHurlModeService::IsPlannedRunActive(const AHurlingPlayer& Runner) const { return PlayResolver->IsPlannedRunActive(Runner); }
void UHurlModeService::TickPlannedRun(AHurlingPlayer& Runner, float DeltaSeconds) const { PlayResolver->TickPlannedRun(Runner, DeltaSeconds); }
const FVector& UHurlModeService::GetPassRunTarget() const { return PlayResolver->GetPassRunTarget(); }
void UHurlModeService::ResetForRep() const { PlayResolver->ResetForRep(); }
