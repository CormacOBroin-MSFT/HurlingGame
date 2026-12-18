#include "HurlingAudioSubsystem.h"

#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "HurlingGame.h"
#include "HurlingPractice.h"
#include "HurlingVenue.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundWaveProcedural.h"

namespace
{
	constexpr float MaxSwellVolume = 0.44f;
	constexpr float MaxCrowdBedVolume = 0.36f;
	constexpr float MaxSprintBreathVolume = 0.22f;
	constexpr float ActiveSwellThreshold = 0.004f;

	struct FLcgNoise
	{
		uint32 State = 0x13579BDFu;
		explicit FLcgNoise(uint32 Seed) : State(Seed ? Seed : 1u) {}

		float NextSigned()
		{
			State = State * 1664525u + 1013904223u;
			return static_cast<float>(static_cast<int32>(State >> 8)) / 8388608.f - 1.f;
		}
	};

	int16 FloatToPcm16(float Sample)
	{
		const float Clamped = FMath::Clamp(Sample, -0.98f, 0.98f);
		return static_cast<int16>(FMath::RoundToInt(Clamped * 32767.f));
	}

	void SynthesizeHandPass(TArray<int16>& Out, int32 SampleRate)
	{
		// Palm thud (~190 Hz warm skin/leather body) + crisp short slap pop (~920 Hz + 1420 Hz).
		const int32 NumSamples = FMath::RoundToInt(0.14f * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x11A2B3C4u);
		float Lp1 = 0.f, Lp2 = 0.f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float EnvThud = FMath::Exp(-T * 38.f) * FMath::Min(1.f, T / 0.002f);
			const float EnvPop = FMath::Exp(-T * 75.f);
			const float PalmBody = FMath::Sin(2.f * PI * (192.f - 30.f * T) * T) * EnvThud * 0.44f;
			const float PopPing = (0.62f * FMath::Sin(2.f * PI * 920.f * T)
				+ 0.38f * FMath::Sin(2.f * PI * 1420.f * T)) * EnvPop * 0.48f;
			Lp1 = FMath::Lerp(Lp1, Noise.NextSigned(), 0.14f);
			Lp2 = FMath::Lerp(Lp2, Lp1, 0.14f);
			const float SlapNoise = Lp2 * FMath::Exp(-T * 95.f) * 0.28f;
			Out[I] = FloatToPcm16(PalmBody + PopPing + SlapNoise);
		}
	}

	void SynthesizeGroundStrike(TArray<int16>& Out, int32 SampleRate)
	{
		// Turf thump (~76 Hz deep soil impact + 2-pole warm grass brush) + low dense ash crack (~460 Hz + 890 Hz).
		const int32 NumSamples = FMath::RoundToInt(0.22f * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x22B3C4D5u);
		float TurfLp1 = 0.f, TurfLp2 = 0.f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float EnvTurf = FMath::Exp(-T * 16.f) * FMath::Min(1.f, T / 0.003f);
			const float EnvCrack = FMath::Exp(-T * 52.f);
			const float TurfThump = FMath::Sin(2.f * PI * (78.f - 16.f * T) * T) * EnvTurf * 0.64f;
			TurfLp1 = FMath::Lerp(TurfLp1, Noise.NextSigned(), 0.045f);
			TurfLp2 = FMath::Lerp(TurfLp2, TurfLp1, 0.045f);
			const float GrassBrush = TurfLp2 * FMath::Exp(-T * 26.f) * 0.42f;
			const float LowAsh = (0.65f * FMath::Sin(2.f * PI * 460.f * T)
				+ 0.35f * FMath::Sin(2.f * PI * 890.f * T)) * EnvCrack * 0.36f;
			Out[I] = FloatToPcm16(TurfThump + GrassBrush + LowAsh);
		}
	}

	void SynthesizeAirStrike(TArray<int16>& Out, int32 SampleRate)
	{
		// Pre-impact resonant ash whip whoosh (20 ms) + high-pitched sweet-spot crack (~1850 Hz + 3100 Hz ring).
		const int32 NumSamples = FMath::RoundToInt(0.24f * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x33C4D5E6u);
		float WhipLp1 = 0.f, WhipLp2 = 0.f;
		constexpr float ImpactTime = 0.020f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			float Sample = 0.f;
			if (T < ImpactTime)
			{
				const float W = T / ImpactTime;
				const float Freq = FMath::Lerp(420.f, 1150.f, W);
				WhipLp1 = FMath::Lerp(WhipLp1, Noise.NextSigned(), 0.18f);
				WhipLp2 = FMath::Lerp(WhipLp2, WhipLp1, 0.18f);
				Sample = (0.24f * FMath::Sin(2.f * PI * Freq * T) + 0.22f * WhipLp2) * FMath::Sin(PI * W);
			}
			else
			{
				const float Dt = T - ImpactTime;
				const float EnvRing = FMath::Exp(-Dt * 22.f);
				const float EnvSnap = FMath::Exp(-Dt * 95.f);
				const float SweetSpot = (0.52f * FMath::Sin(2.f * PI * 1850.f * Dt)
					+ 0.36f * FMath::Sin(2.f * PI * 3100.f * Dt)
					+ 0.20f * FMath::Sin(2.f * PI * 2450.f * Dt)) * EnvRing;
				const float CrispTransient = Noise.NextSigned() * EnvSnap * 0.26f;
				Sample = SweetSpot * 0.80f + CrispTransient;
			}
			Out[I] = FloatToPcm16(Sample);
		}
	}

	void SynthesizeHurleyClash(TArray<int16>& Out, int32 SampleRate)
	{
		// Dry ash-on-ash clash: resonant wood modes (~820 Hz & 1460 Hz) + bright click + quick secondary rattle at 26 ms.
		const int32 NumSamples = FMath::RoundToInt(0.18f * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x44D5E6F7u);
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float Env1 = FMath::Exp(-T * 42.f);
			float Signal = (0.48f * FMath::Sin(2.f * PI * 820.f * T)
				+ 0.38f * FMath::Sin(2.f * PI * 1460.f * T)
				+ 0.20f * FMath::Sin(2.f * PI * 2880.f * T) * FMath::Exp(-T * 110.f)) * Env1;
			if (T > 0.026f)
			{
				const float T2 = T - 0.026f;
				Signal += (0.28f * FMath::Sin(2.f * PI * 910.f * T2)
					+ 0.22f * FMath::Sin(2.f * PI * 1590.f * T2)) * FMath::Exp(-T2 * 55.f);
			}
			Signal += Noise.NextSigned() * FMath::Exp(-T * 130.f) * 0.18f;
			Out[I] = FloatToPcm16(Signal * 0.80f);
		}
	}

	void SynthesizeCallShout(TArray<int16>& Out, int32 SampleRate)
	{
		// A short shouted "hup!": a falling ~230 Hz voiced pulse through two vowel formants (~700 Hz, ~1150 Hz) plus breath.
		const int32 NumSamples = FMath::RoundToInt(0.26f * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x6677A8B9u);
		float Breath = 0.f;
		float Phase = 0.f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float Env = FMath::Min(1.f, T / 0.014f) * FMath::Exp(-FMath::Max(0.f, T - 0.06f) * 16.f);
			const float F0 = 232.f - 70.f * T;
			Phase += 2.f * PI * F0 / static_cast<float>(SampleRate);
			const float Voice = 0.50f * FMath::Sin(Phase) + 0.30f * FMath::Sin(3.f * Phase) * (0.5f + 0.5f * FMath::Sin(2.f * PI * 700.f * T))
				+ 0.20f * FMath::Sin(5.f * Phase) * (0.5f + 0.5f * FMath::Sin(2.f * PI * 1150.f * T));
			Breath = FMath::Lerp(Breath, Noise.NextSigned(), 0.30f);
			Out[I] = FloatToPcm16((Voice * 0.62f + Breath * FMath::Exp(-T * 30.f) * 0.18f) * Env);
		}
	}

	void SynthesizeBootImpact(TArray<int16>& Out, int32 SampleRate)
	{
		// Subtle grounded grass boot thud (~82 Hz soft turf impulse + muted cleat brush).
		const int32 NumSamples = FMath::RoundToInt(0.095f * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x55E6F708u);
		float LP = 0.f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float Env = FMath::Exp(-T * 44.f) * FMath::Min(1.f, T / 0.004f);
			const float Thud = FMath::Sin(2.f * PI * (86.f - 24.f * T) * T) * Env * 0.58f;
			LP = FMath::Lerp(LP, Noise.NextSigned(), 0.12f);
			const float Grass = LP * FMath::Exp(-T * 32.f) * 0.22f;
			Out[I] = FloatToPcm16(Thud + Grass);
		}
	}

	void SynthesizeSprintBreath(TArray<int16>& Out, int32 SampleRate)
	{
		// Rhythmic 1.1 s athletic breath cycle (soft band-limited inhale + exhale envelope).
		const float CycleSec = 1.10f;
		const int32 NumSamples = FMath::RoundToInt(CycleSec * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x66F70819u);
		float Lp1 = 0.f;
		float Lp2 = 0.f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float Phase = T / CycleSec;
			float BreathEnv = 0.f;
			if (Phase < 0.36f)
			{
				BreathEnv = 0.55f * FMath::Sin(PI * (Phase / 0.36f));
			}
			else if (Phase > 0.46f && Phase < 0.90f)
			{
				BreathEnv = 0.85f * FMath::Sin(PI * ((Phase - 0.46f) / 0.44f));
			}
			const float Raw = Noise.NextSigned();
			Lp1 = FMath::Lerp(Lp1, Raw, 0.09f);
			Lp2 = FMath::Lerp(Lp2, Lp1, 0.03f);
			const float Band = (Lp1 - Lp2) * 2.2f;
			Out[I] = FloatToPcm16(Band * BreathEnv * 0.50f);
		}
	}

	void SynthesizeCrowdBed(TArray<int16>& Out, int32 SampleRate)
	{
		// Seamless 2.0 s warm stadium crowd murmur bed (pink-filtered noise with slow swell modulation).
		const float DurationSec = 2.0f;
		const int32 NumSamples = FMath::RoundToInt(DurationSec * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(0x7708192Au);
		float B0 = 0.f, B1 = 0.f, B2 = 0.f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float W = Noise.NextSigned();
			B0 = 0.997f * B0 + W * 0.029f;
			B1 = 0.985f * B1 + W * 0.032f;
			B2 = 0.950f * B2 + W * 0.048f;
			const float Mod = 0.88f + 0.12f * FMath::Sin(2.f * PI * 0.5f * T);
			Out[I] = FloatToPcm16((B0 + B1 + B2) * Mod * 0.55f);
		}
	}

	void SynthesizeCrowdSwellCue(TArray<int16>& Out, int32 SampleRate, float DurationSec, float WarmthHz, uint32 Seed)
	{
		const int32 NumSamples = FMath::RoundToInt(DurationSec * static_cast<float>(SampleRate));
		Out.SetNumUninitialized(NumSamples);
		FLcgNoise Noise(Seed);
		float LpA = 0.f;
		float LpB = 0.f;
		for (int32 I = 0; I < NumSamples; ++I)
		{
			const float T = static_cast<float>(I) / static_cast<float>(SampleRate);
			const float Norm = T / DurationSec;
			const float Attack = FMath::Clamp(Norm / 0.14f, 0.f, 1.f);
			const float Release = FMath::Pow(FMath::Clamp(1.f - Norm, 0.f, 1.f), 1.35f);
			const float Env = Attack * Release;
			const float W = Noise.NextSigned();
			LpA = FMath::Lerp(LpA, W, 0.14f);
			LpB = FMath::Lerp(LpB, LpA, 0.035f);
			const float Roar = (LpA * 0.65f + LpB * 0.55f) + 0.08f * FMath::Sin(2.f * PI * WarmthHz * T);
			Out[I] = FloatToPcm16(Roar * Env * 0.85f);
		}
	}

	void AnalyzePcm(const TArray<int16>& Pcm, int32 SampleRate, float& OutPeakAbs, float& OutZeroCrossingHz, int32& OutCount)
	{
		OutCount = Pcm.Num();
		OutPeakAbs = 0.f;
		OutZeroCrossingHz = 0.f;
		if (Pcm.Num() < 2)
		{
			return;
		}
		int32 Crossings = 0;
		for (int32 I = 0; I < Pcm.Num(); ++I)
		{
			const float V = FMath::Abs(static_cast<float>(Pcm[I])) / 32767.f;
			OutPeakAbs = FMath::Max(OutPeakAbs, V);
			if (I > 0 && ((Pcm[I - 1] < 0 && Pcm[I] >= 0) || (Pcm[I - 1] >= 0 && Pcm[I] < 0)))
			{
				++Crossings;
			}
		}
		const float DurationSec = static_cast<float>(Pcm.Num()) / static_cast<float>(SampleRate);
		OutZeroCrossingHz = DurationSec > UE_SMALL_NUMBER ? (static_cast<float>(Crossings) / (2.f * DurationSec)) : 0.f;
	}
}

