#include "HurlDrillDirector.h"

#include "Engine/World.h"
#include "HurlAITuning.h"
#include "HurlModeShared.h"
#include "HurlStrikeTuning.h"
#include "HurlingGame.h"
#include "HurlingGameState.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingSliotar.h"
#include "HurlPlayerCameraManager.h"
#include "MatchCameraDirector.h"

namespace
{
	using namespace HurlingPractice;
	using HurlModeShared::OnPitch;
	constexpr float ClearanceWarning = 1.15f;
	constexpr float ClearanceStart = 1.65f;
	constexpr double KeeperMaxWidth = GoalHalfWidth - 80;
	const FVector2D DefenderMarks[] = {{StartX + 1360, -180}, {StartX + 1530, -1140}, {StartX + 1590, 1080}};
	constexpr double FirstTouchX = GoalLine - 4500.0;
	constexpr float RepDuration = 30.f;

	FTransform At(double X, double Y, double Yaw = 0.0)
	{
		return FTransform(FRotator(0, Yaw, 0), FVector(X, Y, CapsuleHalfHeight + 2.0));
	}

	FTransform DefenderStart(int32 Index, bool bDefending)
	{
		const FVector2D Mark = bDefending && Index == 0 ? FVector2D(StartX + 800, 0) : DefenderMarks[Index];
		return At(Mark.X, Mark.Y, 180);
	}
}

void UHurlDrillDirector::TickActivity(float DeltaSeconds)
{
	LastTickFrame = GFrameCounter;
	if (!IsContactDrill() || !IsValid(Teammate) || !IsValid(Keeper) || !Sliotar)
	{
		return;
	}
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const AHurlingPlayer* Controlled = Controller ? Cast<AHurlingPlayer>(Controller->GetPawn()) : nullptr;
	if (Controlled)
	{
		const AHurlingPlayer* Carrier = Sliotar->GetCarrier();
		RivalCarryTime = Carrier && !Carrier->IsHome() ? RivalCarryTime + DeltaSeconds : 0.f;
		if (IsFirstTouchDrill() && !TickFirstTouch(DeltaSeconds, *Controlled))
		{
			return;
		}
		if (AHurlingPlayer* Runner = GetTeammate(*Controlled))
		{
			TickSupport(*Runner, *Controlled, DeltaSeconds);
		}
		bRepEngaged = bRepEngaged || Carrier != GetCaptain()
			|| FVector::DistSquared2D(GetCaptain()->GetActorLocation(), HurlingPractice::StartTransform().GetLocation()) > FMath::Square(60.0);
		if (bRepEngaged && !IsFirstTouchDrill())
		{
			TickDefenders(DeltaSeconds);
		}
		TickKeeper(DeltaSeconds);
	}
}
bool UHurlDrillDirector::SpawnDrillPlayers()
{
	using namespace HurlingPractice;
	if (!IsValid(Teammate))
	{
		Teammate = SpawnHurler(At(StartX + 680, -660), EHurlerRole::Support, 13);
	}
	const int32 Count = IsFirstTouchDrill() ? 2 : UE_ARRAY_COUNT(DefenderMarks);
	while (Defenders.Num() > Count)
	{
		if (IsValid(Defenders.Last()))
		{
			Defenders.Last()->Destroy();
		}
		Defenders.Pop();
	}
	Defenders.SetNum(Count);
	bool bDefendersReady = true;
	for (int32 Index = 0; Index < Defenders.Num(); ++Index)
	{
		if (!IsValid(Defenders[Index]))
		{
			Defenders[Index] = SpawnHurler(DefenderStart(Index, false), EHurlerRole::Visitor, 5 + Index);
		}
		bDefendersReady &= IsValid(Defenders[Index]);
	}
	if (!IsValid(Keeper))
	{
		Keeper = SpawnHurler(At(KeeperLine, 0, 180), EHurlerRole::Keeper, 1);
	}
	if (!Teammate || !bDefendersReady || !Keeper)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Unable to spawn the contact drill's runners or keeper."));
		return false;
	}
	return true;
}

