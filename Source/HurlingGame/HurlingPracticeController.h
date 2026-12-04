#pragma once

#include "GameFramework/PlayerController.h"
#include "HurlingPracticeController.generated.h"

class AHurlingPlayer;

UCLASS()
class AHurlingPracticeController final : public APlayerController
{
	GENERATED_BODY()

public:
	void SelectHurler(AHurlingPlayer& Hurler, bool bBlend);
	void CompleteReception(AHurlingPlayer& Receiver);
	void ClearReception();

private:
	enum class EDrillCommand : uint8 { None, Reset, Defend, Toggle, Switch };

	virtual void SetupInputComponent() override;
	virtual void PostProcessInput(float DeltaTime, bool bGamePaused) override;
	void PressShoot();
	void ReleaseShoot();
	void QueueReset() { Command = EDrillCommand::Reset; }
	void QueueDefend() { Command = EDrillCommand::Defend; }
	void QueueToggle() { Command = EDrillCommand::Toggle; }
	void QueueSwitch() { Command = EDrillCommand::Switch; }

	EDrillCommand Command = EDrillCommand::None;
	TWeakObjectPtr<AHurlingPlayer> IntendedReceiver;
	TOptional<double> ReceiveChargeAt;
	TOptional<double> ReceiveReleasedAt;
	FVector ReceiveAim = FVector::ZeroVector;
	bool bReceiveGoal = false;
};
