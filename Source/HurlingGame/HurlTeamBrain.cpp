#include "HurlTeamBrain.h"

#include "Engine/World.h"
#include "HurlAIAgentComponent.h"
#include "HurlAITuning.h"
#include "HurlBeAProTuning.h"
#include "HurlHandlingTuning.h"
#include "HurlMatchRules.h"
#include "HurlPlayResolver.h"
#include "HurlProDirector.h"
#include "HurlStrikeTuning.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.h"

namespace
{
	using HurlMatchRules::InsidePitch;
	using HurlingMatch::Formation;
	using HurlingPractice::KeeperLine;
	using HurlingPractice::IsKeeperPickupArea;
	using HurlingMatch::ERestart;
	using HurlingPractice::GoalLine;
	using HurlingPractice::GoalHalfWidth;
	using HurlingPractice::BallRadius;
}

void UHurlTeamBrain::TakeSetPiece(AHurlingPlayer* Taker)
{
	LastDecideFrame = GFrameCounter;
	Taker->GetAIAgent()->CancelShotCharge();
	const double Attack = Taker->AttackEnd();
	const FVector At = Taker->GetActorLocation();
	const FVector TowardGoal = (FVector(GoalLine * Attack, 0, 0) - At).GetSafeNormal2D();
	const bool bPenalty = MatchState->GetReadySetPiece() == ERestart::Penalty;
	const bool bShoot = bPenalty || ((MatchState->GetReadySetPiece() == ERestart::Free || MatchState->GetReadySetPiece() == ERestart::SixtyFive)
		&& GoalLine - At.X * Attack < UHurlAITuning::GetDefault().SetPieceShotMaxRangeCm && TowardGoal.X * Attack > UHurlAITuning::GetDefault().SetPieceShotMinForwardDot);
	const float SetPiecePower = !bShoot ? 0.f : bPenalty ? UHurlAITuning::GetDefault().GoalShotPower
		: UHurlStrikeTuning::GetDefault().SolveAIPointPower(Sliotar->GetActorLocation(), TowardGoal, Attack,
			Taker->GetCurrentStrikeStance(), GetWorld()->GetGravityZ());
	if (!bShoot || !Taker->GetAIAgent()->TryAIShot(TowardGoal, SetPiecePower, bPenalty))
	{
		const FVector Aim = FVector(Attack, -FMath::Clamp(At.Y / UHurlAITuning::GetDefault().SetPieceAimLateralSpanCm, -1.0, 1.0), 0).GetSafeNormal2D();
		if (!Taker->GetAIAgent()->TryAIPass(Aim))
		{
			Taker->GetAIAgent()->ClearToward(At + Aim * UHurlAITuning::GetDefault().SetPieceClearDistCm);
		}
	}
}

void UHurlTeamBrain::TickScans(float DeltaSeconds, double NowSec, const FHurlAIDifficultyPreset& AI, const UHurlAITuning& AITuning)
{
	LastScanFrame = GFrameCounter;
	const bool bSide = IsHomeSide();
	const auto& Squad = GetMatchTeam(bSide);
	for (AHurlingPlayer* Hurler : Squad)
	{
		if (IsValid(Hurler) && !Hurler->IsPlayerControlled())
		{
			Hurler->GetAIAgent()->TickAIScan(DeltaSeconds, NowSec, Squad, AI, AITuning, AIRng());
		}
	}
}

