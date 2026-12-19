#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlLocomotionComponent.generated.h"

/** The hurler's movement model: stick shaping, the sprint ramp, cuts, stamina, guard and jockey speed caps, set-piece aim. */
UCLASS()
class UHurlLocomotionComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;
};