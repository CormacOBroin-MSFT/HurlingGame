#pragma once

#include "CoreMinimal.h"
#include "BonePose.h"

enum class EHurlingReachLimb : uint8
{
	LeftHand,    // upperarm_l -> lowerarm_l -> hand_l (catching / hand-pass / gathering)
	RightHurley  // upperarm_r -> lowerarm_r -> hand_r (hurley contact guidance)
};

// Bounded component-space Active-Touch reach warp applied around an action's contact frame.
struct FHurlingReachWarp
{
	bool bActive = false;
	EHurlingReachLimb Limb = EHurlingReachLimb::LeftHand;
	FVector TargetCS = FVector::ZeroVector;          // Desired contact position in skeletal-mesh space (cm)
	FVector EndEffectorOffsetCS = FVector::ZeroVector; // Offset from hand bone to actual contact socket (cm)
	bool bAutoHurleyBasOffset = false;               // When true on RightHurley, measures hurley_bas_r - hand_r automatically
	float CurrentTime = 0.f;                         // Current clip playback time (s)
	float ContactTime = 0.f;                         // Peak contact_s (s)
	float WindowHalfWidth = 0.16f;                   // Bell-curve half-width around ContactTime (s)
	float MaxWarpCm = 28.f;                          // Anatomical safety clamp (hard-capped at <= 28 cm)
	float WeightScale = 1.f;                         // Extra blend scalar (0..1)
};

namespace HurlingBallWarper
{
	inline constexpr float DefaultMinHorizonSec = 0.05f;
	inline constexpr float DefaultMaxHorizonSec = 0.35f;
	inline constexpr float HardMaxWarpCm = 28.f;

	// Predicts sliotar ballistic trajectory under GravityZ over [MinHorizonSec, MaxHorizonSec] and locates
	// the closest intercept point to PlayerPos (+ PlayerVel * t). Returns true when within ReachRadius.
	bool PredictBallIntercept(
		const FVector& BallPos,
		const FVector& BallVel,
		float GravityZ,
		const FVector& PlayerPos,
		float ReachRadius,
		FVector& OutInterceptWorld,
		float& OutTimeToIntercept,
		const FVector& PlayerVel = FVector::ZeroVector,
		float MinHorizonSec = DefaultMinHorizonSec,
		float MaxHorizonSec = DefaultMaxHorizonSec);

	// Smooth raised bell-curve weight peaking at 1.0 when CurrentTime == ContactTime and 0.0 outside +-HalfWidth.
	float EvaluateReachBellWeight(float CurrentTime, float ContactTime, float WindowHalfWidth);

	// Convenience builder converting a world intercept point into a bounded component-space FHurlingReachWarp.
	FHurlingReachWarp BuildReachWarp(
		const FVector& InterceptWorld,
		const FTransform& ComponentToWorld,
		EHurlingReachLimb Limb,
		float CurrentTime,
		float ContactTime,
		float WeightScale = 1.f,
		float WindowHalfWidth = 0.16f,
		float MaxWarpCm = HardMaxWarpCm,
		const FVector& EndEffectorOffsetCS = FVector::ZeroVector,
		bool bAutoHurleyBasOffset = false);

	// Applies analytic two-bone arm/shoulder warp directly on FCompactPose with <= 28 cm anatomical reach clamp.
	bool ApplyBallReachWarp(FCompactPose& Pose, const FBoneContainer& Bones, const FHurlingReachWarp& Warp);
}
