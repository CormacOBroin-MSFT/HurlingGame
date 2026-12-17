#pragma once

#include "GameFramework/PlayerController.h"
#include "HurlPassingTuning.h"
#include "HurlingMatch.h"
#include "HurlingPracticeController.generated.h"

class AHurlingPlayer;
class UHurlInputRecorder;

/** BeAPro (Phase 7) joins the D-pad cycle only in a Be a Pro match, where it is the default. */
enum class EHurlingCameraView : uint8 { ProAngled, Broadcast, EndToEnd, BeAPro, Count };
enum class EHurlingCameraZoom : uint8 { VeryClose, Close, Normal, Wide, VeryWide, Count };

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
	void SetCameraView(EHurlingCameraView NewView);
	const TCHAR* GetCameraViewName() const;
	/** Views in the D-pad cycle: the Be a Pro follow cam is added only while a Be a Pro match is on. */
	int32 GetCameraViewCycleCount() const;
	EHurlingCameraZoom GetCameraZoomLevel() const { return CameraZoomLevel; }
	void SetCameraZoomLevel(EHurlingCameraZoom NewZoom);
	void AdjustCameraZoom(int32 Direction);
	const TCHAR* GetCameraZoomName() const;
	/** Through-ball assist (user setting: Y in the pause menu or hurl.Pass.Assist). */
	EHurlPassAssist GetPassAssist() const { return PassAssist; }
	void SetPassAssist(EHurlPassAssist NewAssist);
	void CyclePassAssist(int32 Direction);
	const TCHAR* GetPassAssistName() const;
	/** Tackle context icon above the rival X would challenge (user setting: X in the pause menu or hurl.Tackle.Icon). */
	bool IsTackleIconEnabled() const;
	void SetTackleIconEnabled(bool bEnabled) { bTackleIcon = bEnabled; }
	/** Normalized zoom depth in [-1..+1]: -1 = Very Close, 0 = Normal (1.0x), +1 = Very Wide. */
	float GetCameraZoomNormalized() const;
	FVector ScreenToField(const FVector2D& Input, double AttackEnd) const;
	/** Be a Pro: the camera yaw the left stick is read against (latched while it is held through a camera swing). */
	double GetProStickYawDeg() const { return ProStickYawDeg; }
	bool IsSelectingSwitchTarget() const { return bSelectingSwitchTarget; }
	const AHurlingPlayer* GetSwitchPreview() const;
	HurlingMatch::ESetupRow GetSetupRow() const { return SetupRow; }

private:
	enum class EDrillCommand : uint8 { None, Reset, Defend, Toggle, Switch, StartMatch, TeamSetup };

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void SetupInputComponent() override;
	virtual void PostProcessInput(float DeltaTime, bool bGamePaused) override;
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
	EHurlingCameraView CameraView = EHurlingCameraView::ProAngled;
	EHurlingCameraZoom CameraZoomLevel = EHurlingCameraZoom::Normal;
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
