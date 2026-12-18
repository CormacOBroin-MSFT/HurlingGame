#pragma once

#include "CoreMinimal.h"
#include "HurlTackleTuning.h"
#include "HurlerAnim.h"
#include "HurlingSidelineCast.h"
#include "HurlingSliotar.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlingReplaySubsystem.generated.h"

class ACameraActor;
class AHurlingPlayer;
class APlayerController;

/** Replay camera angles obeying central-60% framing & 150 cm capsule lens clearance (Phase 1.5). */
UENUM(BlueprintType)
enum class EHurlReplayCamAngle : uint8
{
	Broadcast   UMETA(DisplayName = "Broadcast"),
	LowTracking UMETA(DisplayName = "Low Tracking"),
	BehindGoal  UMETA(DisplayName = "Behind Goal"),
	Count       UMETA(Hidden)
};

/** Discrete match moments at which replay shot cuts are permitted (Phase 1.5: strike/catch; Phase 6: tackles). */
enum class EHurlReplayEventType : uint8
{
	Strike,
	Catch,
	Tackle
};

struct FReplayEventMarker
{
	double Timestamp = 0.0;
	EHurlReplayEventType Type = EHurlReplayEventType::Strike;
};

struct FReplayShotSegment
{
	float StartPlaybackSec = 0.f;
	float EndPlaybackSec = 0.f;
	EHurlReplayCamAngle Angle = EHurlReplayCamAngle::Broadcast;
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
	FReplayOfficialsSnapshot Officials;
};

