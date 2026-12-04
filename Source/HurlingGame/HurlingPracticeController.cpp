#include "HurlingPracticeController.h"

#include "Components/InputComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"

void AHurlingPracticeController::SetupInputComponent()
{
	Super::SetupInputComponent();
	InputComponent->BindAction(TEXT("ResetPractice"), IE_Pressed, this, &AHurlingPracticeController::QueueReset);
	InputComponent->BindAction(TEXT("DefendRep"), IE_Pressed, this, &AHurlingPracticeController::QueueDefend);
	InputComponent->BindAction(TEXT("ToggleDrill"), IE_Pressed, this, &AHurlingPracticeController::QueueToggle);
	InputComponent->BindAction(TEXT("SwitchHurler"), IE_Pressed, this, &AHurlingPracticeController::QueueSwitch);
}

void AHurlingPracticeController::SelectHurler(AHurlingPlayer& Hurler, bool bBlend)
{
	if (GetPawn() == &Hurler)
	{
		if (!bBlend)
		{
			SetViewTarget(&Hurler);
		}
		return;
	}

	AActor* PreviousView = GetViewTarget();
	UCharacterMovementComponent* Movement = Hurler.GetCharacterMovement();
	const FVector IncomingVelocity = Movement->Velocity;
	TGuardValue<bool> ManageCamera(bAutoManageActiveCameraTarget, false);
	Possess(&Hurler);
	if (GetPawn() != &Hurler)
	{
		return;
	}
	// Pawn::Restart stops movement during possession; a receiver should keep their stride.
	Movement->Velocity = IncomingVelocity;
	Movement->UpdateComponentVelocity();
	if (bBlend && IsValid(PreviousView) && PreviousView != &Hurler && PreviousView != this)
	{
		SetViewTarget(PreviousView);
		SetViewTargetWithBlend(&Hurler, .42f, VTBlend_Cubic, 0.f, true);
	}
	else
	{
		SetViewTarget(&Hurler);
	}
}

void AHurlingPracticeController::PostProcessInput(float DeltaTime, bool bGamePaused)
{
	Super::PostProcessInput(DeltaTime, bGamePaused);
	if (bGamePaused || !PlayerInput)
	{
		return;
	}

	if (Command != EDrillCommand::None)
	{
		const EDrillCommand Pending = Command;
		Command = EDrillCommand::None;
		if (auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>())
		{
			switch (Pending)
			{
			case EDrillCommand::Reset: Mode->ResetDrill(*this, false); break;
			case EDrillCommand::Defend: Mode->ResetDrill(*this, true); break;
			case EDrillCommand::Toggle: Mode->SetContactDrill(*this, !Mode->IsContactDrill()); break;
			case EDrillCommand::Switch: Mode->SwitchSupport(*this); break;
			default: break;
			}
		}
		return;
	}

	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Hurler)
	{
		return;
	}
	// Read both raw axes together so Unreal's per-axis dead zones don't snap diagonals.
	const FVector2D Stick(PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftX), PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftY));
	const float Sprint = PlayerInput->IsPressed(EKeys::LeftShift) ? 1.f : PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightTriggerAxis);
	const bool bGuard = PlayerInput->IsPressed(EKeys::Q) || PlayerInput->IsPressed(EKeys::Gamepad_LeftShoulder);
	Hurler->ApplyDriveInput(Stick, Sprint, bGuard, DeltaTime);
}
