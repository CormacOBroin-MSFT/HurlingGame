#include "HurlingAudioSubsystem.h"

#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "HurlingGame.h"
#include "HurlingVenue.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Sound/SoundBase.h"

namespace
{
	constexpr float MaxSwellVolume = 0.42f;
	constexpr float ActiveSwellThreshold = 0.004f;
}

bool UHurlingAudioSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld();
}

void UHurlingAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	LoadAudioAssets();
}

void UHurlingAudioSubsystem::Deinitialize()
{
	if (IsValid(CrowdSwellComponent))
	{
		CrowdSwellComponent->Stop();
		CrowdSwellComponent->DestroyComponent();
	}
	CrowdSwellComponent = nullptr;
	SmoothedTension = 0.f;
	bAssetsLoaded = false;
	Super::Deinitialize();
}

bool UHurlingAudioSubsystem::IsAudioSuppressed() const
{
	return IsRunningCommandlet() || FParse::Param(FCommandLine::Get(), TEXT("NoSound"));
}

void UHurlingAudioSubsystem::LoadAudioAssets()
{
	if (bAssetsLoaded)
	{
		return;
	}
	bAssetsLoaded = true;

	const auto LoadCue = [](const TCHAR* AssetName) -> USoundBase*
	{
		return HurlingVenue::TryLoad<USoundBase>(TEXT("Audio"), AssetName);
	};

	CrowdAttackSwellSound = LoadCue(TEXT("SW_CrowdAttackSwell"));
	CrowdNearMissSound = LoadCue(TEXT("SW_CrowdNearMiss"));
	CrowdGoalRoarSound = LoadCue(TEXT("SW_CrowdGoalRoar"));
	HurleyHookSound = LoadCue(TEXT("SW_HurleyHook"));
	HandPassSound = LoadCue(TEXT("SW_HandPass"));
	TurfSkidSound = LoadCue(TEXT("SW_TurfSkid"));
	WhistleSingleSound = LoadCue(TEXT("SW_Whistle"));
	WhistleDoubleSound = LoadCue(TEXT("SW_WhistleDouble"));
	WhistleFullTimeSound = LoadCue(TEXT("SW_WhistleFullTime"));
	StadiumPAChimeSound = LoadCue(TEXT("SW_StadiumPAChime"));
}

bool UHurlingAudioSubsystem::PassCooldown(double& LastPlayedAt, double MinIntervalSeconds) const
{
	const UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return false;
	}
	const double Now = WorldObj->GetTimeSeconds();
	if (Now - LastPlayedAt < MinIntervalSeconds)
	{
		return false;
	}
	LastPlayedAt = Now;
	return true;
}

void UHurlingAudioSubsystem::PlayOneShot2D(USoundBase* Sound, float Volume, float PitchMin, float PitchMax) const
{
	if (!Sound || IsAudioSuppressed())
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	const float Pitch = PitchMax > PitchMin ? FMath::FRandRange(PitchMin, PitchMax) : PitchMin;
	UGameplayStatics::PlaySound2D(WorldObj, Sound, Volume, Pitch);
}

void UHurlingAudioSubsystem::PlayOneShotAt(USoundBase* Sound, const FVector& At, float Volume, float PitchMin, float PitchMax) const
{
	if (!Sound || IsAudioSuppressed())
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	const float Pitch = PitchMax > PitchMin ? FMath::FRandRange(PitchMin, PitchMax) : PitchMin;
	UGameplayStatics::PlaySoundAtLocation(WorldObj, Sound, At, Volume, Pitch);
}

void UHurlingAudioSubsystem::UpdateCrowdTension(float Tension01, float DeltaSeconds)
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}

	const float Target = FMath::Clamp(Tension01, 0.f, 1.f);
	const float ClampedDt = FMath::Clamp(DeltaSeconds, 0.f, 0.25f);
	const float InterpRate = Target > SmoothedTension ? 2.8f : 1.35f;
	SmoothedTension = ClampedDt > 0.f
		? FMath::FInterpTo(SmoothedTension, Target, ClampedDt, InterpRate)
		: Target;

	if (IsAudioSuppressed() || !CrowdAttackSwellSound)
	{
		return;
	}

	const float TargetVolume = SmoothedTension * MaxSwellVolume;
	if (TargetVolume <= ActiveSwellThreshold)
	{
		if (IsValid(CrowdSwellComponent) && CrowdSwellComponent->IsPlaying())
		{
			CrowdSwellComponent->SetVolumeMultiplier(0.f);
			CrowdSwellComponent->Stop();
		}
		return;
	}

	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	if (!IsValid(CrowdSwellComponent))
	{
		CrowdSwellComponent = UGameplayStatics::SpawnSound2D(WorldObj, CrowdAttackSwellSound,
			TargetVolume, 1.f, 0.f, nullptr, false, false);
		if (IsValid(CrowdSwellComponent))
		{
			CrowdSwellComponent->bAllowSpatialization = false;
			CrowdSwellComponent->bIsUISound = false;
		}
	}
	if (IsValid(CrowdSwellComponent))
	{
		if (!CrowdSwellComponent->IsPlaying())
		{
			CrowdSwellComponent->Play();
		}
		CrowdSwellComponent->SetVolumeMultiplier(TargetVolume);
		CrowdSwellComponent->SetPitchMultiplier(FMath::Lerp(0.97f, 1.05f, SmoothedTension));
	}
}

void UHurlingAudioSubsystem::PlayGoalRoar()
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	PlayOneShot2D(CrowdGoalRoarSound, 0.78f, 0.98f, 1.02f);
}

void UHurlingAudioSubsystem::PlayNearMiss()
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	if (PassCooldown(LastNearMissAt, 0.65))
	{
		PlayOneShot2D(CrowdNearMissSound, 0.62f, 0.97f, 1.03f);
	}
}

void UHurlingAudioSubsystem::PlayHurleyHook(const FVector& At)
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	if (PassCooldown(LastHookAt, 0.08))
	{
		PlayOneShotAt(HurleyHookSound, At, 0.72f, 0.94f, 1.07f);
	}
}

void UHurlingAudioSubsystem::PlayHandPass(const FVector& At)
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	if (PassCooldown(LastHandPassAt, 0.06))
	{
		PlayOneShotAt(HandPassSound, At, 0.68f, 0.95f, 1.06f);
	}
}

void UHurlingAudioSubsystem::PlayTurfSkid(const FVector& At)
{
	// Sharp braking skids only; walking and running remain silent by design.
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	if (PassCooldown(LastTurfSkidAt, 0.22))
	{
		PlayOneShotAt(TurfSkidSound, At, 0.52f, 0.92f, 1.08f);
	}
}

void UHurlingAudioSubsystem::PlayWhistle(bool bFullTime, bool bDouble)
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	if (bFullTime)
	{
		PlayOneShot2D(WhistleFullTimeSound ? WhistleFullTimeSound.Get() : WhistleSingleSound.Get(), 0.62f, 0.99f, 1.01f);
	}
	else if (bDouble)
	{
		PlayOneShot2D(WhistleDoubleSound ? WhistleDoubleSound.Get() : WhistleSingleSound.Get(), 0.56f, 0.99f, 1.02f);
	}
	else
	{
		PlayOneShot2D(WhistleSingleSound, 0.48f, 0.98f, 1.02f);
	}
}

void UHurlingAudioSubsystem::PlayPAChime()
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	if (PassCooldown(LastPAChimeAt, 1.0))
	{
		PlayOneShot2D(StadiumPAChimeSound, 0.44f, 1.f, 1.f);
	}
}
