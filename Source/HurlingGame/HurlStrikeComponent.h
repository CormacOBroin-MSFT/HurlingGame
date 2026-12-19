#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlStrikeComponent.generated.h"

/** Swing execution: clip choice, the toss warp, strike footwork, the pop-up, the contact point, the release and the launch. */
UCLASS()
class UHurlStrikeComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;
};