// Fixed-60Hz circular-buffer instant replay subsystem (Phase 1.5):
// Records transforms of all players, the sliotar, and officials plus anim state at a fixed 60 Hz with timestamps,
// interpolates (lerp pos / slerp rot) at render time, drives replay cameras with the unified UHurlCameraTuning
// spring/half-life framework, enforces central-60% subject framing & 150 cm capsule occlusion clearance,
// and cuts shots (>= 2.0 s each) only on strike/catch moments across Broadcast / LowTracking / BehindGoal.
UCLASS()
class UHurlingReplaySubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static constexpr double MaxBufferedSeconds = 12.0;
	static constexpr int32 NominalSampleHz = 60;
	static constexpr int32 MinFramesAt30Hz = 360;
	static constexpr int32 MaxFrames = 780;
	static constexpr double MinLensClearanceCm = 150.0;

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Deinitialize() override;

	void RecordFrame(float DeltaSeconds, AHurlingSliotar* Ball,
		const TArray<TObjectPtr<AHurlingPlayer>>& Home,
		const TArray<TObjectPtr<AHurlingPlayer>>& Away);

	/** Explicitly marks a strike or catch moment in the replay timeline for shot-cut planning. */
	void NotifyReplayEvent(EHurlReplayEventType EventType);

	void TriggerScoreReplay(bool bGoal, double ScoringEnd, const FVector& FocusPoint,
		float ReplayDuration = -1.f, float TimeScale = -1.f);

	/**
	 * Phase 6: replays the moments before a whistled tackle in slow motion (UHurlTackleTuning::TackleReplayTimeScale),
	 * from a side-on angle around FocusPoint. Label is the foul's reason, shown in the banner.
	 */
	void TriggerTackleReplay(const FVector& FocusPoint, const FString& Label);
	/** The slow-motion tackle replay option (hurl.Replay.TackleSlowMo); default from UHurlTackleTuning. */
	bool AreTackleReplaysEnabled() const { return bTackleReplays.Get(UHurlTackleTuning::GetDefault().bTackleReplaysByDefault); }
	void SetTackleReplaysEnabled(bool bEnabled) { bTackleReplays = bEnabled; }
	bool IsTackleReplay() const { return bPlayingReplay && bTackleReplay; }
	float GetActiveTimeScale() const { return ReplayActiveTimeScale; }

	void SkipReplay();
	void TickReplay(float RealDeltaSeconds, APlayerController* PC);
	void ResetBuffer();

	bool IsPlayingReplay() const { return bPlayingReplay; }
	bool DidReplayCutThisFrame() const { return bReplayCutThisFrame; }
	int32 GetActiveShotCount() const { return ShotPlan.Num(); }
	const TArray<FReplayShotSegment>& GetShotPlan() const { return ShotPlan; }
	const TArray<FReplayEventMarker>& GetRecordedEventMarkers() const { return EventMarkers; }
	FString GetReplayBannerText() const;
	float GetReplayProgress() const;

	// ---- 3-Angle Replay Camera Controls ----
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
	bool GetRecordedFrameTimestamps(TArray<double>& OutTimestamps) const;
	bool HasRecordedOfficials() const;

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
	void PushRingFrame(const FReplayFrame& Frame);
	void BuildShotPlan(float TimeScale);
	void CaptureLiveState();
	void RestoreLiveState(APlayerController* PreferredPC);
	void EnsureReplayCamera();
	void ApplyInterpolatedFrame(double SampleTime, FVector& OutBallPos, FVector& OutStrikerPos, FVector& OutPrimarySubjectPos);
	void UpdateReplayCamera(float Progress, const FVector& BallPos, const FVector& StrikerPos,
		const FVector& PrimarySubjectPos, float DeltaSeconds, bool bShotCut);
	void GatherLensOccluders(TArray<FVector>& OutOccluders) const;
	FVector ComputeSmoothOcclusionOffset(const FVector& DesiredCamPos, const FVector& FocusPos,
		const TArray<FVector>& Occluders) const;
	FVector ResolveLensOcclusion(const FVector& DesiredCamPos, const FVector& FocusPos,
		const TArray<FVector>& Occluders) const;
	void FinishReplay(APlayerController* PreferredPC);

	UPROPERTY(Transient)
	TObjectPtr<ACameraActor> ReplayCamera;

	TArray<FReplayFrame> RingBuffer;
	int32 HeadCursor = 0;
	int32 WriteCursor = 0;
	int32 BufferedCount = 0;
	double LiveRecordClock = 0.0;
	double NextSampleTimestamp = 0.0;
	bool bHasPrevLiveSample = false;
	FReplayFrame PrevLiveSample;
	ESliotarState PrevRecordedBallState = ESliotarState::Loose;

	TArray<FReplayEventMarker> EventMarkers;
	TArray<FReplayShotSegment> ShotPlan;
	int32 ActiveShotIndex = 0;

	TWeakObjectPtr<AHurlingSliotar> TrackedBall;
	TWeakObjectPtr<AHurlingSidelineCast> TrackedSidelineCast;
	TWeakObjectPtr<APlayerController> CachedController;
	TWeakObjectPtr<AActor> SavedViewTarget;

	FSavedBallState SavedBall;
	TArray<FSavedPlayerState> SavedPlayers;

	bool bPlayingReplay = false;
	bool bReplayCutThisFrame = false;
	bool bAllowInAutomation = false;
	bool bReplayGoal = false;
	bool bTackleReplay = false;
	TOptional<bool> bTackleReplays;
	FString TackleReplayLabel;
	double ReplayScoringEnd = 1.0;
	double CameraSideSign = -1.0;
	EHurlReplayCamAngle ActiveCameraAngle = EHurlReplayCamAngle::LowTracking;
	int32 NextCycleAngleIndex = 0;
	bool bCameraAngleLocked = false;
	FVector ReplayFocusPoint = FVector::ZeroVector;
	bool bFailedOverToBroadcast = false;

	// Unified Phase 1.5 spring & substep state (matches live camera framework!)
	bool bCamRigInitialized = false;
	FVector PrevSampleBallPos = FVector::ZeroVector;
	FVector PrevSampleStrikerPos = FVector::ZeroVector;
	FVector PrevSampleSubjectPos = FVector::ZeroVector;
	float PrevSampleProgress = 0.f;

	FVector ReplayCamPos = FVector::ZeroVector;
	FVector ReplayCamVel = FVector::ZeroVector;
	FVector PreFilteredReplayCamPos = FVector::ZeroVector;
	FVector PreFilteredReplayCamVel = FVector::ZeroVector;
	FVector SmoothedCamFocus = FVector::ZeroVector;
	FVector SmoothedCamFocusVel = FVector::ZeroVector;
	double ReplayYawDeg = 0.0;
	double ReplayYawVelDegS = 0.0;
	double ReplayPitchDeg = 0.0;
	double ReplayPitchVelDegS = 0.0;
	float ReplayFovDeg = 42.f;
	float ReplayFovVel = 0.f;
	FVector CamAvoidanceOffset = FVector::ZeroVector;
	FVector CamAvoidanceVel = FVector::ZeroVector;

	float ReplayDofBlend = 0.f;
	float ReplayDofFocusCm = 1200.f;
	TArray<FVector> OccluderScratch;

	double ReplayStartTimestamp = 0.0;
	double ReplayEndTimestamp = 0.0;
	float ReplayElapsed = 0.f;
	float ReplayTotalDuration = 4.6f;
	float ReplayActiveTimeScale = 0.45f;
};
