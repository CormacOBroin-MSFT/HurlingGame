#include "HurlingMatch.h"
#include "HurlingPracticeMode.h"

#include "Engine/World.h"
#include "Components/SkeletalMeshComponent.h"
#include "HurlerMotionTable.h"
#include "HurlingAudioSubsystem.h"
#include "HurlingGame.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeController.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSidelineCast.h"
#include "HurlMatchRules.h"
#include "HurlAITuning.h"
#include "HurlBeAProTuning.h"
#include "HurlCameraTuning.h"
#include "HurlDeadBallCameraRig.h"
#include "HurlDrillDirector.h"
#include "HurlMatchDirector.h"
#include "HurlModeShared.h"
#include "HurlPlaytestSim.h"
#include "HurlPlayResolver.h"
#include "HurlProDirector.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingSliotar.h"
#include "MatchCameraDirector.h"
#include "SliotarStateComponent.h"
#include "HurlingStadiumLiveProps.h"
#include "HurlingTurfShellActor.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"

namespace
{
	using namespace HurlingPractice;
	using namespace HurlingMatch;

	using HurlMatchRules::InsidePitch;
}

void HurlingMatch::FOptions::Adjust(ESetupRow Row, int32 Direction)
{
	const auto Wrap = [Direction](int32 Value, int32 Count) { return (Value + Direction + Count) % Count; };
	switch (Row)
	{
	case ESetupRow::Home:
	case ESetupRow::Away:
	{
		const bool bHome = Row == ESetupRow::Home;
		int32& Selected = bHome ? Home : Away;
		do
		{
			Selected = Wrap(Selected, UE_ARRAY_COUNT(Clubs));
		} while (Selected == ClubIndex(!bHome));
		break;
	}
	case ESetupRow::Length: HalfLength = Wrap(HalfLength, UE_ARRAY_COUNT(HalfLengths)); break;
	case ESetupRow::Difficulty:
		Difficulty = static_cast<EDifficulty>(Wrap(static_cast<int32>(Difficulty), static_cast<int32>(EDifficulty::Count)));
		break;
	case ESetupRow::Mode:
	{
		// Team play, then Be a Pro as each outfield shirt in turn.
		const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
		const int32 Choices = Pro.MaxShirtNumber - Pro.MinShirtNumber + 2;
		const int32 Current = bBeAPro ? FMath::Clamp(ProShirt, Pro.MinShirtNumber, Pro.MaxShirtNumber) - Pro.MinShirtNumber + 1 : 0;
		const int32 Next = Wrap(Current, Choices);
		bBeAPro = Next > 0;
		if (bBeAPro)
		{
			ProShirt = Pro.MinShirtNumber + Next - 1;
		}
		break;
	}
	default: break;
	}
}

FString HurlingMatch::PlayerName(int32 Club, int32 ShirtNumber)
{
	static const TCHAR* const First[] = {TEXT("Aidan"), TEXT("Cian"), TEXT("Dara"), TEXT("Eoin"), TEXT("Finn"),
		TEXT("Jack"), TEXT("Liam"), TEXT("Niall"), TEXT("Oisin"), TEXT("Ronan"), TEXT("Sean"), TEXT("Tom")};
	static const TCHAR* const Last[] = {TEXT("Bell"), TEXT("Byrne"), TEXT("Cahill"), TEXT("Carroll"), TEXT("Casey"),
		TEXT("Clancy"), TEXT("Crowley"), TEXT("Daly"), TEXT("Doyle"), TEXT("Dunne"), TEXT("Flynn"), TEXT("Hogan"),
		TEXT("Kane"), TEXT("Kelly"), TEXT("Keogh"), TEXT("Moran"), TEXT("Nash"), TEXT("Quinn"), TEXT("Ryan"),
		TEXT("Shaw"), TEXT("Smyth"), TEXT("Walsh"), TEXT("Ward"), TEXT("White")};
	const int32 Index = FMath::Clamp(ShirtNumber, 1, TeamSize) - 1;
	const int32 Team = FMath::Max(Club, 0);
	return FString::Printf(TEXT("%s %s"), First[(Index + Team * 3) % UE_ARRAY_COUNT(First)],
		Last[(Index + Team * 7) % UE_ARRAY_COUNT(Last)]);
}

void AHurlingPracticeMode::RecordMatchShot(const AHurlingPlayer& Player)
{
	MatchDirector->RecordMatchShot(Player);
}

bool AHurlingPracticeMode::StartSimMatch(float SimHalfSeconds, const FVector2D& ThrowInOffset, int32 Seed)
{
	return MatchDirector->StartSimMatch(SimHalfSeconds, ThrowInOffset, Seed);
}

void AHurlingPracticeMode::StopSimMatch()
{
	MatchDirector->StopSimMatch();
}

void AHurlingPracticeMode::ReleaseMatchSetPiece(AHurlingPlayer& Player, const FVector& Origin)
{
	MatchDirector->ReleaseMatchSetPiece(Player, Origin);
}

bool AHurlingPracticeMode::CanCollectMatchBall(const AHurlingPlayer& Player) const
{
	return MatchDirector->CanCollectMatchBall(Player);
}

void AHurlingPracticeMode::ObserveMatchBall(const FVector& Previous, const FVector& Current)
{
	MatchDirector->ObserveMatchBall(Previous, Current);
}

void AHurlingPracticeMode::AdjustMatchOption(HurlingMatch::ESetupRow Row, int32 Direction)
{
	if (IsSetup() && (Direction == 1 || Direction == -1))
	{
		MatchState->MatchOptions.Adjust(Row, Direction);
	}
}

void AHurlingPracticeMode::StartSelectedMatch(AHurlingPracticeController& Controller)
{
	if (IsSetup())
	{
		MatchState->MatchHalfLength = HurlingMatch::HalfLengths[MatchState->MatchOptions.HalfLength];
		SetDrill(Controller, EPracticeDrill::Match);
	}
}