bool UHurlingAudioSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld();
}

void UHurlingAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	PitchRng.Initialize(static_cast<int32>(GetTypeHash(InWorld.GetFName())));
	LoadAudioAssets();
	EnsureProceduralAssetsReady();
}

void UHurlingAudioSubsystem::Deinitialize()
{
	if (IsValid(ProceduralCrowdBedWave))
	{
		ProceduralCrowdBedWave->OnSoundWaveProceduralUnderflow.Unbind();
	}
	if (IsValid(ProceduralSprintBreathWave))
	{
		ProceduralSprintBreathWave->OnSoundWaveProceduralUnderflow.Unbind();
	}
	for (TObjectPtr<UAudioComponent>* CompPtr : {&CrowdBedComponent, &CrowdSwellComponent, &SprintBreathComponent})
	{
		if (IsValid(*CompPtr))
		{
			(*CompPtr)->Stop();
			(*CompPtr)->DestroyComponent();
		}
		*CompPtr = nullptr;
	}
	SmoothedTension = 0.f;
	CrowdBedIntensity = 0.f;
	PointSwellLevel = 0.f;
	GoalSwellLevel = 0.f;
	SprintBreathIntensity = 0.f;
	bAssetsLoaded = false;
	bProceduralReady = false;
	OneShotWaveRing.Reset();
	OneShotWaveRingCursor = 0;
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

	CrowdBedSound = LoadCue(TEXT("SW_CrowdBed"));
	CrowdAttackSwellSound = LoadCue(TEXT("SW_CrowdAttackSwell"));
	CrowdNearMissSound = LoadCue(TEXT("SW_CrowdNearMiss"));
	CrowdPointSwellSound = LoadCue(TEXT("SW_ScoreCrowd"));
	CrowdGoalRoarSound = LoadCue(TEXT("SW_CrowdGoalRoar"));
	HurleyStrikeSound = LoadCue(TEXT("SW_Hurley"));
	HurleyHookSound = LoadCue(TEXT("SW_HurleyHook"));
	HandPassSound = LoadCue(TEXT("SW_HandPass"));
	TurfSkidSound = LoadCue(TEXT("SW_TurfSkid"));
	WhistleSingleSound = LoadCue(TEXT("SW_Whistle"));
	WhistleDoubleSound = LoadCue(TEXT("SW_WhistleDouble"));
	WhistleFullTimeSound = LoadCue(TEXT("SW_WhistleFullTime"));
	StadiumPAChimeSound = LoadCue(TEXT("SW_StadiumPAChime"));
	TackleThudSound = LoadCue(TEXT("SW_Tackle"));
}

