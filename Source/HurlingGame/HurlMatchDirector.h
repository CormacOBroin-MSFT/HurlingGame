#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlMatchDirector.generated.h"

/** The match: lifecycle, restarts, set pieces, the boundary, carries and the match tick and AI shape. */
UCLASS(Within=HurlingPracticeMode)
class UHurlMatchDirector final : public UHurlModeDirector
{
	GENERATED_BODY()

public:
	virtual void TickActivity(float DeltaSeconds) override;
};