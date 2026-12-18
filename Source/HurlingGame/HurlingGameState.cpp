#include "HurlingGameState.h"

#include "Engine/World.h"
#include "HurlMatchRules.h"
#include "HurlingPlayer.h"
#include "HurlingSliotar.h"

AHurlingGameState::AHurlingGameState()
{
	PrimaryActorTick.bCanEverTick = false;
}

double AHurlingGameState::AttackEnd(bool bHome) const
{
	return HurlMatchRules::AttackEnd(IsMatch(), bHome, MatchHalf);
}

double AHurlingGameState::GetBallWindTime() const
{
	const double Now = GetWorld()->GetTimeSeconds();
	return PreSimHalfLength ? Now - SimMatchStart : Now;
}

HurlingMatch::ERestart AHurlingGameState::GetReadySetPiece() const
{
	return IsMatch() && SetPieceTaker.IsValid() && Sliotar && SetPieceTaker.Get() == Sliotar->GetCarrier()
		? ReadySetPiece : HurlingMatch::ERestart::None;
}

bool AHurlingGameState::IsSetPieceTaker(const AHurlingPlayer& Player) const
{
	return SetPieceTaker.Get() == &Player && GetReadySetPiece() != HurlingMatch::ERestart::None;
}

TOptional<FVector> AHurlingGameState::GetGroundSetPiece(const AHurlingPlayer& Player) const
{
	return IsSetPieceTaker(Player) ? GroundSetPiece : TOptional<FVector>();
}

bool AHurlingGameState::CanPlayPuckOut(const AHurlingPlayer& Player, const FVector& At) const
{
	return HurlMatchRules::CanPlayPuckOut(IsMatch(), PuckOutOrigin, Player.IsHome(), bHomeRestarts,
		Sliotar && Sliotar->GetLauncher() == &Player, At);
}

float AHurlingGameState::GetCarryFraction() const
{
	return IsMatch() ? MatchCarry.Fraction() : 0.f;
}

int32 AHurlingGameState::GetHandReturnsLeft(const AHurlingPlayer& Player) const
{
	if (!IsMatch())
	{
		return INDEX_NONE;
	}
	return HurlMatchRules::HandReturnsLeft(true, LastMatchCarrier.Get() == &Player, MatchCarry,
		UHurlHandlingTuning::GetDefault().Rules);
}

void AHurlingGameState::SetActivity(EPracticeDrill NewActivity)
{
	Drill = NewActivity;
	Commit();
}

void AHurlingGameState::SetRestart(HurlingMatch::ERestart NewRestart)
{
	MatchRestart = NewRestart;
	Commit();
}

void AHurlingGameState::AddScore(bool bHome, bool bGoal)
{
	HurlingMatch::FScore& Score = bHome ? HomeScore : AwayScore;
	++(bGoal ? Score.Goals : Score.Points);
	PendingScoreEvents.Emplace(bHome, bGoal);
	Commit();
}

void AHurlingGameState::ResetScores()
{
	for (const bool bHome : {true, false})
	{
		HurlingMatch::FScore& Score = bHome ? HomeScore : AwayScore;
		const bool bHadScore = Score.Goals != 0 || Score.Points != 0;
		Score = {};
		if (bHadScore)
		{
			PendingScoreEvents.Emplace(bHome, false);
		}
	}
	Commit();
}

void AHurlingGameState::SyncPhase()
{
	CurrentPhase = HurlMatchRules::DerivePhase(Drill, MatchRestart);
}

void AHurlingGameState::Commit()
{
	if (BatchDepth > 0)
	{
		return;
	}
	// Settle the phase first so every listener (score or phase) sees the final state.
	const EHurlMatchPhase Old = CurrentPhase;
	SyncPhase();
	if (!PendingScoreEvents.IsEmpty())
	{
		const TArray<TPair<bool, bool>, TInlineAllocator<4>> Events = MoveTemp(PendingScoreEvents);
		PendingScoreEvents.Reset();
		for (const TPair<bool, bool>& Event : Events)
		{
			OnScoreChanged.Broadcast(Event.Key, GetScore(Event.Key), Event.Value);
		}
	}
	if (CurrentPhase != Old)
	{
		OnPhaseChanged.Broadcast(Old, CurrentPhase);
	}
}

FHurlPhaseBatch::FHurlPhaseBatch(AHurlingGameState* InState)
	: State(InState)
{
	if (State)
	{
		++State->BatchDepth;
	}
}

FHurlPhaseBatch::~FHurlPhaseBatch()
{
	if (State && --State->BatchDepth == 0)
	{
		State->Commit();
	}
}