void UHurlingAudioSubsystem::BuildProceduralPcmBuffers()
{
	if (bProceduralReady)
	{
		return;
	}
	bProceduralReady = true;

	SynthesizeHandPass(HandPassPcm, ProceduralSampleRate);
	SynthesizeGroundStrike(GroundStrikePcm, ProceduralSampleRate);
	SynthesizeAirStrike(AirStrikePcm, ProceduralSampleRate);
	SynthesizeHurleyClash(HurleyClashPcm, ProceduralSampleRate);
	SynthesizeBootImpact(BootImpactPcm, ProceduralSampleRate);
	SynthesizeSprintBreath(SprintBreathPcm, ProceduralSampleRate);
	SynthesizeCrowdBed(CrowdBedPcm, ProceduralSampleRate);
	SynthesizeCrowdSwellCue(PointSwellPcm, ProceduralSampleRate, 1.35f, 220.f, 0x88192A3Bu);
	SynthesizeCrowdSwellCue(GoalRoarPcm, ProceduralSampleRate, 2.40f, 130.f, 0x992A3B4Cu);
	SynthesizeCallShout(CallShoutPcm, ProceduralSampleRate);
}

void UHurlingAudioSubsystem::EnsureProceduralAssetsReady()
{
	if (!bAssetsLoaded)
	{
		LoadAudioAssets();
	}
	if (!bProceduralReady)
	{
		BuildProceduralPcmBuffers();
	}
}

