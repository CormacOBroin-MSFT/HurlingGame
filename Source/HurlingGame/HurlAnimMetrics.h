#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "HAL/PlatformTime.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlAnimMetrics.generated.h"

class AHurlingPlayer;
class APawn;
class UCanvas;
class UFont;
class USkeletalMesh;

// Per-frame telemetry row captured during an animation metrics session and exported to CSV.
struct FHurlAnimMetricsFrame
{
	int32 FrameIndex = 0;
	double TimeSec = 0.0;
	FVector ActorLocation = FVector::ZeroVector;
	float YawDeg = 0.f;
	float SpeedCmS = 0.f;

	// Calibrated sole heights above GroundZ (cm): Min(BallZ - GroundZ, FootZ - GroundZ - AnkleOffsetCm).
	float FootLSoleZ = 0.f;
	float FootRSoleZ = 0.f;
	// Raw ankle bone heights above GroundZ (cm).
	float FootLRawZ = 0.f;
	float FootRRawZ = 0.f;

	bool bFootLContact = false;
	bool bFootRContact = false;
	float FootLSkateCmS = 0.f;
	float FootRSkateCmS = 0.f;

	float MaxBoneDeltaCm = 0.f;
	FName OffendingBone = NAME_None;
	bool bPosePop = false;

	float MatchCost = 0.f;
	float AnimGameThreadMs = 0.f;
	float AnimEvalMs = 0.f;
	float AnimTotalMs = 0.f;
	int32 ActiveHurlers = 0;

	FString PoseSearchDatabase;
	FString PoseSearchAnim;
	bool bPivotWindowActive = false;
	bool bPivotDBSelected = false;
};

// Single completed (or timed-out) stick-change to velocity-turn latency event.
struct FHurlAnimLatencyEvent
{
	int32 StartFrame = 0;
	int32 EndFrame = 0;
	int32 LatencyFrames = 0;
	float DeltaAngleDeg = 0.f;
	float InitialSpeedCmS = 0.f;
	bool bWasJog = false;
	bool bTimedOut = false;
};

// Aggregate Phase 0.2 metrics summary returned by FinishAndExport() / GetCurrentSummary() and serialized to JSON.
struct FHurlAnimMetricsSummary
{
	FString SessionTag;
	int32 Frames = 0;
	FVector EndLocation = FVector::ZeroVector;
	float EndYawDeg = 0.f;

	float FootSkateMeanCmS = 0.f;
	float FootSkateP95CmS = 0.f;
	int32 ContactSamples = 0;

	int32 PosePops = 0;
	float MaxBoneDeltaCm = 0.f;
	FName MaxBoneDeltaBone = NAME_None;

	int32 LatencyEvents = 0;
	float LatencyMeanFrames = 0.f;
	int32 LatencyMaxFrames = 0;
	float Jog90LatencyMeanFrames = 0.f;
	int32 Jog90LatencyEvents = 0;

	float DbCostMean = 0.f;
	float DbCostP95 = 0.f;

	float AnimMsMean = 0.f;
	float AnimMsP95 = 0.f;
	float Anim30pEquivMsMean = 0.f;
	float ActiveHurlersMean = 0.f;

	int32 PivotFlickEvents = 0;
	int32 PivotDBHitEvents = 0;
	float PivotHitPct = 0.f;
	FString LastPoseSearchDatabase;

	FString CsvPath;
	FString JsonPath;
	bool bExportedCsv = false;
	bool bExportedJson = false;
};

// Pure-C++ per-frame input consumed by FHurlAnimMetricsRecorder (populated from AHurlingPlayer or synthetic tests).
struct FHurlAnimMetricsSampleInput
{
	FVector ActorLocation = FVector::ZeroVector;
	float ActorYawDeg = 0.f;
	FVector Velocity = FVector::ZeroVector;
	FVector DesiredStickWorldDir = FVector::ZeroVector;

	FVector PelvisWorld = FVector::ZeroVector;
	FVector HandLWorld = FVector::ZeroVector;
	FVector HandRWorld = FVector::ZeroVector;
	FVector FootLWorld = FVector::ZeroVector;
	FVector FootRWorld = FVector::ZeroVector;
	FVector BallLWorld = FVector::ZeroVector;
	FVector BallRWorld = FVector::ZeroVector;

	bool bHasPelvis = false;
	bool bHasHandL = false;
	bool bHasHandR = false;
	bool bHasFootL = false;
	bool bHasFootR = false;
	bool bHasBallL = false;
	bool bHasBallR = false;

	float AnkleOffsetLCm = 0.f;
	float AnkleOffsetRCm = 0.f;
	float GroundZ = 0.f;

	float MatchCost = 0.f;
	int32 ActiveHurlers = 1;
	float DeltaSeconds = 1.f / 60.f;

	double AnimGameThreadMs = 0.0;
	double AnimEvalMs = 0.0;
	bool bConsumeStaticAnimTimings = true;
	bool bForceTeleportReset = false;

	FString PoseSearchDatabase;
	FString PoseSearchAnim;
	bool bHasPoseSearchResult = false;
	bool bPivotWindowActive = false;
};