void AHurlingPracticeMode::TickMatch(float DeltaSeconds)
{
	if (auto* Sim = GetWorld()->GetSubsystem<UHurlPlaytestSim>(); Sim && Sim->Advance(*this))
	{
		return;
	}
	auto* Controller = GetWorld()->GetFirstPlayerController<AHurlingPracticeController>();
	if (!Controller || !Sliotar || MatchState->HomeTeam.Num() != TeamSize || MatchState->AwayTeam.Num() != TeamSize)
	{
		return;
	}
	if (auto* Replay = GetWorld()->GetSubsystem<UHurlingReplaySubsystem>())
	{
		Replay->TickPendingScoreReplay(DeltaSeconds);
		if (Replay->IsPlayingReplay())
		{
			Replay->TickReplay(DeltaSeconds, Controller);
			return;
		}
		// Live match replay frames are captured post-movement / post-physics inside AHurlPlayerCameraManager::UpdateCamera.
	}
	ProDirector->TickControl(*Controller);
	if (Pitch && Pitch->GetLiveProps())
	{
		const FClub& HomeClub = MatchState->MatchOptions.Club(true);
		const FClub& AwayClub = MatchState->MatchOptions.Club(false);
		Pitch->GetLiveProps()->UpdateScoreboard(
			HomeClub.Name, HomeClub.Code, MatchState->HomeScore.Goals, MatchState->HomeScore.Points, HomeClub.Jersey,
			AwayClub.Name, AwayClub.Code, MatchState->AwayScore.Goals, MatchState->AwayScore.Points, AwayClub.Jersey,
			MatchState->MatchHalf, MatchState->MatchTimeLeft, MatchState->MatchHalfLength);
	}
	if (auto* Audio = GetWorld()->GetSubsystem<UHurlingAudioSubsystem>())
	{
		const FVector BallLoc = Sliotar->GetActorLocation();
		float Tension = static_cast<float>(FMath::SmoothStep(GoalLine * 0.42, GoalLine * 0.94, FMath::Abs(BallLoc.X)));
		if (Sliotar->GetState() == ESliotarState::Shot)
		{
			Tension = FMath::Max(Tension, 0.92f);
		}
		Audio->UpdateCrowdTension(MatchState->MatchRestart == ERestart::None ? Tension : 0.f, DeltaSeconds);
	}
	if (MatchState->MatchRestart != ERestart::None)
	{
		if (MatchState->MatchRestart != ERestart::FullTime && (MatchState->RestartTime -= DeltaSeconds) <= 0.f)
		{
			MatchDirector->TakeMatchRestart(*Controller);
		}
		return;
	}
	if (GetReadySetPiece() != ERestart::None)
	{
		AHurlingPlayer* Taker = MatchState->SetPieceTaker.Get();
		if ((MatchDirector->SetPieceTime -= DeltaSeconds) <= 0.f)
		{
			Taker->CancelShotCharge();
			const double Attack = Taker->AttackEnd();
			const FVector At = Taker->GetActorLocation();
			const FVector TowardGoal = (FVector(GoalLine * Attack, 0, 0) - At).GetSafeNormal2D();
			const bool bPenalty = MatchState->ReadySetPiece == ERestart::Penalty;
			const bool bShoot = bPenalty || ((MatchState->ReadySetPiece == ERestart::Free || MatchState->ReadySetPiece == ERestart::SixtyFive)
				&& GoalLine - At.X * Attack < 6700 && TowardGoal.X * Attack > .72);
			const float SetPiecePower = !bShoot ? 0.f : bPenalty ? UHurlAITuning::GetDefault().GoalShotPower
				: UHurlStrikeTuning::GetDefault().SolveAIPointPower(Sliotar->GetActorLocation(), TowardGoal, Attack,
					Taker->GetCurrentStrikeStance(), GetWorld()->GetGravityZ());
			if (!bShoot || !Taker->TryAIShot(TowardGoal, SetPiecePower, bPenalty))
			{
				const FVector Aim = FVector(Attack, -FMath::Clamp(At.Y / 3900.0, -1.0, 1.0), 0).GetSafeNormal2D();
				if (!Taker->TryAIPass(Aim))
				{
					Taker->ClearToward(At + Aim * 3000.0);
				}
			}
		}
		return;
	}

	if (!bMatchClockFrozenForTest)
	{
		MatchState->MatchTimeLeft = FMath::Max(0.f, MatchState->MatchTimeLeft - DeltaSeconds);
	}
	if (MatchState->MatchTimeLeft <= 0.f)
	{
		MatchDirector->QueueMatchRestart(HurlMatchRules::HalfExpiryRestart(MatchState->MatchHalf), FVector::ZeroVector, true,
			MatchState->MatchHalf == 1 ? TEXT("HALF-TIME - switching ends")
			: MatchState->HomeScore.Total() == MatchState->AwayScore.Total() ? TEXT("FULL-TIME - draw")
			: FString::Printf(TEXT("FULL-TIME - %s win"), MatchState->MatchOptions.Club(MatchState->HomeScore.Total() > MatchState->AwayScore.Total()).Name), 3.f);
		return;
	}
	AHurlingPlayer* Carrier = Sliotar->GetCarrier();
	const FVector Ball = Sliotar->GetActorLocation();
	if (MatchState->PuckOutOrigin && FVector::DistSquared2D(Ball, *MatchState->PuckOutOrigin) >= FMath::Square(PuckOutDistance))
	{
		MatchState->PuckOutOrigin.Reset();
	}
	if (Carrier)
	{
		const FVector At = Carrier->GetActorLocation();
		const bool bSame = Carrier == MatchState->LastMatchCarrier;
		if (!bSame)
		{
			MatchDirector->BeginMatchCarry(Carrier, EHurlPossessionStart::Caught);
		}
		// Once the shot is committed, its wind-up cannot spend the carry budget or waive a recatch.
		const bool bCountCarry = !Carrier->IsShotCommitted();
		const int32 ReturnsBefore = MatchState->MatchCarry.HandReturnsUsed;
		const ECarryFoul Foul = MatchState->MatchCarry.Advance(bSame && bCountCarry ? FVector::Dist2D(At, MatchState->PreviousCarryPosition) : 0.0,
			bCountCarry ? DeltaSeconds : 0.f,
			Sliotar->GetState() == ESliotarState::Carried && !Carrier->IsTossingSliotar());
		MatchState->PreviousCarryPosition = At;
		if (Foul == ECarryFoul::None && MatchState->MatchCarry.HandReturnsUsed > ReturnsBefore && MatchState->MatchCarry.ReturnsLeft() == 0)
		{
			Carrier->NotifyHandReturnsExhausted();
		}
		if (Foul != ECarryFoul::None)
		{
			if (auto* Stats = UHurlPlaytestSim::ActiveStats(GetWorld()))
			{
				++Stats->HandlingFouls;
			}
			MatchDirector->AwardMatchFoul(*Carrier, At, Foul == ECarryFoul::ThirdCatch ? TEXT("Third catch") : TEXT("Overcarrying"));
			return;
		}
	}
	else
	{
		MatchDirector->BeginMatchCarry(nullptr, EHurlPossessionStart::Caught);
	}
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& AI = AITuning.GetPreset(MatchState->MatchOptions.Difficulty);
	const double NowSec = GetWorld()->GetTimeSeconds();

	// Phase 2.2: Periodic shoulder-check scans (with head-turn hook) for every AI hurler on both teams.
	for (const bool bSide : {true, false})
	{
		const auto& Squad = GetMatchTeam(bSide);
		for (AHurlingPlayer* Hurler : Squad)
		{
			if (IsValid(Hurler) && !Hurler->IsPlayerControlled())
			{
				Hurler->TickAIScan(DeltaSeconds, NowSec, Squad, AI, AITuning, MatchAIRng);
			}
		}
	}

	if (Carrier && !Carrier->IsPlayerControlled()
		&& (Sliotar->GetState() == ESliotarState::Carried || Sliotar->GetState() == ESliotarState::Solo))
	{
		// If carrier acquired the ball outside OnCollection (e.g., direct GiveTo in a test), seed a clean reception.
		if (Carrier->GetAIReceptionState().Kind == EHurlReceptionKind::None)
		{
			const AHurlingPlayer* ImmediateOpp = PlayResolver->NearestMatchPlayer(!Carrier->IsHome(), Carrier->GetActorLocation(), nullptr, FVector::ZeroVector, true);
			const bool bUnderPress = ImmediateOpp
				&& FVector::DistSquared2D(Carrier->GetActorLocation(), ImmediateOpp->GetActorLocation())
					<= FMath::Square(static_cast<double>(AITuning.ControlPressureRadiusCm));
			Carrier->BeginAIReception(EHurlReceptionKind::CleanCatch, NowSec, bUnderPress, false, 0.f, AI, AITuning);
		}
		Carrier->TickAIReception(DeltaSeconds);
		FHurlAIReceptionState& Rec = Carrier->GetMutableAIReceptionState();

		const double Attack = Carrier->AttackEnd();
		const FVector Position = Carrier->GetActorLocation();
		const FVector CarrierFwd = Carrier->GetActorForwardVector().GetSafeNormal2D();
		const double Range = GoalLine - Position.X * Attack;
		const FVector AimGoal = (FVector(GoalLine * Attack, 0, 0) - Position).GetSafeNormal2D();
		const AHurlingPlayer* Pressure = PlayResolver->NearestMatchPlayer(!Carrier->IsHome(), Position, nullptr, FVector::ZeroVector, true);
		const double NearestOppCm = Pressure ? FVector::Dist2D(Position, Pressure->GetActorLocation()) : 10000.0;
		const bool bPressed = NearestOppCm < static_cast<double>(AI.PressRangeCm);
		const bool bClosePressure = NearestOppCm < static_cast<double>(AITuning.ClosePressureDistCm);
		const UHurlStrikeTuning& StrikeTuning = UHurlStrikeTuning::GetDefault();
		const auto PointPower = [&]()
		{
			return StrikeTuning.SolveAIPointPower(Position, AimGoal, Attack, Carrier->GetCurrentStrikeStance(), GetWorld()->GetGravityZ());
		};
		// Unpressured strikers also take on longer points while the strike model still rates them as likely to score.
		const auto LongPointOn = [&](float ShotPower)
		{
			if (bPressed || Range >= static_cast<double>(AI.PointRangeCm + StrikeTuning.AILongPointMaxExtraRangeCm))
			{
				return false;
			}
			FHurlStrikeErrorContext Ctx;
			Ctx.DistanceCm = static_cast<float>(FVector::Dist2D(Position, FVector(GoalLine * Attack, 0, 0)));
			Ctx.NearestOpponentCm = static_cast<float>(NearestOppCm);
			Ctx.StrikerSpeedCmS = static_cast<float>(Carrier->GetVelocity().Size2D());
			Ctx.Stamina = Carrier->GetStamina();
			Ctx.Charge = ShotPower;
			Ctx.SkillFactor = GetStrikeSkillFactor();
			return StrikeTuning.EstimatePointSuccess(Ctx, (GoalHalfWidth - BallRadius) * FMath::Abs(AimGoal.X))
				>= StrikeTuning.AILongPointMinSuccess;
		};

		// Phase 2.1: First-time strikes allowed ONLY when ball arrived in air at good height, player faces target,
		// and skill roll passes (hard-capped <= 25% of receptions).
		if (Sliotar->GetState() == ESliotarState::Carried && Rec.bArrivedInAir && !Rec.bFirstTimeStrikeRolled)
		{
			Rec.bFirstTimeStrikeRolled = true;
			const bool bShotWindow = Range < static_cast<double>(AI.PointRangeCm) && Range > static_cast<double>(AITuning.ShotMinRangeCm)
				&& AimGoal.X * Attack > static_cast<double>(AITuning.ShotMinForwardDot)
				&& (!bPressed || Range < static_cast<double>(AITuning.PressuredShotMaxRangeCm));
			FVector FirstTimeTargetDir = FVector::ZeroVector;
			AHurlingPlayer* FirstTimeMate = nullptr;
			bool bFirstTimeShoot = false;
			if (bShotWindow)
			{
				FirstTimeTargetDir = AimGoal;
				bFirstTimeShoot = true;
			}
			else
			{
				double MateScore = -1.e6;
				FirstTimeMate = FindBestAIPassTarget(*Carrier, MateScore);
				if (FirstTimeMate && MateScore >= static_cast<double>(AITuning.MinOpenPassScore))
				{
					FirstTimeTargetDir = (FirstTimeMate->GetActorLocation() - Position).GetSafeNormal2D();
				}
				else
				{
					FirstTimeMate = nullptr;
				}
			}
			if (!FirstTimeTargetDir.IsNearlyZero())
			{
				const float FacingAngleDeg = static_cast<float>(FMath::RadiansToDegrees(
					FMath::Acos(FMath::Clamp(FVector::DotProduct(CarrierFwd, FirstTimeTargetDir), -1.0, 1.0))));
				const float Prob = AITuning.ComputeFirstTimeStrikeProbability(
					AI, Carrier->GetAIAwareness(), Rec.bArrivedInAir, Rec.ArrivalHeightCm, FacingAngleDeg);
				if (Prob > 0.f && MatchAIRng.GetFraction() < Prob)
				{
					Rec.bFirstTimeStrikeApproved = true;
					if (bFirstTimeShoot)
					{
						const bool bGoal = Range < static_cast<double>(AITuning.GoalAttemptRangeCm)
							&& FMath::Abs(Position.Y) < static_cast<double>(bPressed ? AITuning.GoalAttemptMaxYPressuredCm : AITuning.GoalAttemptMaxYUnpressuredCm);
						Carrier->TryAIShot(AimGoal, bGoal ? AITuning.GoalShotPower : PointPower(), bGoal);
					}
					else if (FirstTimeMate)
					{
						Carrier->TryAIPassTo(*FirstTimeMate);
					}
					Rec.ActionCooldownSec = AI.ThinkRetryIntervalSec;
				}
			}
		}

		// Normal action evaluation ONLY after both control phase and decision phase have completed. A carrier out of
		// hand returns is still deciding while it solos, because it can only play the ball off the hurley.
		const bool bSoloLocked = Sliotar->GetState() == ESliotarState::Solo && MatchState->MatchCarry.ReturnsLeft() == 0;
		if ((Sliotar->GetState() == ESliotarState::Carried || bSoloLocked) && Carrier->IsAIReadyToAct() && Rec.ActionCooldownSec <= 0.f)
		{
			const bool bShotAngle = Range > static_cast<double>(AITuning.ShotMinRangeCm)
				&& AimGoal.X * Attack > static_cast<double>(AITuning.ShotMinForwardDot);
			const bool bGoal = Range < static_cast<double>(AITuning.GoalAttemptRangeCm)
				&& FMath::Abs(Position.Y) < static_cast<double>(bPressed ? AITuning.GoalAttemptMaxYPressuredCm : AITuning.GoalAttemptMaxYUnpressuredCm);
			const bool bPresetRange = Range < static_cast<double>(AI.PointRangeCm);
			const float Power = bShotAngle && !bGoal && (bPresetRange || !bPressed) ? PointPower() : 1.f;
			const bool bInRange = bShotAngle && (bPresetRange || (!bGoal && LongPointOn(Power)));
			const bool bShot = bInRange && (!bPressed || Range < static_cast<double>(AITuning.PressuredShotMaxRangeCm))
				&& Carrier->TryAIShot(AimGoal, bGoal ? AITuning.GoalShotPower : Power, bGoal);
			// Be a Pro: whether passing was open to him on this decision (a call he heard is weighed now) and who he passed to.
			bool bPassOpen = bShot;
			const AHurlingPlayer* PassedTo = nullptr;

			if (!bShot)
			{
				double BestPassScore = -1.e6;
				AHurlingPlayer* BestMate = FindBestAIPassTarget(*Carrier, BestPassScore);
				const float CarryFrac = MatchState->MatchCarry.Fraction();
				const float TimeOnBall = Carrier->GetAITimeOnBall();

				// Check if an opponent sits directly ahead in the carrier's running lane.
				bool bLaneBlocked = false;
				const FVector UpfieldDir(Attack, 0.0, 0.0);
				for (const AHurlingPlayer* Opp : GetMatchTeam(!Carrier->IsHome()))
				{
					if (!IsValid(Opp))
					{
						continue;
					}
					const FVector ToOpp = Opp->GetActorLocation() - Position;
					const double DistSq = ToOpp.SizeSquared2D();
					if (DistSq < FMath::Square(static_cast<double>(AITuning.CarryLaneClearDistCm))
						&& FVector::DotProduct(UpfieldDir, ToOpp.GetSafeNormal2D()) > 0.55)
					{
						bLaneBlocked = true;
						break;
					}
				}

				bool bActed = false;
				if (Carrier->IsKeeper())
				{
					bPassOpen = true;
					bActed = BestMate && BestPassScore >= static_cast<double>(AITuning.MinUrgentPassScore)
						&& Carrier->TryAIPassTo(*BestMate);
					PassedTo = bActed ? BestMate : nullptr;
					if (!bActed)
					{
						Carrier->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * .40, 0));
						bActed = true;
					}
				}
				else if (bSoloLocked)
				{
					// No hand returns left: keep soloing into space, otherwise pass or strike it off the hurley.
					const bool bKeepSoloing = !bClosePressure && !bLaneBlocked
						&& Carrier->GetSoloBalanceSec() < UHurlHandlingTuning::GetDefault().AILockedSoloMaxSec;
					const double PassBar = static_cast<double>(bKeepSoloing ? AITuning.PreferPassOverCarryScore : AITuning.MinUrgentPassScore);
					bPassOpen = true;
					if (BestMate && BestPassScore >= PassBar)
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
					if (!bActed && !bKeepSoloing)
					{
						Carrier->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * .40, 0));
					}
				}
				else if (!bClosePressure && CarryFrac < AITuning.PassUrgencyCarryFraction)
				{
					// Prefer carrying/soloing into open space or selecting crisp short/medium passes.
					bPassOpen = TimeOnBall >= AITuning.UnpressuredMinCarrySec;
					if (BestMate && BestPassScore >= static_cast<double>(AITuning.PreferPassOverCarryScore)
						&& TimeOnBall >= AITuning.UnpressuredMinCarrySec)
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
					else if (!bLaneBlocked && CarryFrac >= AITuning.SoloAttemptCarryFraction)
					{
						bActed = Carrier->TrySolo();
					}
					else if (bPressed && BestMate && BestPassScore >= static_cast<double>(AITuning.MinOpenPassScore)
						&& TimeOnBall >= AITuning.UnpressuredMinCarrySec)
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
				}
				else
				{
					// Under close pressure or approaching carry budget: offload to best visible option, solo if clear, or clear upfield.
					bPassOpen = true;
					if (BestMate && BestPassScore >= static_cast<double>(AITuning.MinUrgentPassScore))
					{
						bActed = Carrier->TryAIPassTo(*BestMate);
						PassedTo = bActed ? BestMate : nullptr;
					}
					if (!bActed && !bClosePressure)
					{
						bActed = Carrier->TrySolo();
					}
					if (!bActed && (CarryFrac >= AITuning.ForcedClearCarryFraction || bClosePressure))
					{
						Carrier->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * .40, 0));
					}
				}
			}
			if (bPassOpen)
			{
				NoteProCallDecision(*Carrier, PassedTo);
			}
			Rec.ActionCooldownSec = AI.ThinkRetryIntervalSec;
		}
	}
	GuideMatchSide(true, Ball, Carrier, DeltaSeconds);
	GuideMatchSide(false, Ball, Carrier, DeltaSeconds);
	ProDirector->TickPlay(DeltaSeconds);
	// In AI-vs-AI spectator sim, mirror a human tapping LB off-ball to track the active home chaser (no gameplay/AI impact).
	// A Be a Pro sim stays on the pro, as the human would.
	if (Controller->IsSimulationSpectator() && IsBeAPro())
	{
		if (AHurlingPlayer* Pro = GetProHurler(); Pro && Controller->GetCameraHurler() != Pro)
		{
			Controller->SelectHurler(*Pro, true);
		}
	}
	else if (Controller->IsSimulationSpectator() && (!Carrier || !Carrier->IsHome()) && MatchDirector->HomeChaser.IsValid())
	{
		const AHurlingPlayer* CurrentSpec = Controller->GetCameraHurler();
		if (!CurrentSpec || (CurrentSpec != MatchDirector->HomeChaser.Get()
			&& FVector::Dist2D(MatchDirector->HomeChaser->GetActorLocation(), Ball) + 600.0 < FVector::Dist2D(CurrentSpec->GetActorLocation(), Ball)))
		{
			Controller->SelectHurler(*MatchDirector->HomeChaser, true);
		}
	}
}