USoundWaveProcedural* UHurlingAudioSubsystem::CreateOrResetOneShotWave(
	TObjectPtr<USoundWaveProcedural>& Slot, const TArray<int16>& Pcm)
{
	if (Pcm.IsEmpty())
	{
		return nullptr;
	}
	// Allocate a fresh immutable USoundWaveProcedural per one-shot so we NEVER call ResetAudio()
	// on a wave that the Audio Mixer thread is actively reading 2048-byte chunks from.
	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
	if (!IsValid(Wave))
	{
		return nullptr;
	}
	Wave->SetSampleRate(ProceduralSampleRate);
	Wave->NumChannels = 1;
	Wave->SoundGroup = SOUNDGROUP_Effects;
	Wave->bLooping = false;
	Wave->Duration = static_cast<float>(Pcm.Num()) / static_cast<float>(ProceduralSampleRate);
	Wave->QueueAudio(reinterpret_cast<const uint8*>(Pcm.GetData()), Pcm.Num() * static_cast<int32>(sizeof(int16)));

	constexpr int32 RingCapacity = 32;
	if (OneShotWaveRing.Num() < RingCapacity)
	{
		OneShotWaveRing.Add(Wave);
	}
	else
	{
		OneShotWaveRing[OneShotWaveRingCursor % RingCapacity] = Wave;
	}
	++OneShotWaveRingCursor;
	Slot = Wave;
	return Wave;
}

void UHurlingAudioSubsystem::RefillLoopingWave(USoundWaveProcedural* Wave, const TArray<int16>& Pcm)
{
	if (IsValid(Wave) && !Pcm.IsEmpty())
	{
		Wave->QueueAudio(reinterpret_cast<const uint8*>(Pcm.GetData()), Pcm.Num() * static_cast<int32>(sizeof(int16)));
	}
}

bool UHurlingAudioSubsystem::PassCooldown(double& LastPlayedAt, double MinIntervalSeconds) const
{
	const UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return true;
	}
	const double Now = WorldObj->GetTimeSeconds();
	if (GIsAutomationTesting && Now <= UE_SMALL_NUMBER)
	{
		return true;
	}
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
	const float Pitch = PitchMax > PitchMin ? PitchRng.FRandRange(PitchMin, PitchMax) : PitchMin;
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
	const float Pitch = PitchMax > PitchMin ? PitchRng.FRandRange(PitchMin, PitchMax) : PitchMin;
	UGameplayStatics::PlaySoundAtLocation(WorldObj, Sound, At, Volume, Pitch);
}

