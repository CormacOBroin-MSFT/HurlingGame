#include "HurlProDirector.h"

#include "Engine/World.h"
#include "HurlBeAProTuning.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPlayer.h"
#include "HurlingPlayerState.h"
#include "HurlingPracticeController.h"
#include "HurlingSliotar.h"

namespace
{
	using namespace HurlingPractice;
	using namespace HurlingMatch;
}

FHurlProState& UHurlProDirector::MutableLedger() const
{
	const APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	AHurlingPlayerState* Human = Controller ? Controller->GetPlayerState<AHurlingPlayerState>() : nullptr;
	return Human ? Human->Pro : ScratchPro;
}

const FHurlProState& UHurlProDirector::Ledger() const
{
	return MutableLedger();
}

AHurlingPlayer* UHurlProDirector::GetProHurler() const
{
	if (!IsBeAPro() || MatchState->HomeTeam.Num() != TeamSize)
	{
		return nullptr;
	}
	return MatchState->HomeTeam[FMath::Clamp(MatchState->MatchOptions.ProShirt, 1, TeamSize) - 1].Get();
}

void UHurlProDirector::ResetState()
{
	ProLedger().Call = {};
	ProLedger().Indicator = {};
	ProLedger().Stats = {};
	ProRoleTarget = FVector::ZeroVector;
	bProRoleTargetValid = false;
	ProObservedCarrier.Reset();
	bProPassPending = false;
}

bool UHurlProDirector::CallForPass(AHurlingPlayer& Caller)
{
	if (!IsProHurler(Caller) || IsPlayStopped() || Caller.HasSliotar())
	{
		return false;
	}
	const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - ProLedger().Call.PressedAt < static_cast<double>(Pro.CallCooldownSec))
	{
		return false;
	}
	ProLedger().Call = {};
	ProLedger().Call.Caller = &Caller;
	ProLedger().Call.PressedAt = Now;
	ProLedger().Call.bActive = true;
	++ProLedger().Stats.CallsMade;
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		Audio->PlayCallForPass(Caller.GetActorLocation(), Pro.CallShoutVolume, Pro.CallShoutPitch);
	}
	Caller.ShowCue(TEXT("Calling for the sliotar."));
	UE_LOG(LogHurlingGame, Log, TEXT("[BeAPro] #%d calls for the sliotar at %.2f s"), Caller.GetShirtNumber(), Now);
	return true;
}

bool UHurlProDirector::IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const
{
	if (!ProLedger().Call.bActive || ProLedger().Call.Caller.Get() != &Candidate || &Passer == &Candidate || Passer.IsHome() != Candidate.IsHome())
	{
		return false;
	}
	const double Hearing = static_cast<double>(UHurlBeAProTuning::GetDefault().CallHearingRadiusCm);
	return FVector::DistSquared2D(Passer.GetActorLocation(), Candidate.GetActorLocation()) <= FMath::Square(Hearing);
}

void UHurlProDirector::NoteProCallDecision(const AHurlingPlayer& Carrier, const AHurlingPlayer* PassedTo)
{
	// Once he has picked the caller, later decision ticks during his wind-up (when he cannot swing again) change nothing.
	if (!ProLedger().Call.bActive || !ProLedger().Call.bAwaitingAnswer || ProLedger().Call.bPassChosen || ProLedger().Call.Listener.Get() != &Carrier)
	{
		return;
	}
	if (PassedTo && PassedTo == ProLedger().Call.Caller.Get())
	{
		// He picked the caller: the call holds through his wind-up and is answered on the release.
		ProLedger().Call.bPassChosen = true;
		return;
	}
	// He weighed the caller and played on (carried, soloed, shot or passed elsewhere): the call is spent.
	ProLedger().Call.bActive = false;
	ProLedger().Call.bAwaitingAnswer = false;
	UE_LOG(LogHurlingGame, Log, TEXT("[BeAPro] #%d weighs the call and plays on (%.2f s after the press)"),
		Carrier.GetShirtNumber(), GetWorld()->GetTimeSeconds() - ProLedger().Call.PressedAt);
}

float UHurlProDirector::GetProRating() const
{
	return UHurlBeAProTuning::GetDefault().ComputeRating(ProLedger().Stats);
}

void UHurlProDirector::RecordProTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Opponent, EHurlTackleOutcome Outcome)
{
	const AHurlingPlayer* Pro = GetProHurler();
	if (!Pro)
	{
		return;
	}
	if (&Initiator == Pro)
	{
		++ProLedger().Stats.TacklesAttempted;
		ProLedger().Stats.TacklesWon += Outcome == EHurlTackleOutcome::Won ? 1 : 0;
	}
	else if (&Opponent == Pro && Outcome == EHurlTackleOutcome::Won)
	{
		++ProLedger().Stats.Dispossessed;
	}
}