void UHurlDrillDirector::ResetRep(AHurlingPracticeController& Controller, bool bDefending)
{
	using namespace HurlingPractice;
	if (bDefending && !IsContactDrill())
	{
		NotifyPlayer(TEXT("Switch to the defence drill to start a defensive rep."));
		return;
	}

	Controller.SelectHurler(*GetCaptain(), false);
	Controller.ClearReception();
	if (auto* Director = GetWorld()->GetSubsystem<UMatchCameraDirector>())
	{
		Director->ResetDirector(true);
	}
	if (auto* CamMgr = Cast<AHurlPlayerCameraManager>(Controller.PlayerCameraManager))
	{
		CamMgr->ResetCameraRig();
	}
	const bool bFirstTouch = IsFirstTouchDrill();
	bool bReady = GetCaptain()->ResetAt(bFirstTouch ? At(FirstTouchX - 240, 0) : StartTransform());
	if (IsContactDrill())
	{
		bReady &= Teammate->ResetAt(bFirstTouch ? At(FirstTouchX + 460, -700)
			: bDefending ? At(StartX + 80, 650) : At(StartX + 680, -660));
		bReady &= Keeper->ResetAt(At(KeeperLine, 0, 180));
		for (int32 Index = 0; Index < Defenders.Num(); ++Index)
		{
			bReady &= Defenders[Index]->ResetAt(bFirstTouch
				? At(FirstTouchX + (Index == 0 ? 720 : 1530), Index == 0 ? 330 : -490, 180)
				: DefenderStart(Index, bDefending));
		}
	}
	if (!bReady)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("One or more hurlers could not return to their drill starting position."));
		NotifyPlayer(TEXT("Reset failed. Restart the play session."));
		return;
	}

	PressingDefender.Reset();
	ResetForRep();
	RivalCarryTime = KeeperShotAge = 0.f;
	bRepEngaged = bDefending;
	bRepStarted = false;
	MatchState->RepTimeLeft = RepDuration;
	MatchState->RepResult = nullptr;
	if (bFirstTouch)
	{
		Sliotar->PlaceLoose(FVector(FirstTouchX, 0, BallRadius));
		Sliotar->ClearHistory();
		NotifyPlayer(TEXT("Scoop the sliotar, then carry or use your runner."));
		return;
	}
	Sliotar->GiveTo(bDefending ? *Defenders[0] : *GetCaptain());
	NotifyPlayer(bDefending ? TEXT("Rival on the ball. Win it or block the clearance.")
		: IsContactDrill() ? TEXT("Draw a defender, then look for the blue runner.") : TEXT("Back on the mark."));
}

bool UHurlDrillDirector::IsClearanceComing() const
{
	const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr;
	return IsContactDrill() && !IsMatch() && Carrier && !Carrier->IsHome()
		&& RivalCarryTime >= (IsFirstTouchDrill() ? 2.3f : ClearanceWarning);
}

AHurlingPlayer* UHurlDrillDirector::GetTeammate(const AHurlingPlayer& Player) const
{
	return IsContactDrill() ? (&Player == GetCaptain() ? Teammate.Get() : &Player == Teammate ? GetCaptain() : nullptr) : nullptr;
}

void UHurlDrillDirector::TickSupport(AHurlingPlayer& Runner, const AHurlingPlayer& Controlled, float DeltaSeconds)
{
	if (IsPlannedRunActive(Runner))
	{
		TickPlannedRun(Runner, DeltaSeconds);
		return;
	}
	if (Sliotar->GetReceiver() == &Runner)
	{
		Runner.GuideTo(GetPassRunTarget(), .88f, false, DeltaSeconds);
		return;
	}
	const FVector Ball = Sliotar->GetActorLocation();
	if (Sliotar->GetState() == ESliotarState::Loose
		&& FVector::Dist2D(Runner.GetActorLocation(), Ball) + 145 < FVector::Dist2D(Controlled.GetActorLocation(), Ball))
	{
		Runner.GuideTo(OnPitch(Ball), .87f, false, DeltaSeconds);
		return;
	}
	const FVector Position = Controlled.GetActorLocation();
	const FVector Width(800, Position.Y < -300 ? 680 : -680, 0);
	Runner.GuideTo(OnPitch(Position + Width), .81f, false, DeltaSeconds);
}

AHurlingPlayer* UHurlDrillDirector::ClosestDefender(const FVector& Position, const FVector& Facing, const AHurlingPlayer* Preferred) const
{
	AHurlingPlayer* Closest = nullptr;
	double Best = TNumericLimits<double>::Max();
	for (AHurlingPlayer* Defender : Defenders)
	{
		if (IsValid(Defender))
		{
			const FVector Offset = Defender->GetActorLocation() - Position;
			const double Distance = Offset.Size2D() + (Preferred && Defender != Preferred ? 120.0 : 0.0);
			if (Distance < Best && (Facing.IsNearlyZero() || FVector::DotProduct(Offset.GetSafeNormal2D(), Facing) >= .20))
			{
				Closest = Defender;
				Best = Distance;
			}
		}
	}
	return Closest;
}

