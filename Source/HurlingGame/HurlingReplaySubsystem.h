#pragma once

#include "CoreMinimal.h"
#include "HurlerAnim.h"
#include "HurlingSliotar.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlingReplaySubsystem.generated.h"

class ACameraActor;
class AHurlingPlayer;
class APlayerController;

struct FReplayPlayerSnapshot
{
	TWeakObjectPtr<AHurlingPlayer> Player;
	FTransform Transform = FTransform::Identity;
	FHurlerPoseInput PoseInput;
};

struct FReplayFrame
{
	double Timestamp = 0.0;
	FTransform BallTransform = FTransform::Identity;
	ESliotarState BallState = ESliotarState::Loose;
	TWeakObjectPtr<AHurlingPlayer> BallCarrier;
	TWeakObjectPtr<AHurlingPlayer> BallLauncher;
	TArray<FReplayPlayerSnapshot> Players;
};

// Lightweight circular-buffer instant replay subsystem for goals and points.
// Captures ~6.5 s of 60 Hz match snapshots and plays back a slow-motion cinematic low-angle arc
// before cleanly restoring pre-replay live actor transforms, physics, animation poses, and camera.
UCLASS()
class UHurlingReplaySubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static constexpr int32 MaxFrames = 390;

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Deinitialize() override;

	void RecordFrame(float DeltaSeconds, AHurlingSliotar* Ball,
		const TArray<TObjectPtr<AHurlingPlayer>>& Home,
		const TArray<TObjectPtr<AHurlingPlayer>>& Away);

	void TriggerScoreReplay(bool bGoal, double ScoringEnd, const FVector& FocusPoint,
		float ReplayDuration = 3.2f, float TimeScale = 0.45f);

	void SkipReplay();
	void TickReplay(float RealDeltaSeconds, APlayerController* PC);
	void ResetBuffer();

	bool IsPlayingReplay() const { return bPlayingReplay; }
	FString GetReplayBannerText() const;
	float GetReplayProgress() const;

	void SetAllowInAutomation(bool bAllow) { bAllowInAutomation = bAllow; }
	bool GetAllowInAutomation() const { return bAllowInAutomation; }
	int32 GetBufferedFrameCount() const { return BufferedCount; }

private:
	struct FSavedPlayerState
	{
		TWeakObjectPtr<AHurlingPlayer> Player;
		FTransform Transform = FTransform::Identity;
		FVector Velocity = FVector::ZeroVector;
		FHurlerPoseInput PoseInput;
		ECollisionEnabled::Type CapsuleCollision = ECollisionEnabled::QueryAndPhysics;
		bool bActorTickEnabled = true;
		bool bMovementTickEnabled = true;
	};

	struct FSavedBallState
	{
		TWeakObjectPtr<AHurlingSliotar> Ball;
		FTransform Transform = FTransform::Identity;
		FVector LinearVelocity = FVector::ZeroVector;
		FVector AngularVelocity = FVector::ZeroVector;
		ECollisionEnabled::Type Collision = ECollisionEnabled::NoCollision;
		bool bSimulatingPhysics = false;
		bool bActorTickEnabled = true;
		bool bValid = false;
	};

	bool IsReplayBypassed() const;
	const FReplayFrame& FrameAtLogicalIndex(int32 LogicalIndex) const;
	void CaptureLiveState();
	void RestoreLiveState(APlayerController* PreferredPC);
	void EnsureReplayCamera();
	void ApplyInterpolatedFrame(double SampleTime, FVector& OutBallPos, FVector& OutStrikerPos, FVector& OutPrimarySubjectPos);
	void UpdateReplayCamera(float Progress, const FVector& BallPos, const FVector& StrikerPos,
		const FVector& PrimarySubjectPos, float DeltaSeconds);
	void GatherLensOccluders(TArray<FVector>& OutOccluders) const;
	FVector ResolveLensOcclusion(const FVector& DesiredCamPos, const FVector& FocusPos,
		const TArray<FVector>& Occluders) const;
	void FinishReplay(APlayerController* PreferredPC);

	UPROPERTY(Transient)
	TObjectPtr<ACameraActor> ReplayCamera;

	TArray<FReplayFrame> RingBuffer;
	int32 WriteCursor = 0;
	int32 BufferedCount = 0;
	double RecordClock = 0.0;

	TWeakObjectPtr<AHurlingSliotar> TrackedBall;
	TWeakObjectPtr<APlayerController> CachedController;
	TWeakObjectPtr<AActor> SavedViewTarget;

	FSavedBallState SavedBall;
	TArray<FSavedPlayerState> SavedPlayers;

	bool bPlayingReplay = false;
	bool bAllowInAutomation = false;
	bool bReplayGoal = false;
	double ReplayScoringEnd = 1.0;
	double CameraSideSign = -1.0;
	FVector ReplayFocusPoint = FVector::ZeroVector;
	FVector SmoothedCamFocus = FVector::ZeroVector;
	FVector CamAvoidanceOffset = FVector::ZeroVector;
	bool bCamFocusInitialized = false;
	bool bFailedOverToBroadcast = false;
	float ReplayFovBoost = 0.f;
	float OutOfFrameElapsed = 0.f;
	float ReplayDofBlend = 0.f;
	float ReplayDofFocusCm = 1200.f;
	TArray<FVector> OccluderScratch;

	double ReplayStartTimestamp = 0.0;
	double ReplayEndTimestamp = 0.0;
	float ReplayElapsed = 0.f;
	float ReplayTotalDuration = 3.2f;
};
