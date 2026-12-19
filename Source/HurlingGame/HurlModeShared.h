#pragma once

#include "CoreMinimal.h"
#include "HurlingPractice.h"

/** Helpers shared by the mode's parts (one definition each, so unity blobs never see two). */
namespace HurlModeShared
{
	inline FVector OnPitch(const FVector& Position)
	{
		using namespace HurlingPractice;
		return FVector(FMath::Clamp(Position.X, -GoalLine + 140, GoalLine - 140),
			FMath::Clamp(Position.Y, -Touchline + 140, Touchline - 140), Position.Z);
	}

	/** A hurler's spot on his formation mark, facing the end he attacks. */
	inline FTransform AtMark(FVector Position, double Attack)
	{
		Position.Z = HurlingPractice::CapsuleHalfHeight + 2.0;
		return FTransform(FRotator(0, Attack > 0 ? 0 : 180, 0), Position);
	}
}