void UHurlTeamBrain::DecideCarrier(AHurlingPlayer* Carrier, float DeltaSeconds, double NowSec, const FHurlAIDifficultyPreset& AI,
	const UHurlAITuning& AITuning)
{
	LastDecideFrame = GFrameCounter;
	// If carrier acquired the ball outside OnCollection (e.g., direct GiveTo in a test), seed a clean reception.
	if (Carrier->GetAIAgent()->GetAIReceptionState().Kind == EHurlReceptionKind::None)
	{
		const AHurlingPlayer* ImmediateOpp = PlayResolver->NearestMatchPlayer(!Carrier->IsHome(), Carrier->GetActorLocation(), nullptr, FVector::ZeroVector, true);
		const bool bUnderPress = ImmediateOpp
			&& FVector::DistSquared2D(Carrier->GetActorLocation(), ImmediateOpp->GetActorLocation())
				<= FMath::Square(static_cast<double>(AITuning.ControlPressureRadiusCm));
		Carrier->GetAIAgent()->BeginAIReception(EHurlReceptionKind::CleanCatch, NowSec, bUnderPress, false, 0.f, AI, AITuning);
	}
	Carrier->GetAIAgent()->TickAIReception(DeltaSeconds);
	FHurlAIReceptionState& Rec = Carrier->GetAIAgent()->GetMutableAIReceptionState();

	const double Attack = Carrier->AttackEnd();
	const FVector Position = Carrier->GetActorLocation();
	const FVector CarrierFwd = Carrier->GetActorForwardVector().GetSafeNormal2D();
	const double Range = GoalLine - Position.X * Attack;
	const FVector AimGoal = (FVector(GoalLine * Attack, 0, 0) - Position).GetSafeNormal2D();
	const AHurlingPlayer* Pressure = PlayResolver->NearestMatchPlayer(!Carrier->IsHome(), Position, nullptr, FVector::ZeroVector, true);
	const double NearestOppCm = Pressure ? FVector::Dist2D(Position, Pressure->GetActorLocation()) : AITuning.NoOpponentDistanceCm;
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
			FirstTimeMate = PlayResolver->FindBestAIPassTarget(*Carrier, MateScore);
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
			if (Prob > 0.f && AIRng().GetFraction() < Prob)
			{
				Rec.bFirstTimeStrikeApproved = true;
				if (bFirstTimeShoot)
				{
					const bool bGoal = Range < static_cast<double>(AITuning.GoalAttemptRangeCm)
						&& FMath::Abs(Position.Y) < static_cast<double>(bPressed ? AITuning.GoalAttemptMaxYPressuredCm : AITuning.GoalAttemptMaxYUnpressuredCm);
					Carrier->GetAIAgent()->TryAIShot(AimGoal, bGoal ? AITuning.GoalShotPower : PointPower(), bGoal);
				}
				else if (FirstTimeMate)
				{
					Carrier->GetAIAgent()->TryAIPassTo(*FirstTimeMate);
				}
				Rec.ActionCooldownSec = AI.ThinkRetryIntervalSec;
			}
		}
	}

	// Normal action evaluation ONLY after both control phase and decision phase have completed. A carrier out of
	// hand returns is still deciding while it solos, because it can only play the ball off the hurley.
	const bool bSoloLocked = Sliotar->GetState() == ESliotarState::Solo && MatchState->GetCarry().ReturnsLeft() == 0;
	if ((Sliotar->GetState() == ESliotarState::Carried || bSoloLocked) && Carrier->GetAIAgent()->IsAIReadyToAct() && Rec.ActionCooldownSec <= 0.f)
	{
		const bool bShotAngle = Range > static_cast<double>(AITuning.ShotMinRangeCm)
			&& AimGoal.X * Attack > static_cast<double>(AITuning.ShotMinForwardDot);
		const bool bGoal = Range < static_cast<double>(AITuning.GoalAttemptRangeCm)
			&& FMath::Abs(Position.Y) < static_cast<double>(bPressed ? AITuning.GoalAttemptMaxYPressuredCm : AITuning.GoalAttemptMaxYUnpressuredCm);
		const bool bPresetRange = Range < static_cast<double>(AI.PointRangeCm);
		const float Power = bShotAngle && !bGoal && (bPresetRange || !bPressed) ? PointPower() : 1.f;
		const bool bInRange = bShotAngle && (bPresetRange || (!bGoal && LongPointOn(Power)));
		const bool bShot = bInRange && (!bPressed || Range < static_cast<double>(AITuning.PressuredShotMaxRangeCm))
			&& Carrier->GetAIAgent()->TryAIShot(AimGoal, bGoal ? AITuning.GoalShotPower : Power, bGoal);
		// Be a Pro: whether passing was open to him on this decision (a call he heard is weighed now) and who he passed to.
		bool bPassOpen = bShot;
		const AHurlingPlayer* PassedTo = nullptr;

		if (!bShot)
		{
			double BestPassScore = -1.e6;
			AHurlingPlayer* BestMate = PlayResolver->FindBestAIPassTarget(*Carrier, BestPassScore);
			const float CarryFrac = MatchState->GetCarry().Fraction();
			const float TimeOnBall = Carrier->GetAIAgent()->GetAITimeOnBall();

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
					&& FVector::DotProduct(UpfieldDir, ToOpp.GetSafeNormal2D()) > AITuning.CarryLaneBlockMinDot)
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
					&& Carrier->GetAIAgent()->TryAIPassTo(*BestMate);
				PassedTo = bActed ? BestMate : nullptr;
				if (!bActed)
				{
					Carrier->GetAIAgent()->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * AITuning.ClearCentreFactor, 0));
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
					bActed = Carrier->GetAIAgent()->TryAIPassTo(*BestMate);
					PassedTo = bActed ? BestMate : nullptr;
				}
				if (!bActed && !bKeepSoloing)
				{
					Carrier->GetAIAgent()->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * AITuning.ClearCentreFactor, 0));
				}
			}
			else if (!bClosePressure && CarryFrac < AITuning.PassUrgencyCarryFraction)
			{
				// Prefer carrying/soloing into open space or selecting crisp short/medium passes.
				bPassOpen = TimeOnBall >= AITuning.UnpressuredMinCarrySec;
				if (BestMate && BestPassScore >= static_cast<double>(AITuning.PreferPassOverCarryScore)
					&& TimeOnBall >= AITuning.UnpressuredMinCarrySec)
				{
					bActed = Carrier->GetAIAgent()->TryAIPassTo(*BestMate);
					PassedTo = bActed ? BestMate : nullptr;
				}
				else if (!bLaneBlocked && CarryFrac >= AITuning.SoloAttemptCarryFraction)
				{
					bActed = Carrier->GetAIAgent()->TrySolo();
				}
				else if (bPressed && BestMate && BestPassScore >= static_cast<double>(AITuning.MinOpenPassScore)
					&& TimeOnBall >= AITuning.UnpressuredMinCarrySec)
				{
					bActed = Carrier->GetAIAgent()->TryAIPassTo(*BestMate);
					PassedTo = bActed ? BestMate : nullptr;
				}
			}
			else
			{
				// Under close pressure or approaching carry budget: offload to best visible option, solo if clear, or clear upfield.
				bPassOpen = true;
				if (BestMate && BestPassScore >= static_cast<double>(AITuning.MinUrgentPassScore))
				{
					bActed = Carrier->GetAIAgent()->TryAIPassTo(*BestMate);
					PassedTo = bActed ? BestMate : nullptr;
				}
				if (!bActed && !bClosePressure)
				{
					bActed = Carrier->GetAIAgent()->TrySolo();
				}
				if (!bActed && (CarryFrac >= AITuning.ForcedClearCarryFraction || bClosePressure))
				{
					Carrier->GetAIAgent()->ClearToward(Position + FVector(Attack * static_cast<double>(AITuning.ClearForwardDistCm), -Position.Y * AITuning.ClearCentreFactor, 0));
				}
			}
		}
		if (bPassOpen)
		{
			ProDirector->NoteProCallDecision(*Carrier, PassedTo);
		}
		Rec.ActionCooldownSec = AI.ThinkRetryIntervalSec;
	}
}

