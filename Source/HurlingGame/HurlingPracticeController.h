#pragma once

#include "GameFramework/PlayerController.h"
#include "HurlingMatch.h"
#include "HurlingPracticeController.generated.h"

class AHurlingPlayer;

enum class EHurlingCameraView : uint8 { Broadcast, Tactical, Upfield, ShotFollow, Count };

UCLASS()
class AHurlingPracticeController final : public APlayerController
{
	GENERATED_BODY()

public:
	void SelectHurler(AHurlingPlayer& Hurler, bool bBlend);
	void CompleteReception(AHurlingPlayer& Receiver);
	void ClearReception();
	EHurlingCameraView GetCameraView() const { return CameraView; }
	const TCHAR* GetCameraViewName() const;
	FVector ScreenToField(const FVector2D& Input, double AttackEnd) const;
	bool IsSelectingSwitchTarget() const { return bSelectingSwitchTarget; }
	const AHurlingPlayer* GetSwitchPreview() const;
	HurlingMatch::ESetupRow GetSetupRow() const { return SetupRow; }

private:
	enum class EDrillCommand : uint8 { None, Reset, Defend, Toggle, Switch, StartMatch, TeamSetup };

	virtual void SetupInputComponent() override;
	virtual void PostProcessInput(float DeltaTime, bool bGamePaused) override;
	void PressShoot();
	void ReleaseShoot();
	void ConfirmOrPass();
	void MoveSetupRow(int32 Direction);
	void NextSetupRow() { MoveSetupRow(1); }
	void CycleCameraView(int32 Direction);
	void NextCameraView() { CycleCameraView(1); }
	void PreviousCameraView() { CycleCameraView(-1); }
	void QueueReset();
	void QueueDefend();
	void OpenMenu();
	void QueueSwitch() { Command = EDrillCommand::Switch; }
	void PressSwitchBumper();
	void ReleaseSwitchBumper();
	void ToggleSwitchSelection();
	void UpdateSwitchSelection();
	void ClearSwitchSelection();

	EDrillCommand Command = EDrillCommand::None;
	EHurlingCameraView CameraView = EHurlingCameraView::Broadcast;
	HurlingMatch::ESetupRow SetupRow = HurlingMatch::ESetupRow::Home;
	TWeakObjectPtr<AHurlingPlayer> IntendedReceiver;
	TWeakObjectPtr<AHurlingPlayer> SwitchPressHurler;
	TWeakObjectPtr<AHurlingPlayer> SwitchPreview;
	TOptional<double> SwitchPressAt;
	bool bSelectingSwitchTarget = false;
	TOptional<double> ReceiveChargeAt;
	TOptional<double> ReceiveReleasedAt;
	FVector ReceiveAim = FVector::ZeroVector;
	bool bReceiveGoal = false;
};
