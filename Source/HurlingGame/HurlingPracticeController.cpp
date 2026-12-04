#include "HurlingPracticeController.h"

#include "GameFramework/PlayerInput.h"
#include "HurlingPlayer.h"

void AHurlingPracticeController::PostProcessInput(float DeltaTime, bool bGamePaused)
{
	Super::PostProcessInput(DeltaTime, bGamePaused);
	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (bGamePaused || !Hurler || !PlayerInput)
	{
		return;
	}

	// Read both raw axes together so Unreal's per-axis dead zones don't snap diagonals.
	const FVector2D Stick(PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftX), PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftY));
	Hurler->ApplyDriveInput(Stick, PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightTriggerAxis));
}
