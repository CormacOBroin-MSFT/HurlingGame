#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlPlayResolver.generated.h"

/** Ball, pass, contact and keeper-read services shared by the match and the drills. */
UCLASS(Within=HurlingPracticeMode)
class UHurlPlayResolver final : public UHurlModeService
{
	GENERATED_BODY()
};