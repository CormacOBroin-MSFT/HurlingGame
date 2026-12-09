#include "HurlingReplaySubsystem.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HurlingCameraOptics.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingSidelineCast.h"
#include "Misc/App.h"

namespace
{
	TOptional<EHurlReplayCamAngle> GReplayCamOverride;

	FAutoConsoleCommand GReplayCamConsoleCmd(
		TEXT("hurl.Replay.Camera"),
		TEXT("Select replay camera angle: broadcast | low | behindgoal | auto"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (Args.IsEmpty())
			{
				const FString Current = GReplayCamOverride.IsSet()
					? FString(UHurlingReplaySubsystem::GetReplayCameraAngleName(*GReplayCamOverride))
					: TEXT("Auto (cycles Broadcast / LowTracking / BehindGoal)");
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.Camera = %s"), *Current);
				return;
			}

			const FString& Token = Args[0];
			if (Token.Equals(TEXT("auto"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("cycle"), ESearchCase::IgnoreCase))
			{
				GReplayCamOverride.Reset();
				if (GEngine)
				{
					for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
					{
						if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
						{
							if (UHurlingReplaySubsystem* Sub = W->GetSubsystem<UHurlingReplaySubsystem>())
							{
								Sub->ClearReplayCameraOverride();
							}
						}
					}
				}
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.Camera -> Auto cycling across all 3 angles."));
				return;
			}

			EHurlReplayCamAngle Parsed = EHurlReplayCamAngle::LowTracking;
			if (!UHurlingReplaySubsystem::ParseReplayCameraAngle(Token, Parsed))
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Replay.Camera: unknown angle '%s'. Use broadcast | low | behindgoal | auto."), *Token);
				return;
			}

			GReplayCamOverride = Parsed;
			if (GEngine)
			{
				for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
				{
					if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
					{
						if (UHurlingReplaySubsystem* Sub = W->GetSubsystem<UHurlingReplaySubsystem>())
						{
							Sub->SetReplayCameraAngle(Parsed, true);
						}
					}
				}
			}
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.Camera -> %s"), UHurlingReplaySubsystem::GetReplayCameraAngleName(Parsed));
		}));

	float LerpCyclicPhase(float A, float B, float Alpha)
	{
		float Delta = B - A;
		if (Delta < -0.5f)
		{
			Delta += 1.f;
		}
		else if (Delta > 0.5f)
		{
			Delta -= 1.f;
		}
		float Result = FMath::Fmod(A + Delta * Alpha, 1.f);
		return Result < 0.f ? Result + 1.f : Result;
	}

	FHurlerPoseInput BlendPoseInput(const FHurlerPoseInput& A, const FHurlerPoseInput& B, float Alpha)
	{
		FHurlerPoseInput Out;
		Out.Speed = FMath::Lerp(A.Speed, B.Speed, Alpha);
		Out.MoveLocal = FMath::Lerp(A.MoveLocal, B.MoveLocal, Alpha);
		Out.GaitPhase = LerpCyclicPhase(A.GaitPhase, B.GaitPhase, Alpha);
		Out.GuardPhase = LerpCyclicPhase(A.GuardPhase, B.GuardPhase, Alpha);
		Out.IdlePhase = LerpCyclicPhase(A.IdlePhase, B.IdlePhase, Alpha);
		Out.CarryAlpha = FMath::Lerp(A.CarryAlpha, B.CarryAlpha, Alpha);
		Out.GuardAlpha = FMath::Lerp(A.GuardAlpha, B.GuardAlpha, Alpha);
		Out.bKeeper = Alpha < 0.5f ? A.bKeeper : B.bKeeper;
		if (A.Action == B.Action)
		{
			Out.Action = A.Action;
			Out.ActionTime = FMath::Lerp(A.ActionTime, B.ActionTime, Alpha);
		}
		else
		{
			const FHurlerPoseInput& Pick = Alpha < 0.5f ? A : B;
			Out.Action = Pick.Action;
			Out.ActionTime = Pick.ActionTime;
		}
		Out.ActionWeight = FMath::Lerp(A.ActionWeight, B.ActionWeight, Alpha);
		Out.ActionLower = FMath::Lerp(A.ActionLower, B.ActionLower, Alpha);
		Out.StrikeForwardCorrection = FMath::Lerp(A.StrikeForwardCorrection, B.StrikeForwardCorrection, Alpha);
		Out.LookLocal = FMath::Lerp(A.LookLocal, B.LookLocal, Alpha);
		Out.LookWeight = FMath::Lerp(A.LookWeight, B.LookWeight, Alpha);
		Out.LeanForward = FMath::Lerp(A.LeanForward, B.LeanForward, Alpha);
		Out.LeanRight = FMath::Lerp(A.LeanRight, B.LeanRight, Alpha);
		return Out;
	}

	FTransform BlendTransform(const FTransform& A, const FTransform& B, float Alpha)
	{
		FTransform Out;
		Out.SetLocation(FMath::Lerp(A.GetLocation(), B.GetLocation(), static_cast<double>(Alpha)));
		Out.SetRotation(FQuat::Slerp(A.GetRotation(), B.GetRotation(), static_cast<double>(Alpha)).GetNormalized());
		Out.SetScale3D(FMath::Lerp(A.GetScale3D(), B.GetScale3D(), static_cast<double>(Alpha)));
		return Out;
	}

	const FReplayPlayerSnapshot* FindMatchingSnapshot(const TArray<FReplayPlayerSnapshot>& Snapshots,
		int32 HintIndex, const AHurlingPlayer* Target)
	{
		if (Snapshots.IsValidIndex(HintIndex) && Snapshots[HintIndex].Player.Get() == Target)
		{
			return &Snapshots[HintIndex];
		}
		for (const FReplayPlayerSnapshot& Entry : Snapshots)
		{
			if (Entry.Player.Get() == Target)
			{
				return &Entry;
			}
		}
		return nullptr;
	}

	bool IsSubjectInCentral60(const FVector& CamPos, const FRotator& CamRot, float HorizontalFovDeg, const FVector& SubjectWorld)
	{
		const FVector Local = CamRot.UnrotateVector(SubjectWorld - CamPos);
		if (Local.X <= 80.0)
		{
			return false;
		}
		constexpr double Aspect = 16.0 / 9.0;
		const double HalfFovX = FMath::DegreesToRadians(static_cast<double>(HorizontalFovDeg) * 0.5);
		const double HalfFovY = FMath::Atan(FMath::Tan(HalfFovX) / Aspect);
		const double TanHalfY = FMath::Tan(HalfFovY);
		const double TanHalfX = TanHalfY * Aspect;
		if (TanHalfX <= UE_SMALL_NUMBER || TanHalfY <= UE_SMALL_NUMBER)
		{
			return false;
		}
		const double NdcX = Local.Y / (Local.X * TanHalfX);
		const double NdcY = Local.Z / (Local.X * TanHalfY);
		return FMath::Abs(NdcX) <= 0.60 && FMath::Abs(NdcY) <= 0.60;
	}
}