void AHurlingPracticeMode::GuideMatchSide(bool bHome, const FVector& Ball, AHurlingPlayer* Carrier, float DeltaSeconds)
{
	const auto& Team = GetMatchTeam(bHome);
	const bool bAttacking = Carrier && Carrier->IsHome() == bHome;
	const double Attack = AttackEnd(bHome);
	const auto* Receiver = Sliotar->GetReceiver();
	const FVector BallVelocity = Sliotar->GetFlightVelocity();
	const double Horizon = Ball.Z > 120 ? .55 : .18;
	// Defenders read a human lob's drop point instead of chasing the ball's line, so the drop can be contested.
	const AHurlingPlayer* Lobber = PlayResolver->GetPlannedRun().Passer.Get();
	const bool bReadLobDrop = PlayResolver->GetPlannedRun().bLob && PlayResolver->GetPlannedRun().bLaunched && Sliotar->GetState() == ESliotarState::Pass
		&& Lobber && Sliotar->GetLauncher() == Lobber && Lobber->IsHome() != bHome;
	const FVector Pursuit = Sliotar->GetPuckOutFlightOrigin() ? PlayResolver->PuckOutContestPoint()
		: Carrier ? Carrier->GetActorLocation() + Carrier->GetVelocity() * .15
		: bReadLobDrop ? InsidePitch(PlayResolver->GetPlannedRun().DropPoint)
		: Ball + (BallVelocity * Horizon).GetClampedToMaxSize2D(1450);
	auto& Chaser = bHome ? MatchDirector->HomeChaser : MatchDirector->AwayChaser;
	// Be a Pro: the human's teammates keep their roles. Only a hurler whose role spot is within his line's leash of the play
	// chases, supports or runs, and the AI never counts on the human to be the one pressing.
	const bool bDiscipline = bHome && IsBeAPro();
	const AHurlingPlayer* ProSkip = bDiscipline && GetProHurler() && GetProHurler()->IsPlayerControlled() ? GetProHurler() : nullptr;
	AHurlingPlayer* Nearest = bAttacking ? nullptr
		: bDiscipline ? NearestDisciplinedPlayer(bHome, Pursuit, Ball, bAttacking, Carrier, ProSkip, nullptr)
		: PlayResolver->NearestMatchPlayer(bHome, Pursuit);
	if (bDiscipline && Chaser.IsValid() && (Chaser.Get() == ProSkip || !IsWithinRoleLeash(*Chaser, Pursuit, Ball, bAttacking, Carrier)))
	{
		Chaser.Reset();
	}
	if (!Nearest || !Chaser.IsValid() || FVector::Dist2D(Nearest->GetActorLocation(), Pursuit) + 360.0
		< FVector::Dist2D(Chaser->GetActorLocation(), Pursuit))
	{
		Chaser = Nearest;
	}
	// Bring a second nearby player into contested breakdowns so midfield play forms realistic hurling clusters.
	AHurlingPlayer* SupportChaser = !bAttacking && Chaser.IsValid()
		? (bDiscipline ? NearestDisciplinedPlayer(bHome, Pursuit, Ball, bAttacking, Carrier, Chaser.Get(), ProSkip)
			: PlayResolver->NearestMatchPlayer(bHome, Pursuit, Chaser.Get())) : nullptr;
	if (SupportChaser && (SupportChaser->IsPlayerControlled()
		|| FVector::DistSquared2D(SupportChaser->GetActorLocation(), Pursuit) > FMath::Square(1650.0)))
	{
		SupportChaser = nullptr;
	}
	AHurlingPlayer* Outlet[2] = {};
	FVector Runs[2];
	if (bAttacking)
	{
		for (int32 Side = 0; Side < 2; ++Side)
		{
			Runs[Side] = InsidePitch(Ball + FVector(Attack * (Side == 0 ? 1080.0 : -370.0), Side == 0 ? -1040.0 : 1210.0, 0));
			double Best = FMath::Square(2450.0);
			for (AHurlingPlayer* Candidate : Team)
			{
				if (Candidate == Carrier || Candidate->IsKeeper() || Candidate->IsPlayerControlled() || Candidate == Outlet[0]
					|| (bDiscipline && !IsWithinRoleLeash(*Candidate, Runs[Side], Ball, bAttacking, Carrier)))
				{
					continue;
				}
				const double Cost = FVector::DistSquared2D(Candidate->GetActorLocation(), Runs[Side]);
				if (Cost < Best)
				{
					Best = Cost;
					Outlet[Side] = Candidate;
				}
			}
		}
	}
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const FHurlAIDifficultyPreset& AI = AITuning.GetPreset(MatchState->MatchOptions.Difficulty);
	TArray<const AHurlingPlayer*, TInlineAllocator<6>> AssignedMarks;
	for (int32 Index = 0; Index < Team.Num(); ++Index)
	{
		AHurlingPlayer* Player = Team[Index];
		if (Player->IsPlayerControlled())
		{
			continue;
		}
		const FVector Position = Player->GetActorLocation();
		if (Player == Carrier)
		{
			FVector DriveDir = FVector(Attack, -FMath::Clamp(Position.Y / 3000.0, -0.45, 0.45), 0.0).GetSafeNormal2D();
			const AHurlingPlayer* ClosestDef = PlayResolver->NearestMatchPlayer(!bHome, Position);
			double ClosestDefDistCm = 10000.0;
			if (ClosestDef)
			{
				ClosestDefDistCm = FVector::Dist2D(Position, ClosestDef->GetActorLocation());
				if (ClosestDefDistCm < static_cast<double>(AITuning.CarrierEvadeRadiusCm))
				{
					// Break away from the nearest marker into open grass instead of running into their tackle.
					const FVector AwayFromDef = (Position - ClosestDef->GetActorLocation()).GetSafeNormal2D();
					const double EvadeBlend = 1.0 - (ClosestDefDistCm / FMath::Max(static_cast<double>(AITuning.CarrierEvadeRadiusCm), 1.0));
					const double SidelineBias = Position.Y >= 0.0 ? -1.0 : 1.0;
					const FVector OpenSide(0.0, SidelineBias * 0.45, 0.0);
					DriveDir = (DriveDir + (AwayFromDef + OpenSide) * (static_cast<double>(AITuning.CarrierEvadeWeight) * EvadeBlend)).GetSafeNormal2D();
				}
			}
			const FVector CarrierDest = InsidePitch(Position + DriveDir * 950.0);
			const bool bEvadingCloseDef = ClosestDefDistCm < static_cast<double>(AITuning.CarrierEvadeRadiusCm);
			const bool bCarrierSprint = (bEvadingCloseDef || ClosestDefDistCm > static_cast<double>(AITuning.CarryLaneClearDistCm))
				&& Player->GetStamina() >= (bEvadingCloseDef ? AITuning.StaminaSprintResumeThreshold : AITuning.AISprintCarrierMinStamina);
			Player->GuideTo(CarrierDest, AITuning.CarrierBasePace, false, DeltaSeconds, bCarrierSprint);
			continue;
		}
		if (PlayResolver->IsPlannedRunActive(*Player))
		{
			// Through ball or lob receiver: the run he started (or kept) on the release, timed to meet the ball in stride.
			PlayResolver->TickPlannedRun(*Player, DeltaSeconds);
			continue;
		}
		if (Player == Receiver)
		{
			FVector TrackTarget = PlayResolver->GetPassRunTarget();
			if (Sliotar->GetState() == ESliotarState::Pass)
			{
				const FVector LiveIntercept = InsidePitch(Ball + FVector(BallVelocity.X, BallVelocity.Y, 0.0) * static_cast<double>(AITuning.ReceiverFlightTrackHorizonSec));
				TrackTarget = FMath::Lerp(PlayResolver->GetPassRunTarget(), LiveIntercept, static_cast<double>(AITuning.ReceiverLiveBallTrackWeight));
			}
			const bool bReceiverSprint = FVector::Dist2D(Position, TrackTarget) > static_cast<double>(AITuning.AISprintMinDistanceCm);
			Player->GuideTo(TrackTarget, AITuning.ReceiverRunPace, false, DeltaSeconds, bReceiverSprint);
			continue;
		}
		if (Player->IsKeeper())
		{
			double Cover = FMath::Clamp(Ball.Y * .18, -245.0, 245.0);
			double Depth = -KeeperLine * Attack;
			if (Sliotar->GetState() == ESliotarState::Shot && BallVelocity.X * Attack < -300)
			{
				const double Travel = FMath::Clamp((Depth - Ball.X) / BallVelocity.X, 0.0, 1.5);
				Cover = FMath::Clamp(Ball.Y + Travel * BallVelocity.Y, -245.0, 245.0);
				if (PlayResolver->GetKeeperRead().Keeper.Get() == Player)
				{
					// Hold the set position until he reacts, then step toward the lane within his visible correction.
					const UHurlStrikeTuning& Strike = UHurlStrikeTuning::GetDefault();
					const bool bReacted = GetWorld()->GetTimeSeconds() - PlayResolver->GetKeeperRead().StruckAt
						>= Strike.ComputeKeeperReactionSec(GetStrikeSkillFactor());
					const double Correction = static_cast<double>(Strike.KeeperLaneCorrectionCm);
					Cover = bReacted ? FMath::Clamp(Cover, PlayResolver->GetKeeperRead().KeeperY - Correction, PlayResolver->GetKeeperRead().KeeperY + Correction)
						: PlayResolver->GetKeeperRead().KeeperY;
				}
			}
			if (Sliotar->GetState() == ESliotarState::Loose && IsKeeperPickupArea(Ball, -Attack))
			{
				Depth = Ball.X;
				Cover = Ball.Y;
			}
			Player->GuideTo(FVector(Depth, Cover, 0), AITuning.KeeperCoverPace, true, DeltaSeconds, false);
			continue;
		}
		if (Player == Chaser.Get())
		{
			if (Carrier && Carrier->GetFeintState().ShouldFreezeDefender(Carrier->GetActorLocation(), Position))
			{
				// Dummy strike feint caught the defender flat-footed!
				Player->GuideTo(Position, 0.f, true, DeltaSeconds, false);
				continue;
			}
			const FVector ChaseTarget = InsidePitch(Pursuit);
			const double ChaseDistCm = FVector::Dist2D(Position, ChaseTarget);
			const double MinChaseSprintCm = Carrier
				? static_cast<double>(AITuning.AIDefenderJockeyDistCm)
				: static_cast<double>(AITuning.AISprintMinDistanceCm);
			const bool bChaseSprint = ChaseDistCm > MinChaseSprintCm
				&& ChaseDistCm < static_cast<double>(AITuning.AISprintChaseMaxDistanceCm * AI.SprintAggression);
			Player->GuideTo(ChaseTarget, AI.ChasePace, false, DeltaSeconds, bChaseSprint);
			if (Carrier)
			{
				const double GapSq = FVector::DistSquared2D(Position, Ball);
				bool bJostleDispossessed = false;
				if (GapSq < FMath::Square(FHurlingJostleState::EngageDistanceCm))
				{
					bJostleDispossessed = Carrier->TickJostleWith(*Player, DeltaSeconds);
				}
				const bool bCarrierPastGather = Carrier->IsPlayerControlled()
					|| Carrier->GetAITimeOnBall() >= AITuning.AITackleMinCarrierHoldSec;
				if (!bJostleDispossessed && bCarrierPastGather)
				{
					// Phase 6: the same ball-state rules as the human: press the hand, flick the solo, hook or block the toss.
					Player->TickAITackle(*Carrier, DeltaSeconds, AI, MatchAIRng);
				}
				else
				{
					Player->ResetAITackle();
				}
			}
			else
			{
				Player->ResetAITackle();
			}
			continue;
		}
		if (Player == SupportChaser)
		{
			const double SideSign = Position.Y >= Pursuit.Y ? 1.0 : -1.0;
			const FVector SupportSpot = InsidePitch(Pursuit + FVector(-Attack * 180.0, SideSign * 210.0, 0.0));
			const double SupportDistCm = FVector::Dist2D(Position, SupportSpot);
			const bool bSupportSprint = SupportDistCm > static_cast<double>(AITuning.AISprintMinDistanceCm)
				&& SupportDistCm < static_cast<double>(AITuning.AISprintSupportMaxDistanceCm * AI.SprintAggression);
			Player->GuideTo(SupportSpot, AI.ChasePace * AITuning.SupportChaserPaceScale, false, DeltaSeconds, bSupportSprint);
			continue;
		}
		if (Player == Outlet[0] || Player == Outlet[1])
		{
			const FVector RunSpot = Runs[Player == Outlet[0] ? 0 : 1];
			const bool bOutletSprint = FVector::Dist2D(Position, RunSpot) > static_cast<double>(AITuning.AISprintOutletMinDistanceCm);
			Player->GuideTo(RunSpot, AITuning.OutletRunPace, false, DeltaSeconds, bOutletSprint);
			continue;
		}
		const FVector ShapeDest = InsidePitch(ComputeMatchShape(bHome, Index, Ball, bAttacking, Carrier, &AssignedMarks));
		const bool bInLane = !bAttacking && FVector::DistSquared2D(Position, Ball) < FMath::Square(1200.0);
		const bool bRecoverSprint = !bAttacking && !bInLane
			&& ((Position.X - ShapeDest.X) * Attack) > static_cast<double>(AITuning.AISprintRecoverThresholdCm);
		Player->GuideTo(ShapeDest, bAttacking ? AITuning.ShapeAttackPace : AITuning.ShapeDefendPace, bInLane, DeltaSeconds, bRecoverSprint);
	}
	if (bDiscipline)
	{
		// Where the pro's role wants him: his slot in the same shape, marking a rival the AI defenders left free.
		if (const AHurlingPlayer* Pro = GetProHurler())
		{
			const int32 ProIndex = Team.IndexOfByKey(Pro);
			if (ProIndex != INDEX_NONE)
			{
				TArray<const AHurlingPlayer*, TInlineAllocator<6>> FreeMarks = AssignedMarks;
				ProDirector->SetRoleTarget(InsidePitch(ComputeMatchShape(bHome, ProIndex, Ball, bAttacking, Carrier, &FreeMarks)));
			}
		}
	}
}

