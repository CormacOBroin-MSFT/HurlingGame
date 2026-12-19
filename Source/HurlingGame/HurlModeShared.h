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
}