void UHurlDrillDirector::TickDefenders(float DeltaSeconds)
{
	using namespace HurlingPractice;
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const FVector Ball = Sliotar->GetActorLocation();
	const ESliotarState BallState = Sliotar->GetState();
	const bool bHomeCarry = Carrier && Carrier->IsHome();
	const bool bLoose = BallState == ESliotarState::Loose && Ball.X < GoalLine && !IsKeeperPickupArea(Ball);
	const bool bIncoming = Sliotar->GetLauncher() && Sliotar->GetLauncher()->IsHome()
		&& (BallState == ESliotarState::Pass || (BallState == ESliotarState::Shot && Sliotar->GetLastShot().Result == EResult::Unresolved));
	AHurlingPlayer* Press = (bHomeCarry || bLoose) ? ClosestDefender(Ball, FVector::ZeroVector, PressingDefender.Get()) : nullptr;
	if (PressingDefender.Get() != Press)
	{
		if (AHurlingPlayer* Previous = PressingDefender.Get())
		{
			Previous->ResetAITackle();
		}
		PressingDefender = Press;
	}

	for (int32 Index = 0; Index < Defenders.Num(); ++Index)
	{
		AHurlingPlayer* Defender = Defenders[Index];
		if (!IsValid(Defender))
		{
			continue;
		}
		if (Defender == Carrier)
		{
			const FVector Position = Defender->GetActorLocation();
			const double SettleX = FMath::Min(Position.X, StartX + 365);
			Defender->GuideTo(FVector(SettleX, Position.Y, 0), RivalCarryTime < ClearanceWarning ? .56f : 0.f, false, DeltaSeconds);
			if (RivalCarryTime >= ClearanceStart)
			{
				Defender->ClearToward(Position - FVector(2850, 0, 0));
			}
		}
		else if (Defender == Press && bHomeCarry)
		{
			const FVector CarrierPosition = Carrier->GetActorLocation();
			const FVector ToGoal = (FVector(GoalLine, 0, 0) - CarrierPosition).GetSafeNormal2D();
			const double Gap = FVector::Dist2D(Defender->GetActorLocation(), CarrierPosition);
			Defender->GuideTo(OnPitch(CarrierPosition + ToGoal * (Gap < 550 ? 133.0 : 265.0)), .93f, Gap < 460, DeltaSeconds);
			// Phase 6: the drill defender tackles by the same ball-state rules as the match AI (no stick on the hand).
			const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
			Defender->TickAITackle(*Carrier, DeltaSeconds, AITuning.GetPreset(MatchState->MatchOptions.Difficulty), AIRng());
		}
		else if (Defender == Press && bLoose)
		{
			Defender->GuideTo(OnPitch(Ball), .87f, false, DeltaSeconds);
		}
		else
		{
			// Cover stays staggered behind the press; the outer players keep their lanes.
			const FVector2D Mark = DefenderMarks[Index];
			const double Depth = FMath::Clamp(Ball.X + 760.0, Mark.X - 1010.0, GoalLine - 460.0);
			const double Drift = FMath::Clamp(Ball.Y * .30, -520.0, 520.0);
			Defender->GuideTo(FVector(Depth, Mark.Y + Drift, 0), .76f, bHomeCarry || bIncoming, DeltaSeconds);
		}
	}
}