// Pure-C++ stateful evaluator for all 5 Phase 0.2 animation quality metrics plus CSV/JSON export.
class FHurlAnimMetricsRecorder
{
public:
	static constexpr float ContactSoleHeightMaxCm = 4.0f;
	static constexpr float ContactVerticalSpeedMaxCmS = 10.0f;
	static constexpr float PosePopThresholdCm = 8.0f;
	static constexpr float LatencyStickChangeMinDeg = 45.0f;
	static constexpr float LatencyFreshFlickMinSpeedCmS = 120.0f;
	static constexpr float LatencyJogMinAngleDeg = 70.0f;
	static constexpr float LatencyJogMinSpeedCmS = 180.0f;
	static constexpr float LatencyJogMaxSpeedCmS = 600.0f;
	static constexpr int32 LatencyTimeoutFrames = 60;
	static constexpr int32 LiveSampleWindowMax = 3600;
	static constexpr int32 LiveSampleTrimTrigger = 4200;

	void Reset(const FString& InSessionTag = TEXT("session"), bool bInRecordAllFrames = true,
		const FVector& InStartLocation = FVector::ZeroVector, float InStartYawDeg = 0.f);
	void NotifyTeleport();
	void RecordPoseSearchResult(const FString& DatabaseName, const FString& AnimName, float SearchCost, bool bPivotWindowActive);

	const FHurlAnimMetricsFrame& Sample(const FHurlAnimMetricsSampleInput& Input, bool bLogDiagnostics = false);
	FHurlAnimMetricsSummary BuildSummary() const;

	FString FormatCsv() const;
	FString FormatSummaryJson(const FHurlAnimMetricsSummary& Summary) const;
	FString FormatSummaryLogLine(const FHurlAnimMetricsSummary& Summary) const;
	bool ExportToFiles(const FString& CsvPath, FHurlAnimMetricsSummary& InOutSummary) const;

	const FString& GetSessionTag() const { return SessionTag; }
	int32 GetFrameCount() const { return TotalFrames; }
	bool HasFrames() const { return TotalFrames > 0; }
	const FVector& GetStartLocation() const { return StartLocation; }
	float GetStartYawDeg() const { return StartYawDeg; }
	const FHurlAnimMetricsFrame& GetLastFrame() const { return LastFrame; }
	const TArray<FHurlAnimMetricsFrame>& GetRecordedFrames() const { return RecordedFrames; }
	const TArray<FHurlAnimLatencyEvent>& GetLatencyEvents() const { return CompletedLatencyEvents; }

private:
	struct FPendingCut
	{
		bool bActive = false;
		int32 StartFrame = 0;
		FVector2D InitialVelDir = FVector2D::ZeroVector;
		FVector2D TargetDir = FVector2D::ZeroVector;
		float DeltaAngleDeg = 0.f;
		float InitialSpeedCmS = 0.f;
		bool bWasJog = false;
	};

	void TrimLiveBuffersIfNeeded();

	FString SessionTag = TEXT("session");
	bool bRecordAllFrames = true;
	bool bHasPrevFrame = false;
	bool bPendingTeleportReset = false;

	int32 TotalFrames = 0;
	double ElapsedTimeSec = 0.0;
	FVector StartLocation = FVector::ZeroVector;
	float StartYawDeg = 0.f;
	FVector EndLocation = FVector::ZeroVector;
	float EndYawDeg = 0.f;

	FVector PrevActorLocation = FVector::ZeroVector;
	FVector PrevBones[5] = {};
	bool bPrevHasBones[5] = {};

	bool bPrevStickActive = false;
	FVector2D PrevStickDir = FVector2D::ZeroVector;
	static constexpr int32 StickHistoryLen = 6;
	FVector2D StickHistory[StickHistoryLen] = {};
	bool bStickHistoryActive[StickHistoryLen] = {};
	int32 StickHistoryCount = 0;
	int32 LastCutTriggerFrame = -100;
	bool bPrevHasVelDir = false;
	FVector2D PrevVelDir = FVector2D::ZeroVector;
	float PrevSpeedCmS = 0.f;
	FPendingCut PendingCut;

	TArray<FHurlAnimMetricsFrame> RecordedFrames;
	FHurlAnimMetricsFrame LastFrame;

	TArray<float> FootSkateSamples;
	double FootSkateSum = 0.0;

	int32 PosePopFrames = 0;
	float PeakBoneDeltaCm = 0.f;
	FName PeakBoneDeltaName = NAME_None;

	TArray<FHurlAnimLatencyEvent> CompletedLatencyEvents;

	TArray<float> MatchCostSamples;
	double MatchCostSum = 0.0;

	TArray<float> AnimTotalMsSamples;
	double AnimTotalMsSum = 0.0;
	TArray<float> AnimEquiv30pMsSamples;
	double AnimEquiv30pMsSum = 0.0;
	TArray<float> ActiveHurlersSamples;
	double ActiveHurlersSum = 0.0;

