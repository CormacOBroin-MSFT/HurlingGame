#include "HurlFieldingComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlerAnim.h"
#include "HurlingBallWarper.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"

void UHurlFieldingComponent::GatherSliotar()
{
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	if (Anim && Anim->CanPlay(EHurlerClip::KeeperGather))
	{
		Hurler().HubReactionClip() = EHurlerClip::KeeperGather;
		Hurler().HubReactionAge() = 0.f;
		ScoopAge = 10.f;
	}
}

bool UHurlFieldingComponent::IsHighBallOverhead(FVector* OutInterceptWorld) const
{
	if (!Hurler().Sliotar || Hurler().HasSliotar())
	{
		return false;
	}
	const ESliotarState BallState = Hurler().Sliotar->GetState();
	if (BallState != ESliotarState::Pass && BallState != ESliotarState::Loose && BallState != ESliotarState::Shot)
	{
		return false;
	}
	const FVector BallPos = Hurler().Sliotar->GetActorLocation();
	const FVector BallVel = Hurler().Sliotar->GetFlightVelocity();
	const FVector PlayerPos = Hurler().GetActorLocation();
	FVector InterceptWorld = BallPos;
	float TimeToIntercept = 0.f;
	const bool bPredicted = HurlingBallWarper::PredictBallIntercept(
		BallPos, BallVel, static_cast<float>(GetWorld()->GetGravityZ()),
		PlayerPos + FVector(0.0, 0.0, 120.0), 340.f, InterceptWorld, TimeToIntercept,
		Planar(Hurler().GetVelocity()), 0.04f, 0.48f);
	if (bPredicted && InterceptWorld.Z > HurlingPractice::StandingCatchCeilingZ
		&& InterceptWorld.Z <= HurlingPractice::HighFieldCeilingZ + 25.0)
	{
		if (OutInterceptWorld) { *OutInterceptWorld = InterceptWorld; }
		return true;
	}
	if (BallPos.Z > HurlingPractice::StandingCatchCeilingZ - 12.0
		&& BallPos.Z <= HurlingPractice::HighFieldCeilingZ + 20.0
		&& FVector::DistSquared2D(BallPos, PlayerPos) <= FMath::Square(320.0))
	{
		if (OutInterceptWorld) { *OutInterceptWorld = BallPos; }
		return true;
	}
	return false;
}

bool UHurlFieldingComponent::TryJumpCatch(const FVector& TargetWorld)
{
	if (Hurler().HasSliotar() || IsHighFieldLeaping() || JumpCatchCooldown > 0.f || Hurler().RecoveryTime > 0.f
		|| Hurler().HubContact() != HurlingPractice::EContact::None || Hurler().HubSwing() != ESwing::None
		|| (Hurler().PracticeMode && Hurler().PracticeMode->IsPlayStopped())
		|| !Hurler().GetCharacterMovement()->IsMovingOnGround())
	{
		return false;
	}
	HighFieldLeapRemaining = 0.72f;
	JumpCatchCooldown = 0.95f;
	Hurler().LaunchCharacter(FVector(0.0, 0.0, 385.0), false, true);
	const FVector Target = TargetWorld.IsNearlyZero()
		? Hurler().GetActorLocation() + Hurler().GetActorForwardVector() * 45.0 + FVector(0.0, 0.0, 145.0) : TargetWorld;
	if (const FHurlingSkillEntry* LeapSkill = FHurlingSkillLibrary::Get().FindById(TEXT("Skill_Catch_HighLeap")))
	{
		Hurler().StartSkillOverlay(LeapSkill, 1.f, false, Target, true);
	}
	else
	{
		const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
		if (Anim && Anim->CanPlay(EHurlerClip::CatchHighField))
		{
			Hurler().HubReactionClip() = EHurlerClip::CatchHighField;
			Hurler().HubReactionAge() = 0.f;
		}
	}
	return true;
}

void UHurlFieldingComponent::NotifyPassCatch(bool bWasLeaping, const FVector& CatchWorld)
{
	// If the player ALREADY leapt anticipatorily to field a high ball, let the active leap finish landing cleanly
	// instead of magically re-launching a jump AFTER receiving the sliotar.
	if (bWasLeaping)
	{
		ScoopAge = 10.f;
		return;
	}
	const FVector WorldAt = CatchWorld.IsNearlyZero() ? (Hurler().Sliotar ? Hurler().Sliotar->GetActorLocation() : Hurler().GetActorLocation() + FVector(0, 0, 110)) : CatchWorld;
	const FVector Local = Hurler().GetActorQuat().UnrotateVector(WorldAt - Hurler().GetActorLocation());
	const float RelAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Local.Y, FMath::Max(Local.X, 25.0))));
	FHurlingSkillQuery Query;
	Query.Category = TEXT("Catch");
	Query.RelativeAngleDeg = RelAngleDeg;
	// Clamp grounded catches strictly inside the standing band so normal catches never trigger HighLeap.
	Query.BallHeightCm = FMath::Clamp(static_cast<float>(WorldAt.Z), 30.f, 180.f);
	Query.SpeedCmS = static_cast<float>(Hurler().GetVelocity().Size2D());
	if (const FHurlingSkillEntry* Skill = FHurlingSkillLibrary::Get().ChooseSkill(Query))
	{
		if (Skill->Id != TEXT("Skill_Catch_HighLeap"))
		{
			Hurler().StartSkillOverlay(Skill, 0.25f, false, WorldAt, true);
		}
	}
	const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Hurler().GetMesh()->GetAnimInstance());
	if (Anim && Anim->CanPlay(EHurlerClip::ReceiveCatch))
	{
		Hurler().HubReactionClip() = EHurlerClip::ReceiveCatch;
		Hurler().HubReactionAge() = 0.f;
		ScoopAge = 10.f;
	}
}

