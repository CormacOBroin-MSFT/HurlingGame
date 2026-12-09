#pragma once

#include "CoreMinimal.h"
#include "HurlerAnim.h"
#include "HurlingSliotar.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlingReplaySubsystem.generated.h"

class ACameraActor;
class AHurlingPlayer;
class APlayerController;

/** Section 8.4: 3 replay camera angles, all enforcing Section 8.0.3 framing & 150 cm lens clearance. */
UENUM(BlueprintType)
enum class EHurlReplayCamAngle : uint8
{
	Broadcast   UMETA(DisplayName = "Broadcast"),
	LowTracking UMETA(DisplayName = "Low Tracking"),
	BehindGoal  UMETA(DisplayName = "Behind Goal"),
	Count       UMETA(Hidden)
};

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

// Circular-buffer instant replay subsystem (Plan Section 8.4):
// Captures a full 12.0 s match history (360 frames @ 30 Hz, up to 724 frames @ 60 Hz) and plays back
// across 3 replay camera angles (Broadcast, LowTracking, BehindGoal) obeying Section 8.0.3 framing
// (central-60% subject framing + Broadcast failover) and 150 cm character/umpire lens occlusion clearance.
UCLASS()
class UHurlingReplaySubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static constexpr double MaxBufferedSeconds = 12.0;
	static constexpr int32 NominalSampleHz = 30;
	static constexpr int32 MinFramesAt30Hz = 360;
	static constexpr int32 MaxFrames = 724;
	static constexpr double MinLensClearanceCm = 150.0;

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

	// ---- Section 8.4: 3-Angle Replay Camera Controls ----
	void SetReplayCameraAngle(EHurlReplayCamAngle Angle, bool bLockOverride = true);
	void ClearReplayCameraOverride();
	EHurlReplayCamAngle CycleReplayCameraAngle();
	EHurlReplayCamAngle GetActiveReplayCameraAngle() const { return ActiveCameraAngle; }
	bool IsReplayCameraAngleLocked() const { return bCameraAngleLocked; }
	bool HasFailedOverToBroadcast() const { return bFailedOverToBroadcast; }
	FVector GetReplayCameraLocation() const;
	FRotator GetReplayCameraRotation() const;

	static const TCHAR* GetReplayCameraAngleName(EHurlReplayCamAngle Angle);
	static bool ParseReplayCameraAngle(const FString& Token, EHurlReplayCamAngle& OutAngle);
	static bool IsSubjectInCentral60Frame(const FVector& CamPos, const FRotator& CamRot,
		float HorizontalFovDeg, const FVector& SubjectWorld);
	static FVector ComputeReplayAnglePosition(EHurlReplayCamAngle Angle, float Progress,
		const FVector& BallPos, const FVector& StrikerPos,
		bool bGoal, double ScoringEnd, double SideSign);
	FVector ResolveLensOcclusionForTest(const FVector& DesiredCamPos, const FVector& FocusPos,
		const TArray<FVector>& Occluders) const;

	void SetAllowInAutomation(bool bAllow) { bAllowInAutomation = bAllow; }
	bool GetAllowInAutomation() const { return bAllowInAutomation; }
	int32 GetBufferedFrameCount() const { return BufferedCount; }
	double GetBufferedDurationSeconds() const;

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
	int32 HeadCursor = 0;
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
	EHurlReplayCamAngle ActiveCameraAngle = EHurlReplayCamAngle::LowTracking;
	int32 NextCycleAngleIndex = 0;
	bool bCameraAngleLocked = false;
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
