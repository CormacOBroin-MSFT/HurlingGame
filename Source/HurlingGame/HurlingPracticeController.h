#pragma once

#include "GameFramework/PlayerController.h"
#include "HurlingPracticeController.generated.h"

UCLASS()
class AHurlingPracticeController final : public APlayerController
{
	GENERATED_BODY()

private:
	virtual void PostProcessInput(float DeltaTime, bool bGamePaused) override;
};
