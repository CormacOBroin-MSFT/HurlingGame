#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlAnimDriverComponent.generated.h"

/** Game-thread animation driver: action choice, blends, look, lean, skid, the legacy matcher, the skill overlay, reactions and the keeper stance, handed to UHurlerAnimInstance. */
UCLASS()
class UHurlAnimDriverComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;
};