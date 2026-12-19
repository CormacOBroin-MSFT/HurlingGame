#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlStrikeIntentComponent.generated.h"

/** Swing intent: charging and queueing shots, passes, through balls, lobs and clearances, AI intents and the feint. */
UCLASS()
class UHurlStrikeIntentComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;
};