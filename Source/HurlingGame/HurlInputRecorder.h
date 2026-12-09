#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "InputCoreTypes.h"
#include "HurlInputRecorder.generated.h"

class FJsonObject;
class UPlayerInput;

namespace HurlAnimCVars
{
	/**
	 * Returns true when the legacy FHurlingMotionMatcher path is active
	 * (hurl.Anim.UseLegacyMM != 0, default 1 for Phases 0-2), or false for the UE Pose Search path.
	 */
	bool UseLegacyMotionMatcher();
}

enum class EHurlTapeMode : uint8
{
	Idle,
	Recording,
	Playing
};

struct FHurlTapeFrame
{
	int32 FrameIndex = 0;
	double DeltaTime = 1.0 / 60.0;
	float LeftStickX = 0.f;
	float LeftStickY = 0.f;
	float RightStickX = 0.f;
	float RightStickY = 0.f;
	float RightTrigger = 0.f;
	float LeftTrigger = 0.f;
	bool bPass = false;
	bool bShoot = false;
	bool bSolo = false;
	bool bScoop = false;
	bool bShoulder = false;
	bool bGuard = false;
	bool bRightStickClick = false;
};

struct FHurlInputTape
{
	static constexpr int32 CurrentSchemaVersion = 1;
	static constexpr double DefaultFps = 60.0;
	static constexpr double DefaultFixedDt = 1.0 / 60.0;

	int32 SchemaVersion = CurrentSchemaVersion;
	FString Name;
	double Fps = DefaultFps;
	double FixedDt = DefaultFixedDt;
	FVector StartLocation = FVector::ZeroVector;
	float StartYawDeg = 0.f;
	bool bCarryBall = false;
	TArray<FHurlTapeFrame> Frames;

	TSharedRef<FJsonObject> ToJsonObject() const;
	bool FromJsonObject(const TSharedRef<FJsonObject>& Root);
	bool SerializeToJsonString(FString& OutJson) const;
	bool DeserializeFromJsonString(const FString& InJson);
	bool SaveToFile(const FString& FilePath) const;
	bool LoadFromFile(const FString& FilePath);
};

DECLARE_MULTICAST_DELEGATE_OneParam(FOnHurlTapeLifecycle, const FString& /*TapeName*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnHurlTapeFrame, int32 /*FrameIndex*/, const FHurlTapeFrame& /*Frame*/, float /*DeltaTime*/);

UCLASS()
class UHurlInputRecorder final : public UActorComponent
{
	GENERATED_BODY()

public:
	UHurlInputRecorder();

	bool StartRecording(const FString& InTapeName);
	bool StopTape();
	bool StartPlayback(const FString& InTapeName, const FString& InOptionalVideoFrameDir = FString());

	EHurlTapeMode GetMode() const { return Mode; }
	bool IsRecording() const { return Mode == EHurlTapeMode::Recording; }
	bool IsPlaying() const { return Mode == EHurlTapeMode::Playing; }
	bool HasFinishedPlayback() const { return bHasFinishedPlayback; }
	const FString& GetActiveTapeName() const { return ActiveTape.Name; }
	int32 GetPlaybackFrameIndex() const { return PlaybackFrameIndex; }
	int32 GetTotalPlaybackFrames() const { return ActiveTape.Frames.Num(); }
	FVector GetPlaybackEndLocation() const { return PlaybackEndLocation; }
	FRotator GetPlaybackEndRotation() const { return PlaybackEndRotation; }
	const FHurlInputTape& GetActiveTape() const { return ActiveTape; }

	bool ConsumePlaybackDriveOverride(
		FVector2D& OutLeftStick,
		float& OutSprint,
		bool& OutGuard,
		bool& OutSolo,
		FVector2D& OutRightStick) const;

	void TickFromController(float InDeltaTime, UPlayerInput* InPlayerInput);

	void SetTapeDirectoryOverride(const FString& InDirectory) { TapeDirOverride = InDirectory; }

	static FString ResolveTapeReadPath(const FString& InTapeName, const FString& InDirOverride = FString());
	static FString ResolveTapeWritePath(const FString& InTapeName, const FString& InDirOverride = FString());

	FOnHurlTapeLifecycle OnPlaybackStarted;
	FOnHurlTapeLifecycle OnPlaybackFinished;
	FOnHurlTapeFrame OnTapeFrameApplied;

private:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	void InitializePlaybackFrameZero(UPlayerInput* InPlayerInput);
	void CompletePlayback();
	void RecordCurrentFrame(float InDeltaTime, UPlayerInput* InPlayerInput);
	void InjectFrameInputs(const FHurlTapeFrame& InCurrent, const FHurlTapeFrame& InPrevious) const;
	void ReleaseInjectedInputs();
	void SendControllerKey(const FKey& Key, EInputEvent Event, float AnalogValue = 0.f) const;
	void ApplyTimingOverrides(double InFps, double InFixedDt);
	void RestoreTimingOverrides();

	EHurlTapeMode Mode = EHurlTapeMode::Idle;
	FHurlInputTape ActiveTape;
	FHurlTapeFrame CurrentPlaybackFrame;
	FHurlTapeFrame PrevPlaybackFrame;
	int32 PlaybackFrameIndex = 0;
	bool bPlaybackInitialized = false;
	bool bHasActivePlaybackFrame = false;
	bool bHasFinishedPlayback = false;
	FVector PlaybackEndLocation = FVector::ZeroVector;
	FRotator PlaybackEndRotation = FRotator::ZeroRotator;

	FString TapeDirOverride;
	FString VideoFrameDir;
	FString CliVideoFrameDir;
	FString PendingAutoPlayTape;
	int32 AutoPlaySettleFramesRemaining = 0;
	bool bQuitOnPlaybackComplete = false;
	bool bPendingQuitAfterScreenshot = false;
	int32 QuitWaitFrames = 0;

	bool bTimingOverridesActive = false;
	bool bOverrodeMaxFps = false;
	float SavedMaxFps = 0.f;
	bool bSavedUseFixedTimeStep = false;
	double SavedFixedDeltaTime = FHurlInputTape::DefaultFixedDt;
};
