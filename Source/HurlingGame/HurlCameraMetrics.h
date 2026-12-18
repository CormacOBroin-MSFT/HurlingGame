#pragma once

#include "CoreMinimal.h"

struct FHurlCameraTelemetrySample
{
	double TimeSec = 0.0;
	float DeltaSec = 0.f;
	FVector Location = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
	float FovDeg = 40.f;
	float Aspect = 16.f / 9.f;
	bool bInPlay = true;
	bool bReplay = false;
	bool bCut = false;

	FVector2D BallUV = FVector2D(0.5, 0.5);
	bool bBallInFront = false;

	FVector2D PlayerUV = FVector2D(0.5, 0.5);
	bool bPlayerInFront = false;
	float PlayerScreenHeightFrac = 0.f;

	// Replay-specific diagnostics
	bool bReplaySubjectInCentral60 = true;
	float ReplayMinOccluderDistCm = 10000.f;
	int32 ReplayShotIndex = 0;
};

struct FHurlCameraMetricsReport
{
	int32 TotalSamples = 0;
	int32 InPlayNonCutSamples = 0;
	int32 SmoothnessEvaluatedSamples = 0;
	double TotalNonCutSeconds = 0.0;

	double PositionJitterRmsCm = 0.0;
	double PositionJitterMaxCm = 0.0;
	double RotationJitterRmsDeg = 0.0;
	double RotationJitterMaxDeg = 0.0;

	int32 DirectionReversalFrames = 0;
	double DirectionReversalsPerMin = 0.0;

	int32 BallSafeFrameHits = 0;
	double BallSafeFramePct = 0.0;
	int32 PlayerSafeFrameHits = 0;
	double PlayerSafeFramePct = 0.0;

	float MinFovDeg = 0.f;
	float MaxFovDeg = 0.f;
	float MinPlayerScreenHeightFrac = 1.f;
	float MeanPlayerScreenHeightFrac = 0.f;

	// Replay metrics
	int32 ReplaySubjectCentral60Hits = 0;
	double ReplaySubjectCentral60Pct = 100.0;
	float ReplayMinOccluderClearanceCm = 10000.f;

	FString ToSummaryString() const;
};

struct FHurlPathComparisonResult
{
	int32 ComparedSamples = 0;
	double MaxDiffCm = 0.0;
	double RmsDiffCm = 0.0;
	double MaxDiffAtTimeSec = 0.0;
};

namespace HurlCameraMetrics
{
	inline constexpr double CentredLowPassWindowSec = 0.25;
	inline constexpr double CentredLowPassHalfWindowSec = 0.125;
	inline constexpr double ReversalMinSpeedCmS = 5.0;
	inline constexpr double SafeFrameInnerFrac = 0.85;
	inline constexpr double SafeFrameMarginFrac = 0.5 * (1.0 - SafeFrameInnerFrac); // 0.075

	// Phase 1.1 acceptance targets (cm, deg, /min, %)
	inline constexpr double TargetPosJitterRmsCm = 0.5;
	inline constexpr double TargetPosJitterMaxCm = 2.0;
	inline constexpr double TargetRotJitterRmsDeg = 0.03;
	inline constexpr double TargetRotJitterMaxDeg = 0.15;
	inline constexpr double TargetReversalsPerMin = 2.0;
	inline constexpr double TargetFrameTimeMatchCm = 5.0;
	inline constexpr double TargetBallSafeFramePct = 99.0;
	inline constexpr double TargetPlayerSafeFramePct = 100.0;
	inline constexpr double TargetProAngledPlayerHeightFrac = 0.09;
	inline constexpr double TargetReplayMinClearanceCm = 150.0;
	inline constexpr double TargetReplayMinShotDurationSec = 2.0;

	bool IsInsideSafeFrame(const FVector2D& UV, bool bInFront, double InnerFrac = SafeFrameInnerFrac);

	/** Evaluates smoothness (0.25 s centred low-pass residual), reversals, and framing over telemetry samples. */
	FHurlCameraMetricsReport Evaluate(const TArray<FHurlCameraTelemetrySample>& Samples, bool bReplayMode = false);

	/** Compares two camera trajectories sampled at different fixed frame rates (e.g., 30 vs 60 vs 144 fps). */
	FHurlPathComparisonResult ComparePaths(
		const TArray<FHurlCameraTelemetrySample>& SamplesA,
		const TArray<FHurlCameraTelemetrySample>& SamplesB,
		double CutGuardSec = 0.05);

	/** Computes projected screen-height fraction (0..1) of a standing player (feet to head) for the given POV. */
	float ComputePlayerScreenHeightFrac(
		const FVector& FeetWorldPos,
		double PlayerHeightCm,
		const FVector& CamLoc,
		const FRotator& CamRot,
		float HorizontalFovDeg,
		float AspectRatio);
}