bool UHurlingReplaySubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld();
}

void UHurlingReplaySubsystem::Deinitialize()
{
	if (bPlayingReplay)
	{
		RestoreLiveState(CachedController.Get());
		bPlayingReplay = false;
	}
	if (IsValid(ReplayCamera))
	{
		ReplayCamera->Destroy();
	}
	ReplayCamera = nullptr;
	RingBuffer.Reset();
	SavedPlayers.Reset();
	SavedBall = {};
	HeadCursor = 0;
	BufferedCount = 0;
	WriteCursor = 0;
	Super::Deinitialize();
}

bool UHurlingReplaySubsystem::IsReplayBypassed() const
{
	if (bAllowInAutomation)
	{
		return false;
	}
	return GIsAutomationTesting || IsRunningCommandlet() || !FApp::CanEverRender();
}

void UHurlingReplaySubsystem::ResetBuffer()
{
	if (bPlayingReplay)
	{
		SkipReplay();
	}
	RingBuffer.Reset();
	HeadCursor = 0;
	WriteCursor = 0;
	BufferedCount = 0;
	RecordClock = 0.0;
}

const FReplayFrame& UHurlingReplaySubsystem::FrameAtLogicalIndex(int32 LogicalIndex) const
{
	const int32 PhysicalIndex = (HeadCursor + LogicalIndex) % MaxFrames;
	return RingBuffer[PhysicalIndex];
}

double UHurlingReplaySubsystem::GetBufferedDurationSeconds() const
{
	if (BufferedCount < 2)
	{
		return 0.0;
	}
	return FMath::Max(0.0, FrameAtLogicalIndex(BufferedCount - 1).Timestamp - FrameAtLogicalIndex(0).Timestamp);
}

