#pragma once

#include "CoreMinimal.h"
#include "HurlerAnim.h"

// Data authored with the animation clips (Tools/BuildHurlerMotion.py writes manifest.json; Tools/GenerateHurlerMotionTable.py
// turns it into HurlerMotionTable.inl). Gameplay reads event times from here to time-warp the clips onto its own timeline.
namespace HurlerMotion
{
	// Seconds into the clip at which the named event happens, or Default when the clip does not define it.
	float EventTime(EHurlerClip Clip, const TCHAR* Event, float Default);

	// Where the hurley's sweet spot meets the sliotar at a strike's contact frame, in skeletal-mesh space (cm).
	FVector ContactPoint(EHurlerClip Clip, const FVector& Default);

	// Where the hand releases the sliotar on a hurley strike, in skeletal-mesh space (cm).
	TOptional<FVector> TossPoint(EHurlerClip Clip);

	// Ground speed (cm/s) a locomotion loop advertises; 0 for other clips.
	float LoopSpeed(EHurlerClip Clip);

	// Forward travel in centimetres, and its tangent in cm per authored second.
	struct FTravelKey { float Time; float Distance; float Speed; };
	TConstArrayView<FTravelKey> StrikeTravel(EHurlerClip Clip);
	float TravelDistance(TConstArrayView<FTravelKey> Keys, float Time, float* Speed = nullptr);
}