void UHurlProDirector::TickControl(AHurlingPracticeController& Controller)
{
	if (!IsBeAPro())
	{
		ProLedger().Call = {};
		ProLedger().Indicator = {};
		return;
	}
	AHurlingPlayer* Pro = GetProHurler();
	if (!Pro || !Sliotar)
	{
		return;
	}
	// Nothing switches the human off his hurler in Be a Pro (restarts, possession, LB, R3, the switch button).
	if (!Controller.IsSimulationSpectator() && Controller.GetPawn() != Pro)
	{
		Controller.SelectHurler(*Pro, true);
	}
	const UHurlBeAProTuning& Tuning = UHurlBeAProTuning::GetDefault();
	const double Now = GetWorld()->GetTimeSeconds();
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	if (ProLedger().Call.bActive)
	{
		AHurlingPlayer* Caller = ProLedger().Call.Caller.Get();
		const double Age = Now - ProLedger().Call.PressedAt;
		// Unheard it lapses with the scan memory; heard, it waits for the listener's pass decision (NoteProCallDecision).
		const bool bLapsed = Age > static_cast<double>(ProLedger().Call.Listener.IsValid() ? Tuning.CallHeardMaxSec : Tuning.CallWindowSec);
		if (!Caller || bLapsed || Caller->HasSliotar() || IsPlayStopped())
		{
			ProLedger().Call.bActive = false;
		}
		else if (!ProLedger().Call.Listener.IsValid() && Carrier && Carrier != Caller && Carrier->IsHome() == Caller->IsHome()
			&& !Carrier->IsPlayerControlled() && IsHearingProCall(*Carrier, *Caller))
		{
			// The carrier hears it: like a fresh shoulder scan, he has the caller in mind and looks round at him.
			ProLedger().Call.Listener = Carrier;
			ProLedger().Call.HeardAt = Now;
			ProLedger().Call.bAwaitingAnswer = true;
			Carrier->HearCall(*Caller, Now, Tuning.CallHeadTurnSec, Tuning.CallLookHeightCm);
		}
	}
	if (ProLedger().Call.bAwaitingAnswer)
	{
		const AHurlingPlayer* Listener = ProLedger().Call.Listener.Get();
		if (!Listener)
		{
			ProLedger().Call.bAwaitingAnswer = false;
		}
		else if (Carrier != Listener)
		{
			// Still on his stick: deciding. Gone: answered only if it was struck to the caller; either way the call is over.
			ProLedger().Call.bAwaitingAnswer = false;
			ProLedger().Call.bActive = false;
			if (!Carrier && Sliotar->GetLauncher() == Listener && Sliotar->GetState() == ESliotarState::Pass
				&& Sliotar->GetReceiver() == ProLedger().Call.Caller.Get())
			{
				ProLedger().Call.bAnswered = true;
				ProLedger().Call.AnsweredAt = Now;
				++ProLedger().Stats.CallsAnswered;
				ProLedger().Stats.LastCallResponseSec = static_cast<float>(Now - ProLedger().Call.PressedAt);
				UE_LOG(LogHurlingGame, Log, TEXT("[BeAPro] #%d answers the call: pass released %.2f s after the press (heard after %.2f s)"),
					Listener->GetShirtNumber(), ProLedger().Stats.LastCallResponseSec, ProLedger().Call.HeardAt - ProLedger().Call.PressedAt);
			}
		}
	}
	if (IsPlayStopped() || GetReadySetPiece() != ERestart::None)
	{
		ProLedger().Indicator.bVisible = false;
	}
}

void UHurlProDirector::TickPlay(float DeltaSeconds)
{
	AHurlingPlayer* Pro = GetProHurler();
	if (!Pro || !Sliotar)
	{
		return;
	}
	const UHurlBeAProTuning& Tuning = UHurlBeAProTuning::GetDefault();
	ProLedger().Stats.PlayedSec += DeltaSeconds;
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const AHurlingPlayer* Previous = ProObservedCarrier.Get();
	if (Carrier != Previous)
	{
		if (Previous == Pro && !Carrier && Sliotar->GetLauncher() == Pro)
		{
			if (Sliotar->GetState() == ESliotarState::Pass)
			{
				++ProLedger().Stats.PassesAttempted;
				bProPassPending = true;
			}
			else if (Sliotar->GetState() == ESliotarState::Shot)
			{
				++ProLedger().Stats.Shots;
			}
		}
		if (Carrier)
		{
			if (bProPassPending && Carrier != Pro)
			{
				++(Carrier->IsHome() == Pro->IsHome() ? ProLedger().Stats.PassesCompleted : ProLedger().Stats.PassesLost);
			}
			bProPassPending = false;
			ProLedger().Stats.Touches += Carrier == Pro ? 1 : 0;
		}
		ProObservedCarrier = Carrier;
	}

	const FVector ProAt = Pro->GetActorLocation();
	const FVector Ball = Sliotar->GetActorLocation();
	const bool bOffBall = Carrier != Pro;
	ProLedger().Indicator.bValid = bProRoleTargetValid;
	ProLedger().Indicator.Target = ProRoleTarget;
	ProLedger().Indicator.DistanceCm = bProRoleTargetValid ? FVector::Dist2D(ProAt, ProRoleTarget) : 0.0;
	const double BallGap = FVector::Dist2D(ProAt, Ball);
	if (bOffBall)
	{
		ProLedger().Stats.OffBallSec += DeltaSeconds;
		const bool bInPlay = BallGap <= static_cast<double>(Tuning.InPlayRadiusCm);
		const bool bInRole = bProRoleTargetValid && ProLedger().Indicator.DistanceCm <= static_cast<double>(Tuning.InPositionRadiusCm);
		ProLedger().Stats.InPositionSec += bInPlay || bInRole ? DeltaSeconds : 0.f;
	}
	if (!bOffBall || !bProRoleTargetValid || BallGap <= static_cast<double>(Tuning.IndicatorBallSuppressCm))
	{
		ProLedger().Indicator.bVisible = false;
	}
	else if (ProLedger().Indicator.DistanceCm >= static_cast<double>(Tuning.IndicatorShowDistanceCm))
	{
		ProLedger().Indicator.bVisible = true;
	}
	else if (ProLedger().Indicator.DistanceCm <= static_cast<double>(Tuning.IndicatorHideDistanceCm))
	{
		ProLedger().Indicator.bVisible = false;
	}
}
void UHurlProDirector::NoteStoppageWithPassInFlight()
{
	if (bProPassPending)
	{
		// A pass still in the air when play stops did not find a teammate.
		++ProLedger().Stats.PassesLost;
		bProPassPending = false;
	}
}