void UHurlTeamBrain::GuideSide(const FVector& Ball, AHurlingPlayer* Carrier, float DeltaSeconds)
{
	LastGuideFrame = GFrameCounter;
	const bool bHome = IsHomeSide();
	const auto& Team = GetMatchTeam(bHome);
	const bool bAttacking = Carrier && Carrier->IsHome() == bHome;
	const double Attack = AttackEnd(bHome);
	const auto* Receiver = Sliotar->GetReceiver();
	const FVector BallVelocity = Sliotar->GetFlightVelocity();
	const double Horizon = Ball.Z > UHurlAITuning::GetDefault().PursuitHighBallHeightCm ? UHurlAITuning::GetDefault().PursuitHighBallHorizonSec : UHurlAITuning::GetDefault().PursuitLowBallHorizonSec;
	// Defenders read a human lob's drop point instead of chasing the ball's line, so the drop can be contested.
	const AHurlingPlayer* Lobber = PlayResolver->GetPlannedRun().Passer.Get();
	const bool bReadLobDrop = PlayResolver->GetPlannedRun().bLob && PlayResolver->GetPlannedRun().bLaunched && Sliotar->GetState() == ESliotarState::Pass
		&& Lobber && Sliotar->GetLauncher() == Lobber && Lobber->IsHome() != bHome;
	const FVector Pursuit = Sliotar->GetPuckOutFlightOrigin() ? PlayResolver->PuckOutContestPoint()
		: Carrier ? Carrier->GetActorLocation() + Carrier->GetVelocity() * UHurlAITuning::GetDefault().PursuitCarrierLeadSec
		: bReadLobDrop ? InsidePitch(PlayResolver->GetPlannedRun().DropPoint)
		: Ball + (BallVelocity * Horizon).GetClampedToMaxSize2D(UHurlAITuning::GetDefault().PursuitMaxLeadCm);
	auto& Chaser = ActiveChaser;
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
	if (!Nearest || !Chaser.IsValid() || FVector::Dist2D(Nearest->GetActorLocation(), Pursuit) + UHurlAITuning::GetDefault().ChaserSwitchHysteresisCm
		< FVector::Dist2D(Chaser->GetActorLocation(), Pursuit))
	{
		Chaser = Nearest;
	}
	// Bring a second nearby player into contested breakdowns so midfield play forms realistic hurling clusters.
	AHurlingPlayer* SupportChaser = !bAttacking && Chaser.IsValid()
		? (bDiscipline ? NearestDisciplinedPlayer(bHome, Pursuit, Ball, bAttacking, Carrier, Chaser.Get(), ProSkip)
			: PlayResolver->NearestMatchPlayer(bHome, Pursuit, Chaser.Get())) : nullptr;
	if (SupportChaser && (SupportChaser->IsPlayerControlled()
		|| FVector::DistSquared2D(SupportChaser->GetActorLocation(), Pursuit) > FMath::Square(UHurlAITuning::GetDefault().SupportChaserMaxRangeCm)))
	{
		SupportChaser = nullptr;
	}
	AHurlingPlayer* Outlet[2] = {};
	FVector Runs[2];
	if (bAttacking)
	{
		for (int32 Side = 0; Side < 2; ++Side)
		{
			Runs[Side] = InsidePitch(Ball + FVector(Attack * (Side == 0 ? UHurlAITuning::GetDefault().OutletForwardRunDepthCm : UHurlAITuning::GetDefault().OutletSupportRunDepthCm), Side == 0 ? UHurlAITuning::GetDefault().OutletForwardRunLateralCm : UHurlAITuning::GetDefault().OutletSupportRunLateralCm, 0));
			double Best = FMath::Square(UHurlAITuning::GetDefault().OutletSearchRadiusCm);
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
	const FHurlAIDifficultyPreset& AI = AITuning.GetPreset(MatchState->GetMatchOptions().Difficulty);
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
			FVector DriveDir = FVector(Attack, -FMath::Clamp(Position.Y / AITuning.CarrierDriveLateralSpanCm, -AITuning.CarrierDriveMaxLateral, AITuning.CarrierDriveMaxLateral), 0.0).GetSafeNormal2D();
			const AHurlingPlayer* ClosestDef = PlayResolver->NearestMatchPlayer(!bHome, Position);
			double ClosestDefDistCm = AITuning.NoOpponentDistanceCm;
			if (ClosestDef)
			{
				ClosestDefDistCm = FVector::Dist2D(Position, ClosestDef->GetActorLocation());
				if (ClosestDefDistCm < static_cast<double>(AITuning.CarrierEvadeRadiusCm))
				{
					// Break away from the nearest marker into open grass instead of running into their tackle.
					const FVector AwayFromDef = (Position - ClosestDef->GetActorLocation()).GetSafeNormal2D();
					const double EvadeBlend = 1.0 - (ClosestDefDistCm / FMath::Max(static_cast<double>(AITuning.CarrierEvadeRadiusCm), 1.0));
					const double SidelineBias = Position.Y >= 0.0 ? -1.0 : 1.0;
					const FVector OpenSide(0.0, SidelineBias * AITuning.CarrierEvadeOpenSideLateral, 0.0);
					DriveDir = (DriveDir + (AwayFromDef + OpenSide) * (static_cast<double>(AITuning.CarrierEvadeWeight) * EvadeBlend)).GetSafeNormal2D();
				}
			}
			const FVector CarrierDest = InsidePitch(Position + DriveDir * AITuning.CarrierDriveLookAheadCm);
			const bool bEvadingCloseDef = ClosestDefDistCm < static_cast<double>(AITuning.CarrierEvadeRadiusCm);
			const bool bCarrierSprint = (bEvadingCloseDef || ClosestDefDistCm > static_cast<double>(AITuning.CarryLaneClearDistCm))
				&& Player->GetStamina() >= (bEvadingCloseDef ? AITuning.StaminaSprintResumeThreshold : AITuning.AISprintCarrierMinStamina);
			Player->GetAIAgent()->GuideTo(CarrierDest, AITuning.CarrierBasePace, false, DeltaSeconds, bCarrierSprint);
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
			Player->GetAIAgent()->GuideTo(TrackTarget, AITuning.ReceiverRunPace, false, DeltaSeconds, bReceiverSprint);
			continue;
		}
		if (Player->IsKeeper())
		{
			double Cover = FMath::Clamp(Ball.Y * AITuning.KeeperCoverBallYFactor, -AITuning.KeeperCoverMaxYCm, AITuning.KeeperCoverMaxYCm);
			double Depth = -KeeperLine * Attack;
			if (Sliotar->GetState() == ESliotarState::Shot && BallVelocity.X * Attack < -AITuning.KeeperShotReadMinSpeedCmS)
			{
				const double Travel = FMath::Clamp((Depth - Ball.X) / BallVelocity.X, 0.0, AITuning.KeeperShotReadMaxTravelSec);
				Cover = FMath::Clamp(Ball.Y + Travel * BallVelocity.Y, -AITuning.KeeperCoverMaxYCm, AITuning.KeeperCoverMaxYCm);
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
			Player->GetAIAgent()->GuideTo(FVector(Depth, Cover, 0), AITuning.KeeperCoverPace, true, DeltaSeconds, false);
			continue;
		}
		if (Player == Chaser.Get())
		{
			if (Carrier && Carrier->GetFeintState().ShouldFreezeDefender(Carrier->GetActorLocation(), Position))
			{
				// Dummy strike feint caught the defender flat-footed!
				Player->GetAIAgent()->GuideTo(Position, 0.f, true, DeltaSeconds, false);
				continue;
			}
			const FVector ChaseTarget = InsidePitch(Pursuit);
			const double ChaseDistCm = FVector::Dist2D(Position, ChaseTarget);
			const double MinChaseSprintCm = Carrier
				? static_cast<double>(AITuning.AIDefenderJockeyDistCm)
				: static_cast<double>(AITuning.AISprintMinDistanceCm);
			const bool bChaseSprint = ChaseDistCm > MinChaseSprintCm
				&& ChaseDistCm < static_cast<double>(AITuning.AISprintChaseMaxDistanceCm * AI.SprintAggression);
			Player->GetAIAgent()->GuideTo(ChaseTarget, AI.ChasePace, false, DeltaSeconds, bChaseSprint);
			if (Carrier)
			{
				const double GapSq = FVector::DistSquared2D(Position, Ball);
				bool bJostleDispossessed = false;
				if (GapSq < FMath::Square(FHurlingJostleState::EngageDistanceCm))
				{
					bJostleDispossessed = Carrier->TickJostleWith(*Player, DeltaSeconds);
				}
				const bool bCarrierPastGather = Carrier->IsPlayerControlled()
					|| Carrier->GetAIAgent()->GetAITimeOnBall() >= AITuning.AITackleMinCarrierHoldSec;
				if (!bJostleDispossessed && bCarrierPastGather)
				{
					// Phase 6: the same ball-state rules as the human: press the hand, flick the solo, hook or block the toss.
					Player->GetAIAgent()->TickAITackle(*Carrier, DeltaSeconds, AI, AIRng());
				}
				else
				{
					Player->GetAIAgent()->ResetAITackle();
				}
			}
			else
			{
				Player->GetAIAgent()->ResetAITackle();
			}
			continue;
		}
		if (Player == SupportChaser)
		{
			const double SideSign = Position.Y >= Pursuit.Y ? 1.0 : -1.0;
			const FVector SupportSpot = InsidePitch(Pursuit + FVector(-Attack * AITuning.SupportSpotDepthCm, SideSign * AITuning.SupportSpotLateralCm, 0.0));
			const double SupportDistCm = FVector::Dist2D(Position, SupportSpot);
			const bool bSupportSprint = SupportDistCm > static_cast<double>(AITuning.AISprintMinDistanceCm)
				&& SupportDistCm < static_cast<double>(AITuning.AISprintSupportMaxDistanceCm * AI.SprintAggression);
			Player->GetAIAgent()->GuideTo(SupportSpot, AI.ChasePace * AITuning.SupportChaserPaceScale, false, DeltaSeconds, bSupportSprint);
			continue;
		}
		if (Player == Outlet[0] || Player == Outlet[1])
		{
			const FVector RunSpot = Runs[Player == Outlet[0] ? 0 : 1];
			const bool bOutletSprint = FVector::Dist2D(Position, RunSpot) > static_cast<double>(AITuning.AISprintOutletMinDistanceCm);
			Player->GetAIAgent()->GuideTo(RunSpot, AITuning.OutletRunPace, false, DeltaSeconds, bOutletSprint);
			continue;
		}
		const FVector ShapeDest = InsidePitch(ComputeMatchShape(bHome, Index, Ball, bAttacking, Carrier, &AssignedMarks));
		const bool bInLane = !bAttacking && FVector::DistSquared2D(Position, Ball) < FMath::Square(AITuning.ShapeInLaneRadiusCm);
		const bool bRecoverSprint = !bAttacking && !bInLane
			&& ((Position.X - ShapeDest.X) * Attack) > static_cast<double>(AITuning.AISprintRecoverThresholdCm);
		Player->GetAIAgent()->GuideTo(ShapeDest, bAttacking ? AITuning.ShapeAttackPace : AITuning.ShapeDefendPace, bInLane, DeltaSeconds, bRecoverSprint);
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

FVector UHurlTeamBrain::ComputeMatchShape(bool bHome, int32 Index, const FVector& Ball, bool bAttacking,
	const AHurlingPlayer* Carrier, TArray<const AHurlingPlayer*, TInlineAllocator<6>>* AssignedMarks) const
{
	const double Attack = AttackEnd(bHome);
	FVector Shape = Formation(Index, Attack);
	const double Shift = FMath::Clamp(Ball.X * UHurlAITuning::GetDefault().ShapeBallShiftScale + (bAttacking ? UHurlAITuning::GetDefault().ShapeAttackShiftCm : UHurlAITuning::GetDefault().ShapeDefendShiftCm) * Attack, -UHurlAITuning::GetDefault().ShapeMaxShiftCm, UHurlAITuning::GetDefault().ShapeMaxShiftCm);
	// Compress the unit toward the end in play instead of stacking several lines on one point.
	Shape.X = Shape.X * (1.0 - FMath::Abs(Shift) * UHurlAITuning::GetDefault().ShapeCompressionPerCm) + Shift;
	Shape.Y = Shape.Y * UHurlAITuning::GetDefault().ShapeWidthScale + Ball.Y * UHurlAITuning::GetDefault().ShapeBallYPull;
	if (AssignedMarks && !bAttacking && Index <= UHurlAITuning::GetDefault().ShapeMarkerMaxIndex && Ball.X * Attack < -UHurlAITuning::GetDefault().ShapeMarkingBallDepthCm)
	{
		const AHurlingPlayer* Mark = nullptr;
		double Best = FMath::Square(UHurlAITuning::GetDefault().ShapeMarkSearchRadiusCm);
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
			const FVector GoalSide = Mark->GetActorLocation() - FVector(Attack * UHurlAITuning::GetDefault().ShapeMarkGoalSideCm, 0, 0);
			Shape = FMath::Lerp(Shape, GoalSide, UHurlAITuning::GetDefault().ShapeMarkBlend);
		}
	}
	return Shape;
}

FVector UHurlTeamBrain::GetRoleSpot(int32 Index) const
{
	const bool bHome = IsHomeSide();
	const AHurlingPlayer* Carrier = Sliotar ? Sliotar->GetCarrier() : nullptr;
	const FVector Ball = Sliotar ? Sliotar->GetActorLocation() : FVector::ZeroVector;
	return InsidePitch(ComputeMatchShape(bHome, Index, Ball, Carrier && Carrier->IsHome() == bHome, Carrier, nullptr));
}

bool UHurlTeamBrain::IsWithinRoleLeash(const AHurlingPlayer& Player, const FVector& Position, const FVector& Ball,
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

AHurlingPlayer* UHurlTeamBrain::NearestDisciplinedPlayer(bool bHome, const FVector& Position, const FVector& Ball,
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