void UHurlDrillDirector::TickKeeper(float DeltaSeconds)
{
	using namespace HurlingPractice;
	const FVector Ball = Sliotar->GetActorLocation();
	const FVector Position = Keeper->GetActorLocation();
	if (Keeper->HasSliotar())
	{
		KeeperShotAge = 0.f;
		Keeper->GuideTo(Position, 0.f, false, DeltaSeconds);
		if (RivalCarryTime >= ClearanceStart)
		{
			Keeper->ClearToward(Position - FVector(3000, 0, 0));
		}
		return;
	}

	double Depth = KeeperLine - FMath::GetMappedRangeValueClamped(FVector2D(650, 1700), FVector2D(165, 0), GoalLine - Ball.X);
	double Cover = Ball.Y * .63;
	const bool bShot = Sliotar->GetState() == ESliotarState::Shot && Sliotar->GetLastShot().Result == EResult::Unresolved;
	if (bShot)
	{
		if (KeeperShotAge == 0.f)
		{
			KeeperSetY = Position.Y;
		}
		KeeperShotAge += DeltaSeconds;
		Cover = KeeperSetY;
		Depth = Position.X;
		const FVector Velocity = Sliotar->GetFlightVelocity();
		const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
		if (KeeperShotAge >= Strike.ComputeKeeperReactionSec(GetStrikeSkillFactor()) && Velocity.X > 450)
		{
			const double Arrival = (Position.X - Ball.X) / Velocity.X;
			if (Arrival > 0.0)
			{
				const double Height = Ball.Z + Velocity.Z * Arrival + .5 * GetWorld()->GetGravityZ() * FMath::Square(Arrival);
				if (Height <= CrossbarHeight)
				{
					const double Lane = Ball.Y + Velocity.Y * Arrival;
					// Limit the correction once the strike is away, so the open corner still matters.
					Cover += FMath::Clamp(Lane - KeeperSetY, -static_cast<double>(Strike.KeeperLaneCorrectionCm),
						static_cast<double>(Strike.KeeperLaneCorrectionCm));
				}
			}
		}
	}
	else
	{
		KeeperShotAge = 0.f;
		if (Sliotar->GetState() == ESliotarState::Loose && IsKeeperPickupArea(Ball))
		{
			Depth = FMath::Min(Ball.X, KeeperLine);
			Cover = Ball.Y;
		}
	}
	Keeper->GuideTo(FVector(Depth, FMath::Clamp(Cover, -KeeperMaxWidth, KeeperMaxWidth), 0), .88f, true, DeltaSeconds);
}

bool UHurlDrillDirector::TickFirstTouch(float DeltaSeconds, const AHurlingPlayer& Controlled)
{
	using namespace HurlingPractice;
	if (MatchState->RepResult)
	{
		return false;
	}
	bRepStarted = bRepStarted || !Controlled.GetVelocity().IsNearlyZero(10) || Sliotar->IsInPossession();
	if (!bRepStarted)
	{
		return false;
	}

	MatchState->RepTimeLeft = FMath::Max(0.f, MatchState->RepTimeLeft - DeltaSeconds);
	const EResult Shot = Sliotar->GetLastShot().Result;
	const FVector Ball = Sliotar->GetActorLocation();
	const auto* Sender = Sliotar->GetLauncher();
	if (Shot == EResult::Goal || Shot == EResult::Point)
	{
		MatchState->RepResult = Shot == EResult::Goal ? TEXT("GOAL") : TEXT("POINT");
	}
	else if (Sender && !Sender->IsHome() && Ball.X < FirstTouchX - 1000)
	{
		MatchState->RepResult = TEXT("RIVAL CLEARED");
	}
	else if (FMath::Abs(Ball.X) > GoalLine || FMath::Abs(Ball.Y) > Touchline || Ball.Z < -150)
	{
		MatchState->RepResult = TEXT("BALL OUT");
	}
	else if (MatchState->RepTimeLeft <= 0.f)
	{
		MatchState->RepResult = TEXT("TIME UP");
	}
	if (MatchState->RepResult)
	{
		return false;
	}

	const auto* Carrier = Sliotar->GetCarrier();
	const double Time = RepDuration - MatchState->RepTimeLeft;
	for (int32 Index = 0; Index < Defenders.Num(); ++Index)
	{
		AHurlingPlayer& Defender = *Defenders[Index];
		if (&Defender == Carrier)
		{
			const FVector Position = Defender.GetActorLocation();
			Defender.GuideTo(Position - FVector(700, 0, 0), .54f, false, DeltaSeconds);
			if (RivalCarryTime > 2.8f)
			{
				Defender.ClearToward(Position - FVector(2500, 0, 0));
			}
			continue;
		}
		const double Sweep = .5 - .5 * FMath::Cos(Time * (Index == 0 ? .85 : .58));
		const FVector Route = Index == 0 ? FVector(FirstTouchX + 720 - 540 * Sweep, 330 - 350 * Sweep, 0)
			: FVector(FirstTouchX + 1530 - 750 * Sweep, -490 + 490 * Sweep, 0);
		Defender.GuideTo(Route, .76f, FVector::DistSquared2D(Route, Ball) < FMath::Square(360.0), DeltaSeconds);
		if (Carrier && Carrier->IsHome())
		{
			// Phase 6: the same ball-state rules as the match AI.
			const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
			Defender.TickAITackle(*Carrier, DeltaSeconds, AITuning.GetPreset(MatchState->MatchOptions.Difficulty), AIRng());
		}
		else
		{
			Defender.ResetAITackle();
		}
	}
	return true;
}

void UHurlDrillDirector::ResetForMatch()
{
	PressingDefender.Reset();
	RivalCarryTime = KeeperShotAge = 0.f;
	KeeperSetY = 0.0;
}
