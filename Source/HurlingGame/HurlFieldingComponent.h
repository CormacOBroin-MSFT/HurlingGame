#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlFieldingComponent.generated.h"

/** Winning a ball that is not yours: the ground lift, the catch, the high-field leap and the keeper's gather. */
UCLASS()
class UHurlFieldingComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;
};