void UHurlingAudioSubsystem::UpdateContinuousCrowdLayers()
{
	if (IsAudioSuppressed())
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}

	// 1. Dynamic match-state ambient crowd bed (uses SW_CrowdBed or zero-dependency procedural bed).
	const float BedVolume = FMath::Clamp(CrowdBedIntensity, 0.f, 1.5f) * MaxCrowdBedVolume;
	if (BedVolume > ActiveSwellThreshold)
	{
		USoundBase* BedSource = CrowdBedSound.Get();
		if (!BedSource)
		{
			if (!IsValid(ProceduralCrowdBedWave))
			{
				ProceduralCrowdBedWave = NewObject<USoundWaveProcedural>(this);
				if (IsValid(ProceduralCrowdBedWave))
				{
					ProceduralCrowdBedWave->SetSampleRate(ProceduralSampleRate);
					ProceduralCrowdBedWave->NumChannels = 1;
					ProceduralCrowdBedWave->Duration = INDEFINITELY_LOOPING_DURATION;
					ProceduralCrowdBedWave->bLooping = true;
					ProceduralCrowdBedWave->SoundGroup = SOUNDGROUP_Effects;
					ProceduralCrowdBedWave->OnSoundWaveProceduralUnderflow.BindWeakLambda(
						this, [this](USoundWaveProcedural* InWave, int32)
						{
							RefillLoopingWave(InWave, CrowdBedPcm);
						});
					RefillLoopingWave(ProceduralCrowdBedWave, CrowdBedPcm);
				}
			}
			BedSource = ProceduralCrowdBedWave.Get();
		}
		if (BedSource)
		{
			if (!IsValid(CrowdBedComponent))
			{
				CrowdBedComponent = UGameplayStatics::SpawnSound2D(WorldObj, BedSource, BedVolume, 1.f, 0.f, nullptr, false, false);
				if (IsValid(CrowdBedComponent))
				{
					CrowdBedComponent->bAllowSpatialization = false;
					CrowdBedComponent->bIsUISound = false;
				}
			}
			if (IsValid(CrowdBedComponent))
			{
				if (!CrowdBedComponent->IsPlaying())
				{
					CrowdBedComponent->Play();
				}
				CrowdBedComponent->SetVolumeMultiplier(BedVolume);
				CrowdBedComponent->SetPitchMultiplier(FMath::Lerp(0.96f, 1.07f, FMath::Clamp(CrowdBedIntensity, 0.f, 1.2f) / 1.2f));
			}
		}
	}
	else if (IsValid(CrowdBedComponent) && CrowdBedComponent->IsPlaying())
	{
		CrowdBedComponent->SetVolumeMultiplier(0.f);
		CrowdBedComponent->Stop();
	}

	// 2. Attack tension swell layer.
	if (!CrowdAttackSwellSound)
	{
		return;
	}
	const float TargetVolume = FMath::Clamp(SmoothedTension + PointSwellLevel * 0.35f + GoalSwellLevel * 0.50f, 0.f, 1.4f) * MaxSwellVolume;
	if (TargetVolume <= ActiveSwellThreshold)
	{
		if (IsValid(CrowdSwellComponent) && CrowdSwellComponent->IsPlaying())
		{
			CrowdSwellComponent->SetVolumeMultiplier(0.f);
			CrowdSwellComponent->Stop();
		}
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
		CrowdSwellComponent->SetPitchMultiplier(FMath::Lerp(0.97f, 1.06f, FMath::Clamp(SmoothedTension + GoalSwellLevel * 0.4f, 0.f, 1.f)));
	}
}

void UHurlingAudioSubsystem::UpdateCrowdTension(float Tension01, float DeltaSeconds)
{
	EnsureProceduralAssetsReady();

	const float Target = FMath::Clamp(Tension01, 0.f, 1.f);
	const float ClampedDt = FMath::Clamp(DeltaSeconds, 0.f, 0.25f);
	const float InterpRate = Target > SmoothedTension ? 2.8f : 1.35f;
	SmoothedTension = ClampedDt > 0.f
		? FMath::FInterpTo(SmoothedTension, Target, ClampedDt, InterpRate)
		: Target;

	if (ClampedDt > 0.f)
	{
		PointSwellLevel = FMath::FInterpTo(PointSwellLevel, 0.f, ClampedDt, 0.85f);
		GoalSwellLevel = FMath::FInterpTo(GoalSwellLevel, 0.f, ClampedDt, 0.45f);
	}

	const float DesiredBed = FMath::Clamp(SmoothedTension * 0.85f + PointSwellLevel * 0.45f + GoalSwellLevel * 0.90f, 0.f, 1.5f);
	CrowdBedIntensity = ClampedDt > 0.f
		? FMath::FInterpTo(CrowdBedIntensity, DesiredBed, ClampedDt, 2.4f)
		: DesiredBed;

	UpdateContinuousCrowdLayers();
}

void UHurlingAudioSubsystem::UpdateMatchCrowdState(float BallWorldX, float AttackMomentum01, float DeltaSeconds)
{
	EnsureProceduralAssetsReady();

	const float ClampedDt = FMath::Clamp(DeltaSeconds, 0.f, 0.25f);
	const float GoalNormX = FMath::Clamp(FMath::Abs(BallWorldX) / static_cast<float>(HurlingPractice::GoalLine), 0.f, 1.f);
	const float GoalProximity = static_cast<float>(FMath::SmoothStep(0.30, 0.96, static_cast<double>(GoalNormX)));
	const float Momentum = FMath::Clamp(AttackMomentum01, 0.f, 1.f);
	const float CombinedTension = FMath::Clamp(0.60f * GoalProximity + 0.40f * Momentum, 0.f, 1.f);

	const float InterpRate = CombinedTension > SmoothedTension ? 3.0f : 1.45f;
	SmoothedTension = ClampedDt > 0.f
		? FMath::FInterpTo(SmoothedTension, CombinedTension, ClampedDt, InterpRate)
		: CombinedTension;

	if (ClampedDt > 0.f)
	{
		PointSwellLevel = FMath::FInterpTo(PointSwellLevel, 0.f, ClampedDt, 0.85f);
		GoalSwellLevel = FMath::FInterpTo(GoalSwellLevel, 0.f, ClampedDt, 0.45f);
	}

	// Living stadium floor (0.18) + goal proximity & attack momentum + distinct point/goal swells.
	const float TargetBed = FMath::Clamp(
		0.18f + 0.67f * SmoothedTension + PointSwellLevel * 0.45f + GoalSwellLevel * 0.90f,
		0.f, 1.5f);
	CrowdBedIntensity = ClampedDt > 0.f
		? FMath::FInterpTo(CrowdBedIntensity, TargetBed, ClampedDt, 2.6f)
		: TargetBed;

	UpdateContinuousCrowdLayers();
}

