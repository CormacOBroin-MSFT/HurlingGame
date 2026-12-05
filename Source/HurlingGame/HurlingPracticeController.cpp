#include "HurlingPracticeController.h"

#include "Components/InputComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "HurlingPlayer.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"

void AHurlingPracticeController::SetupInputComponent()
{
	Super::SetupInputComponent();
	InputComponent->BindAction(TEXT("ResetPractice"), IE_Pressed, this, &AHurlingPracticeController::QueueReset);
	InputComponent->BindAction(TEXT("DefendRep"), IE_Pressed, this, &AHurlingPracticeController::QueueDefend);
	InputComponent->BindAction(TEXT("ToggleDrill"), IE_Pressed, this, &AHurlingPracticeController::QueueToggle);
	InputComponent->BindAction(TEXT("SwitchHurler"), IE_Pressed, this, &AHurlingPracticeController::QueueSwitch);
	InputComponent->BindAction(TEXT("NextCameraView"), IE_Pressed, this, &AHurlingPracticeController::NextCameraView);
	InputComponent->BindAction(TEXT("PreviousCameraView"), IE_Pressed, this, &AHurlingPracticeController::PreviousCameraView);
	InputComponent->BindAction(TEXT("Shoot"), IE_Pressed, this, &AHurlingPracticeController::PressShoot);
	InputComponent->BindAction(TEXT("Shoot"), IE_Released, this, &AHurlingPracticeController::ReleaseShoot);
}

void AHurlingPracticeController::CycleCameraView(int32 Direction)
{
	constexpr int32 Count = static_cast<int32>(EHurlingCameraView::Count);
	CameraView = static_cast<EHurlingCameraView>((static_cast<int32>(CameraView) + Direction + Count) % Count);
}

const TCHAR* AHurlingPracticeController::GetCameraViewName() const
{
	switch (CameraView)
	{
	case EHurlingCameraView::Tactical: return TEXT("Tactical");
	case EHurlingCameraView::Upfield: return TEXT("Upfield");
	case EHurlingCameraView::ShotFollow: return TEXT("Shot Follow");
	default: return TEXT("Broadcast");
	}
}

FVector AHurlingPracticeController::ScreenToField(const FVector2D& Input, double AttackEnd) const
{
	const FVector Up = CameraView == EHurlingCameraView::Upfield
		? FVector(AttackEnd, 0, 0) : HurlingPractice::ScreenUp;
	return FVector::CrossProduct(FVector::UpVector, Up) * Input.X + Up * Input.Y;
}

void AHurlingPracticeController::ClearReception()
{
	IntendedReceiver.Reset();
	ReceiveChargeAt.Reset();
	ReceiveReleasedAt.Reset();
}

void AHurlingPracticeController::PressShoot()
{
	ClearReception();
	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Hurler)
	{
		return;
	}
	const auto* Mode = GetWorld()->GetAuthGameMode<AHurlingPracticeMode>();
	const auto* Ball = Hurler->GetSliotar();
	if (Mode && (Mode->IsFirstTouchDrill() || Mode->IsMatch()) && !Mode->IsPlayStopped()
		&& Ball && Ball->GetReceiver() && Ball->GetReceiver()->IsHome())
	{
		IntendedReceiver = Ball->GetReceiver();
		ReceiveChargeAt = GetWorld()->GetTimeSeconds();
		Hurler->ShowCue(TEXT("Shot queued for the runner."));
		return;
	}
	Hurler->BeginShot();
}

void AHurlingPracticeController::ReleaseShoot()
{
	AHurlingPlayer* Hurler = Cast<AHurlingPlayer>(GetPawn());
	if (!Hurler)
	{
		return;
	}
	if (ReceiveChargeAt.IsSet())
	{
		ReceiveReleasedAt = GetWorld()->GetTimeSeconds();
		bReceiveGoal = Hurler->IsGoalModifierHeld();
		const double Right = PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftX)
			+ int32(IsInputKeyDown(EKeys::D)) - int32(IsInputKeyDown(EKeys::A));
		const double Up = PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftY)
			+ int32(IsInputKeyDown(EKeys::W)) - int32(IsInputKeyDown(EKeys::S));
		ReceiveAim = ScreenToField(FVector2D(Right, Up), Hurler->AttackEnd()).GetSafeNormal(FMath::Square(.18));
		return;
	}
	Hurler->EndShot();
}

void AHurlingPracticeController::CompleteReception(AHurlingPlayer& Receiver)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (GetPawn() == &Receiver && IntendedReceiver.Get() == &Receiver && ReceiveChargeAt.IsSet())
	{
		if (!ReceiveReleasedAt.IsSet())
		{
			Receiver.ResumeShotCharge(*ReceiveChargeAt);
		}
		else if (Now - *ReceiveReleasedAt <= .40)
		{
			const float Power = FMath::Clamp(static_cast<float>(*ReceiveReleasedAt - *ReceiveChargeAt)
				/ HurlingPractice::ChargeDuration, 0.f, 1.f);
			Receiver.QueueReceivedShot(Power, bReceiveGoal, ReceiveAim);
		}
	}
	ClearReception();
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
			case EDrillCommand::Toggle: Mode->CycleDrill(*this); break;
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
	if (ReceiveChargeAt.IsSet() && (!Hurler->GetSliotar()
		|| Hurler->GetSliotar()->GetReceiver() != IntendedReceiver.Get()))
	{
		ClearReception();
	}
	// Read both raw axes together so Unreal's per-axis dead zones don't snap diagonals.
	const FVector2D Stick(PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftX), PlayerInput->GetRawKeyValue(EKeys::Gamepad_LeftY));
	const float Sprint = PlayerInput->IsPressed(EKeys::LeftShift) ? 1.f : PlayerInput->GetRawKeyValue(EKeys::Gamepad_RightTriggerAxis);
	const bool bGuard = PlayerInput->IsPressed(EKeys::Q) || PlayerInput->IsPressed(EKeys::Gamepad_LeftShoulder);
	Hurler->ApplyDriveInput(Stick, Sprint, bGuard, DeltaTime);
}
