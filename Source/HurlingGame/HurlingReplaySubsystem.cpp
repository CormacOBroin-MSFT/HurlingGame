#include "HurlingReplaySubsystem.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "Misc/App.h"

namespace
{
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
	WriteCursor = 0;
	BufferedCount = 0;
	RecordClock = 0.0;
}

const FReplayFrame& UHurlingReplaySubsystem::FrameAtLogicalIndex(int32 LogicalIndex) const
{
	const int32 OldestCursor = BufferedCount < MaxFrames ? 0 : WriteCursor;
	const int32 PhysicalIndex = (OldestCursor + LogicalIndex) % MaxFrames;
	return RingBuffer[PhysicalIndex];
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

	WriteCursor = (WriteCursor + 1) % MaxFrames;
	BufferedCount = FMath::Min(BufferedCount + 1, MaxFrames);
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
	const float ClampedDuration = FMath::Clamp(ReplayDuration, 0.5f, 10.f);
	const double DesiredSpan = static_cast<double>(ClampedDuration) * static_cast<double>(ClampedScale);
	const double ActualSpan = FMath::Min(AvailableSpan, DesiredSpan);

	ReplayEndTimestamp = Newest.Timestamp;
	ReplayStartTimestamp = ReplayEndTimestamp - ActualSpan;
	ReplayTotalDuration = FMath::Max(0.4f, static_cast<float>(ActualSpan / static_cast<double>(ClampedScale)));
	ReplayElapsed = 0.f;
	bReplayGoal = bGoal;
	ReplayScoringEnd = FMath::IsNearlyZero(ScoringEnd) ? (FocusPoint.X >= 0.0 ? 1.0 : -1.0) : FMath::Sign(ScoringEnd);
	ReplayFocusPoint = FocusPoint;
	CameraSideSign = FocusPoint.Y >= 0.0 ? -1.0 : 1.0;
	bCamFocusInitialized = false;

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
	ApplyInterpolatedFrame(ReplayStartTimestamp, InitialBallPos, InitialStrikerPos);
	UpdateReplayCamera(0.f, InitialBallPos, InitialStrikerPos, 0.f);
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
		if (IsValid(ReplayCamera) && PC->GetViewTarget() != ReplayCamera)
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
	ApplyInterpolatedFrame(SampleTime, BallPos, StrikerPos);
	UpdateReplayCamera(Progress, BallPos, StrikerPos, ClampedDt);
}

FString UHurlingReplaySubsystem::GetReplayBannerText() const
{
	if (!bPlayingReplay)
	{
		return FString();
	}
	return bReplayGoal ? TEXT("INSTANT REPLAY  \u2022  GOAL") : TEXT("INSTANT REPLAY  \u2022  POINT");
}

float UHurlingReplaySubsystem::GetReplayProgress() const
{
	if (!bPlayingReplay || ReplayTotalDuration <= UE_SMALL_NUMBER)
	{
		return 0.f;
	}
	return FMath::Clamp(ReplayElapsed / ReplayTotalDuration, 0.f, 1.f);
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
			FPostProcessSettings& Grade = Cam->PostProcessSettings;
			Grade.bOverride_AutoExposureBias = true;
			Grade.AutoExposureBias = Look.ExposureBias;
			Grade.bOverride_BloomIntensity = true;
			Grade.BloomIntensity = Look.Bloom;
			Grade.bOverride_VignetteIntensity = true;
			Grade.VignetteIntensity = FMath::Min(Look.Vignette + 0.08f, 0.55f);
			Grade.bOverride_ColorSaturation = true;
			Grade.ColorSaturation = FVector4(Look.Saturation, Look.Saturation, Look.Saturation, 1.0);
			Grade.bOverride_ColorContrast = true;
			Grade.ColorContrast = FVector4(Look.Contrast + 0.03f, Look.Contrast + 0.03f, Look.Contrast + 0.03f, 1.0);
			Grade.bOverride_FilmGrainIntensity = true;
			Grade.FilmGrainIntensity = 0.f;
			Grade.bOverride_SceneFringeIntensity = true;
			Grade.SceneFringeIntensity = 0.f;
		}
	}
}

void UHurlingReplaySubsystem::ApplyInterpolatedFrame(double SampleTime, FVector& OutBallPos, FVector& OutStrikerPos)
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
	}

	const FTransform BallXform = BlendTransform(FrameA.BallTransform, FrameB.BallTransform, Alpha);
	OutBallPos = BallXform.GetLocation();
	if (!bFoundStriker)
	{
		OutStrikerPos = ReplayFocusPoint;
	}

	// Place the sliotar after player bone transforms finalize so carrier hand-snap delegates cannot override it.
	if (AHurlingSliotar* Ball = TrackedBall.Get(); IsValid(Ball))
	{
		Ball->SetActorTransform(BallXform, false, nullptr, ETeleportType::TeleportPhysics);
	}
}

void UHurlingReplaySubsystem::UpdateReplayCamera(float Progress, const FVector& BallPos, const FVector& StrikerPos, float DeltaSeconds)
{
	if (!IsValid(ReplayCamera))
	{
		return;
	}

	using namespace HurlingPractice;
	const double Smooth = FMath::SmoothStep(0.0, 1.0, static_cast<double>(Progress));
	const double End = ReplayScoringEnd;
	const double GoalX = End * GoalLine;

	// Low pitch-side angle near the striker sweeping smoothly into a dramatic behind-goal / corner broadcast angle.
	const double StartXClamped = End * FMath::Clamp(StrikerPos.X * End - 320.0, -GoalLine + 600.0, GoalLine - 850.0);
	const FVector ArcStart(StartXClamped, CameraSideSign * 1120.0, bReplayGoal ? 165.0 : 185.0);
	const FVector ArcMid(GoalX - End * 260.0, CameraSideSign * 980.0, bReplayGoal ? 190.0 : 255.0);
	const FVector ArcEnd(GoalX + End * (bReplayGoal ? 520.0 : 420.0),
		CameraSideSign * (bReplayGoal ? -460.0 : 620.0),
		bReplayGoal ? 225.0 : 335.0);

	// Quadratic Bezier arc for silky orbital motion around the goal mouth.
	const double Inv = 1.0 - Smooth;
	const FVector CamPos = Inv * Inv * ArcStart + 2.0 * Inv * Smooth * ArcMid + Smooth * Smooth * ArcEnd;

	const FVector GoalFocus(GoalX, 0.0, bReplayGoal ? 120.0 : CrossbarHeight + 135.0);
	const double StrikerWeight = FMath::Lerp(0.32, 0.0, Smooth);
	const double GoalWeight = FMath::Lerp(0.08, 0.30, Smooth);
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
	}

	const FRotator LookRot = (SmoothedCamFocus - CamPos).GetSafeNormal().Rotation();
	ReplayCamera->SetActorLocationAndRotation(CamPos, LookRot, false, nullptr, ETeleportType::TeleportPhysics);

	if (UCameraComponent* Cam = ReplayCamera->GetCameraComponent())
	{
		const float TargetFov = bReplayGoal
			? FMath::Lerp(44.f, 35.f, static_cast<float>(Smooth))
			: FMath::Lerp(46.f, 39.f, static_cast<float>(Smooth));
		Cam->SetFieldOfView(TargetFov);
	}
}

void UHurlingReplaySubsystem::FinishReplay(APlayerController* PreferredPC)
{
	bPlayingReplay = false;
	ReplayElapsed = 0.f;
	bCamFocusInitialized = false;
	RestoreLiveState(PreferredPC);
}