FVector AHurlingPracticeMode::ComputeMatchShape(bool bHome, int32 Index, const FVector& Ball, bool bAttacking,
	const AHurlingPlayer* Carrier, TArray<const AHurlingPlayer*, TInlineAllocator<6>>* AssignedMarks) const
{
	const double Attack = AttackEnd(bHome);
	FVector Shape = Formation(Index, Attack);
	const double Shift = FMath::Clamp(Ball.X * .68 + (bAttacking ? 540.0 : -310.0) * Attack, -4200.0, 4200.0);
	// Compress the unit toward the end in play instead of stacking several lines on one point.
	Shape.X = Shape.X * (1.0 - FMath::Abs(Shift) * .000071) + Shift;
	Shape.Y = Shape.Y * .86 + Ball.Y * .26;
	if (AssignedMarks && !bAttacking && Index <= 6 && Ball.X * Attack < -900)
	{
		const AHurlingPlayer* Mark = nullptr;
		double Best = FMath::Square(1550.0);
		for (const AHurlingPlayer* Candidate : GetMatchTeam(!bHome))
		{
			if (Candidate != Carrier && !Candidate->IsKeeper() && !AssignedMarks->Contains(Candidate))
			{
				const double Cost = FVector::DistSquared2D(Candidate->GetActorLocation(), Shape);
				if (Cost < Best)
				{
					Mark = Candidate;
					Best = Cost;
				}
			}
		}
		if (Mark)
		{
			AssignedMarks->Add(Mark);
			const FVector GoalSide = Mark->GetActorLocation() - FVector(Attack * 260.0, 0, 0);
			Shape = FMath::Lerp(Shape, GoalSide, .54);
		}
	}
	return Shape;
}

