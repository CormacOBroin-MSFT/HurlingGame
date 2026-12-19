#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlBallCarryComponent.generated.h"

/** The ball you hold: hand and hurley sockets, the carried ball's position, the cosmetic snap and the solo. */
UCLASS()
class UHurlBallCarryComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;
};