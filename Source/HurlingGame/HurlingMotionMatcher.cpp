#include "HurlingMotionMatcher.h"

#include "Animation/AnimSequence.h"
#include "BoneContainer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HurlingGame.h"
#include "HurlingVenue.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	UAnimSequence* ResolveMotionAnimAsset(const FString& InAssetPath, TWeakObjectPtr<UAnimSequence>& Cached, bool& bMissing)
	{
		if (UAnimSequence* Existing = Cached.Get())
		{
			return Existing;
		}
		if (bMissing || InAssetPath.IsEmpty() || !IsInGameThread())
		{
			return nullptr;
		}

		FString PackagePath = InAssetPath;
		FString ObjectPath = InAssetPath;
		int32 DotIndex = INDEX_NONE;
		if (InAssetPath.FindChar(TEXT('.'), DotIndex))
		{
			PackagePath = InAssetPath.Left(DotIndex);
		}
		else
		{
			const FString AssetName = FPackageName::GetLongPackageAssetName(PackagePath);
			if (AssetName.IsEmpty())
			{
				bMissing = true;
				return nullptr;
			}
			ObjectPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *AssetName);
		}

		if (!FPackageName::IsValidLongPackageName(PackagePath) || !FPackageName::DoesPackageExist(PackagePath))
		{
			bMissing = true;
			return nullptr;
		}

		UAnimSequence* Loaded = LoadObject<UAnimSequence>(nullptr, *ObjectPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
		if (!Loaded)
		{
			bMissing = true;
			return nullptr;
		}
		Cached = Loaded;
		return Loaded;
	}

	bool ReadBoolOrIntField(const FJsonObject& Object, const TCHAR* Field, bool DefaultValue = false)
	{
		bool BoolVal = DefaultValue;
		if (Object.TryGetBoolField(Field, BoolVal))
		{
			return BoolVal;
		}
		double NumVal = 0.0;
		if (Object.TryGetNumberField(Field, NumVal))
		{
			return NumVal >= 0.5;
		}
		return DefaultValue;
	}

	bool ReadVector2DField(const FJsonObject& Object, const TCHAR* Field, FVector2D& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Object.TryGetArrayField(Field, Values) || Values->Num() < 2)
		{
			return false;
		}
		Out = FVector2D((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber());
		return true;
	}

	float SmoothCubic01(float Value)
	{
		const float Clamped = FMath::Clamp(Value, 0.f, 1.f);
		return Clamped * Clamped * (3.f - 2.f * Clamped);
	}

	float CircularTimeDistance(float A, float B, float Duration, bool bLoop)
	{
		const float Raw = FMath::Abs(A - B);
		if (!bLoop || Duration <= UE_KINDA_SMALL_NUMBER)
		{
			return Raw;
		}
		return FMath::Min(Raw, FMath::Max(0.f, Duration - Raw));
	}

	float WrapOrClampTime(float InTime, float Duration, bool bLoop)
	{
		if (Duration <= UE_KINDA_SMALL_NUMBER)
		{
			return 0.f;
		}
		if (bLoop)
		{
			const float Mod = FMath::Fmod(InTime, Duration);
			return Mod < 0.f ? Mod + Duration : Mod;
		}
		return FMath::Clamp(InTime, 0.f, Duration);
	}

	FCompactPoseBoneIndex FindCompactBone(const FBoneContainer& Bones, const TCHAR* Name)
	{
		const int32 MeshIndex = Bones.GetPoseBoneIndexForBoneName(FName(Name));
		return MeshIndex == INDEX_NONE
			? FCompactPoseBoneIndex(INDEX_NONE)
			: Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex));
	}

	void RotateBoneComponentSpace(FCSPose<FCompactPose>& CSPose, FCompactPoseBoneIndex Bone, const FQuat& Delta)
	{
		if (Bone.GetInt() == INDEX_NONE)
		{
			return;
		}
		FTransform Transform = CSPose.GetComponentSpaceTransform(Bone);
		Transform.SetRotation((Delta * Transform.GetRotation()).GetNormalized());
		CSPose.SetComponentSpaceTransform(Bone, Transform);
	}

	void LerpMotionFrame(const FHurlingMotionFrame& A, const FHurlingMotionFrame& B, float Alpha, FHurlingMotionFrame& Out)
	{
		Out.Time = FMath::Lerp(A.Time, B.Time, Alpha);
		Out.Speed = FMath::Lerp(A.Speed, B.Speed, Alpha);
		Out.VelLocal = FMath::Lerp(A.VelLocal, B.VelLocal, Alpha);
		Out.YawRateDegS = FMath::Lerp(A.YawRateDegS, B.YawRateDegS, Alpha);
		for (int32 Horizon = 0; Horizon < 3; ++Horizon)
		{
			Out.TrajXY[Horizon] = FMath::Lerp(A.TrajXY[Horizon], B.TrajXY[Horizon], Alpha);
			Out.TrajYawDeg[Horizon] = FMath::Lerp(A.TrajYawDeg[Horizon], B.TrajYawDeg[Horizon], Alpha);
		}
		Out.FootL = FMath::Lerp(A.FootL, B.FootL, Alpha);
		Out.FootR = FMath::Lerp(A.FootR, B.FootR, Alpha);
		Out.FootLVel = FMath::Lerp(A.FootLVel, B.FootLVel, Alpha);
		Out.FootRVel = FMath::Lerp(A.FootRVel, B.FootRVel, Alpha);
		const FHurlingMotionFrame& Nearest = Alpha < 0.5f ? A : B;
		Out.bContactL = Nearest.bContactL;
		Out.bContactR = Nearest.bContactR;
	}

	float ScoreMotionFrame(
		const FHurlingMotionClip& Clip,
		int32 ClipIndex,
		const FHurlingMotionFrame& Frame,
		const FHurlingMotionQuery& Query,
		bool bFilterTag,
		const FHurlingMotionMatcherState& State,
		const FHurlingMotionMatchWeights& Weights)
	{
		double Cost = 0.0;

		for (int32 Horizon = 0; Horizon < 3; ++Horizon)
		{
			const FVector2D DeltaXY = Frame.TrajXY[Horizon] - Query.TrajXY[Horizon];
			Cost += static_cast<double>(Weights.TrajPosWeights[Horizon]) * (DeltaXY.SizeSquared() / (100.0 * 100.0));

			const double DeltaYaw = static_cast<double>(FMath::FindDeltaAngleDegrees(Query.TrajYawDeg[Horizon], Frame.TrajYawDeg[Horizon]));
			Cost += static_cast<double>(Weights.TrajYawWeights[Horizon]) * FMath::Square(DeltaYaw / 45.0);
		}

		const FVector2D DeltaVel = Frame.VelLocal - Query.DesiredVelLocal;
		Cost += static_cast<double>(Weights.VelLocalWeight) * (DeltaVel.SizeSquared() / (250.0 * 250.0));
		Cost += static_cast<double>(Weights.SpeedWeight) * FMath::Square(static_cast<double>(Frame.Speed - Query.CurrentSpeed) / 250.0);
		Cost += static_cast<double>(Weights.YawRateWeight) * FMath::Square(static_cast<double>(Frame.YawRateDegS - Query.DesiredYawRateDegS) / 90.0);

		if (State.bHasCurrentFrame)
		{
			const double FootPosErrSq =
				(Frame.FootL - State.CurrentFrame.FootL).SizeSquared() +
				(Frame.FootR - State.CurrentFrame.FootR).SizeSquared();
			Cost += static_cast<double>(Weights.FootPosWeight) * (FootPosErrSq / (35.0 * 35.0));

			const double FootVelErrSq =
				(Frame.FootLVel - State.CurrentFrame.FootLVel).SizeSquared() +
				(Frame.FootRVel - State.CurrentFrame.FootRVel).SizeSquared();
			Cost += static_cast<double>(Weights.FootVelWeight) * (FootVelErrSq / (250.0 * 250.0));
		}

		if (bFilterTag && Clip.Tag != Query.DesiredTag)
		{
			Cost += static_cast<double>(Weights.TagMismatchPenalty);
		}

		const bool bContinuingSamePose =
			ClipIndex == State.ActiveClipIndex &&
			CircularTimeDistance(Frame.Time, State.ActiveTime, Clip.Duration, Clip.bLoop) <= 0.12f;

		if (!Clip.bLoop && Clip.Duration > Weights.NonLoopEndMarginSec &&
			Frame.Time > Clip.Duration - Weights.NonLoopEndMarginSec && !bContinuingSamePose)
		{
			Cost += static_cast<double>(Weights.NonLoopEndPenalty);
		}

		if (bContinuingSamePose)
		{
			Cost *= static_cast<double>(Weights.ContinuingPoseBias);
		}

		return static_cast<float>(Cost);
	}
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingMotionClip
// -------------------------------------------------------------------------------------------------------------------