FVector AHurlingPracticeMode::GetRoleSpot(bool bHome, int32 Index) const
{
	const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr;
	const FVector Ball = Sliotar ? Sliotar->GetActorLocation() : FVector::ZeroVector;
	return InsidePitch(ComputeMatchShape(bHome, Index, Ball, Carrier && Carrier->IsHome() == bHome, Carrier, nullptr));
}

bool AHurlingPracticeMode::IsWithinRoleLeash(const AHurlingPlayer& Player, const FVector& Position, const FVector& Ball,
	bool bAttacking, const AHurlingPlayer* Carrier) const
{
	const bool bHome = Player.IsHome();
	const int32 Index = GetMatchTeam(bHome).IndexOfByKey(&Player);
	if (Index == INDEX_NONE)
	{
		return true;
	}
	const FVector Spot = ComputeMatchShape(bHome, Index, Ball, bAttacking, Carrier, nullptr);
	return FVector::DistSquared2D(Spot, Position) <= FMath::Square(static_cast<double>(UHurlBeAProTuning::GetDefault().GetRoleLeashCm(Player.GetShirtNumber())));
}

AHurlingPlayer* AHurlingPracticeMode::NearestDisciplinedPlayer(bool bHome, const FVector& Position, const FVector& Ball,
	bool bAttacking, const AHurlingPlayer* Carrier, const AHurlingPlayer* SkipA, const AHurlingPlayer* SkipB) const
{
	AHurlingPlayer* Best = nullptr;
	AHurlingPlayer* Fallback = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	double FallbackDistance = TNumericLimits<double>::Max();
	for (AHurlingPlayer* Player : GetMatchTeam(bHome))
	{
		if (!IsValid(Player) || Player == SkipA || Player == SkipB || Player->IsKeeper())
		{
			continue;
		}
		const double Distance = FVector::DistSquared2D(Player->GetActorLocation(), Position);
		if (Distance < FallbackDistance)
		{
			FallbackDistance = Distance;
			Fallback = Player;
		}
		if (Distance < BestDistance && IsWithinRoleLeash(*Player, Position, Ball, bAttacking, Carrier))
		{
			BestDistance = Distance;
			Best = Player;
		}
	}
	// Nobody's role reaches the play: the nearest still goes, so a loose ball is never left alone.
	return Best ? Best : Fallback;
}

