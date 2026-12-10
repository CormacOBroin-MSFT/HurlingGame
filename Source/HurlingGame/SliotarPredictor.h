#pragma once

#include "CoreMinimal.h"
#include "HurlingPractice.h"
#include "SliotarPredictor.generated.h"

/** Predicted outcome when a struck sliotar path is simulated forward. */
UENUM(BlueprintType)
enum class ESliotarPredictedOutcome : uint8
{
	None           UMETA(DisplayName = "None"),
	Short          UMETA(DisplayName = "Short"),
	PointCandidate UMETA(DisplayName = "Point Candidate"),
	GoalCandidate  UMETA(DisplayName = "Goal Candidate"),
	Wide           UMETA(DisplayName = "Wide"),
};

/** Input configuration for one-shot sliotar trajectory prediction. */
struct FSliotarPredictorParams
{
	/** Fixed integration step in seconds (spec: 1/120 s). */
	double StepSeconds = 1.0 / 120.0;

	/** Simulation horizon in seconds (spec: 4 s -> 480 steps). */
	double HorizonSeconds = 4.0;

	/** Gravity along Z in cm/s^2 (default UE -980 cm/s^2). */
	double GravityZ = -980.0;

	/**
	 * Quadratic air drag coefficient in 1/cm: a_drag = -QuadraticDragCm * |v| * v.
	 * Physically calibrated for a 110 g, 7 cm sliotar so long puck-outs visibly fall shorter than vacuum parabolas.
	 */
	double QuadraticDragCm = 0.000030;

	/** Linear damping matching Chaos rigid body linear damping (1/s). */
	double LinearDamping = 0.015;

	/** Ambient crosswind acceleration in cm/s^2 (optional; matches AHurlingSliotar wind force). */
	FVector WindAcceleration = FVector::ZeroVector;

	/** Catch-height plane in cm for high-catch landing prediction (spec: ~2.2 m). */
	double CatchHeightCm = 220.0;

	/** Ground resting height in cm (sliotar radius). */
	double GroundHeightCm = HurlingPractice::BallRadius;

	/** Optional explicit attacked end sign (+1 or -1); 0 auto-detects whichever end line the path crosses. */
	double PreferredAttackEnd = 0.0;

	/** Downsample interval for stored PathPoints (every N integration steps) to keep debug & render arrays compact. */
	int32 PathPointStride = 3;
};

/** Output of a one-shot sliotar trajectory simulation (recomputed only on strike or deflection). */
USTRUCT(BlueprintType)
struct FSliotarFlightPrediction
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	bool bValid = false;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	FVector StartPosition = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	FVector StartVelocity = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	double StartTimeSeconds = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	TArray<FVector> PathPoints;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	FVector ApexPoint = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	float TimeToApex = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	bool bHasCatchLanding = false;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	FVector CatchLandingPoint = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	float TimeToCatchLanding = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	bool bHasGroundLanding = false;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	FVector GroundLandingPoint = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	float TimeToGroundLanding = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	bool bCrossesEndLine = false;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	FVector EndLineCrossingPoint = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	float TimeToEndLine = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	double CrossedEndSign = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	ESliotarPredictedOutcome Outcome = ESliotarPredictedOutcome::None;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	float ExpectedFlightDuration = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Sliotar|Prediction")
	float HorizontalDistanceCm = 0.f;

	/** Returns the primary landing target (catch-height landing when available, else ground landing, else end-line crossing). */
	FVector GetPrimaryLandingPoint() const
	{
		if (bCrossesEndLine && (Outcome == ESliotarPredictedOutcome::GoalCandidate
			|| Outcome == ESliotarPredictedOutcome::PointCandidate
			|| Outcome == ESliotarPredictedOutcome::Wide))
		{
			return EndLineCrossingPoint;
		}
		if (bHasCatchLanding)
		{
			return CatchLandingPoint;
		}
		if (bHasGroundLanding)
		{
			return GroundLandingPoint;
		}
		return PathPoints.IsEmpty() ? StartPosition : PathPoints.Last();
	}

	/** Remaining time until primary landing / end-line crossing from the given world time. */
	float GetRemainingTime(double CurrentWorldTime) const
	{
		if (!bValid)
		{
			return 0.f;
		}
		const float Elapsed = static_cast<float>(FMath::Max(0.0, CurrentWorldTime - StartTimeSeconds));
		return FMath::Max(0.f, ExpectedFlightDuration - Elapsed);
	}

	/** Normalized flight progress in [0, 1]. */
	float GetFlightProgress(double CurrentWorldTime) const
	{
		if (!bValid || ExpectedFlightDuration <= KINDA_SMALL_NUMBER)
		{
			return 1.f;
		}
		const float Elapsed = static_cast<float>(FMath::Max(0.0, CurrentWorldTime - StartTimeSeconds));
		return FMath::Clamp(Elapsed / ExpectedFlightDuration, 0.f, 1.f);
	}

	void Reset()
	{
		*this = FSliotarFlightPrediction();
	}
};

/**
 * Layer 2: Pure C++ deterministic flight simulator for struck/deflected sliotars.
 * Simulates forward in one shot at 1/120 s for up to 4 s with gravity + quadratic air drag.
 */
struct HURLINGGAME_API FSliotarPredictor
{
	/** Default quadratic air drag used by both AHurlingSliotar physics and FSliotarPredictor (1/cm). */
	static constexpr double DefaultQuadraticDragCm = 0.000030;

	/** Simulates a sliotar flight from StartPos with StartVel. Never called on a timer; call on strike/deflection only. */
	static FSliotarFlightPrediction Simulate(
		const FVector& StartPos,
		const FVector& StartVel,
		double StartTimeSeconds = 0.0,
		const FSliotarPredictorParams& Params = FSliotarPredictorParams());

	/** Classifies an end-line crossing point against the GAA goal frame (goal / point / wide). */
	static ESliotarPredictedOutcome ClassifyEndLineCrossing(const FVector& CrossingPoint);

	/** Human-readable name for debug overlay & logs. */
	static const TCHAR* GetOutcomeName(ESliotarPredictedOutcome Outcome);

	/** Debug draw colour matching the spec: green=goal, white=point, red=wide, grey=short. */
	static FColor GetOutcomeDebugColor(ESliotarPredictedOutcome Outcome);
};