UAnimSequence* FHurlingMotionClip::GetSequence() const
{
	return ResolveMotionAnimAsset(AssetPath, CachedSequence, bPackageMissing);
}

void FHurlingMotionClip::SampleFrameInterpolated(float SampleTime, FHurlingMotionFrame& OutFrame) const
{
	if (Frames.IsEmpty())
	{
		OutFrame = FHurlingMotionFrame();
		return;
	}
	if (Frames.Num() == 1)
	{
		OutFrame = Frames[0];
		return;
	}

	const float ClampedTime = WrapOrClampTime(SampleTime, Duration, bLoop);
	if (ClampedTime <= Frames[0].Time)
	{
		OutFrame = Frames[0];
		return;
	}
	if (ClampedTime >= Frames.Last().Time)
	{
		OutFrame = Frames.Last();
		return;
	}

	int32 Low = 0;
	int32 High = Frames.Num() - 1;
	while (Low + 1 < High)
	{
		const int32 Mid = (Low + High) / 2;
		if (Frames[Mid].Time <= ClampedTime)
		{
			Low = Mid;
		}
		else
		{
			High = Mid;
		}
	}

	const float Span = Frames[High].Time - Frames[Low].Time;
	const float Alpha = Span > UE_KINDA_SMALL_NUMBER ? FMath::Clamp((ClampedTime - Frames[Low].Time) / Span, 0.f, 1.f) : 0.f;
	LerpMotionFrame(Frames[Low], Frames[High], Alpha, OutFrame);
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingMotionDatabase
// -------------------------------------------------------------------------------------------------------------------

const FHurlingMotionDatabase& FHurlingMotionDatabase::Get()
{
	static FHurlingMotionDatabase Instance;
	static bool bInitialized = false;
	if (!bInitialized)
	{
		bInitialized = true;
		Instance.LoadFromDefaultFile();
	}
	return Instance;
}

bool FHurlingMotionDatabase::LoadFromDefaultFile()
{
	Reset();
	const TSharedPtr<FJsonObject> Root = HurlingVenue::ReadData(TEXT("motion_matching_db.json"));
	if (!Root.IsValid())
	{
		return false;
	}
	const bool bLoaded = LoadFromJsonObject(Root.ToSharedRef());
	if (bLoaded)
	{
		UE_LOG(LogHurlingGame, Log, TEXT("Motion matching DB loaded: %d clips, %d frames (%.1f fps)."),
			Clips.Num(), TotalFrameCount, Fps);
	}
	return bLoaded;
}

bool FHurlingMotionDatabase::LoadFromJsonString(const FString& JsonText)
{
	Reset();
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonText), Root) || !Root.IsValid())
	{
		return false;
	}
	return LoadFromJsonObject(Root.ToSharedRef());
}