// ============================================================================================================
// Phase 7: Be a Pro
// ============================================================================================================
AHurlingPlayer* AHurlingPracticeMode::GetProHurler() const
{
	return ProDirector->GetProHurler();
}

bool AHurlingPracticeMode::CallForPass(AHurlingPlayer& Caller)
{
	return ProDirector->CallForPass(Caller);
}

bool AHurlingPracticeMode::IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const
{
	return ProDirector->IsHearingProCall(Passer, Candidate);
}

void AHurlingPracticeMode::NoteProCallDecision(const AHurlingPlayer& Carrier, const AHurlingPlayer* PassedTo)
{
	ProDirector->NoteProCallDecision(Carrier, PassedTo);
}

float AHurlingPracticeMode::GetProRating() const
{
	return ProDirector->GetProRating();
}

void AHurlingPracticeMode::SetBeAPro(AHurlingPracticeController& Controller, bool bEnable, int32 ShirtNumber)
{
	const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
	MatchState->MatchOptions.bBeAPro = bEnable;
	if (Pro.IsSelectableShirt(ShirtNumber))
	{
		MatchState->MatchOptions.ProShirt = ShirtNumber;
	}
	if (IsSetup())
	{
		return;
	}
	if (IsMatch())
	{
		MatchDirector->ResetMatch(Controller);
	}
	else
	{
		SetDrill(Controller, EPracticeDrill::Match);
	}
}

