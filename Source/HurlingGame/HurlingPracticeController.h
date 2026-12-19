#pragma once

#include "GameFramework/PlayerController.h"
#include "HurlCameraUserSettings.h"
#include "HurlPassingTuning.h"
#include "HurlingMatch.h"
#include "HurlingPracticeController.generated.h"

class AHurlingPlayer;
class UHurlInputRecorder;

UCLASS()
class AHurlingPracticeController final : public APlayerController
{
	GENERATED_BODY()

public:
	AHurlingPracticeController();
	UHurlInputRecorder* GetInputRecorder() const { return InputRecorder; }
	void SelectHurler(AHurlingPlayer& Hurler, bool bBlend);
	void SetSimulationSpectator(bool bEnabled);
	bool IsSimulationSpectator() const { return bSimulationSpectator; }
	AHurlingPlayer* GetCameraHurler() const;
	void CompleteReception(AHurlingPlayer& Receiver);
	void ClearReception();
	EHurlingCameraView GetCameraView() const { return CameraView; }
	/** Selects a camera without saving it (mode changes, tests). */
	void SetCameraView(EHurlingCameraView NewView);
	/** The player picked a camera (console): selected, and saved as the mode's camera when it is in the mode's cycle. */
	void SelectCameraView(EHurlingCameraView NewView);
	/** Selects the mode's saved camera (Broadcast in team play, Pro in Be a Pro until one is chosen). */
	void ApplySavedCamera(bool bBeAPro);
	const TCHAR* GetCameraViewName() const;
	static const TCHAR* GetCameraViewName(EHurlingCameraView View);
	/** Cameras in the D-pad cycle: Broadcast, End-to-End, Pro, Pro Angled (PT P8b: the Pro camera in every mode). */
	int32 GetCameraViewCycleCount() const;
	/** PT P8a closeness: each camera's preset (0 = closest .. GetCameraClosenessCount() - 1 = widest), saved per camera. */
	int32 GetCameraCloseness() const { return GetCameraCloseness(CameraView); }
	int32 GetCameraCloseness(EHurlingCameraView View) const;
	int32 GetCameraClosenessCount() const;
	void SetCameraCloseness(EHurlingCameraView View, int32 Preset);
	/** D-pad Up (-1, closer) / Down (+1, wider) on the selected camera. */
	void AdjustCameraCloseness(int32 Direction);
	FString GetCameraClosenessName() const { return GetCameraClosenessName(CameraView); }
	FString GetCameraClosenessName(EHurlingCameraView View) const;
	/** Through-ball assist (user setting: Y in the pause menu or hurl.Pass.Assist). */
	EHurlPassAssist GetPassAssist() const { return PassAssist; }
	void SetPassAssist(EHurlPassAssist NewAssist);
	void CyclePassAssist(int32 Direction);
	const TCHAR* GetPassAssistName() const;
	/** Tackle context icon above the rival X would challenge (user setting: X in the pause menu or hurl.Tackle.Icon). */
	bool IsTackleIconEnabled() const;
	void SetTackleIconEnabled(bool bEnabled) { bTackleIcon = bEnabled; }
	FVector ScreenToField(const FVector2D& Input, double AttackEnd) const;
	/** Be a Pro: the camera yaw the left stick is read against (latched while it is held through a camera swing). */
	double GetProStickYawDeg() const { return ProStickYawDeg; }
	bool IsSelectingSwitchTarget() const { return bSelectingSwitchTarget; }
	/** PT P8b: R3 held in the Pro camera swings the view onto the sliotar (cleared on a camera change and on pause). */
	bool IsBallFocusHeld() const;
	const AHurlingPlayer* GetSwitchPreview() const;
	HurlingMatch::ESetupRow GetSetupRow() const { return SetupRow; }

private:
	enum class EDrillCommand : uint8 { None, Reset, Defend, Toggle, Switch, StartMatch, TeamSetup };

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void SetupInputComponent() override;
	virtual void PostProcessInput(float DeltaTime, bool bGamePaused) override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;
	/** Records the controlled shirt on the human's AHurlingPlayerState (bookkeeping only). */
	void NoteControlledHurler(const AHurlingPlayer& Hurler);
	void HandleTapePlaybackStarted(const FString& TapeName);
	void HandleTapePlaybackFinished(const FString& TapeName);
	void HandleWorldPostActorTick(UWorld* InWorld, ELevelTick TickType, float DeltaSeconds);
	void PressShoot();
	void ReleaseShoot();
	void ConfirmOrPass();
	void PressThroughBall();
	void ReleaseThroughBall();
	/** X / Square: the stick tackle, scoop or leap in play; toggles the tackle icon in the pause menu. */
	void PressStickTackle();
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
	/** R3: ball focus (held) in the Pro camera, the switch-target pick (tap) on every other camera. */
	void PressRightStick();
	void ReleaseRightStick();
	void SetBallFocus(bool bHeld);
	void ToggleSwitchSelection();
	void UpdateSwitchSelection();
	void ClearSwitchSelection();
	/** Be a Pro: latches the stick's camera yaw when it is pushed, holds it while the camera swings, and re-latches when
	 *  it is released or the camera settles (UHurlBeAProTuning Controls). */
	void UpdateProStickFrame(const FVector2D& Stick, float DeltaTime);

	UPROPERTY()
	TObjectPtr<UHurlInputRecorder> InputRecorder;

	FDelegateHandle PostActorTickHandle;
	FVector LatestStickWorldDir = FVector::ZeroVector;
	double ProStickYawDeg = 0.0;
	double ProStickPrevCamYawDeg = 0.0;
	double ProStickCamYawRateDegS = 0.0;
	double ProStickSettledSec = 0.0;
	bool bProStickHeld = false;
	bool bProStickFrameValid = false;
	bool bMetricsSessionOwnedByTape = false;
	bool bSimulationSpectator = false;
	TWeakObjectPtr<AHurlingPlayer> SpectatedHurler;
	EDrillCommand Command = EDrillCommand::None;
	EHurlingCameraView CameraView = EHurlingCameraView::Broadcast;
	EHurlPassAssist PassAssist = EHurlPassAssist::Assisted;
	HurlingMatch::ESetupRow SetupRow = HurlingMatch::ESetupRow::Home;
	TWeakObjectPtr<AHurlingPlayer> IntendedReceiver;
	TWeakObjectPtr<AHurlingPlayer> SwitchPressHurler;
	TWeakObjectPtr<AHurlingPlayer> SwitchPreview;
	TOptional<double> SwitchPressAt;
	bool bSelectingSwitchTarget = false;
	TOptional<double> ReceiveChargeAt;
	TOptional<double> ReceiveReleasedAt;
	/** Y off the ball with a pass on its way to a teammate: a first-time through ball on the catch. */
	TOptional<double> ReceiveThroughAt;
	TOptional<double> ReceiveThroughReleasedAt;
	TOptional<bool> bTackleIcon;
	FVector ReceiveAim = FVector::ZeroVector;
	float ReceiveLoft = 0.f;
	bool bReceiveGoal = false;
};