bool FHurlingMotionDatabase::LoadFromJsonObject(const TSharedRef<FJsonObject>& Root)
{
	Reset();

	double ParsedFps = 30.0;
	if (Root->TryGetNumberField(TEXT("fps"), ParsedFps) && ParsedFps > 1.0)
	{
		Fps = static_cast<float>(ParsedFps);
	}

	double ParsedStride = 1.0;
	if (Root->TryGetNumberField(TEXT("sample_stride_frames"), ParsedStride) && ParsedStride >= 1.0)
	{
		SampleStrideFrames = FMath::Max(1, FMath::RoundToInt(static_cast<float>(ParsedStride)));
	}

	const TArray<TSharedPtr<FJsonValue>>* HorizonValues = nullptr;
	if (Root->TryGetArrayField(TEXT("trajectory_horizons_s"), HorizonValues) && HorizonValues->Num() >= 3)
	{
		for (int32 Index = 0; Index < 3; ++Index)
		{
			TrajectoryHorizonsSec[Index] = static_cast<float>((*HorizonValues)[Index]->AsNumber());
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* ClipValues = nullptr;
	if (!Root->TryGetArrayField(TEXT("clips"), ClipValues))
	{
		return false;
	}

	Clips.Reserve(ClipValues->Num());
	for (const TSharedPtr<FJsonValue>& ClipVal : *ClipValues)
	{
		const TSharedPtr<FJsonObject> ClipObj = ClipVal.IsValid() ? ClipVal->AsObject() : nullptr;
		if (!ClipObj.IsValid())
		{
			continue;
		}

		FHurlingMotionClip Clip;
		FString IdStr;
		if (ClipObj->TryGetStringField(TEXT("id"), IdStr))
		{
			Clip.Id = FName(*IdStr);
		}
		ClipObj->TryGetStringField(TEXT("asset_path"), Clip.AssetPath);

		FString TagStr;
		if (ClipObj->TryGetStringField(TEXT("tag"), TagStr))
		{
			Clip.Tag = FName(*TagStr);
		}

		Clip.bLoop = ReadBoolOrIntField(*ClipObj, TEXT("loop"), true);

		double NumVal = 0.0;
		if (ClipObj->TryGetNumberField(TEXT("duration_s"), NumVal))
		{
			Clip.Duration = static_cast<float>(FMath::Max(0.0, NumVal));
		}
		if (ClipObj->TryGetNumberField(TEXT("avg_speed_cm_s"), NumVal))
		{
			Clip.AvgSpeedCmS = static_cast<float>(NumVal);
		}
		if (ClipObj->TryGetNumberField(TEXT("turn_deg"), NumVal))
		{
			Clip.TurnDeg = static_cast<float>(NumVal);
		}

		const TArray<TSharedPtr<FJsonValue>>* FrameValues = nullptr;
		if (ClipObj->TryGetArrayField(TEXT("frames"), FrameValues))
		{
			Clip.Frames.Reserve(FrameValues->Num());
			for (const TSharedPtr<FJsonValue>& FrameVal : *FrameValues)
			{
				const TSharedPtr<FJsonObject> FrameObj = FrameVal.IsValid() ? FrameVal->AsObject() : nullptr;
				if (!FrameObj.IsValid())
				{
					continue;
				}

				FHurlingMotionFrame Frame;
				if (FrameObj->TryGetNumberField(TEXT("t"), NumVal))
				{
					Frame.Time = static_cast<float>(NumVal);
				}
				if (FrameObj->TryGetNumberField(TEXT("speed"), NumVal))
				{
					Frame.Speed = static_cast<float>(NumVal);
				}
				ReadVector2DField(*FrameObj, TEXT("vel_local"), Frame.VelLocal);
				if (FrameObj->TryGetNumberField(TEXT("yaw_rate_deg_s"), NumVal))
				{
					Frame.YawRateDegS = static_cast<float>(NumVal);
				}

				const TArray<TSharedPtr<FJsonValue>>* TrajXYValues = nullptr;
				if (FrameObj->TryGetArrayField(TEXT("traj_xy"), TrajXYValues))
				{
					const int32 Count = FMath::Min(3, TrajXYValues->Num());
					for (int32 Horizon = 0; Horizon < Count; ++Horizon)
					{
						const TArray<TSharedPtr<FJsonValue>>* Pair = nullptr;
						if ((*TrajXYValues)[Horizon].IsValid() && (*TrajXYValues)[Horizon]->TryGetArray(Pair) && Pair->Num() >= 2)
						{
							Frame.TrajXY[Horizon] = FVector2D((*Pair)[0]->AsNumber(), (*Pair)[1]->AsNumber());
						}
					}
				}

				const TArray<TSharedPtr<FJsonValue>>* TrajYawValues = nullptr;
				if (FrameObj->TryGetArrayField(TEXT("traj_yaw_deg"), TrajYawValues))
				{
					const int32 Count = FMath::Min(3, TrajYawValues->Num());
					for (int32 Horizon = 0; Horizon < Count; ++Horizon)
					{
						Frame.TrajYawDeg[Horizon] = static_cast<float>((*TrajYawValues)[Horizon]->AsNumber());
					}
				}

				HurlingVenue::ReadVector(*FrameObj, TEXT("foot_l"), Frame.FootL);
				HurlingVenue::ReadVector(*FrameObj, TEXT("foot_r"), Frame.FootR);
				HurlingVenue::ReadVector(*FrameObj, TEXT("foot_l_vel"), Frame.FootLVel);
				HurlingVenue::ReadVector(*FrameObj, TEXT("foot_r_vel"), Frame.FootRVel);
				Frame.bContactL = ReadBoolOrIntField(*FrameObj, TEXT("contact_l"), false);
				Frame.bContactR = ReadBoolOrIntField(*FrameObj, TEXT("contact_r"), false);

				Clip.Frames.Add(Frame);
			}
		}

		if (!Clip.Frames.IsEmpty())
		{
			Clip.Frames.Sort([](const FHurlingMotionFrame& A, const FHurlingMotionFrame& B) { return A.Time < B.Time; });
			if (Clip.Duration <= UE_KINDA_SMALL_NUMBER)
			{
				Clip.Duration = Clip.Frames.Last().Time;
			}
			Clips.Add(MoveTemp(Clip));
		}
	}

	RebuildIndex();
	return IsValid();
}

void FHurlingMotionDatabase::LoadFromClips(TArray<FHurlingMotionClip> InClips, float InFps, int32 InSampleStrideFrames,
	const float* InHorizonsSec)
{
	Reset();
	Fps = FMath::Max(1.f, InFps);
	SampleStrideFrames = FMath::Max(1, InSampleStrideFrames);
	if (InHorizonsSec)
	{
		for (int32 Index = 0; Index < 3; ++Index)
		{
			TrajectoryHorizonsSec[Index] = InHorizonsSec[Index];
		}
	}
	Clips = MoveTemp(InClips);
	for (FHurlingMotionClip& Clip : Clips)
	{
		Clip.Frames.Sort([](const FHurlingMotionFrame& A, const FHurlingMotionFrame& B) { return A.Time < B.Time; });
		if (Clip.Duration <= UE_KINDA_SMALL_NUMBER && !Clip.Frames.IsEmpty())
		{
			Clip.Duration = Clip.Frames.Last().Time;
		}
	}
	RebuildIndex();
}

void FHurlingMotionDatabase::Reset()
{
	Fps = 30.f;
	SampleStrideFrames = 1;
	TrajectoryHorizonsSec[0] = 0.15f;
	TrajectoryHorizonsSec[1] = 0.35f;
	TrajectoryHorizonsSec[2] = 0.60f;
	Clips.Reset();
	PresentTags.Reset();
	TotalFrameCount = 0;
}

void FHurlingMotionDatabase::RebuildIndex()
{
	PresentTags.Reset();
	TotalFrameCount = 0;
	for (const FHurlingMotionClip& Clip : Clips)
	{
		if (Clip.Tag != NAME_None)
		{
			PresentTags.Add(Clip.Tag);
		}
		TotalFrameCount += Clip.Frames.Num();
	}
}

bool FHurlingMotionDatabase::HasTag(FName InTag) const
{
	return InTag != NAME_None && PresentTags.Contains(InTag);
}

void FHurlingMotionDatabase::PreloadSequences() const
{
	if (!IsInGameThread())
	{
		return;
	}
	for (const FHurlingMotionClip& Clip : Clips)
	{
		Clip.GetSequence();
	}
}

void FHurlingMotionDatabase::CollectSequences(TArray<TObjectPtr<UAnimSequence>>& OutSequences) const
{
	OutSequences.Reserve(OutSequences.Num() + Clips.Num());
	for (const FHurlingMotionClip& Clip : Clips)
	{
		if (UAnimSequence* Seq = Clip.GetSequence())
		{
			OutSequences.AddUnique(Seq);
		}
	}
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingMotionQuery
// -------------------------------------------------------------------------------------------------------------------

void FHurlingMotionQuery::BuildPredictedTrajectory(
	const FVector2D& CurrentVelLocal,
	const FVector2D& InDesiredVelLocal,
	float CurrentYawRateDegS,
	float InDesiredYawRateDegS,
	float VelResponseHz,
	float YawResponseHz,
	const float HorizonsSec[3],
	FVector2D OutTrajXY[3],
	float OutTrajYawDeg[3])
{
	const double VelK = static_cast<double>(FMath::Max(VelResponseHz, 0.f));
	const double YawK = static_cast<double>(FMath::Max(YawResponseHz, 0.f));
	const FVector2D VelDiff = CurrentVelLocal - InDesiredVelLocal;
	const double YawDiff = static_cast<double>(CurrentYawRateDegS - InDesiredYawRateDegS);

	for (int32 Index = 0; Index < 3; ++Index)
	{
		const double Horizon = static_cast<double>(FMath::Max(HorizonsSec[Index], 0.f));
		if (VelK > 1e-4)
		{
			const double DecayIntegral = (1.0 - FMath::Exp(-VelK * Horizon)) / VelK;
			OutTrajXY[Index] = InDesiredVelLocal * Horizon + VelDiff * DecayIntegral;
		}
		else
		{
			OutTrajXY[Index] = CurrentVelLocal * Horizon;
		}

		double PredictedYaw = 0.0;
		if (YawK > 1e-4)
		{
			const double YawIntegral = (1.0 - FMath::Exp(-YawK * Horizon)) / YawK;
			PredictedYaw = static_cast<double>(InDesiredYawRateDegS) * Horizon + YawDiff * YawIntegral;
		}
		else
		{
			PredictedYaw = static_cast<double>(CurrentYawRateDegS) * Horizon;
		}
		OutTrajYawDeg[Index] = static_cast<float>(FMath::Clamp(PredictedYaw, -180.0, 180.0));
	}
}

void FHurlingMotionQuery::BuildPredictedTrajectory(
	const FVector2D& CurrentVelLocal,
	const FVector2D& InDesiredVelLocal,
	float CurrentYawRateDegS,
	float InDesiredYawRateDegS,
	float VelResponseHz,
	float YawResponseHz)
{
	static constexpr float DefaultHorizons[3] = {0.15f, 0.35f, 0.60f};
	DesiredVelLocal = InDesiredVelLocal;
	DesiredYawRateDegS = InDesiredYawRateDegS;
	CurrentSpeed = static_cast<float>(CurrentVelLocal.Size());
	BuildPredictedTrajectory(CurrentVelLocal, InDesiredVelLocal, CurrentYawRateDegS, InDesiredYawRateDegS,
		VelResponseHz, YawResponseHz, DefaultHorizons, TrajXY, TrajYawDeg);
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingMotionMatcherState
// -------------------------------------------------------------------------------------------------------------------

void FHurlingMotionMatcherState::Reset()
{
	ActiveClipIndex = INDEX_NONE;
	ActiveTime = 0.f;
	PrevClipIndex = INDEX_NONE;
	PrevTime = 0.f;
	BlendElapsed = BlendDuration;
	BlendAlpha = 1.f;
	TimeSinceSearch = SearchCooldown + 1.f;
	bContactL = false;
	bContactR = false;
	LastMatchCost = 0.f;
	LastQueryTag = NAME_None;
	LastDesiredVelLocal = FVector2D::ZeroVector;
	LastDesiredYawRateDegS = 0.f;
	CurrentFrame = FHurlingMotionFrame();
	bHasCurrentFrame = false;
}

bool FHurlingMotionMatcherState::Advance(float DeltaSeconds, const FHurlingMotionQuery& Query,
	const FHurlingMotionDatabase* Database, const FHurlingMotionMatchWeights& Weights)
{
	const FHurlingMotionDatabase& Db = Database ? *Database : FHurlingMotionDatabase::Get();
	if (!Db.IsValid())
	{
		Reset();
		return false;
	}

	const float ClampedDelta = FMath::Max(DeltaSeconds, 0.f);
	TimeSinceSearch += ClampedDelta;

	// Advance currently playing clips before evaluating whether a transition is warranted.
	if (const FHurlingMotionClip* ActiveClip = Db.GetClip(ActiveClipIndex))
	{
		ActiveTime = WrapOrClampTime(ActiveTime + ClampedDelta, ActiveClip->Duration, ActiveClip->bLoop);
		ActiveClip->SampleFrameInterpolated(ActiveTime, CurrentFrame);
		bHasCurrentFrame = true;
	}
	else
	{
		ActiveClipIndex = INDEX_NONE;
		bHasCurrentFrame = false;
	}

	if (const FHurlingMotionClip* PrevClip = Db.GetClip(PrevClipIndex))
	{
		PrevTime = WrapOrClampTime(PrevTime + ClampedDelta, PrevClip->Duration, PrevClip->bLoop);
		BlendElapsed += ClampedDelta;
		if (BlendDuration <= UE_KINDA_SMALL_NUMBER || BlendElapsed >= BlendDuration)
		{
			PrevClipIndex = INDEX_NONE;
			BlendElapsed = BlendDuration;
			BlendAlpha = 1.f;
		}
		else
		{
			BlendAlpha = SmoothCubic01(BlendElapsed / BlendDuration);
		}
	}
	else
	{
		PrevClipIndex = INDEX_NONE;
		BlendAlpha = 1.f;
	}

	// Determine whether search cooldown is bypassed by reactive tag changes, sharp cuts, or one-shot clip completion.
	bool bSharpChange = (Query.DesiredTag != LastQueryTag) ||
		(FMath::Abs(Query.DesiredYawRateDegS - LastDesiredYawRateDegS) >= 90.f);
	if (!bSharpChange)
	{
		const double PrevSpeedSq = LastDesiredVelLocal.SizeSquared();
		const double CurSpeedSq = Query.DesiredVelLocal.SizeSquared();
		if (PrevSpeedSq > 120.0 * 120.0 && CurSpeedSq > 120.0 * 120.0)
		{
			const double Alignment = FVector2D::DotProduct(LastDesiredVelLocal.GetSafeNormal(), Query.DesiredVelLocal.GetSafeNormal());
			if (Alignment < 0.5)
			{
				bSharpChange = true;
			}
		}
		else if ((PrevSpeedSq > 250.0 * 250.0 && CurSpeedSq < 80.0 * 80.0) ||
			(PrevSpeedSq < 60.0 * 60.0 && CurSpeedSq > 200.0 * 200.0))
		{
			bSharpChange = true;
		}
	}

	bool bClipFinished = false;
	if (const FHurlingMotionClip* ActiveClip = Db.GetClip(ActiveClipIndex))
	{
		bClipFinished = !ActiveClip->bLoop && ActiveTime >= FMath::Max(0.f, ActiveClip->Duration - 0.02f);
	}

	const bool bShouldSearch = ActiveClipIndex == INDEX_NONE || Query.bForceSearch || bSharpChange || bClipFinished ||
		TimeSinceSearch >= SearchCooldown;

	if (bShouldSearch)
	{
		const bool bFilterTag = Query.DesiredTag != NAME_None && Db.HasTag(Query.DesiredTag);
		const TArray<FHurlingMotionClip>& Clips = Db.GetClips();

		int32 BestClipIndex = INDEX_NONE;
		float BestTime = 0.f;
		float BestCost = TNumericLimits<float>::Max();

		for (int32 ClipIndex = 0; ClipIndex < Clips.Num(); ++ClipIndex)
		{
			const FHurlingMotionClip& Clip = Clips[ClipIndex];
			for (const FHurlingMotionFrame& Frame : Clip.Frames)
			{
				const float Cost = ScoreMotionFrame(Clip, ClipIndex, Frame, Query, bFilterTag, *this, Weights);
				if (Cost < BestCost)
				{
					BestCost = Cost;
					BestClipIndex = ClipIndex;
					BestTime = Frame.Time;
				}
			}
		}

		if (BestClipIndex != INDEX_NONE)
		{
			TimeSinceSearch = 0.f;

			if (ActiveClipIndex == INDEX_NONE)
			{
				ActiveClipIndex = BestClipIndex;
				ActiveTime = BestTime;
				PrevClipIndex = INDEX_NONE;
				BlendElapsed = BlendDuration;
				BlendAlpha = 1.f;
				LastMatchCost = BestCost;
			}
			else
			{
				const FHurlingMotionClip* CurrentClip = Db.GetClip(ActiveClipIndex);
				const float ContinuingCost = (CurrentClip && bHasCurrentFrame && !bClipFinished)
					? ScoreMotionFrame(*CurrentClip, ActiveClipIndex, CurrentFrame, Query, bFilterTag, *this, Weights)
					: TNumericLimits<float>::Max();

				const bool bDifferentClip = BestClipIndex != ActiveClipIndex;
				const float TimeJump = CurrentClip
					? CircularTimeDistance(BestTime, ActiveTime, CurrentClip->Duration, CurrentClip->bLoop)
					: 1.f;
				const bool bMeaningfullyBetter = bClipFinished || (BestCost + 0.02f < ContinuingCost);

				if (bMeaningfullyBetter && (bDifferentClip || TimeJump > 0.16f))
				{
					PrevClipIndex = ActiveClipIndex;
					PrevTime = ActiveTime;
					ActiveClipIndex = BestClipIndex;
					ActiveTime = BestTime;
					BlendElapsed = 0.f;
					BlendAlpha = 0.f;
					LastMatchCost = BestCost;
				}
				else
				{
					LastMatchCost = FMath::Min(BestCost, ContinuingCost);
				}
			}
		}
	}

	if (const FHurlingMotionClip* ActiveClip = Db.GetClip(ActiveClipIndex))
	{
		ActiveClip->SampleFrameInterpolated(ActiveTime, CurrentFrame);
		bHasCurrentFrame = true;

		if (PrevClipIndex != INDEX_NONE && BlendAlpha < 0.35f)
		{
			if (const FHurlingMotionClip* PrevClip = Db.GetClip(PrevClipIndex))
			{
				FHurlingMotionFrame PrevFrame;
				PrevClip->SampleFrameInterpolated(PrevTime, PrevFrame);
				bContactL = PrevFrame.bContactL;
				bContactR = PrevFrame.bContactR;
			}
			else
			{
				bContactL = CurrentFrame.bContactL;
				bContactR = CurrentFrame.bContactR;
			}
		}
		else
		{
			bContactL = CurrentFrame.bContactL;
			bContactR = CurrentFrame.bContactR;
		}
	}

	LastQueryTag = Query.DesiredTag;
	LastDesiredVelLocal = Query.DesiredVelLocal;
	LastDesiredYawRateDegS = Query.DesiredYawRateDegS;
	return ActiveClipIndex != INDEX_NONE;
}

FHurlingMotionPlayback FHurlingMotionMatcherState::GetPlayback(const FHurlingMotionDatabase* Database) const
{
	FHurlingMotionPlayback Playback;
	const FHurlingMotionDatabase& Db = Database ? *Database : FHurlingMotionDatabase::Get();
	if (const FHurlingMotionClip* ActiveClip = Db.GetClip(ActiveClipIndex))
	{
		Playback.ActiveClipIndex = ActiveClipIndex;
		Playback.ActiveSequence = ActiveClip->GetSequence();
		Playback.ActiveTime = ActiveTime;
		Playback.bActiveLoop = ActiveClip->bLoop;
	}
	if (const FHurlingMotionClip* PrevClip = Db.GetClip(PrevClipIndex))
	{
		Playback.PrevClipIndex = PrevClipIndex;
		Playback.PrevSequence = PrevClip->GetSequence();
		Playback.PrevTime = PrevTime;
		Playback.bPrevLoop = PrevClip->bLoop;
	}
	Playback.BlendAlpha = BlendAlpha;
	Playback.bContactL = bContactL;
	Playback.bContactR = bContactR;
	Playback.BestCost = LastMatchCost;
	return Playback;
}

// -------------------------------------------------------------------------------------------------------------------
// Procedural Pose Warping & Analytic Two-Bone IK (worker-thread safe on FCompactPose)
// -------------------------------------------------------------------------------------------------------------------

namespace HurlingMotionWarp
{
	void BlendMatchedPoses(FCompactPose& OutPose, const FCompactPose& PrevPose, const FCompactPose& ActivePose, float BlendAlpha)
	{
		const float Alpha = FMath::Clamp(BlendAlpha, 0.f, 1.f);
		if (Alpha >= 1.f - UE_KINDA_SMALL_NUMBER)
		{
			OutPose = ActivePose;
			return;
		}
		if (Alpha <= UE_KINDA_SMALL_NUMBER)
		{
			OutPose = PrevPose;
			return;
		}
		OutPose = PrevPose;
		for (const FCompactPoseBoneIndex Index : OutPose.ForEachBoneIndex())
		{
			OutPose[Index].BlendWith(ActivePose[Index], Alpha);
		}
		OutPose.NormalizeRotations();
	}

	bool SolveTwoBoneIKComponentSpace(FCSPose<FCompactPose>& InOutCSPose,
		FCompactPoseBoneIndex RootBone, FCompactPoseBoneIndex MidBone, FCompactPoseBoneIndex EndBone,
		const FVector& TargetPosCS, const FVector& PoleHintDirCS, float Alpha, bool bPreserveEndRotation)
	{
		const float ClampedAlpha = FMath::Clamp(Alpha, 0.f, 1.f);
		if (ClampedAlpha <= UE_KINDA_SMALL_NUMBER ||
			RootBone.GetInt() == INDEX_NONE || MidBone.GetInt() == INDEX_NONE || EndBone.GetInt() == INDEX_NONE)
		{
			return false;
		}

		FTransform RootTM = InOutCSPose.GetComponentSpaceTransform(RootBone);
		FTransform MidTM = InOutCSPose.GetComponentSpaceTransform(MidBone);
		FTransform EndTM = InOutCSPose.GetComponentSpaceTransform(EndBone);

		const FVector P0 = RootTM.GetLocation();
		const FVector P1 = MidTM.GetLocation();
		const FVector P2 = EndTM.GetLocation();
		const FQuat OriginalEndRot = EndTM.GetRotation();

		const double L1 = (P1 - P0).Size();
		const double L2 = (P2 - P1).Size();
		if (L1 < 1.0 || L2 < 1.0)
		{
			return false;
		}

		FVector BlendedTarget = FMath::Lerp(P2, TargetPosCS, static_cast<double>(ClampedAlpha));
		FVector RootToTarget = BlendedTarget - P0;
		const double RawDist = RootToTarget.Size();
		if (RawDist < 1e-3)
		{
			return false;
		}

		const double MinReach = FMath::Abs(L1 - L2) + 0.5;
		const double MaxReach = (L1 + L2) * 0.995;
		const double ClampedDist = FMath::Clamp(RawDist, MinReach, MaxReach);
		const FVector TargetDir = RootToTarget / RawDist;
		BlendedTarget = P0 + TargetDir * ClampedDist;

		// Preserve the animated limb bend plane smoothly, falling back to PoleHintDirCS if nearly straight.
		const FVector OrigRootToEnd = (P2 - P0).GetSafeNormal();
		FVector BendDir = (P1 - P0) - OrigRootToEnd * FVector::DotProduct(P1 - P0, OrigRootToEnd);
		if (BendDir.SizeSquared() > 0.25 && !OrigRootToEnd.IsNearlyZero())
		{
			const FQuat PlaneSwing = FQuat::FindBetweenNormals(OrigRootToEnd, TargetDir);
			BendDir = PlaneSwing.RotateVector(BendDir);
		}
		else
		{
			BendDir = PoleHintDirCS;
		}
		BendDir = BendDir - TargetDir * FVector::DotProduct(BendDir, TargetDir);
		if (!BendDir.Normalize(1e-4))
		{
			BendDir = PoleHintDirCS - TargetDir * FVector::DotProduct(PoleHintDirCS, TargetDir);
			if (!BendDir.Normalize(1e-4))
			{
				return false;
			}
		}

		const double CosUpper = FMath::Clamp((L1 * L1 + ClampedDist * ClampedDist - L2 * L2) / (2.0 * L1 * ClampedDist), -1.0, 1.0);
		const double SinUpper = FMath::Sqrt(FMath::Max(0.0, 1.0 - CosUpper * CosUpper));
		const FVector NewP1 = P0 + TargetDir * (L1 * CosUpper) + BendDir * (L1 * SinUpper);

		const FVector OldUpperDir = (P1 - P0).GetSafeNormal();
		const FVector NewUpperDir = (NewP1 - P0).GetSafeNormal();
		if (OldUpperDir.IsNearlyZero() || NewUpperDir.IsNearlyZero())
		{
			return false;
		}

		const FQuat UpperDelta = FQuat::FindBetweenNormals(OldUpperDir, NewUpperDir);
		RootTM.SetRotation((UpperDelta * RootTM.GetRotation()).GetNormalized());
		InOutCSPose.SetComponentSpaceTransform(RootBone, RootTM);

		MidTM = InOutCSPose.GetComponentSpaceTransform(MidBone);
		EndTM = InOutCSPose.GetComponentSpaceTransform(EndBone);
		const FVector OldLowerDir = (EndTM.GetLocation() - MidTM.GetLocation()).GetSafeNormal();
		const FVector NewLowerDir = (BlendedTarget - MidTM.GetLocation()).GetSafeNormal();
		if (!OldLowerDir.IsNearlyZero() && !NewLowerDir.IsNearlyZero())
		{
			const FQuat LowerDelta = FQuat::FindBetweenNormals(OldLowerDir, NewLowerDir);
			MidTM.SetRotation((LowerDelta * MidTM.GetRotation()).GetNormalized());
			InOutCSPose.SetComponentSpaceTransform(MidBone, MidTM);
		}

		if (bPreserveEndRotation)
		{
			FTransform UpdatedEndTM = InOutCSPose.GetComponentSpaceTransform(EndBone);
			UpdatedEndTM.SetRotation(FQuat::Slerp(UpdatedEndTM.GetRotation(), OriginalEndRot, ClampedAlpha).GetNormalized());
			InOutCSPose.SetComponentSpaceTransform(EndBone, UpdatedEndTM);
		}

		return true;
	}

	void ApplyOrientationAndStrideWarping(FCompactPose& Pose, const FBoneContainer& Bones, float VelocityAngleRad, float StrideScale)
	{
		if (Pose.GetNumBones() == 0)
		{
			return;
		}

		constexpr float MaxYawRad = FMath::DegreesToRadians(38.f);
		const float ClampedYaw = FMath::Clamp(VelocityAngleRad, -MaxYawRad, MaxYawRad);
		const float ClampedStride = FMath::Clamp(StrideScale, 0.78f, 1.25f);

		const bool bWarpYaw = FMath::Abs(ClampedYaw) > 1e-3f;
		const bool bWarpStride = FMath::Abs(ClampedStride - 1.f) > 1e-3f;
		if (!bWarpYaw && !bWarpStride)
		{
			return;
		}

		const FCompactPoseBoneIndex Pelvis = FindCompactBone(Bones, TEXT("pelvis"));
		if (Pelvis.GetInt() == INDEX_NONE)
		{
			return;
		}

		FCSPose<FCompactPose> CSPose;
		CSPose.InitPose(Pose);

		// 1. Orientation warping: turn pelvis/legs toward travel direction (+Z yaw turns mesh +Y forward toward -X right)
		//    and counter-rotate spine_01..03 so the chest/head/arms stay facing aim.
		if (bWarpYaw)
		{
			const FQuat PelvisYaw(FVector::ZAxisVector, static_cast<double>(ClampedYaw));
			RotateBoneComponentSpace(CSPose, Pelvis, PelvisYaw);

			static const TCHAR* const SpineNames[3] = {TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03")};
			static constexpr float SpineShare[3] = {0.40f, 0.35f, 0.25f};
			for (int32 Index = 0; Index < 3; ++Index)
			{
				const FCompactPoseBoneIndex SpineBone = FindCompactBone(Bones, SpineNames[Index]);
				if (SpineBone.GetInt() != INDEX_NONE)
				{
					const FQuat CounterYaw(FVector::ZAxisVector, static_cast<double>(-ClampedYaw * SpineShare[Index]));
					RotateBoneComponentSpace(CSPose, SpineBone, CounterYaw);
				}
			}
		}

		// 2. Stride warping: scale horizontal foot reach along warped travel direction via two-bone IK.
		if (bWarpStride)
		{
			FTransform PelvisTM = CSPose.GetComponentSpaceTransform(Pelvis);
			if (ClampedStride > 1.04f)
			{
				const double PelvisDrop = FMath::Clamp(static_cast<double>(ClampedStride - 1.04f) * 14.0, 0.0, 3.0);
				PelvisTM.AddToTranslation(FVector(0.0, 0.0, -PelvisDrop));
				CSPose.SetComponentSpaceTransform(Pelvis, PelvisTM);
			}

			const FVector TravelDir(-FMath::Sin(static_cast<double>(ClampedYaw)), FMath::Cos(static_cast<double>(ClampedYaw)), 0.0);
			const FVector PelvisPos = PelvisTM.GetLocation();
			const FVector KneePole = TravelDir;

			struct FLegBones { const TCHAR* Thigh; const TCHAR* Calf; const TCHAR* Foot; };
			static constexpr FLegBones Legs[2] = {
				{TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l")},
				{TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r")}
			};

			for (const FLegBones& Leg : Legs)
			{
				const FCompactPoseBoneIndex Thigh = FindCompactBone(Bones, Leg.Thigh);
				const FCompactPoseBoneIndex Calf = FindCompactBone(Bones, Leg.Calf);
				const FCompactPoseBoneIndex Foot = FindCompactBone(Bones, Leg.Foot);
				if (Thigh.GetInt() == INDEX_NONE || Calf.GetInt() == INDEX_NONE || Foot.GetInt() == INDEX_NONE)
				{
					continue;
				}

				const FVector FootPos = CSPose.GetComponentSpaceTransform(Foot).GetLocation();
				const double Along = FVector::DotProduct(FootPos - PelvisPos, TravelDir);
				const double Shift = FMath::Clamp(Along * static_cast<double>(ClampedStride - 1.f), -22.0, 22.0);
				if (FMath::Abs(Shift) > 0.1)
				{
					const FVector WarpedFoot = FootPos + TravelDir * Shift;
					SolveTwoBoneIKComponentSpace(CSPose, Thigh, Calf, Foot, WarpedFoot, KneePole, 1.f, true);
				}
			}
		}

		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(CSPose, Pose);
		Pose.NormalizeRotations();
	}

	void ApplyTwoBoneFootLockIK(FCompactPose& Pose, const FBoneContainer& Bones, const FTransform& ComponentToWorld,
		FHurlerFootLockState& State, bool bContactL, bool bContactR, float GroundZ, float DeltaSeconds)
	{
		if (Pose.GetNumBones() == 0)
		{
			return;
		}

		const FCompactPoseBoneIndex ThighL = FindCompactBone(Bones, TEXT("thigh_l"));
		const FCompactPoseBoneIndex CalfL = FindCompactBone(Bones, TEXT("calf_l"));
		const FCompactPoseBoneIndex FootL = FindCompactBone(Bones, TEXT("foot_l"));
		const FCompactPoseBoneIndex ThighR = FindCompactBone(Bones, TEXT("thigh_r"));
		const FCompactPoseBoneIndex CalfR = FindCompactBone(Bones, TEXT("calf_r"));
		const FCompactPoseBoneIndex FootR = FindCompactBone(Bones, TEXT("foot_r"));

		const bool bHasL = ThighL.GetInt() != INDEX_NONE && CalfL.GetInt() != INDEX_NONE && FootL.GetInt() != INDEX_NONE;
		const bool bHasR = ThighR.GetInt() != INDEX_NONE && CalfR.GetInt() != INDEX_NONE && FootR.GetInt() != INDEX_NONE;
		if (!bHasL && !bHasR)
		{
			return;
		}

		const float ClampedDelta = FMath::Max(DeltaSeconds, 0.f);
		const float ReleaseDur = FMath::Max(State.ReleaseBlendDuration, 0.01f);
		const double MaxReachCm = FMath::Clamp(static_cast<double>(State.MaxReachClampCm), 1.0, 22.0);
		constexpr double TeleportResetDistCm = 48.0;

		FCSPose<FCompactPose> CSPose;
		CSPose.InitPose(Pose);
		bool bModified = false;

		auto ProcessFoot = [&](FHurlerFootLockChannel& Channel, bool bContact,
			FCompactPoseBoneIndex Thigh, FCompactPoseBoneIndex Calf, FCompactPoseBoneIndex Foot)
		{
			const FVector AnimFootCS = CSPose.GetComponentSpaceTransform(Foot).GetLocation();
			const FVector AnimFootWorld = ComponentToWorld.TransformPosition(AnimFootCS);

			if (bContact)
			{
				if (!Channel.bLocked)
				{
					Channel.bLocked = true;
					Channel.AnkleHeightAboveSole = static_cast<float>(FMath::Clamp(AnimFootCS.Z, 5.0, 14.0));
					Channel.LockedWorldPos = FVector(AnimFootWorld.X, AnimFootWorld.Y,
						static_cast<double>(GroundZ) + static_cast<double>(Channel.AnkleHeightAboveSole));
					Channel.LockAlpha = 1.f;
				}
				else
				{
					Channel.LockedWorldPos.Z = static_cast<double>(GroundZ) + static_cast<double>(Channel.AnkleHeightAboveSole);
					Channel.LockAlpha = FMath::Min(1.f, Channel.LockAlpha + ClampedDelta / 0.04f);
				}
			}
			else if (Channel.LockAlpha > 0.f)
			{
				Channel.LockAlpha = FMath::Max(0.f, Channel.LockAlpha - ClampedDelta / ReleaseDur);
				if (Channel.LockAlpha <= UE_KINDA_SMALL_NUMBER)
				{
					Channel.bLocked = false;
					Channel.LockAlpha = 0.f;
					return;
				}
			}
			else
			{
				Channel.bLocked = false;
				return;
			}

			FVector TargetCS = ComponentToWorld.InverseTransformPosition(Channel.LockedWorldPos);
			const FVector Offset = TargetCS - AnimFootCS;
			const double OffsetLen = Offset.Size();
			if (OffsetLen > TeleportResetDistCm)
			{
				// Character teleported or was pushed sharply; re-anchor cleanly rather than stretching the leg.
				Channel.LockedWorldPos = FVector(AnimFootWorld.X, AnimFootWorld.Y,
					static_cast<double>(GroundZ) + static_cast<double>(Channel.AnkleHeightAboveSole));
				Channel.LockAlpha = bContact ? 1.f : 0.f;
				Channel.bLocked = bContact;
				return;
			}

			if (OffsetLen > MaxReachCm)
			{
				TargetCS = AnimFootCS + Offset * (MaxReachCm / OffsetLen);
			}

			const float SmoothAlpha = SmoothCubic01(Channel.LockAlpha);
			if (SmoothAlpha > UE_KINDA_SMALL_NUMBER)
			{
				// Mesh forward is +Y, which is the anatomical knee bend direction.
				if (SolveTwoBoneIKComponentSpace(CSPose, Thigh, Calf, Foot, TargetCS, FVector::YAxisVector, SmoothAlpha, true))
				{
					bModified = true;
				}
			}
		};

		if (bHasL)
		{
			ProcessFoot(State.Left, bContactL, ThighL, CalfL, FootL);
		}
		if (bHasR)
		{
			ProcessFoot(State.Right, bContactR, ThighR, CalfR, FootR);
		}

		if (bModified)
		{
			FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(CSPose, Pose);
			Pose.NormalizeRotations();
		}
	}
}
