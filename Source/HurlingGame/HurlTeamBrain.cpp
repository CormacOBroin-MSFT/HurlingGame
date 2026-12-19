#include "HurlTeamBrain.h"

#include "Engine/World.h"
#include "HurlAIAgentComponent.h"
#include "HurlAITuning.h"
#include "HurlBeAProTuning.h"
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