void UHurlingReplaySubsystem::RecordFrame(float DeltaSeconds, AHurlingSliotar* Ball,
	const TArray<TObjectPtr<AHurlingPlayer>>& Home,
	const TArray<TObjectPtr<AHurlingPlayer>>& Away)
{
	if (bPlayingReplay || IsReplayBypassed() || !IsValid(Ball) || DeltaSeconds <= 0.f)
	{
		return;
	}
	if (RingBuffer.Num() < MaxFrames)
	{
		RingBuffer.SetNum(MaxFrames);
	}

	TrackedBall = Ball;
	RecordClock += static_cast<double>(FMath::Clamp(DeltaSeconds, 0.f, 0.25f));

	FReplayFrame& Slot = RingBuffer[WriteCursor];
	Slot.Timestamp = RecordClock;
	Slot.BallTransform = Ball->GetActorTransform();
	Slot.BallState = Ball->GetState();
	Slot.BallCarrier = Ball->GetCarrier();
	Slot.BallLauncher = Ball->GetLauncher();
	Slot.Players.Reset(Home.Num() + Away.Num());

	const auto CaptureSquad = [&Slot](const TArray<TObjectPtr<AHurlingPlayer>>& Squad)
	{
		for (AHurlingPlayer* Player : Squad)
		{
			if (!IsValid(Player))
			{
				continue;
			}
			FReplayPlayerSnapshot& Snap = Slot.Players.AddDefaulted_GetRef();
			Snap.Player = Player;
			Snap.Transform = Player->GetActorTransform();
			if (const USkeletalMeshComponent* MeshComp = Player->GetMesh())
			{
				if (const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
				{
					Snap.PoseInput = Anim->GetInput();
				}
			}
		}
	};
	CaptureSquad(Home);
	CaptureSquad(Away);

	if (BufferedCount == MaxFrames)
	{
		HeadCursor = (HeadCursor + 1) % MaxFrames;
	}
	else
	{
		++BufferedCount;
	}
	WriteCursor = (WriteCursor + 1) % MaxFrames;

	// Retain a clean rolling 12.0 s window (360 frames @ 30 Hz, up to 724 frames @ 60 Hz).
	while (BufferedCount > 2 && (RecordClock - RingBuffer[HeadCursor].Timestamp) > (MaxBufferedSeconds + 0.05))
	{
		HeadCursor = (HeadCursor + 1) % MaxFrames;
		--BufferedCount;
	}
}

void UHurlingReplaySubsystem::TriggerScoreReplay(bool bGoal, double ScoringEnd, const FVector& FocusPoint,
	float ReplayDuration, float TimeScale)
{
	if (bPlayingReplay || IsReplayBypassed() || BufferedCount < 2)
	{
		return;
	}

	const FReplayFrame& Oldest = FrameAtLogicalIndex(0);
	const FReplayFrame& Newest = FrameAtLogicalIndex(BufferedCount - 1);
	const double AvailableSpan = Newest.Timestamp - Oldest.Timestamp;
	if (AvailableSpan <= 0.05)
	{
		return;
	}

	const float ClampedScale = FMath::Clamp(TimeScale, 0.1f, 2.0f);
	const float ClampedDuration = FMath::Clamp(ReplayDuration, 0.5f, 24.f);
	const double DesiredSpan = FMath::Min(MaxBufferedSeconds, static_cast<double>(ClampedDuration) * static_cast<double>(ClampedScale));
	const double ActualSpan = FMath::Min(AvailableSpan, DesiredSpan);

	ReplayEndTimestamp = Newest.Timestamp;
	ReplayStartTimestamp = ReplayEndTimestamp - ActualSpan;
	ReplayTotalDuration = FMath::Max(0.4f, static_cast<float>(ActualSpan / static_cast<double>(ClampedScale)));
	ReplayElapsed = 0.f;
	bReplayGoal = bGoal;
	ReplayScoringEnd = FMath::IsNearlyZero(ScoringEnd) ? (FocusPoint.X >= 0.0 ? 1.0 : -1.0) : FMath::Sign(ScoringEnd);
	ReplayFocusPoint = FocusPoint;
	CameraSideSign = FocusPoint.Y >= 0.0 ? -1.0 : 1.0;

	if (GReplayCamOverride.IsSet())
	{
		ActiveCameraAngle = *GReplayCamOverride;
		bCameraAngleLocked = true;
	}
	else if (!bCameraAngleLocked)
	{
		constexpr int32 AngleCount = static_cast<int32>(EHurlReplayCamAngle::Count);
		ActiveCameraAngle = static_cast<EHurlReplayCamAngle>(NextCycleAngleIndex % AngleCount);
		NextCycleAngleIndex = (NextCycleAngleIndex + 1) % AngleCount;
	}

	bCamFocusInitialized = false;
	CamAvoidanceOffset = FVector::ZeroVector;
	ReplayFovBoost = 0.f;
	OutOfFrameElapsed = 0.f;
	bFailedOverToBroadcast = false;

	CaptureLiveState();
	EnsureReplayCamera();

	if (UWorld* WorldObj = GetWorld())
	{
		if (APlayerController* FirstPC = WorldObj->GetFirstPlayerController())
		{
			CachedController = FirstPC;
			SavedViewTarget = FirstPC->GetViewTarget();
			if (IsValid(ReplayCamera))
			{
				FirstPC->SetViewTarget(ReplayCamera);
			}
		}
	}

	bPlayingReplay = true;

	FVector InitialBallPos = FocusPoint;
	FVector InitialStrikerPos = FocusPoint;
	FVector InitialSubjectPos = FocusPoint;
	ApplyInterpolatedFrame(ReplayStartTimestamp, InitialBallPos, InitialStrikerPos, InitialSubjectPos);
	UpdateReplayCamera(0.f, InitialBallPos, InitialStrikerPos, InitialSubjectPos, 0.f);
}

void UHurlingReplaySubsystem::SkipReplay()
{
	if (!bPlayingReplay)
	{
		return;
	}
	FinishReplay(CachedController.Get());
}

void UHurlingReplaySubsystem::TickReplay(float RealDeltaSeconds, APlayerController* PC)
{
	if (!bPlayingReplay)
	{
		return;
	}
	if (IsReplayBypassed())
	{
		FinishReplay(PC);
		return;
	}

	if (IsValid(PC))
	{
		if (!CachedController.IsValid())
		{
			CachedController = PC;
			SavedViewTarget = PC->GetViewTarget();
		}
		if (!bFailedOverToBroadcast && IsValid(ReplayCamera) && PC->GetViewTarget() != ReplayCamera)
		{
			PC->SetViewTarget(ReplayCamera);
		}
	}

	const float ClampedDt = FMath::Clamp(RealDeltaSeconds, 0.f, 0.1f);
	ReplayElapsed += ClampedDt;
	if (ReplayElapsed >= ReplayTotalDuration)
	{
		FinishReplay(IsValid(PC) ? PC : CachedController.Get());
		return;
	}

	const float Progress = GetReplayProgress();
	const double SampleTime = FMath::Lerp(ReplayStartTimestamp, ReplayEndTimestamp, static_cast<double>(Progress));

	FVector BallPos = ReplayFocusPoint;
	FVector StrikerPos = ReplayFocusPoint;
	FVector PrimarySubjectPos = ReplayFocusPoint;
	ApplyInterpolatedFrame(SampleTime, BallPos, StrikerPos, PrimarySubjectPos);
	UpdateReplayCamera(Progress, BallPos, StrikerPos, PrimarySubjectPos, ClampedDt);
}

FString UHurlingReplaySubsystem::GetReplayBannerText() const
{
	if (!bPlayingReplay)
	{
		return FString();
	}
	const TCHAR* EventLabel = bReplayGoal ? TEXT("GOAL") : TEXT("POINT");
	return FString::Printf(TEXT("INSTANT REPLAY  \u2022  %s  \u2022  %s"),
		EventLabel, GetReplayCameraAngleName(ActiveCameraAngle));
}

float UHurlingReplaySubsystem::GetReplayProgress() const
{
	if (!bPlayingReplay || ReplayTotalDuration <= UE_SMALL_NUMBER)
	{
		return 0.f;
	}
	return FMath::Clamp(ReplayElapsed / ReplayTotalDuration, 0.f, 1.f);
}

void UHurlingReplaySubsystem::SetReplayCameraAngle(EHurlReplayCamAngle Angle, bool bLockOverride)
{
	const int32 Clamped = FMath::Clamp(static_cast<int32>(Angle), 0, static_cast<int32>(EHurlReplayCamAngle::Count) - 1);
	ActiveCameraAngle = static_cast<EHurlReplayCamAngle>(Clamped);
	bCameraAngleLocked = bLockOverride;
}

void UHurlingReplaySubsystem::ClearReplayCameraOverride()
{
	bCameraAngleLocked = false;
}

EHurlReplayCamAngle UHurlingReplaySubsystem::CycleReplayCameraAngle()
{
	constexpr int32 AngleCount = static_cast<int32>(EHurlReplayCamAngle::Count);
	ActiveCameraAngle = static_cast<EHurlReplayCamAngle>((static_cast<int32>(ActiveCameraAngle) + 1) % AngleCount);
	NextCycleAngleIndex = (static_cast<int32>(ActiveCameraAngle) + 1) % AngleCount;
	return ActiveCameraAngle;
}

FVector UHurlingReplaySubsystem::GetReplayCameraLocation() const
{
	return IsValid(ReplayCamera) ? ReplayCamera->GetActorLocation() : FVector::ZeroVector;
}

FRotator UHurlingReplaySubsystem::GetReplayCameraRotation() const
{
	return IsValid(ReplayCamera) ? ReplayCamera->GetActorRotation() : FRotator::ZeroRotator;
}

const TCHAR* UHurlingReplaySubsystem::GetReplayCameraAngleName(EHurlReplayCamAngle Angle)
{
	switch (Angle)
	{
	case EHurlReplayCamAngle::Broadcast:   return TEXT("BROADCAST");
	case EHurlReplayCamAngle::LowTracking: return TEXT("LOW TRACKING");
	case EHurlReplayCamAngle::BehindGoal:  return TEXT("BEHIND GOAL");
	default:                               return TEXT("LOW TRACKING");
	}
}

bool UHurlingReplaySubsystem::ParseReplayCameraAngle(const FString& Token, EHurlReplayCamAngle& OutAngle)
{
	if (Token.Equals(TEXT("broadcast"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("0")))
	{
		OutAngle = EHurlReplayCamAngle::Broadcast;
		return true;
	}
	if (Token.Equals(TEXT("low"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("lowtracking"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("low_tracking"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("1")))
	{
		OutAngle = EHurlReplayCamAngle::LowTracking;
		return true;
	}
	if (Token.Equals(TEXT("behindgoal"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("behind_goal"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("behind"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("goal"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("2")))
	{
		OutAngle = EHurlReplayCamAngle::BehindGoal;
		return true;
	}
	return false;
}

bool UHurlingReplaySubsystem::IsSubjectInCentral60Frame(
	const FVector& CamPos, const FRotator& CamRot, float HorizontalFovDeg, const FVector& SubjectWorld)
{
	return IsSubjectInCentral60(CamPos, CamRot, HorizontalFovDeg, SubjectWorld);
}

FVector UHurlingReplaySubsystem::ComputeReplayAnglePosition(
	EHurlReplayCamAngle Angle,
	float Progress,
	const FVector& BallPos,
	const FVector& StrikerPos,
	bool bGoal,
	double ScoringEnd,
	double SideSign)
{
	using namespace HurlingPractice;
	const double Smooth = FMath::SmoothStep(0.0, 1.0, static_cast<double>(FMath::Clamp(Progress, 0.f, 1.f)));
	const double End = FMath::IsNearlyZero(ScoringEnd) ? 1.0 : FMath::Sign(ScoringEnd);
	const double GoalX = End * GoalLine;
	const double SignY = FMath::IsNearlyZero(SideSign) ? -1.0 : FMath::Sign(SideSign);

	switch (Angle)
	{
	case EHurlReplayCamAngle::Broadcast:
	{
		// Elevated sideline broadcast vantage (13.5..15.0 m high, 31 m sideline pullback) tracking the score cleanly.
		const double TrackX = FMath::Clamp(FMath::Lerp(StrikerPos.X, BallPos.X, Smooth), -GoalLine + 500.0, GoalLine - 500.0);
		const double TrackY = FMath::Clamp(FMath::Lerp(StrikerPos.Y, BallPos.Y, Smooth), -Touchline * 0.75, Touchline * 0.75);
		const double HeightZ = FMath::Lerp(1420.0, bGoal ? 1360.0 : 1480.0, Smooth);
		return FVector(TrackX - End * 220.0, TrackY + 3100.0, HeightZ);
	}

	case EHurlReplayCamAngle::BehindGoal:
	{
		// Elevated behind-the-posts dramatic angle looking back upfield through the H-posts at the incoming shot.
		const double DepthBehindGoal = FMath::Lerp(760.0, 620.0, Smooth);
		const double SweepY = FMath::Lerp(SignY * 260.0, -SignY * 180.0, Smooth);
		const double HeightZ = bGoal
			? FMath::Lerp(290.0, 355.0, Smooth)
			: FMath::Lerp(380.0, 470.0, Smooth);
		return FVector(GoalX + End * DepthBehindGoal, SweepY, HeightZ);
	}

	case EHurlReplayCamAngle::LowTracking:
	default:
	{
		// Low pitch-side orbital tracking Bezier arc sweeping from striker toward the goal mouth.
		const double StartXClamped = End * FMath::Clamp(StrikerPos.X * End - 320.0, -GoalLine + 600.0, GoalLine - 850.0);
		const FVector ArcStart(StartXClamped, SignY * 1120.0, bGoal ? 165.0 : 185.0);
		const FVector ArcMid(GoalX - End * 260.0, SignY * 980.0, bGoal ? 190.0 : 255.0);
		const FVector ArcEnd(GoalX + End * (bGoal ? 520.0 : 420.0),
			SignY * (bGoal ? -460.0 : 620.0),
			bGoal ? 225.0 : 335.0);
		const double Inv = 1.0 - Smooth;
		return Inv * Inv * ArcStart + 2.0 * Inv * Smooth * ArcMid + Smooth * Smooth * ArcEnd;
	}
	}
}

FVector UHurlingReplaySubsystem::ResolveLensOcclusionForTest(
	const FVector& DesiredCamPos, const FVector& FocusPos, const TArray<FVector>& Occluders) const
{
	return ResolveLensOcclusion(DesiredCamPos, FocusPos, Occluders);
}

void UHurlingReplaySubsystem::CaptureLiveState()
{
	SavedBall = {};
	SavedPlayers.Reset();

	if (AHurlingSliotar* Ball = TrackedBall.Get(); IsValid(Ball))
	{
		SavedBall.Ball = Ball;
		SavedBall.Transform = Ball->GetActorTransform();
		SavedBall.bActorTickEnabled = Ball->IsActorTickEnabled();
		if (UPrimitiveComponent* RootPrim = Cast<UPrimitiveComponent>(Ball->GetRootComponent()))
		{
			SavedBall.Collision = RootPrim->GetCollisionEnabled();
			SavedBall.bSimulatingPhysics = RootPrim->IsSimulatingPhysics();
			if (SavedBall.bSimulatingPhysics)
			{
				SavedBall.LinearVelocity = RootPrim->GetPhysicsLinearVelocity();
				SavedBall.AngularVelocity = RootPrim->GetPhysicsAngularVelocityInRadians();
			}
			RootPrim->SetSimulatePhysics(false);
			RootPrim->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		Ball->SetActorTickEnabled(false);
		SavedBall.bValid = true;
	}

	// Collect every distinct player present across the buffered replay window so all mutated actors are restored.
	TSet<AHurlingPlayer*> SeenPlayers;
	for (int32 LogicalIdx = 0; LogicalIdx < BufferedCount; ++LogicalIdx)
	{
		const FReplayFrame& Frame = FrameAtLogicalIndex(LogicalIdx);
		if (Frame.Timestamp < ReplayStartTimestamp - 0.1)
		{
			continue;
		}
		for (const FReplayPlayerSnapshot& Snap : Frame.Players)
		{
			AHurlingPlayer* Player = Snap.Player.Get();
			if (!IsValid(Player) || SeenPlayers.Contains(Player))
			{
				continue;
			}
			SeenPlayers.Add(Player);

			FSavedPlayerState& Saved = SavedPlayers.AddDefaulted_GetRef();
			Saved.Player = Player;
			Saved.Transform = Player->GetActorTransform();
			Saved.bActorTickEnabled = Player->IsActorTickEnabled();
			if (UCharacterMovementComponent* Movement = Player->GetCharacterMovement())
			{
				Saved.Velocity = Movement->Velocity;
				Saved.bMovementTickEnabled = Movement->IsComponentTickEnabled();
				Movement->Velocity = FVector::ZeroVector;
				Movement->SetComponentTickEnabled(false);
			}
			if (UCapsuleComponent* Capsule = Player->GetCapsuleComponent())
			{
				Saved.CapsuleCollision = Capsule->GetCollisionEnabled();
				Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			}
			if (const USkeletalMeshComponent* MeshComp = Player->GetMesh())
			{
				if (const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
				{
					Saved.PoseInput = Anim->GetInput();
				}
			}
			Player->SetActorTickEnabled(false);
		}
	}
}

void UHurlingReplaySubsystem::RestoreLiveState(APlayerController* PreferredPC)
{
	for (const FSavedPlayerState& Saved : SavedPlayers)
	{
		AHurlingPlayer* Player = Saved.Player.Get();
		if (!IsValid(Player))
		{
			continue;
		}
		Player->SetActorTransform(Saved.Transform, false, nullptr, ETeleportType::TeleportPhysics);
		if (UCapsuleComponent* Capsule = Player->GetCapsuleComponent())
		{
			Capsule->SetCollisionEnabled(Saved.CapsuleCollision);
		}
		if (UCharacterMovementComponent* Movement = Player->GetCharacterMovement())
		{
			Movement->Velocity = Saved.Velocity;
			Movement->SetComponentTickEnabled(Saved.bMovementTickEnabled);
		}
		if (USkeletalMeshComponent* MeshComp = Player->GetMesh())
		{
			if (UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
			{
				Anim->SetInput(Saved.PoseInput);
			}
			MeshComp->TickAnimation(0.f, false);
			MeshComp->RefreshBoneTransforms();
		}
		Player->SetActorTickEnabled(Saved.bActorTickEnabled);
	}
	SavedPlayers.Reset();

	if (SavedBall.bValid)
	{
		if (AHurlingSliotar* Ball = SavedBall.Ball.Get(); IsValid(Ball))
		{
			Ball->SetActorTransform(SavedBall.Transform, false, nullptr, ETeleportType::TeleportPhysics);
			if (UPrimitiveComponent* RootPrim = Cast<UPrimitiveComponent>(Ball->GetRootComponent()))
			{
				RootPrim->SetCollisionEnabled(SavedBall.Collision);
				RootPrim->SetSimulatePhysics(SavedBall.bSimulatingPhysics);
				if (SavedBall.bSimulatingPhysics)
				{
					RootPrim->SetPhysicsLinearVelocity(SavedBall.LinearVelocity);
					RootPrim->SetPhysicsAngularVelocityInRadians(SavedBall.AngularVelocity);
				}
			}
			Ball->SetActorTickEnabled(SavedBall.bActorTickEnabled);
		}
		SavedBall = {};
	}

	APlayerController* PC = IsValid(PreferredPC) ? PreferredPC : CachedController.Get();
	if (IsValid(PC))
	{
		AActor* Target = SavedViewTarget.Get();
		if (!IsValid(Target) || Target == ReplayCamera)
		{
			Target = PC->GetPawn();
		}
		if (IsValid(Target))
		{
			PC->SetViewTarget(Target);
		}
	}
	CachedController.Reset();
	SavedViewTarget.Reset();
}

void UHurlingReplaySubsystem::EnsureReplayCamera()
{
	if (IsValid(ReplayCamera))
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ReplayCamera = WorldObj->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
	if (IsValid(ReplayCamera))
	{
		if (UCameraComponent* Cam = ReplayCamera->GetCameraComponent())
		{
			const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
			Cam->SetFieldOfView(42.f);
			Cam->bConstrainAspectRatio = false;
			HurlingCameraOptics::ApplyBroadcastPostProcess(Cam->PostProcessSettings, Look, true, 1200.f);
			ReplayDofBlend = 1.f;
			ReplayDofFocusCm = 1200.f;
		}
	}
}

void UHurlingReplaySubsystem::ApplyInterpolatedFrame(double SampleTime, FVector& OutBallPos, FVector& OutStrikerPos,
	FVector& OutPrimarySubjectPos)
{
	int32 IndexA = 0;
	int32 IndexB = BufferedCount - 1;
	if (SampleTime <= FrameAtLogicalIndex(0).Timestamp)
	{
		IndexA = IndexB = 0;
	}
	else if (SampleTime >= FrameAtLogicalIndex(BufferedCount - 1).Timestamp)
	{
		IndexA = IndexB = BufferedCount - 1;
	}
	else
	{
		int32 Low = 0;
		int32 High = BufferedCount - 1;
		while (Low + 1 < High)
		{
			const int32 Mid = (Low + High) / 2;
			if (FrameAtLogicalIndex(Mid).Timestamp <= SampleTime)
			{
				Low = Mid;
			}
			else
			{
				High = Mid;
			}
		}
		IndexA = Low;
		IndexB = High;
	}

	const FReplayFrame& FrameA = FrameAtLogicalIndex(IndexA);
	const FReplayFrame& FrameB = FrameAtLogicalIndex(IndexB);
	const double Span = FrameB.Timestamp - FrameA.Timestamp;
	const float Alpha = Span > UE_SMALL_NUMBER
		? static_cast<float>(FMath::Clamp((SampleTime - FrameA.Timestamp) / Span, 0.0, 1.0))
		: 0.f;

	const FReplayFrame& ActiveFrame = Alpha < 0.5f ? FrameA : FrameB;
	const bool bBallCarried = (ActiveFrame.BallState == ESliotarState::Carried || ActiveFrame.BallState == ESliotarState::Solo)
		&& ActiveFrame.BallCarrier.IsValid();
	const AHurlingPlayer* Carrier = bBallCarried ? ActiveFrame.BallCarrier.Get() : nullptr;

	const AHurlingPlayer* Striker = FrameB.BallLauncher.Get();
	if (!Striker)
	{
		Striker = FrameA.BallLauncher.Get();
	}
	if (!Striker)
	{
		Striker = FrameA.BallCarrier.Get();
	}

	bool bFoundStriker = false;
	bool bFoundCarrier = false;
	FVector CarrierPos = FVector::ZeroVector;
	for (int32 Idx = 0; Idx < FrameA.Players.Num(); ++Idx)
	{
		const FReplayPlayerSnapshot& SnapA = FrameA.Players[Idx];
		AHurlingPlayer* Player = SnapA.Player.Get();
		if (!IsValid(Player))
		{
			continue;
		}
		const FReplayPlayerSnapshot* SnapB = FindMatchingSnapshot(FrameB.Players, Idx, Player);
		const FTransform BlendedXform = SnapB ? BlendTransform(SnapA.Transform, SnapB->Transform, Alpha) : SnapA.Transform;
		const FHurlerPoseInput BlendedPose = SnapB ? BlendPoseInput(SnapA.PoseInput, SnapB->PoseInput, Alpha) : SnapA.PoseInput;

		Player->SetActorTransform(BlendedXform, false, nullptr, ETeleportType::TeleportPhysics);
		if (USkeletalMeshComponent* MeshComp = Player->GetMesh())
		{
			if (UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
			{
				Anim->SetInput(BlendedPose);
			}
			MeshComp->TickAnimation(0.f, false);
			MeshComp->RefreshBoneTransforms();
		}
		if (Player == Striker)
		{
			OutStrikerPos = BlendedXform.GetLocation() + FVector(0.0, 0.0, 45.0);
			bFoundStriker = true;
		}
		if (Player == Carrier)
		{
			CarrierPos = BlendedXform.GetLocation() + FVector(0.0, 0.0, 45.0);
			bFoundCarrier = true;
		}
	}

	const FTransform BallXform = BlendTransform(FrameA.BallTransform, FrameB.BallTransform, Alpha);
	OutBallPos = BallXform.GetLocation();
	if (!bFoundStriker)
	{
		OutStrikerPos = ReplayFocusPoint;
	}

	if (bFoundCarrier)
	{
		OutPrimarySubjectPos = CarrierPos;
	}
	else if (TrackedBall.IsValid() && !OutBallPos.ContainsNaN())
	{
		OutPrimarySubjectPos = OutBallPos;
	}
	else
	{
		OutPrimarySubjectPos = OutStrikerPos;
	}

	// Place the sliotar after player bone transforms finalize so carrier hand-snap delegates cannot override it.
	if (AHurlingSliotar* Ball = TrackedBall.Get(); IsValid(Ball))
	{
		Ball->SetActorTransform(BallXform, false, nullptr, ETeleportType::TeleportPhysics);
	}
}

void UHurlingReplaySubsystem::GatherLensOccluders(TArray<FVector>& OutOccluders) const
{
	OutOccluders.Reset();
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}

	for (TActorIterator<AHurlingPlayer> It(WorldObj); It; ++It)
	{
		const AHurlingPlayer* Player = *It;
		if (!IsValid(Player))
		{
			continue;
		}
		const FVector Center = Player->GetActorLocation();
		const double HalfHeight = Player->GetCapsuleComponent()
			? static_cast<double>(Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())
			: HurlingPractice::CapsuleHalfHeight;
		OutOccluders.Add(Center);
		OutOccluders.Add(Center + FVector(0.0, 0.0, HalfHeight * 0.85));
	}

	TArray<FVector> CastLocations;
	for (TActorIterator<AHurlingSidelineCast> It(WorldObj); It; ++It)
	{
		if (const AHurlingSidelineCast* CastActor = *It; IsValid(CastActor))
		{
			CastActor->GetCharacterLocations(CastLocations);
			OutOccluders.Append(CastLocations);
		}
	}
}

FVector UHurlingReplaySubsystem::ResolveLensOcclusion(const FVector& DesiredCamPos, const FVector& FocusPos,
	const TArray<FVector>& Occluders) const
{
	if (Occluders.IsEmpty())
	{
		return DesiredCamPos;
	}

	constexpr double TargetClearanceCm = 165.0;
	constexpr double ViewRayCheckCm = 220.0;

	const auto EvalClearance = [&Occluders](const FVector& CandidatePos, const FVector& LookFocus,
		FVector& OutClosestOccluder) -> double
	{
		const FVector ToFocus = LookFocus - CandidatePos;
		const double FocusDist = ToFocus.Size();
		const FVector ViewDir = FocusDist > UE_SMALL_NUMBER ? (ToFocus / FocusDist) : FVector::ForwardVector;
		const double RayLen = FMath::Min(ViewRayCheckCm, FMath::Max(0.0, FocusDist - TargetClearanceCm));
		const FVector RayEnd = CandidatePos + ViewDir * RayLen;

		double MinDist = TNumericLimits<double>::Max();
		OutClosestOccluder = CandidatePos;
		for (const FVector& Occ : Occluders)
		{
			const double Dist = FMath::PointDistToSegment(Occ, CandidatePos, RayEnd);
			if (Dist < MinDist)
			{
				MinDist = Dist;
				OutClosestOccluder = Occ;
			}
		}
		return MinDist;
	};

	FVector ClosestOccluder = DesiredCamPos;
	const double InitialClearance = EvalClearance(DesiredCamPos, FocusPos, ClosestOccluder);
	if (InitialClearance >= MinLensClearanceCm)
	{
		return DesiredCamPos;
	}

	const FVector ViewDir = (FocusPos - DesiredCamPos).GetSafeNormal();
	FVector Fwd2D(ViewDir.X, ViewDir.Y, 0.0);
	if (!Fwd2D.Normalize())
	{
		Fwd2D = FVector::ForwardVector;
	}
	const FVector Right2D(-Fwd2D.Y, Fwd2D.X, 0.0);
	FVector Away2D(DesiredCamPos.X - ClosestOccluder.X, DesiredCamPos.Y - ClosestOccluder.Y, 0.0);
	if (!Away2D.Normalize())
	{
		Away2D = Right2D;
	}
	const double LateralSign = FVector::DotProduct(Away2D, Right2D) >= 0.0 ? 1.0 : -1.0;
	const FVector LateralAway = Right2D * LateralSign;

	const FVector CandidateOffsets[4] = {
		Fwd2D * 200.0 + FVector(0.0, 0.0, 115.0),
		LateralAway * 220.0 + FVector(0.0, 0.0, 95.0),
		FVector(0.0, 0.0, 240.0) + Away2D * 95.0,
		-LateralAway * 220.0 + Fwd2D * 190.0 + FVector(0.0, 0.0, 220.0),
	};

	FVector BestPos = DesiredCamPos;
	double BestClearance = InitialClearance;
	FVector UnusedOccluder = FVector::ZeroVector;
	for (int32 CandidateIdx = 0; CandidateIdx < UE_ARRAY_COUNT(CandidateOffsets); ++CandidateIdx)
	{
		FVector Candidate = DesiredCamPos + CandidateOffsets[CandidateIdx];
		Candidate.Z = FMath::Max(Candidate.Z, 120.0);
		const double CandidateClearance = EvalClearance(Candidate, FocusPos, UnusedOccluder);
		if (CandidateClearance > BestClearance)
		{
			BestClearance = CandidateClearance;
			BestPos = Candidate;
		}
		if (CandidateClearance >= TargetClearanceCm)
		{
			break;
		}
	}
	return BestPos;
}

void UHurlingReplaySubsystem::UpdateReplayCamera(float Progress, const FVector& BallPos, const FVector& StrikerPos,
	const FVector& PrimarySubjectPos, float DeltaSeconds)
{
	if (!IsValid(ReplayCamera))
	{
		return;
	}

	using namespace HurlingPractice;
	const double Smooth = FMath::SmoothStep(0.0, 1.0, static_cast<double>(Progress));
	const double End = ReplayScoringEnd;
	const double GoalX = End * GoalLine;

	const FVector ArcPos = ComputeReplayAnglePosition(
		ActiveCameraAngle, Progress, BallPos, StrikerPos, bReplayGoal, End, CameraSideSign);

	const FVector GoalFocus(GoalX, 0.0, bReplayGoal ? 120.0 : CrossbarHeight + 135.0);
	const double StrikerWeight = (ActiveCameraAngle == EHurlReplayCamAngle::BehindGoal)
		? FMath::Lerp(0.45, 0.10, Smooth)
		: FMath::Lerp(0.32, 0.0, Smooth);
	const double GoalWeight = (ActiveCameraAngle == EHurlReplayCamAngle::BehindGoal)
		? FMath::Lerp(0.05, 0.22, Smooth)
		: FMath::Lerp(0.08, 0.30, Smooth);
	const double BallWeight = 1.0 - StrikerWeight - GoalWeight;
	const FVector DesiredFocus = BallPos * BallWeight + StrikerPos * StrikerWeight + GoalFocus * GoalWeight;

	if (!bCamFocusInitialized || DeltaSeconds <= UE_SMALL_NUMBER)
	{
		SmoothedCamFocus = DesiredFocus;
		bCamFocusInitialized = true;
	}
	else
	{
		SmoothedCamFocus = FMath::VInterpTo(SmoothedCamFocus, DesiredFocus, DeltaSeconds, 9.5f);
		CamAvoidanceOffset = FMath::VInterpTo(CamAvoidanceOffset, FVector::ZeroVector, DeltaSeconds, 4.5f);
	}

	// Keep 150 cm lens & view-ray clearance from all players, umpires, referee, and broadcast camera ops.
	GatherLensOccluders(OccluderScratch);
	FVector CamPos = ResolveLensOcclusion(ArcPos + CamAvoidanceOffset, SmoothedCamFocus, OccluderScratch);
	if (!CamPos.Equals(ArcPos + CamAvoidanceOffset, 0.5))
	{
		CamPos = ResolveLensOcclusion(ArcPos, SmoothedCamFocus, OccluderScratch);
		CamAvoidanceOffset = CamPos - ArcPos;
	}

	float BaseFov = 42.f;
	switch (ActiveCameraAngle)
	{
	case EHurlReplayCamAngle::Broadcast:
		BaseFov = FMath::Lerp(39.f, 35.f, static_cast<float>(Smooth));
		break;
	case EHurlReplayCamAngle::BehindGoal:
		BaseFov = bReplayGoal
			? FMath::Lerp(46.f, 38.f, static_cast<float>(Smooth))
			: FMath::Lerp(48.f, 41.f, static_cast<float>(Smooth));
		break;
	case EHurlReplayCamAngle::LowTracking:
	default:
		BaseFov = bReplayGoal
			? FMath::Lerp(44.f, 35.f, static_cast<float>(Smooth))
			: FMath::Lerp(46.f, 39.f, static_cast<float>(Smooth));
		break;
	}
	if (DeltaSeconds > UE_SMALL_NUMBER)
	{
		ReplayFovBoost = FMath::FInterpTo(ReplayFovBoost, 0.f, DeltaSeconds, 3.0f);
	}
	float TargetFov = FMath::Clamp(BaseFov + ReplayFovBoost, 35.f, 58.f);
	FRotator LookRot = (SmoothedCamFocus - CamPos).GetSafeNormal().Rotation();

	// Central-60% Framing Guard: re-center tightly and widen FOV on drift; fail over to Broadcast after > 0.25s.
	if (!IsSubjectInCentral60(CamPos, LookRot, TargetFov, PrimarySubjectPos))
	{
		const double SnapAlpha = DeltaSeconds <= UE_SMALL_NUMBER ? 1.0 : 0.85;
		SmoothedCamFocus = FMath::Lerp(SmoothedCamFocus, PrimarySubjectPos, SnapAlpha);
		ReplayFovBoost = FMath::Clamp(ReplayFovBoost + 8.f, 0.f, 14.f);
		TargetFov = FMath::Clamp(BaseFov + ReplayFovBoost, 35.f, 58.f);

		const FVector RecheckedPos = ResolveLensOcclusion(CamPos, SmoothedCamFocus, OccluderScratch);
		if (!RecheckedPos.Equals(CamPos, 0.5))
		{
			CamPos = ResolveLensOcclusion(ArcPos, SmoothedCamFocus, OccluderScratch);
			CamAvoidanceOffset = CamPos - ArcPos;
		}
		LookRot = (SmoothedCamFocus - CamPos).GetSafeNormal().Rotation();

		if (!IsSubjectInCentral60(CamPos, LookRot, TargetFov, PrimarySubjectPos))
		{
			OutOfFrameElapsed += DeltaSeconds;
		}
		else
		{
			OutOfFrameElapsed = FMath::Max(0.f, OutOfFrameElapsed - DeltaSeconds * 2.f);
		}

		if (!bFailedOverToBroadcast && OutOfFrameElapsed > 0.25f)
		{
			if (APlayerController* PC = CachedController.Get(); IsValid(PC))
			{
				AActor* BroadcastTarget = SavedViewTarget.Get();
				if (!IsValid(BroadcastTarget) || BroadcastTarget == ReplayCamera)
				{
					BroadcastTarget = PC->GetPawn();
				}
				if (IsValid(BroadcastTarget))
				{
					PC->SetViewTargetWithBlend(BroadcastTarget, 0.22f, EViewTargetBlendFunction::VTBlend_Cubic);
					bFailedOverToBroadcast = true;
					UE_LOG(LogHurlingGame, Display,
						TEXT("Replay camera framing guard failed over to Broadcast camera (out of central 60%% for %.2fs)."),
						OutOfFrameElapsed);
				}
			}
		}
	}
	else
	{
		OutOfFrameElapsed = FMath::Max(0.f, OutOfFrameElapsed - DeltaSeconds * 2.f);
	}

	ReplayCamera->SetActorLocationAndRotation(CamPos, LookRot, false, nullptr, ETeleportType::TeleportPhysics);

	if (UCameraComponent* Cam = ReplayCamera->GetCameraComponent())
	{
		Cam->SetFieldOfView(TargetFov);
		const float FocusDist = static_cast<float>(FVector::Dist(CamPos, SmoothedCamFocus));
		HurlingCameraOptics::UpdateBroadcastDepthOfField(
			Cam->PostProcessSettings, true, FocusDist, DeltaSeconds, ReplayDofBlend, ReplayDofFocusCm);
	}
}

void UHurlingReplaySubsystem::FinishReplay(APlayerController* PreferredPC)
{
	bPlayingReplay = false;
	ReplayElapsed = 0.f;
	bCamFocusInitialized = false;
	CamAvoidanceOffset = FVector::ZeroVector;
	ReplayFovBoost = 0.f;
	OutOfFrameElapsed = 0.f;
	bFailedOverToBroadcast = false;
	RestoreLiveState(PreferredPC);
}