void UHurlingAudioSubsystem::PlayPointSwell()
{
	EnsureProceduralAssetsReady();
	PointSwellLevel = FMath::Max(PointSwellLevel, 0.60f);
	CrowdBedIntensity = FMath::Clamp(FMath::Max(CrowdBedIntensity, 0.55f + PointSwellLevel * 0.45f), 0.f, 1.5f);

	if (CrowdPointSwellSound)
	{
		PlayOneShot2D(CrowdPointSwellSound, 0.64f, 0.98f, 1.03f);
	}
	else if (!IsAudioSuppressed())
	{
		PlayOneShot2D(CreateOrResetOneShotWave(ProceduralPointSwellWave, PointSwellPcm), 0.58f, 0.98f, 1.02f);
	}
	UpdateContinuousCrowdLayers();
}

void UHurlingAudioSubsystem::PlayGoalRoar()
{
	EnsureProceduralAssetsReady();
	GoalSwellLevel = 1.0f;
	CrowdBedIntensity = FMath::Clamp(FMath::Max(CrowdBedIntensity, 1.25f), 0.f, 1.5f);

	if (CrowdGoalRoarSound)
	{
		PlayOneShot2D(CrowdGoalRoarSound, 0.80f, 0.98f, 1.02f);
	}
	else if (!IsAudioSuppressed())
	{
		PlayOneShot2D(CreateOrResetOneShotWave(ProceduralGoalRoarWave, GoalRoarPcm), 0.76f, 0.97f, 1.02f);
	}
	UpdateContinuousCrowdLayers();
}

void UHurlingAudioSubsystem::PlayNearMiss()
{
	EnsureProceduralAssetsReady();
	if (PassCooldown(LastNearMissAt, 0.65))
	{
		PlayOneShot2D(CrowdNearMissSound, 0.62f, 0.97f, 1.03f);
	}
}

void UHurlingAudioSubsystem::PlayHurleyClash(const FVector& Location, float Intensity)
{
	EnsureProceduralAssetsReady();
	if (!PassCooldown(LastHookAt, 0.06))
	{
		return;
	}
	const float ClampedIntensity = FMath::Clamp(Intensity, 0.1f, 1.f);
	++HurleyClashPlayCount;

	if (!IsAudioSuppressed())
	{
		const float Vol = FMath::Lerp(0.32f, 0.78f, ClampedIntensity);
		const float PitchBase = FMath::Lerp(0.92f, 1.08f, ClampedIntensity);
		if (HurleyHookSound)
		{
			PlayOneShotAt(HurleyHookSound, Location, Vol * 0.82f, PitchBase - 0.04f, PitchBase + 0.04f);
		}
		PlayOneShotAt(CreateOrResetOneShotWave(ProceduralHurleyClashWave, HurleyClashPcm),
			Location, Vol * 0.65f, PitchBase - 0.03f, PitchBase + 0.05f);
	}
}

void UHurlingAudioSubsystem::PlayHurleyHook(const FVector& At)
{
	PlayHurleyClash(At, 0.85f);
}

void UHurlingAudioSubsystem::PlaySliotarStrike(EHurlSliotarStrikeLayer Layer, const FVector& Location, float Power01)
{
	EnsureProceduralAssetsReady();
	const float Power = FMath::Clamp(Power01, 0.15f, 1.f);
	const int32 LayerIdx = FMath::Clamp(static_cast<int32>(Layer), 0, 2);

	double* CooldownSlot = &LastHandPassAt;
	double CooldownSec = 0.06;
	if (Layer == EHurlSliotarStrikeLayer::GroundStrike)
	{
		CooldownSlot = &LastGroundStrikeAt;
		CooldownSec = 0.08;
	}
	else if (Layer == EHurlSliotarStrikeLayer::AirStrike)
	{
		CooldownSlot = &LastAirStrikeAt;
		CooldownSec = 0.08;
	}
	if (!PassCooldown(*CooldownSlot, CooldownSec))
	{
		return;
	}

	LastStrikeLayer = Layer;
	++StrikePlayCounts[LayerIdx];

	if (IsAudioSuppressed())
	{
		return;
	}

	switch (Layer)
	{
	case EHurlSliotarStrikeLayer::HandPass:
		if (HandPassSound)
		{
			PlayOneShotAt(HandPassSound, Location, FMath::Lerp(0.45f, 0.72f, Power), 0.95f, 1.06f);
		}
		PlayOneShotAt(CreateOrResetOneShotWave(ProceduralHandPassWave, HandPassPcm),
			Location, FMath::Lerp(0.32f, 0.54f, Power), 0.96f, 1.05f);
		break;

	case EHurlSliotarStrikeLayer::GroundStrike:
		if (HurleyStrikeSound)
		{
			PlayOneShotAt(HurleyStrikeSound, Location, FMath::Lerp(0.50f, 0.78f, Power), 0.86f, 0.94f);
		}
		if (TurfSkidSound)
		{
			PlayOneShotAt(TurfSkidSound, Location, FMath::Lerp(0.24f, 0.44f, Power), 0.88f, 0.98f);
		}
		PlayOneShotAt(CreateOrResetOneShotWave(ProceduralGroundStrikeWave, GroundStrikePcm),
			Location, FMath::Lerp(0.42f, 0.68f, Power), 0.92f, 1.02f);
		break;

	case EHurlSliotarStrikeLayer::AirStrike:
		if (HurleyStrikeSound)
		{
			PlayOneShotAt(HurleyStrikeSound, Location, FMath::Lerp(0.58f, 0.88f, Power), 1.04f, 1.15f);
		}
		PlayOneShotAt(CreateOrResetOneShotWave(ProceduralAirStrikeWave, AirStrikePcm),
			Location, FMath::Lerp(0.45f, 0.72f, Power), 1.00f, 1.10f);
		break;
	}
}