bool UHurlFieldingComponent::TryCollect(double Reach, double Height)
{
	if (!Hurler().Sliotar || !Hurler().Sliotar->CanCollect(Hurler())
		|| (Hurler().PracticeMode && (Hurler().PracticeMode->IsPlayStopped() || !Hurler().PracticeMode->CanCollectMatchBall(Hurler()))))
	{
		return false;
	}
	const FVector Ball = Hurler().Sliotar->GetActorLocation();
	const double MaxWorldZ = FMath::Min(Hurler().GetActorLocation().Z + Height,
		IsHighFieldLeaping() ? HurlingPractice::HighFieldCeilingZ : HurlingPractice::StandingCatchCeilingZ);
	if (FVector::DistSquared2D(Ball, Hurler().GetActorLocation()) > FMath::Square(Reach)
		|| Ball.Z < HurlingPractice::BallRadius * 0.5
		|| Ball.Z > MaxWorldZ)
	{
		return false;
	}
	ScoopOrigin = Ball;
	bScoopRun = Planar(Hurler().GetVelocity()).SizeSquared() > FMath::Square(RunStrikeSpeed);
	const UHurlAITuning& AITuning = UHurlAITuning::GetDefault();
	const bool bMidAirGrab = Ball.Z > static_cast<double>(AITuning.CleanCatchMinHeightCm);
	ScoopAge = bMidAirGrab ? 10.f : 0.f;
	if (!Hurler().IsKeeper() && !bMidAirGrab)
	{
		FHurlingSkillQuery LiftQuery;
		LiftQuery.Category = TEXT("Lift");
		LiftQuery.BallHeightCm = static_cast<float>(Ball.Z);
		LiftQuery.SpeedCmS = static_cast<float>(Planar(Hurler().GetVelocity()).Size());
		if (const FHurlingSkillEntry* LiftSkill = FHurlingSkillLibrary::Get().ChooseSkill(LiftQuery))
		{
			Hurler().StartSkillOverlay(LiftSkill, bScoopRun ? 0.25f : 0.85f, false, Ball, true);
		}
	}
	Hurler().Sliotar->GiveTo(Hurler());
	if (Hurler().IsKeeper())
	{
		GatherSliotar();
	}
	else if (bMidAirGrab)
	{
		NotifyPassCatch(IsHighFieldLeaping(), Ball);
	}
	if (Hurler().PracticeMode)
	{
		Hurler().PracticeMode->OnCollection(Hurler(),
			bMidAirGrab ? EHurlReceptionKind::CleanCatch : EHurlReceptionKind::GroundLift,
			bMidAirGrab, static_cast<float>(Ball.Z));
	}
	return true;
}

void UHurlFieldingComponent::StepLeapCooldowns(float DeltaSeconds)
{
	HighFieldLeapRemaining = FMath::Max(0.f, HighFieldLeapRemaining - DeltaSeconds);
	JumpCatchCooldown = FMath::Max(0.f, JumpCatchCooldown - DeltaSeconds);
}

void UHurlFieldingComponent::StepLooseBall()
{
	const double OwnEnd = Hurler().PracticeMode && Hurler().PracticeMode->IsMatch() ? -Hurler().AttackEnd() : 1.0;
	if (!Hurler().HasSliotar())
	{
		// AI hurlers leap anticipatorily BEFORE an overhead high ball arrives instead of jumping post-catch.
		if (!Hurler().IsPlayerControlled() && !Hurler().IsKeeper() && !IsHighFieldLeaping() && JumpCatchCooldown <= 0.f
			&& (Hurler().Sliotar->GetState() == ESliotarState::Pass || Hurler().Sliotar->GetState() == ESliotarState::Loose))
		{
			FVector HighTarget = FVector::ZeroVector;
			float TimeToHit = 0.f;
			if (HurlingBallWarper::PredictBallIntercept(
				Hurler().Sliotar->GetActorLocation(), Hurler().Sliotar->GetFlightVelocity(), static_cast<float>(GetWorld()->GetGravityZ()),
				Hurler().GetActorLocation() + FVector(0.0, 0.0, 120.0), 190.f, HighTarget, TimeToHit,
				Planar(Hurler().GetVelocity()), 0.14f, 0.44f)
				&& HighTarget.Z > HurlingPractice::StandingCatchCeilingZ
				&& HighTarget.Z <= HurlingPractice::HighFieldCeilingZ)
			{
				TryJumpCatch(HighTarget);
			}
		}
		if (!Hurler().IsKeeper() || HurlingPractice::IsKeeperPickupArea(Hurler().Sliotar->GetActorLocation(), OwnEnd))
		{
			TryCollect(IsHighFieldLeaping() ? 115.0 : 90.0, IsHighFieldLeaping() ? 168.0 : 0.0);
		}
	}
}