	int32 PivotFlickEvents = 0;
	int32 PivotDBHitEvents = 0;
	bool bInPivotWindow = false;
	bool bCurrentPivotWindowHit = false;
	FString LastPoseSearchDatabase;
	FString LastPoseSearchAnim;
};

// World subsystem tracking Phase 0.2 locomotion & animation telemetry:
// 1) Foot skate (cm/s, sole-calibrated via ball_l/ball_r + ref-pose ankle offset)
// 2) Pose pops (>8 cm excess bone delta beyond root displacement)
// 3) Input-to-motion latency (frames at 60 fps from >45 deg stick cut to 50% velocity turn)
// 4) Database hit quality (best match cost mean/p95)
// 5) Anim thread cost (lock-free GT + worker-thread eval accumulators, raw & 30-player normalized)
UCLASS()
class UHurlAnimMetricsSubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	// Lightweight RAII scope timer for game-thread animation update (AHurlingPlayer::UpdateAnimation).
	struct FScopedAnimGameThreadTimer
	{
		double StartSeconds = 0.0;
		FScopedAnimGameThreadTimer() : StartSeconds(FPlatformTime::Seconds()) {}
		~FScopedAnimGameThreadTimer()
		{
			UHurlAnimMetricsSubsystem::RecordAnimGameThreadMs((FPlatformTime::Seconds() - StartSeconds) * 1000.0);
		}
	};

	// Lightweight RAII scope timer safe for animation worker threads (FHurlerAnimProxy::Evaluate).
	struct FScopedAnimEvalTimer
	{
		double StartSeconds = 0.0;
		FScopedAnimEvalTimer() : StartSeconds(FPlatformTime::Seconds()) {}
		~FScopedAnimEvalTimer()
		{
			UHurlAnimMetricsSubsystem::RecordAnimEvalMs((FPlatformTime::Seconds() - StartSeconds) * 1000.0);
		}
	};

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Deinitialize() override;

	// Console variable hurl.Anim.Metrics (0=off, 1=HUD overlay + diagnostic logging).
	bool IsMetricsOverlayEnabled() const;
	static bool IsMetricsCVarEnabled();

	// Atomic lock-free timing accumulators safe to call from game thread and animation worker threads.
	static void RecordAnimGameThreadMs(double Ms);
	static void RecordAnimEvalMs(double Ms);
	static void ResetPendingAnimTimings();
	static void ConsumePendingAnimTimings(double& OutGameThreadMs, double& OutEvalMs);

	// Session / tape recording lifecycle.
	void BeginSession(const FString& SessionTag, AHurlingPlayer* TrackedPawn);
	void SampleFrame(AHurlingPlayer* TrackedPawn, const FVector& DesiredStickWorldDir,
		float MatchCost, int32 ActiveHurlers, float DeltaSeconds);
	FHurlAnimMetricsSummary FinishAndExport(const FString& OptionalCsvPath = FString());

	// Thread-safe Pose Search telemetry sink (called from ABP_Hurler_MM or SampleFrame).
	void RecordPoseSearchResult(const FString& DatabaseName, const FString& AnimName, float SearchCost, bool bPivotWindowActive);

	// Returns true when Pawn is the active metrics subject (tracked tape pawn or player-controlled pawn).
	bool IsTrackedSubject(const APawn* Pawn) const;

	// Marks the next sampled frame as a discontinuity (e.g., drill reset/teleport) so velocity/pops aren't spiked.
	void NotifyTeleport();

	void SetGroundZ(float InGroundZ) { GroundZ = InGroundZ; }
	float GetGroundZ() const { return GroundZ; }
	bool IsSessionActive() const { return bSessionActive; }

	FHurlAnimMetricsSummary GetCurrentSummary() const;
	const FHurlAnimMetricsSummary& GetLastSummary() const { return LastSummary; }
	const FHurlAnimMetricsRecorder& GetRecorder() const { return Recorder; }

	// Renders translucent top-right live telemetry card when hurl.Anim.Metrics 1 is active.
	void DrawOverlay(UCanvas* Canvas, UFont* Font, float Scale) const;

private:
	void RefreshAnkleCalibration(const AHurlingPlayer* Pawn);
	FString ResolveExportCsvPath(const FString& OptionalCsvPath) const;

	FHurlAnimMetricsRecorder Recorder;
	FHurlAnimMetricsSummary LastSummary;

	TWeakObjectPtr<AHurlingPlayer> TrackedActor;
	TWeakObjectPtr<AHurlingPlayer> LastSampledPawn;
	TWeakObjectPtr<const USkeletalMesh> CalibratedMesh;

	float CalibratedAnkleOffsetLCm = 0.f;
	float CalibratedAnkleOffsetRCm = 0.f;
	float CalibratedScaleZ = 0.f;
	float GroundZ = 0.f;
	bool bSessionActive = false;
	bool bLiveInitialized = false;

	struct FPendingPoseSearchResult
	{
		FString DatabaseName;
		FString AnimName;
		float SearchCost = 0.f;
		bool bPivotWindowActive = false;
		bool bValid = false;
	};
	mutable FCriticalSection PoseSearchMutex;
	FPendingPoseSearchResult PendingPoseSearch;
};