void UHurlingAudioSubsystem::PlayHandPass(const FVector& At)
{
	PlaySliotarStrike(EHurlSliotarStrikeLayer::HandPass, At, 0.72f);
}

void UHurlingAudioSubsystem::PlayGroundStrike(const FVector& Location, float Power01)
{
	PlaySliotarStrike(EHurlSliotarStrikeLayer::GroundStrike, Location, Power01);
}

void UHurlingAudioSubsystem::PlayAirStrike(const FVector& Location, float Power01)
{
	PlaySliotarStrike(EHurlSliotarStrikeLayer::AirStrike, Location, Power01);
}

void UHurlingAudioSubsystem::PlayBootImpact(const FVector& Location, float SpeedCmS)
{
	EnsureProceduralAssetsReady();

	// Normal idle/walk footsteps stay silent by design; only athletic run/sprint/cut turf impacts play.
	if (SpeedCmS < MinBootImpactSpeedCmS)
	{
		LastBootImpactVolume = 0.f;
		return;
	}
	const bool bSameSpot = FVector::DistSquared(Location, LastBootImpactLocation) < FMath::Square(50.f);
	if (bSameSpot && !PassCooldown(LastBootImpactAt, 0.14))
	{
		return;
	}
	if (!bSameSpot)
	{
		if (const UWorld* WorldObj = GetWorld())
		{
			LastBootImpactAt = WorldObj->GetTimeSeconds();
		}
	}
	LastBootImpactLocation = Location;

	const float SpeedAlpha = FMath::Clamp((SpeedCmS - MinBootImpactSpeedCmS) / 390.f, 0.f, 1.f);
	LastBootImpactVolume = FMath::Lerp(0.10f, 0.38f, SpeedAlpha);
	++BootImpactPlayCount;

	if (!IsAudioSuppressed())
	{
		const float Pitch = FMath::Lerp(0.90f, 1.14f, SpeedAlpha);
		PlayOneShotAt(CreateOrResetOneShotWave(ProceduralBootImpactWave, BootImpactPcm),
			Location, LastBootImpactVolume, Pitch - 0.03f, Pitch + 0.03f);
	}
}

void UHurlingAudioSubsystem::UpdateSprintBreathing(float SpeedCmS, float SprintDuration, float DeltaSeconds)
{
	EnsureProceduralAssetsReady();

	const float ClampedDt = FMath::Clamp(DeltaSeconds, 0.f, 0.25f);
	float TargetIntensity = 0.f;
	if (SpeedCmS > SprintBreathMinSpeedCmS)
	{
		const float SpeedFactor = FMath::Clamp((SpeedCmS - SprintBreathMinSpeedCmS) / 140.f, 0.15f, 1.f);
		const float DurationFactor = FMath::Clamp(0.30f + 0.70f * (FMath::Max(SprintDuration, 0.f) / 4.0f), 0.30f, 1.f);
		TargetIntensity = FMath::Clamp(SpeedFactor * DurationFactor, 0.f, 1.f);
	}

	const float Rate = TargetIntensity > SprintBreathIntensity ? 3.2f : 1.6f;
	SprintBreathIntensity = ClampedDt > 0.f
		? FMath::FInterpTo(SprintBreathIntensity, TargetIntensity, ClampedDt, Rate)
		: TargetIntensity;

	if (IsAudioSuppressed())
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}

	const float TargetVolume = SprintBreathIntensity * MaxSprintBreathVolume;
	if (TargetVolume <= ActiveSwellThreshold)
	{
		if (IsValid(SprintBreathComponent) && SprintBreathComponent->IsPlaying())
		{
			SprintBreathComponent->SetVolumeMultiplier(0.f);
			SprintBreathComponent->Stop();
		}
		return;
	}

	if (!IsValid(ProceduralSprintBreathWave))
	{
		ProceduralSprintBreathWave = NewObject<USoundWaveProcedural>(this);
		if (IsValid(ProceduralSprintBreathWave))
		{
			ProceduralSprintBreathWave->SetSampleRate(ProceduralSampleRate);
			ProceduralSprintBreathWave->NumChannels = 1;
			ProceduralSprintBreathWave->Duration = INDEFINITELY_LOOPING_DURATION;
			ProceduralSprintBreathWave->bLooping = true;
			ProceduralSprintBreathWave->SoundGroup = SOUNDGROUP_Effects;
			ProceduralSprintBreathWave->OnSoundWaveProceduralUnderflow.BindWeakLambda(
				this, [this](USoundWaveProcedural* InWave, int32)
				{
					RefillLoopingWave(InWave, SprintBreathPcm);
				});
			RefillLoopingWave(ProceduralSprintBreathWave, SprintBreathPcm);
		}
	}
	if (!IsValid(ProceduralSprintBreathWave))
	{
		return;
	}

	if (!IsValid(SprintBreathComponent))
	{
		SprintBreathComponent = UGameplayStatics::SpawnSound2D(WorldObj, ProceduralSprintBreathWave,
			TargetVolume, 1.f, 0.f, nullptr, false, false);
		if (IsValid(SprintBreathComponent))
		{
			SprintBreathComponent->bAllowSpatialization = false;
			SprintBreathComponent->bIsUISound = false;
		}
	}
	if (IsValid(SprintBreathComponent))
	{
		if (!SprintBreathComponent->IsPlaying())
		{
			SprintBreathComponent->Play();
		}
		SprintBreathComponent->SetVolumeMultiplier(TargetVolume);
		SprintBreathComponent->SetPitchMultiplier(FMath::Lerp(0.94f, 1.16f, SprintBreathIntensity));
	}
}

