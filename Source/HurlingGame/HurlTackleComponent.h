#pragma once

#include "CoreMinimal.h"
#include "HurlPlayerPart.h"
#include "HurlTackleComponent.generated.h"

/** Tackles made and taken: the contact in progress, the jockey and the shoulder battle (jostle). */
UCLASS()
class UHurlTackleComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;
};