void UHurlingAudioSubsystem::PlayTurfSkid(const FVector& At)
{
	// Sharp braking skids only; walking and idle remain silent by design.
	EnsureProceduralAssetsReady();
	if (PassCooldown(LastTurfSkidAt, 0.22))
	{
		PlayOneShotAt(TurfSkidSound, At, 0.52f, 0.92f, 1.08f);
	}
}

void UHurlingAudioSubsystem::PlayWhistle(bool bFullTime, bool bDouble)
{
	EnsureProceduralAssetsReady();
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
	EnsureProceduralAssetsReady();
	if (PassCooldown(LastPAChimeAt, 1.0))
	{
		PlayOneShot2D(StadiumPAChimeSound, 0.44f, 1.f, 1.f);
	}
}

int32 UHurlingAudioSubsystem::GetStrikeLayerPlayCount(EHurlSliotarStrikeLayer Layer) const
{
	const int32 Idx = FMath::Clamp(static_cast<int32>(Layer), 0, 2);
	return StrikePlayCounts[Idx];
}

void UHurlingAudioSubsystem::PlayTackleFeedback(EHurlTackleOutcome Outcome, bool bStick, bool bStickContact, const FVector& At)
{
	EnsureProceduralAssetsReady();
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const int32 Index = static_cast<int32>(Outcome);
	if (Index >= 0 && Index < UE_ARRAY_COUNT(TackleFeedbackCounts))
	{
		++TackleFeedbackCounts[Index];
	}
	if (bStickContact)
	{
		// Ash on ash whenever the hurleys meet, won or not.
		PlayHurleyClash(At, Tackle.ClashIntensity);
	}
	if (IsAudioSuppressed())
	{
		return;
	}
	switch (Outcome)
	{
	case EHurlTackleOutcome::Won:
	case EHurlTackleOutcome::OffBalance:
		PlayOneShotAt(TackleThudSound, At, Tackle.WonVolume, Tackle.WonPitch, Tackle.WonPitch);
		break;
	case EHurlTackleOutcome::Foul:
		PlayOneShotAt(TackleThudSound, At, Tackle.FoulVolume, Tackle.FoulPitch, Tackle.FoulPitch);
		break;
	case EHurlTackleOutcome::Missed:
	case EHurlTackleOutcome::Nudge:
		// A whiff is a light swish of the hurley (or a scuff of boots for a shoulder that never connects).
		PlayOneShotAt(bStick ? HurleyHookSound.Get() : TurfSkidSound.Get(), At, Tackle.MissVolume, Tackle.MissPitch, Tackle.MissPitch);
		break;
	default:
		break;
	}
}

int32 UHurlingAudioSubsystem::GetTackleFeedbackCount(EHurlTackleOutcome Outcome) const
{
	const int32 Index = static_cast<int32>(Outcome);
	return Index >= 0 && Index < UE_ARRAY_COUNT(TackleFeedbackCounts) ? TackleFeedbackCounts[Index] : 0;
}

void UHurlingAudioSubsystem::PlayCallForPass(const FVector& At, float Volume, float Pitch)
{
	EnsureProceduralAssetsReady();
	++CallForPassPlayCount;
	if (IsAudioSuppressed())
	{
		return;
	}
	PlayOneShotAt(CreateOrResetOneShotWave(ProceduralCallShoutWave, CallShoutPcm), At, Volume, Pitch, Pitch);
}

bool UHurlingAudioSubsystem::GetStrikeLayerAcousticProfile(
	EHurlSliotarStrikeLayer Layer,
	float& OutPeakAbs,
	float& OutZeroCrossingHz,
	int32& OutSampleCount) const
{
	const_cast<UHurlingAudioSubsystem*>(this)->EnsureProceduralAssetsReady();
	switch (Layer)
	{
	case EHurlSliotarStrikeLayer::HandPass:
		AnalyzePcm(HandPassPcm, ProceduralSampleRate, OutPeakAbs, OutZeroCrossingHz, OutSampleCount);
		return OutSampleCount > 0;
	case EHurlSliotarStrikeLayer::GroundStrike:
		AnalyzePcm(GroundStrikePcm, ProceduralSampleRate, OutPeakAbs, OutZeroCrossingHz, OutSampleCount);
		return OutSampleCount > 0;
	case EHurlSliotarStrikeLayer::AirStrike:
		AnalyzePcm(AirStrikePcm, ProceduralSampleRate, OutPeakAbs, OutZeroCrossingHz, OutSampleCount);
		return OutSampleCount > 0;
	default:
		OutPeakAbs = 0.f;
		OutZeroCrossingHz = 0.f;
		OutSampleCount = 0;
		return false;
	}
}
