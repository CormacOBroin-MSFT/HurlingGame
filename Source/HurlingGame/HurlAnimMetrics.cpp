#include "HurlAnimMetrics.h"

#include "Algo/Sort.h"
#include "AnimationRuntime.h"
#include "CanvasItem.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Fonts/SlateFontInfo.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlerAnim.h"
#include "HurlingGame.h"
#include "HurlingPlayer.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "ReferenceSkeleton.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SkeletalMeshComponentBudgeted.h"

#include <atomic>

namespace
{
	TAutoConsoleVariable<int32> CVarHurlAnimMetrics(
		TEXT("hurl.Anim.Metrics"),
		0,
		TEXT("Enable live Ashfield animation quality metrics HUD overlay and diagnostic logging (0=off, 1=on)."),
		ECVF_Default);

	// Lock-free nanosecond accumulators so worker-thread FHurlerAnimProxy::Evaluate calls never contend.
	std::atomic<int64> GPendingAnimGameThreadNs{0};
	std::atomic<int64> GPendingAnimEvalNs{0};

	const FName TrackedBoneNames[5] = {
		FName(TEXT("pelvis")),
		FName(TEXT("hand_l")),
		FName(TEXT("hand_r")),
		FName(TEXT("foot_l")),
		FName(TEXT("foot_r"))
	};

	const FName BoneBallL(TEXT("ball_l"));
	const FName BoneBallR(TEXT("ball_r"));

	constexpr int32 BoneIdxPelvis = 0;
	constexpr int32 BoneIdxHandL = 1;
	constexpr int32 BoneIdxHandR = 2;
	constexpr int32 BoneIdxFootL = 3;
	constexpr int32 BoneIdxFootR = 4;

	double AngleBetweenUnit2DDeg(const FVector2D& A, const FVector2D& B)
	{
		const double Dot = FMath::Clamp(FVector2D::DotProduct(A, B), -1.0, 1.0);
		return FMath::RadiansToDegrees(FMath::Acos(Dot));
	}

	float ComputePercentile(const TArray<float>& Values, double Percentile01)
	{
		const int32 Count = Values.Num();
		if (Count <= 0)
		{
			return 0.f;
		}
		if (Count == 1)
		{
			return Values[0];
		}

		TArray<float> Sorted(Values);
		Algo::Sort(Sorted);

		const double Rank = FMath::Clamp(Percentile01, 0.0, 1.0) * static_cast<double>(Count - 1);
		const int32 LowIdx = FMath::FloorToInt(Rank);
		const int32 HighIdx = FMath::Min(LowIdx + 1, Count - 1);
		const double Frac = Rank - static_cast<double>(LowIdx);
		return static_cast<float>(FMath::Lerp(
			static_cast<double>(Sorted[LowIdx]),
			static_cast<double>(Sorted[HighIdx]),
			Frac));
	}

	void TrimArrayAndRecomputeSum(TArray<float>& Samples, double& OutSum, int32 TriggerCount, int32 KeepCount)
	{
		if (Samples.Num() < TriggerCount)
		{
			return;
		}
		const int32 RemoveCount = Samples.Num() - KeepCount;
		if (RemoveCount > 0)
		{
			Samples.RemoveAt(0, RemoveCount, EAllowShrinking::No);
		}
		double NewSum = 0.0;
		for (const float Value : Samples)
		{
			NewSum += static_cast<double>(Value);
		}
		OutSum = NewSum;
	}

	float MeasureRefAnkleOffsetCm(const FReferenceSkeleton& RefSkel, const FName& FootBone, const FName& BallBone, float ScaleZ)
	{
		const int32 FootIdx = RefSkel.FindBoneIndex(FootBone);
		const int32 BallIdx = RefSkel.FindBoneIndex(BallBone);
		if (FootIdx == INDEX_NONE || BallIdx == INDEX_NONE)
		{
			return 0.f;
		}
		const double RefFootZ = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, FootIdx).GetLocation().Z;
		const double RefBallZ = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, BallIdx).GetLocation().Z;
		const double SafeScaleZ = FMath::Max(static_cast<double>(FMath::Abs(ScaleZ)), 0.01);
		return static_cast<float>(FMath::Clamp((RefFootZ - RefBallZ) * SafeScaleZ, 0.0, 12.0));
	}

	bool SampleBoneWorldLocation(const USkeletalMeshComponent& Mesh, const FName& BoneName, FVector& OutWorld)
	{
		if (Mesh.GetBoneIndex(BoneName) == INDEX_NONE && !Mesh.DoesSocketExist(BoneName))
		{
			return false;
		}
		OutWorld = Mesh.GetSocketLocation(BoneName);
		return true;
	}

	const USkeletalMeshComponent* ResolveMeasuredMesh(const AHurlingPlayer* Pawn)
	{
		if (!Pawn)
		{
			return nullptr;
		}
		if (const UHurlMetaHumanRigComponent* Rig = Pawn->GetMetaHumanRig())
		{
			if (Rig->IsActive() && Rig->GetMetaHumanBody())
			{
				return Rig->GetMetaHumanBody();
			}
		}
		return Pawn->GetMesh();
	}

	FString SanitizeFileTag(const FString& RawTag)
	{
		FString Tag = RawTag;
		Tag.TrimStartAndEndInline();
		if (Tag.IsEmpty())
		{
			return TEXT("session");
		}
		Tag.ReplaceInline(TEXT("/"), TEXT("_"));
		Tag.ReplaceInline(TEXT("\\"), TEXT("_"));
		Tag = FPaths::MakeValidFileName(Tag, TEXT('_'));
		return Tag.IsEmpty() ? TEXT("session") : Tag;
	}
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlAnimMetricsRecorder
// -------------------------------------------------------------------------------------------------------------------

void FHurlAnimMetricsRecorder::Reset(const FString& InSessionTag, bool bInRecordAllFrames,
	const FVector& InStartLocation, float InStartYawDeg)
{
	SessionTag = InSessionTag.IsEmpty() ? TEXT("session") : InSessionTag;
	bRecordAllFrames = bInRecordAllFrames;
	bHasPrevFrame = false;
	bPendingTeleportReset = false;

	TotalFrames = 0;
	ElapsedTimeSec = 0.0;
	StartLocation = InStartLocation;
	StartYawDeg = InStartYawDeg;
	EndLocation = InStartLocation;
	EndYawDeg = InStartYawDeg;

	PrevActorLocation = FVector::ZeroVector;
	for (int32 Idx = 0; Idx < 5; ++Idx)
	{
		PrevBones[Idx] = FVector::ZeroVector;
		bPrevHasBones[Idx] = false;
	}

	bPrevStickActive = false;
	PrevStickDir = FVector2D::ZeroVector;
	for (int32 I = 0; I < StickHistoryLen; ++I)
	{
		StickHistory[I] = FVector2D::ZeroVector;
		bStickHistoryActive[I] = false;
	}
	StickHistoryCount = 0;
	LastCutTriggerFrame = -100;
	bPrevHasVelDir = false;
	PrevVelDir = FVector2D::ZeroVector;
	PrevSpeedCmS = 0.f;
	PendingCut = FPendingCut();

	RecordedFrames.Reset();
	if (bRecordAllFrames)
	{
		RecordedFrames.Reserve(1024);
	}
	LastFrame = FHurlAnimMetricsFrame();

	FootSkateSamples.Reset();
	FootSkateSum = 0.0;

	PosePopFrames = 0;
	PeakBoneDeltaCm = 0.f;
	PeakBoneDeltaName = NAME_None;

	CompletedLatencyEvents.Reset();

	MatchCostSamples.Reset();
	MatchCostSum = 0.0;

	AnimTotalMsSamples.Reset();
	AnimTotalMsSum = 0.0;
	AnimEquiv30pMsSamples.Reset();
	AnimEquiv30pMsSum = 0.0;
	ActiveHurlersSamples.Reset();
	ActiveHurlersSum = 0.0;

	PivotFlickEvents = 0;
	PivotDBHitEvents = 0;
	bInPivotWindow = false;
	bCurrentPivotWindowHit = false;
	LastPoseSearchDatabase.Reset();
	LastPoseSearchAnim.Reset();
}

void FHurlAnimMetricsRecorder::NotifyTeleport()
{
	bPendingTeleportReset = true;
}

void FHurlAnimMetricsRecorder::RecordPoseSearchResult(
	const FString& DatabaseName, const FString& AnimName, float SearchCost, bool bPivotWindowActive)
{
	(void)SearchCost;
	LastPoseSearchDatabase = DatabaseName;
	LastPoseSearchAnim = AnimName;

	const bool bSelectedPivotDB = DatabaseName.Contains(TEXT("Pivot"), ESearchCase::IgnoreCase);
	if (bPivotWindowActive)
	{
		if (!bInPivotWindow)
		{
			bInPivotWindow = true;
			++PivotFlickEvents;
			bCurrentPivotWindowHit = bSelectedPivotDB;
			if (bCurrentPivotWindowHit)
			{
				++PivotDBHitEvents;
			}
		}
		else if (!bCurrentPivotWindowHit && bSelectedPivotDB)
		{
			bCurrentPivotWindowHit = true;
			++PivotDBHitEvents;
		}
	}
	else
	{
		bInPivotWindow = false;
		bCurrentPivotWindowHit = false;
	}
}

void FHurlAnimMetricsRecorder::TrimLiveBuffersIfNeeded()
{
	if (bRecordAllFrames)
	{
		return;
	}
	TrimArrayAndRecomputeSum(FootSkateSamples, FootSkateSum, LiveSampleTrimTrigger, LiveSampleWindowMax);
	TrimArrayAndRecomputeSum(MatchCostSamples, MatchCostSum, LiveSampleTrimTrigger, LiveSampleWindowMax);
	TrimArrayAndRecomputeSum(AnimTotalMsSamples, AnimTotalMsSum, LiveSampleTrimTrigger, LiveSampleWindowMax);
	TrimArrayAndRecomputeSum(AnimEquiv30pMsSamples, AnimEquiv30pMsSum, LiveSampleTrimTrigger, LiveSampleWindowMax);
	TrimArrayAndRecomputeSum(ActiveHurlersSamples, ActiveHurlersSum, LiveSampleTrimTrigger, LiveSampleWindowMax);
	if (CompletedLatencyEvents.Num() >= 512)
	{
		CompletedLatencyEvents.RemoveAt(0, CompletedLatencyEvents.Num() - 256, EAllowShrinking::No);
	}
}

const FHurlAnimMetricsFrame& FHurlAnimMetricsRecorder::Sample(const FHurlAnimMetricsSampleInput& Input, bool bLogDiagnostics)
{
	const int32 FrameIdx = TotalFrames;
	const double ClampedDt = FMath::Max(static_cast<double>(Input.DeltaSeconds), 0.0);
	if (FrameIdx > 0)
	{
		ElapsedTimeSec += ClampedDt;
	}

	FHurlAnimMetricsFrame Frame;
	Frame.FrameIndex = FrameIdx;
	Frame.TimeSec = ElapsedTimeSec;
	Frame.ActorLocation = Input.ActorLocation;
	Frame.YawDeg = Input.ActorYawDeg;

	const FVector2D Velocity2D(Input.Velocity.X, Input.Velocity.Y);
	const double SpeedCmS = Velocity2D.Size();
	Frame.SpeedCmS = static_cast<float>(SpeedCmS);

	const FVector CurrBones[5] = {
		Input.PelvisWorld,
		Input.HandLWorld,
		Input.HandRWorld,
		Input.FootLWorld,
		Input.FootRWorld
	};
	const bool bCurrHasBones[5] = {
		Input.bHasPelvis,
		Input.bHasHandL,
		Input.bHasHandR,
		Input.bHasFootL,
		Input.bHasFootR
	};

	const double GroundZ = static_cast<double>(Input.GroundZ);
	const double RawFootLZ = Input.bHasFootL ? (Input.FootLWorld.Z - GroundZ) : 0.0;
	const double RawFootRZ = Input.bHasFootR ? (Input.FootRWorld.Z - GroundZ) : 0.0;
	Frame.FootLRawZ = static_cast<float>(RawFootLZ);
	Frame.FootRRawZ = static_cast<float>(RawFootRZ);

	// Calibrated sole height: Min(BallZ - GroundZ, FootZ - GroundZ - AnkleOffsetCm) when ball_l/ball_r exist.
	const double CalibFootLZ = RawFootLZ - static_cast<double>(Input.AnkleOffsetLCm);
	const double CalibFootRZ = RawFootRZ - static_cast<double>(Input.AnkleOffsetRCm);
	const double SoleLZ = Input.bHasBallL
		? (Input.bHasFootL ? FMath::Min(Input.BallLWorld.Z - GroundZ, CalibFootLZ) : (Input.BallLWorld.Z - GroundZ))
		: CalibFootLZ;
	const double SoleRZ = Input.bHasBallR
		? (Input.bHasFootR ? FMath::Min(Input.BallRWorld.Z - GroundZ, CalibFootRZ) : (Input.BallRWorld.Z - GroundZ))
		: CalibFootRZ;

	Frame.FootLSoleZ = static_cast<float>(SoleLZ);
	Frame.FootRSoleZ = static_cast<float>(SoleRZ);

	const FVector RootDelta = bHasPrevFrame ? (Input.ActorLocation - PrevActorLocation) : FVector::ZeroVector;
	const double TeleportThresholdCm = FMath::Max(100.0, 1800.0 * ClampedDt);
	const bool bTeleportFrame = !bHasPrevFrame || bPendingTeleportReset || Input.bForceTeleportReset
		|| RootDelta.Size() > TeleportThresholdCm;
	bPendingTeleportReset = false;

	// ---- Metric 1: Foot Skate (cm/s) ----
	if (!bTeleportFrame && ClampedDt > 1e-5)
	{
		if (Input.bHasFootL && bPrevHasBones[BoneIdxFootL])
		{
			const double FootLVertSpeed = (Input.FootLWorld.Z - PrevBones[BoneIdxFootL].Z) / ClampedDt;
			if (SoleLZ < static_cast<double>(ContactSoleHeightMaxCm)
				&& FMath::Abs(FootLVertSpeed) < static_cast<double>(ContactVerticalSpeedMaxCmS))
			{
				Frame.bFootLContact = true;
				Frame.FootLSkateCmS = static_cast<float>(FVector::Dist2D(Input.FootLWorld, PrevBones[BoneIdxFootL]) / ClampedDt);
				FootSkateSamples.Add(Frame.FootLSkateCmS);
				FootSkateSum += static_cast<double>(Frame.FootLSkateCmS);
			}
		}

		if (Input.bHasFootR && bPrevHasBones[BoneIdxFootR])
		{
			const double FootRVertSpeed = (Input.FootRWorld.Z - PrevBones[BoneIdxFootR].Z) / ClampedDt;
			if (SoleRZ < static_cast<double>(ContactSoleHeightMaxCm)
				&& FMath::Abs(FootRVertSpeed) < static_cast<double>(ContactVerticalSpeedMaxCmS))
			{
				Frame.bFootRContact = true;
				Frame.FootRSkateCmS = static_cast<float>(FVector::Dist2D(Input.FootRWorld, PrevBones[BoneIdxFootR]) / ClampedDt);
				FootSkateSamples.Add(Frame.FootRSkateCmS);
				FootSkateSum += static_cast<double>(Frame.FootRSkateCmS);
			}
		}
	}

	// ---- Metric 2: Pose Pops (> 8 cm excess bone delta beyond root displacement) ----
	if (!bTeleportFrame)
	{
		double FrameMaxDelta = 0.0;
		FName FrameMaxBone = NAME_None;
		for (int32 Idx = 0; Idx < 5; ++Idx)
		{
			if (!bCurrHasBones[Idx] || !bPrevHasBones[Idx])
			{
				continue;
			}
			const FVector WorldDelta = CurrBones[Idx] - PrevBones[Idx];
			const double ExcessMoveCm = (WorldDelta - RootDelta).Size();
			// A foot planted motionless on the turf during a 770 cm/s sprint (RootDelta = 12.8 cm/frame) has
			// WorldDelta ~ 0 cm; it did not jump, so measure foot pops as Min(WorldDelta, ExcessMove).
			const bool bIsFootBone = (Idx == BoneIdxFootL || Idx == BoneIdxFootR);
			const double BoneJumpCm = bIsFootBone ? FMath::Min(WorldDelta.Size(), ExcessMoveCm) : ExcessMoveCm;
			if (BoneJumpCm > FrameMaxDelta)
			{
				FrameMaxDelta = BoneJumpCm;
				FrameMaxBone = TrackedBoneNames[Idx];
			}
		}

		Frame.MaxBoneDeltaCm = static_cast<float>(FrameMaxDelta);
		Frame.OffendingBone = FrameMaxBone;
		if (Frame.MaxBoneDeltaCm > PeakBoneDeltaCm)
		{
			PeakBoneDeltaCm = Frame.MaxBoneDeltaCm;
			PeakBoneDeltaName = FrameMaxBone;
		}
		if (Frame.MaxBoneDeltaCm > PosePopThresholdCm)
		{
			Frame.bPosePop = true;
			++PosePopFrames;
			if (bLogDiagnostics)
			{
				UE_LOG(LogHurlingGame, Display,
					TEXT("HurlAnimMetrics [%s] POSE POP frame=%d bone=%s delta=%.2fcm (root=%.2fcm)"),
					*SessionTag, FrameIdx, *FrameMaxBone.ToString(), Frame.MaxBoneDeltaCm, RootDelta.Size());
			}
		}
	}

	// ---- Metric 3: Input-to-Motion Latency (frames from >45 deg stick cut to 50% velocity turn) ----
	const FVector2D Stick2D(Input.DesiredStickWorldDir.X, Input.DesiredStickWorldDir.Y);
	const bool bStickActive = Stick2D.SizeSquared() > 1e-4;
	const FVector2D StickDir = bStickActive ? Stick2D.GetSafeNormal() : FVector2D::ZeroVector;
	const bool bHasVelDir = SpeedCmS > 10.0;
	const FVector2D VelDir = bHasVelDir ? (Velocity2D / SpeedCmS) : FVector2D::ZeroVector;

	if (bTeleportFrame && FrameIdx > 0)
	{
		// Clear in-flight turn measurement across teleports/resets.
		PendingCut = FPendingCut();
		bPrevStickActive = false;
		bPrevHasVelDir = false;
	}
	else
	{
		// 1) Evaluate any currently pending cut before checking whether a new cut starts on this frame.
		if (PendingCut.bActive)
		{
			if (!bStickActive)
			{
				// Stick returned to neutral before velocity reached 50%; cancel pending cut.
				PendingCut = FPendingCut();
			}
			else if (FrameIdx > PendingCut.StartFrame)
			{
				const int32 ElapsedFrames = FrameIdx - PendingCut.StartFrame;
				bool bCompleted = false;
				if (bHasVelDir)
				{
					const double RemainingAngleDeg = AngleBetweenUnit2DDeg(VelDir, PendingCut.TargetDir);
					if (RemainingAngleDeg <= 0.5 * static_cast<double>(PendingCut.DeltaAngleDeg) + 1e-3)
					{
						bCompleted = true;
					}
				}

				if (bCompleted || ElapsedFrames >= LatencyTimeoutFrames)
				{
					FHurlAnimLatencyEvent Event;
					Event.StartFrame = PendingCut.StartFrame;
					Event.EndFrame = FrameIdx;
					Event.LatencyFrames = bCompleted ? ElapsedFrames : LatencyTimeoutFrames;
					Event.DeltaAngleDeg = PendingCut.DeltaAngleDeg;
					Event.InitialSpeedCmS = PendingCut.InitialSpeedCmS;
					Event.bWasJog = PendingCut.bWasJog;
					Event.bTimedOut = !bCompleted;
					CompletedLatencyEvents.Add(Event);

					if (bLogDiagnostics)
					{
						UE_LOG(LogHurlingGame, Display,
							TEXT("HurlAnimMetrics [%s] CUT %s frames=%d delta=%.1fdeg speed=%.0fcm/s jog90=%d"),
							*SessionTag,
							Event.bTimedOut ? TEXT("TIMEOUT") : TEXT("DONE"),
							Event.LatencyFrames,
							Event.DeltaAngleDeg,
							Event.InitialSpeedCmS,
							Event.bWasJog ? 1 : 0);
					}
					PendingCut = FPendingCut();
				}
			}
		}

		// 2) Detect new >45 deg stick cut (1-frame snap OR smooth 2-5 frame analog thumbstick sweep, or fresh flick while moving >120 cm/s).
		if (bStickActive)
		{
			bool bTriggerCut = false;
			if (bPrevStickActive)
			{
				const double StickChangeDeg = AngleBetweenUnit2DDeg(PrevStickDir, StickDir);
				if (StickChangeDeg > static_cast<double>(LatencyStickChangeMinDeg))
				{
					bTriggerCut = true;
				}
				else if (!PendingCut.bActive && (FrameIdx - LastCutTriggerFrame) >= 10)
				{
					// Also catch realistic 3-5 frame analog stick sweeps exceeding 45 deg.
					const int32 WindowCount = FMath::Min(StickHistoryCount, StickHistoryLen);
					for (int32 Back = 1; Back < WindowCount; ++Back)
					{
						const int32 Slot = (StickHistoryCount - 1 - Back) % StickHistoryLen;
						if (bStickHistoryActive[Slot]
							&& AngleBetweenUnit2DDeg(StickHistory[Slot], StickDir) > static_cast<double>(LatencyStickChangeMinDeg))
						{
							bTriggerCut = true;
							break;
						}
					}
				}
			}
			else
			{
				const double RefSpeed = bPrevHasVelDir ? static_cast<double>(PrevSpeedCmS) : SpeedCmS;
				const bool bHasRefDir = bPrevHasVelDir || bHasVelDir;
				const FVector2D RefDir = bPrevHasVelDir ? PrevVelDir : VelDir;
				if (bHasRefDir && RefSpeed > static_cast<double>(LatencyFreshFlickMinSpeedCmS))
				{
					const double FlickAngleDeg = AngleBetweenUnit2DDeg(RefDir, StickDir);
					if (FlickAngleDeg > static_cast<double>(LatencyStickChangeMinDeg))
					{
						bTriggerCut = true;
					}
				}
			}

			if (bTriggerCut)
			{
				const bool bUsePrevVel = bPrevHasVelDir;
				const bool bHasInitialDir = bUsePrevVel || bHasVelDir || bPrevStickActive;
				if (bHasInitialDir)
				{
					const FVector2D InitialDir = bUsePrevVel ? PrevVelDir : (bHasVelDir ? VelDir : PrevStickDir);
					const float InitialSpeed = bUsePrevVel ? PrevSpeedCmS : static_cast<float>(SpeedCmS);
					const double DeltaAngleDeg = AngleBetweenUnit2DDeg(InitialDir, StickDir);
					// Require velocity to genuinely need turning toward the new stick direction.
					if (DeltaAngleDeg > 15.0)
					{
						PendingCut.bActive = true;
						PendingCut.StartFrame = FrameIdx;
						PendingCut.InitialVelDir = InitialDir;
						PendingCut.TargetDir = StickDir;
						PendingCut.DeltaAngleDeg = static_cast<float>(DeltaAngleDeg);
						PendingCut.InitialSpeedCmS = InitialSpeed;
						PendingCut.bWasJog = (DeltaAngleDeg >= static_cast<double>(LatencyJogMinAngleDeg))
							&& (InitialSpeed >= LatencyJogMinSpeedCmS)
							&& (InitialSpeed <= LatencyJogMaxSpeedCmS);
						LastCutTriggerFrame = FrameIdx;
					}
				}
			}
		}
	}

	// ---- Metric 4: Database Hit Quality (Motion Matcher / Pose Search best cost + pivot DB hit tracking) ----
	if (Input.bHasPoseSearchResult)
	{
		RecordPoseSearchResult(Input.PoseSearchDatabase, Input.PoseSearchAnim, Input.MatchCost, Input.bPivotWindowActive);
		Frame.PoseSearchDatabase = Input.PoseSearchDatabase;
		Frame.PoseSearchAnim = Input.PoseSearchAnim;
		Frame.bPivotWindowActive = Input.bPivotWindowActive;
		Frame.bPivotDBSelected = Input.PoseSearchDatabase.Contains(TEXT("Pivot"), ESearchCase::IgnoreCase);
	}
	else
	{
		Frame.PoseSearchDatabase = LastPoseSearchDatabase;
		Frame.PoseSearchAnim = LastPoseSearchAnim;
	}
	Frame.MatchCost = Input.MatchCost;
	if (FMath::IsFinite(Input.MatchCost) && Input.MatchCost >= 0.f && Input.MatchCost < MAX_flt * 0.5f)
	{
		MatchCostSamples.Add(Input.MatchCost);
		MatchCostSum += static_cast<double>(Input.MatchCost);
	}

	// ---- Metric 5: Anim Thread Cost (ms) ----
	double ConsumedGtMs = 0.0;
	double ConsumedEvalMs = 0.0;
	if (Input.bConsumeStaticAnimTimings)
	{
		UHurlAnimMetricsSubsystem::ConsumePendingAnimTimings(ConsumedGtMs, ConsumedEvalMs);
	}
	const double FrameGtMs = FMath::Max(0.0, ConsumedGtMs + Input.AnimGameThreadMs);
	const double FrameEvalMs = FMath::Max(0.0, ConsumedEvalMs + Input.AnimEvalMs);
	const double FrameTotalMs = FrameGtMs + FrameEvalMs;
	const int32 RawActiveHurlers = FMath::Max(0, Input.ActiveHurlers);
	const int32 EffectiveHurlers = FMath::Max(1, RawActiveHurlers);
	const double Equiv30pMs = (FrameTotalMs / static_cast<double>(EffectiveHurlers)) * 30.0;

	Frame.AnimGameThreadMs = static_cast<float>(FrameGtMs);
	Frame.AnimEvalMs = static_cast<float>(FrameEvalMs);
	Frame.AnimTotalMs = static_cast<float>(FrameTotalMs);
	Frame.ActiveHurlers = RawActiveHurlers;

	AnimTotalMsSamples.Add(Frame.AnimTotalMs);
	AnimTotalMsSum += FrameTotalMs;
	AnimEquiv30pMsSamples.Add(static_cast<float>(Equiv30pMs));
	AnimEquiv30pMsSum += Equiv30pMs;
	ActiveHurlersSamples.Add(static_cast<float>(RawActiveHurlers));
	ActiveHurlersSum += static_cast<double>(RawActiveHurlers);

	// Persist history for next frame.
	PrevActorLocation = Input.ActorLocation;
	for (int32 Idx = 0; Idx < 5; ++Idx)
	{
		PrevBones[Idx] = CurrBones[Idx];
		bPrevHasBones[Idx] = bCurrHasBones[Idx];
	}
	bHasPrevFrame = true;
	bPrevStickActive = bStickActive;
	PrevStickDir = StickDir;
	const int32 HistSlot = StickHistoryCount % StickHistoryLen;
	StickHistory[HistSlot] = StickDir;
	bStickHistoryActive[HistSlot] = bStickActive;
	++StickHistoryCount;
	bPrevHasVelDir = bHasVelDir;
	PrevVelDir = VelDir;
	PrevSpeedCmS = static_cast<float>(SpeedCmS);

	EndLocation = Input.ActorLocation;
	EndYawDeg = Input.ActorYawDeg;
	++TotalFrames;
	LastFrame = Frame;

	if (bRecordAllFrames)
	{
		RecordedFrames.Add(Frame);
	}
	else
	{
		TrimLiveBuffersIfNeeded();
	}

	return LastFrame;
}

FHurlAnimMetricsSummary FHurlAnimMetricsRecorder::BuildSummary() const
{
	FHurlAnimMetricsSummary Out;
	Out.SessionTag = SessionTag;
	Out.Frames = TotalFrames;
	Out.EndLocation = EndLocation;
	Out.EndYawDeg = EndYawDeg;

	Out.ContactSamples = FootSkateSamples.Num();
	if (Out.ContactSamples > 0)
	{
		Out.FootSkateMeanCmS = static_cast<float>(FootSkateSum / static_cast<double>(Out.ContactSamples));
		Out.FootSkateP95CmS = ComputePercentile(FootSkateSamples, 0.95);
	}

	Out.PosePops = PosePopFrames;
	Out.MaxBoneDeltaCm = PeakBoneDeltaCm;
	Out.MaxBoneDeltaBone = PeakBoneDeltaName;

	Out.LatencyEvents = CompletedLatencyEvents.Num();
	if (Out.LatencyEvents > 0)
	{
		double AllSum = 0.0;
		int32 MaxFrames = 0;
		double Jog90Sum = 0.0;
		int32 Jog90Count = 0;
		for (const FHurlAnimLatencyEvent& Event : CompletedLatencyEvents)
		{
			AllSum += static_cast<double>(Event.LatencyFrames);
			MaxFrames = FMath::Max(MaxFrames, Event.LatencyFrames);
			if (Event.bWasJog)
			{
				Jog90Sum += static_cast<double>(Event.LatencyFrames);
				++Jog90Count;
			}
		}
		Out.LatencyMeanFrames = static_cast<float>(AllSum / static_cast<double>(Out.LatencyEvents));
		Out.LatencyMaxFrames = MaxFrames;
		Out.Jog90LatencyEvents = Jog90Count;
		Out.Jog90LatencyMeanFrames = Jog90Count > 0 ? static_cast<float>(Jog90Sum / static_cast<double>(Jog90Count)) : 0.f;
	}

	if (!MatchCostSamples.IsEmpty())
	{
		Out.DbCostMean = static_cast<float>(MatchCostSum / static_cast<double>(MatchCostSamples.Num()));
		Out.DbCostP95 = ComputePercentile(MatchCostSamples, 0.95);
	}

	if (!AnimTotalMsSamples.IsEmpty())
	{
		Out.AnimMsMean = static_cast<float>(AnimTotalMsSum / static_cast<double>(AnimTotalMsSamples.Num()));
		Out.AnimMsP95 = ComputePercentile(AnimTotalMsSamples, 0.95);
	}
	if (!AnimEquiv30pMsSamples.IsEmpty())
	{
		Out.Anim30pEquivMsMean = static_cast<float>(AnimEquiv30pMsSum / static_cast<double>(AnimEquiv30pMsSamples.Num()));
	}
	if (!ActiveHurlersSamples.IsEmpty())
	{
		Out.ActiveHurlersMean = static_cast<float>(ActiveHurlersSum / static_cast<double>(ActiveHurlersSamples.Num()));
	}

	Out.PivotFlickEvents = PivotFlickEvents;
	Out.PivotDBHitEvents = PivotDBHitEvents;
	Out.PivotHitPct = PivotFlickEvents > 0
		? (100.f * static_cast<float>(PivotDBHitEvents) / static_cast<float>(PivotFlickEvents))
		: 0.f;
	Out.LastPoseSearchDatabase = LastPoseSearchDatabase;

	return Out;
}

FString FHurlAnimMetricsRecorder::FormatCsv() const
{
	FString Csv;
	Csv.Reserve(256 + RecordedFrames.Num() * 180);
	Csv += TEXT("frame,time_s,pos_x,pos_y,pos_z,yaw_deg,speed_cm_s,foot_l_z,foot_r_z,foot_l_contact,foot_r_contact,foot_l_skate_cm_s,foot_r_skate_cm_s,max_bone_delta_cm,pose_pop,match_cost,anim_total_ms,active_hurlers,pose_search_db,pose_search_anim,pivot_window,pivot_db_hit\n");

	for (const FHurlAnimMetricsFrame& Row : RecordedFrames)
	{
		Csv += FString::Printf(
			TEXT("%d,%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f,%.3f,%d,%.4f,%.4f,%d,%s,%s,%d,%d\n"),
			Row.FrameIndex,
			Row.TimeSec,
			Row.ActorLocation.X,
			Row.ActorLocation.Y,
			Row.ActorLocation.Z,
			Row.YawDeg,
			Row.SpeedCmS,
			Row.FootLSoleZ,
			Row.FootRSoleZ,
			Row.bFootLContact ? 1 : 0,
			Row.bFootRContact ? 1 : 0,
			Row.FootLSkateCmS,
			Row.FootRSkateCmS,
			Row.MaxBoneDeltaCm,
			Row.bPosePop ? 1 : 0,
			Row.MatchCost,
			Row.AnimTotalMs,
			Row.ActiveHurlers,
			*Row.PoseSearchDatabase,
			*Row.PoseSearchAnim,
			Row.bPivotWindowActive ? 1 : 0,
			Row.bPivotDBSelected ? 1 : 0);
	}
	return Csv;
}

FString FHurlAnimMetricsRecorder::FormatSummaryJson(const FHurlAnimMetricsSummary& Summary) const
{
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("session_tag"), Summary.SessionTag);
	Root->SetNumberField(TEXT("frames"), Summary.Frames);

	TArray<TSharedPtr<FJsonValue>> EndLocArray;
	EndLocArray.Reserve(3);
	EndLocArray.Add(MakeShared<FJsonValueNumber>(Summary.EndLocation.X));
	EndLocArray.Add(MakeShared<FJsonValueNumber>(Summary.EndLocation.Y));
	EndLocArray.Add(MakeShared<FJsonValueNumber>(Summary.EndLocation.Z));
	Root->SetArrayField(TEXT("end_location"), EndLocArray);

	Root->SetNumberField(TEXT("end_yaw_deg"), static_cast<double>(Summary.EndYawDeg));
	Root->SetNumberField(TEXT("foot_skate_mean_cm_s"), static_cast<double>(Summary.FootSkateMeanCmS));
	Root->SetNumberField(TEXT("foot_skate_p95_cm_s"), static_cast<double>(Summary.FootSkateP95CmS));
	Root->SetNumberField(TEXT("contact_samples"), Summary.ContactSamples);
	Root->SetNumberField(TEXT("pose_pops"), Summary.PosePops);
	Root->SetNumberField(TEXT("max_bone_delta_cm"), static_cast<double>(Summary.MaxBoneDeltaCm));
	Root->SetNumberField(TEXT("latency_events"), Summary.LatencyEvents);
	Root->SetNumberField(TEXT("latency_mean_frames"), static_cast<double>(Summary.LatencyMeanFrames));
	Root->SetNumberField(TEXT("latency_max_frames"), Summary.LatencyMaxFrames);
	Root->SetNumberField(TEXT("jog90_latency_mean_frames"), static_cast<double>(Summary.Jog90LatencyMeanFrames));
	Root->SetNumberField(TEXT("db_cost_mean"), static_cast<double>(Summary.DbCostMean));
	Root->SetNumberField(TEXT("db_cost_p95"), static_cast<double>(Summary.DbCostP95));
	Root->SetNumberField(TEXT("anim_ms_mean"), static_cast<double>(Summary.AnimMsMean));
	Root->SetNumberField(TEXT("anim_ms_p95"), static_cast<double>(Summary.AnimMsP95));
	Root->SetNumberField(TEXT("anim_30p_equiv_ms_mean"), static_cast<double>(Summary.Anim30pEquivMsMean));
	Root->SetNumberField(TEXT("active_hurlers_mean"), static_cast<double>(Summary.ActiveHurlersMean));
	Root->SetNumberField(TEXT("pivot_flick_events"), Summary.PivotFlickEvents);
	Root->SetNumberField(TEXT("pivot_db_hit_events"), Summary.PivotDBHitEvents);
	Root->SetNumberField(TEXT("pivot_hit_pct"), static_cast<double>(Summary.PivotHitPct));
	Root->SetStringField(TEXT("last_pose_search_db"), Summary.LastPoseSearchDatabase);

	FString OutputText;
	const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&OutputText);
	FJsonSerializer::Serialize(Root, Writer);
	return OutputText;
}

FString FHurlAnimMetricsRecorder::FormatSummaryLogLine(const FHurlAnimMetricsSummary& Summary) const
{
	return FString::Printf(
		TEXT("HurlAnimMetricsSummary [%s] frames=%d end=(%.1f,%.1f,%.1f) yaw=%.1f skate=%.2f/%.2fcm/s(n=%d) pops=%d(max=%.2fcm) latency=%.2f/%df(n=%d,jog90=%.2ff) dbCost=%.3f/%.3f pivotHit=%d/%d(%.1f%%) anim=%.3f/%.3fms(30p=%.3fms,n=%.1f) csv=%s"),
		*Summary.SessionTag,
		Summary.Frames,
		Summary.EndLocation.X,
		Summary.EndLocation.Y,
		Summary.EndLocation.Z,
		Summary.EndYawDeg,
		Summary.FootSkateMeanCmS,
		Summary.FootSkateP95CmS,
		Summary.ContactSamples,
		Summary.PosePops,
		Summary.MaxBoneDeltaCm,
		Summary.LatencyMeanFrames,
		Summary.LatencyMaxFrames,
		Summary.LatencyEvents,
		Summary.Jog90LatencyMeanFrames,
		Summary.DbCostMean,
		Summary.DbCostP95,
		Summary.PivotDBHitEvents,
		Summary.PivotFlickEvents,
		Summary.PivotHitPct,
		Summary.AnimMsMean,
		Summary.AnimMsP95,
		Summary.Anim30pEquivMsMean,
		Summary.ActiveHurlersMean,
		*Summary.CsvPath);
}

bool FHurlAnimMetricsRecorder::ExportToFiles(const FString& CsvPath, FHurlAnimMetricsSummary& InOutSummary) const
{
	if (CsvPath.IsEmpty())
	{
		return false;
	}

	const FString Directory = FPaths::GetPath(CsvPath);
	if (!Directory.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*Directory, true);
	}

	const FString BaseName = FPaths::GetBaseFilename(CsvPath);
	const FString JsonPath = FPaths::Combine(Directory, BaseName + TEXT("_summary.json"));

	InOutSummary.CsvPath = CsvPath;
	InOutSummary.JsonPath = JsonPath;

	const FString CsvText = FormatCsv();
	const FString JsonText = FormatSummaryJson(InOutSummary);

	InOutSummary.bExportedCsv = FFileHelper::SaveStringToFile(
		CsvText, *CsvPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	InOutSummary.bExportedJson = FFileHelper::SaveStringToFile(
		JsonText, *JsonPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);

	return InOutSummary.bExportedCsv && InOutSummary.bExportedJson;
}

// -------------------------------------------------------------------------------------------------------------------
// UHurlAnimMetricsSubsystem
// -------------------------------------------------------------------------------------------------------------------

bool UHurlAnimMetricsSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld();
}

void UHurlAnimMetricsSubsystem::Deinitialize()
{
	bSessionActive = false;
	bLiveInitialized = false;
	TrackedActor.Reset();
	LastSampledPawn.Reset();
	CalibratedMesh.Reset();
	Recorder.Reset(TEXT("session"), false);
	Super::Deinitialize();
}

bool UHurlAnimMetricsSubsystem::IsMetricsOverlayEnabled() const
{
	return IsMetricsCVarEnabled();
}

bool UHurlAnimMetricsSubsystem::IsMetricsCVarEnabled()
{
	return CVarHurlAnimMetrics.GetValueOnGameThread() != 0;
}

void UHurlAnimMetricsSubsystem::RecordAnimGameThreadMs(double Ms)
{
	if (Ms > 0.0 && FMath::IsFinite(Ms))
	{
		const int64 Nanos = static_cast<int64>(FMath::RoundToDouble(Ms * 1000000.0));
		if (Nanos > 0)
		{
			GPendingAnimGameThreadNs.fetch_add(Nanos, std::memory_order_relaxed);
		}
	}
}

void UHurlAnimMetricsSubsystem::RecordAnimEvalMs(double Ms)
{
	if (Ms > 0.0 && FMath::IsFinite(Ms))
	{
		const int64 Nanos = static_cast<int64>(FMath::RoundToDouble(Ms * 1000000.0));
		if (Nanos > 0)
		{
			GPendingAnimEvalNs.fetch_add(Nanos, std::memory_order_relaxed);
		}
	}
}

void UHurlAnimMetricsSubsystem::ResetPendingAnimTimings()
{
	GPendingAnimGameThreadNs.store(0, std::memory_order_release);
	GPendingAnimEvalNs.store(0, std::memory_order_release);
}

void UHurlAnimMetricsSubsystem::ConsumePendingAnimTimings(double& OutGameThreadMs, double& OutEvalMs)
{
	const int64 GtNs = GPendingAnimGameThreadNs.exchange(0, std::memory_order_acq_rel);
	const int64 EvalNs = GPendingAnimEvalNs.exchange(0, std::memory_order_acq_rel);
	OutGameThreadMs = static_cast<double>(GtNs) * 1e-6;
	OutEvalMs = static_cast<double>(EvalNs) * 1e-6;
}

void UHurlAnimMetricsSubsystem::RefreshAnkleCalibration(const AHurlingPlayer* Pawn)
{
	if (!Pawn)
	{
		return;
	}
	const USkeletalMeshComponent* Mesh = ResolveMeasuredMesh(Pawn);
	const USkeletalMesh* Asset = Mesh ? Mesh->GetSkeletalMeshAsset() : nullptr;
	if (!Asset)
	{
		return;
	}
	const float ScaleZ = Mesh ? static_cast<float>(Mesh->GetComponentScale().Z) : 1.f;
	if (CalibratedMesh.Get() == Asset && FMath::IsNearlyEqual(CalibratedScaleZ, ScaleZ, 1e-3f))
	{
		return;
	}
	const FReferenceSkeleton& RefSkel = Asset->GetRefSkeleton();
	CalibratedAnkleOffsetLCm = MeasureRefAnkleOffsetCm(RefSkel, TrackedBoneNames[BoneIdxFootL], BoneBallL, ScaleZ);
	CalibratedAnkleOffsetRCm = MeasureRefAnkleOffsetCm(RefSkel, TrackedBoneNames[BoneIdxFootR], BoneBallR, ScaleZ);
	CalibratedMesh = Asset;
	CalibratedScaleZ = ScaleZ;
}

void UHurlAnimMetricsSubsystem::RecordPoseSearchResult(
	const FString& DatabaseName, const FString& AnimName, float SearchCost, bool bPivotWindowActive)
{
	FScopeLock Lock(&PoseSearchMutex);
	PendingPoseSearch.DatabaseName = DatabaseName;
	PendingPoseSearch.AnimName = AnimName;
	PendingPoseSearch.SearchCost = SearchCost;
	PendingPoseSearch.bPivotWindowActive = bPivotWindowActive;
	PendingPoseSearch.bValid = true;
}

bool UHurlAnimMetricsSubsystem::IsTrackedSubject(const APawn* Pawn) const
{
	if (!Pawn)
	{
		return false;
	}
	if (TrackedActor.IsValid())
	{
		return TrackedActor.Get() == Pawn;
	}
	return Pawn->IsPlayerControlled();
}

void UHurlAnimMetricsSubsystem::BeginSession(const FString& SessionTag, AHurlingPlayer* TrackedPawn)
{
	ResetPendingAnimTimings();
	{
		FScopeLock Lock(&PoseSearchMutex);
		PendingPoseSearch = FPendingPoseSearchResult();
	}
	TrackedActor = TrackedPawn;
	LastSampledPawn = TrackedPawn;
	CalibratedMesh.Reset();
	CalibratedAnkleOffsetLCm = 0.f;
	CalibratedAnkleOffsetRCm = 0.f;
	CalibratedScaleZ = 0.f;
	RefreshAnkleCalibration(TrackedPawn);

	const FVector StartLoc = TrackedPawn ? TrackedPawn->GetActorLocation() : FVector::ZeroVector;
	const float StartYaw = TrackedPawn ? static_cast<float>(TrackedPawn->GetActorRotation().Yaw) : 0.f;
	Recorder.Reset(SessionTag.IsEmpty() ? TEXT("session") : SessionTag, /*bInRecordAllFrames=*/true, StartLoc, StartYaw);
	bSessionActive = true;
	bLiveInitialized = false;

	UE_LOG(LogHurlingGame, Display, TEXT("HurlAnimMetrics: BeginSession [%s] start=(%.1f,%.1f,%.1f) yaw=%.1f ankleOffset=(L:%.2f, R:%.2f)cm"),
		*Recorder.GetSessionTag(), StartLoc.X, StartLoc.Y, StartLoc.Z, StartYaw, CalibratedAnkleOffsetLCm, CalibratedAnkleOffsetRCm);
}

void UHurlAnimMetricsSubsystem::NotifyTeleport()
{
	Recorder.NotifyTeleport();
}

void UHurlAnimMetricsSubsystem::SampleFrame(AHurlingPlayer* TrackedPawn, const FVector& DesiredStickWorldDir,
	float MatchCost, int32 ActiveHurlers, float DeltaSeconds)
{
	const bool bOverlayOn = IsMetricsOverlayEnabled();
	if (!bSessionActive && !bOverlayOn)
	{
		// Drain pending anim timings so enabling the overlay later starts cleanly without accumulated lag.
		double UnusedGt = 0.0;
		double UnusedEval = 0.0;
		ConsumePendingAnimTimings(UnusedGt, UnusedEval);
		return;
	}

	AHurlingPlayer* Subject = TrackedPawn ? TrackedPawn : TrackedActor.Get();
	if (!Subject)
	{
		double UnusedGt = 0.0;
		double UnusedEval = 0.0;
		ConsumePendingAnimTimings(UnusedGt, UnusedEval);
		return;
	}

	if (!bSessionActive && !bLiveInitialized)
	{
		ResetPendingAnimTimings();
		Recorder.Reset(TEXT("live"), /*bInRecordAllFrames=*/false);
		bLiveInitialized = true;
		LastSampledPawn = Subject;
	}

	bool bSwitchedPawn = false;
	if (LastSampledPawn.Get() != Subject)
	{
		bSwitchedPawn = LastSampledPawn.IsValid();
		LastSampledPawn = Subject;
		CalibratedMesh.Reset();
	}
	RefreshAnkleCalibration(Subject);

	// Consume worker-thread Pose Search telemetry (or pull live from ABP_Hurler_MM on throttled frames).
	FPendingPoseSearchResult ConsumedPS;
	{
		FScopeLock Lock(&PoseSearchMutex);
		if (PendingPoseSearch.bValid)
		{
			ConsumedPS = PendingPoseSearch;
			PendingPoseSearch.bValid = false;
		}
	}
	if (!ConsumedPS.bValid)
	{
		if (const USkeletalMeshComponent* DriverMesh = Subject->GetMesh())
		{
			if (const UHurlerAnimInstance* HurlAnim = Cast<UHurlerAnimInstance>(DriverMesh->GetAnimInstance()))
			{
				if (HurlAnim->IsNativePoseSearchGraph())
				{
					bool bPivotDBUnused = false;
					if (HurlAnim->GetPoseSearchTelemetry(
						ConsumedPS.DatabaseName, ConsumedPS.AnimName, ConsumedPS.SearchCost,
						ConsumedPS.bPivotWindowActive, bPivotDBUnused))
					{
						ConsumedPS.bValid = true;
					}
				}
			}
		}
	}

	FHurlAnimMetricsSampleInput Input;
	Input.ActorLocation = Subject->GetActorLocation();
	Input.ActorYawDeg = static_cast<float>(Subject->GetActorRotation().Yaw);
	Input.Velocity = Subject->GetVelocity();
	Input.DesiredStickWorldDir = DesiredStickWorldDir;
	Input.AnkleOffsetLCm = CalibratedAnkleOffsetLCm;
	Input.AnkleOffsetRCm = CalibratedAnkleOffsetRCm;
	Input.GroundZ = GroundZ;
	Input.MatchCost = (ConsumedPS.bValid && FMath::IsFinite(ConsumedPS.SearchCost) && ConsumedPS.SearchCost < MAX_flt * 0.5f)
		? ConsumedPS.SearchCost
		: MatchCost;
	Input.ActiveHurlers = ActiveHurlers;
	Input.DeltaSeconds = DeltaSeconds;
	Input.bConsumeStaticAnimTimings = true;
	Input.bForceTeleportReset = bSwitchedPawn;
	if (ConsumedPS.bValid)
	{
		Input.PoseSearchDatabase = ConsumedPS.DatabaseName;
		Input.PoseSearchAnim = ConsumedPS.AnimName;
		Input.bHasPoseSearchResult = true;
		Input.bPivotWindowActive = ConsumedPS.bPivotWindowActive;
	}

	// Measure the ACTUAL rendered MetaHuman feet/pelvis/hands when MetaHumanRig is active, else GetMesh().
	if (const USkeletalMeshComponent* Mesh = ResolveMeasuredMesh(Subject))
	{
		Input.bHasPelvis = SampleBoneWorldLocation(*Mesh, TrackedBoneNames[BoneIdxPelvis], Input.PelvisWorld);
		Input.bHasHandL = SampleBoneWorldLocation(*Mesh, TrackedBoneNames[BoneIdxHandL], Input.HandLWorld);
		Input.bHasHandR = SampleBoneWorldLocation(*Mesh, TrackedBoneNames[BoneIdxHandR], Input.HandRWorld);
		Input.bHasFootL = SampleBoneWorldLocation(*Mesh, TrackedBoneNames[BoneIdxFootL], Input.FootLWorld);
		Input.bHasFootR = SampleBoneWorldLocation(*Mesh, TrackedBoneNames[BoneIdxFootR], Input.FootRWorld);
		Input.bHasBallL = SampleBoneWorldLocation(*Mesh, BoneBallL, Input.BallLWorld);
		Input.bHasBallR = SampleBoneWorldLocation(*Mesh, BoneBallR, Input.BallRWorld);
	}

	Recorder.Sample(Input, bOverlayOn);
}

FString UHurlAnimMetricsSubsystem::ResolveExportCsvPath(const FString& OptionalCsvPath) const
{
	const FString SafeTag = SanitizeFileTag(Recorder.GetSessionTag());
	FString Target = OptionalCsvPath;
	Target.TrimStartAndEndInline();
	Target.TrimQuotesInline();

	if (Target.IsEmpty())
	{
		FString CliOut;
		if (FParse::Value(FCommandLine::Get(), TEXT("HurlMetricsOut="), CliOut))
		{
			CliOut.TrimStartAndEndInline();
			CliOut.TrimQuotesInline();
			Target = CliOut;
		}
	}

	if (Target.IsEmpty())
	{
		FString CliDir;
		FParse::Value(FCommandLine::Get(), TEXT("HurlMetricsDir="), CliDir);
		CliDir.TrimStartAndEndInline();
		CliDir.TrimQuotesInline();

		FString CliPrefix;
		FParse::Value(FCommandLine::Get(), TEXT("HurlMetricsPrefix="), CliPrefix);
		CliPrefix.TrimStartAndEndInline();
		CliPrefix.TrimQuotesInline();

		const FString Dir = CliDir.IsEmpty()
			? FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AnimMetrics")) : CliDir;
		const FString FileStem = CliPrefix.IsEmpty() ? SafeTag : SanitizeFileTag(CliPrefix);
		return FPaths::Combine(Dir, FileStem + TEXT(".csv"));
	}

	if (!Target.EndsWith(TEXT(".csv"), ESearchCase::IgnoreCase))
	{
		const FString Ext = FPaths::GetExtension(Target);
		if (Ext.IsEmpty() || Target.EndsWith(TEXT("/")) || Target.EndsWith(TEXT("\\")))
		{
			Target = FPaths::Combine(Target, SafeTag + TEXT(".csv"));
		}
		else
		{
			Target += TEXT(".csv");
		}
	}

	if (FPaths::IsRelative(Target))
	{
		Target = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Target);
	}
	return Target;
}

FHurlAnimMetricsSummary UHurlAnimMetricsSubsystem::FinishAndExport(const FString& OptionalCsvPath)
{
	FHurlAnimMetricsSummary Summary = Recorder.BuildSummary();
	const FString CsvPath = ResolveExportCsvPath(OptionalCsvPath);
	const bool bSaved = Recorder.ExportToFiles(CsvPath, Summary);
	if (!bSaved)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("HurlAnimMetrics: Failed writing export csv=%s json=%s"),
			*Summary.CsvPath, *Summary.JsonPath);
	}

	UE_LOG(LogHurlingGame, Display, TEXT("%s"), *Recorder.FormatSummaryLogLine(Summary));

	LastSummary = Summary;
	bSessionActive = false;
	return Summary;
}

FHurlAnimMetricsSummary UHurlAnimMetricsSubsystem::GetCurrentSummary() const
{
	if (Recorder.HasFrames())
	{
		return Recorder.BuildSummary();
	}
	return LastSummary;
}

void UHurlAnimMetricsSubsystem::DrawOverlay(UCanvas* Canvas, UFont* Font, float Scale) const
{
	if (!IsMetricsOverlayEnabled() || !Canvas)
	{
		return;
	}

	UFont* ActiveFont = Font ? Font : (GEngine ? GEngine->GetMediumFont() : nullptr);
	if (!ActiveFont)
	{
		return;
	}

	const float S = FMath::Clamp(Scale > 0.f ? Scale : (Canvas->ClipX / 1600.f), 0.65f, 2.2f);
	const float Margin = 24.f * S;
	const float CardW = 392.f * S;
	const float CardH = 178.f * S;
	const float CardX = Canvas->ClipX - Margin - CardW;
	const float CardY = Margin + 32.f * S;

	const FHurlAnimMetricsSummary Summary = GetCurrentSummary();
	const FHurlAnimMetricsFrame& Last = Recorder.GetLastFrame();

	const FLinearColor DarkGlass(0.03f, 0.045f, 0.055f, 0.86f);
	const FLinearColor ShadowCol(0.0f, 0.0f, 0.0f, 0.45f);
	const FLinearColor White(0.95f, 0.97f, 0.96f, 1.0f);
	const FLinearColor Quiet(0.72f, 0.78f, 0.78f, 1.0f);
	const FLinearColor Mint(0.28f, 0.88f, 0.56f, 1.0f);
	const FLinearColor Gold(0.96f, 0.76f, 0.24f, 1.0f);
	const FLinearColor Alert(0.92f, 0.34f, 0.26f, 1.0f);

	const auto DrawBox = [Canvas](float X, float Y, float W, float H, const FLinearColor& Col)
	{
		FCanvasTileItem Tile(FVector2D(X, Y), FVector2D(W, H), Col);
		Tile.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Tile);
	};

	const auto DrawText = [Canvas, ActiveFont, S](const FString& Text, const FLinearColor& Col, float X, float Y, int32 Pt, bool bBold)
	{
		const int32 ScaledPt = FMath::Clamp(FMath::RoundToInt(static_cast<float>(Pt) * S), 8, 48);
		FSlateFontInfo FontInfo(ActiveFont, ScaledPt, bBold ? FName(TEXT("Bold")) : FName(TEXT("Regular")));
		FCanvasTextItem Item(FVector2D(X, Y), FText::FromString(Text), FontInfo, Col);
		Item.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.55f), FVector2D(1.f, 1.5f));
		Canvas->DrawItem(Item);
	};

	const FLinearColor SkateCol = (Summary.FootSkateMeanCmS < 4.f && Summary.FootSkateP95CmS < 15.f)
		? Mint : (Summary.FootSkateMeanCmS < 10.f ? Gold : Alert);
	const FLinearColor PopCol = Summary.PosePops == 0 ? Mint : Alert;
	const FLinearColor LatCol = Summary.LatencyEvents == 0
		? Quiet : (Summary.LatencyMeanFrames <= 6.f ? Mint : (Summary.LatencyMeanFrames <= 10.f ? Gold : Alert));
	const FLinearColor AnimCol = Summary.Anim30pEquivMsMean < 2.0f
		? Mint : (Summary.Anim30pEquivMsMean < 4.0f ? Gold : Alert);
	const FLinearColor AccentCol = (Summary.PosePops > 0 || Summary.FootSkateMeanCmS >= 10.f || Summary.Anim30pEquivMsMean >= 4.0f)
		? Alert : ((Summary.FootSkateMeanCmS < 4.f && Summary.FootSkateP95CmS < 15.f && Summary.Anim30pEquivMsMean < 2.0f) ? Mint : Gold);

	DrawBox(CardX + 3.f * S, CardY + 3.f * S, CardW, CardH, ShadowCol);
	DrawBox(CardX, CardY, CardW, CardH, DarkGlass);
	DrawBox(CardX + CardW - 4.f * S, CardY, 4.f * S, CardH, AccentCol);

	const float PadX = CardX + 12.f * S;
	const float RowStep = 24.f * S;
	float Y = CardY + 10.f * S;

	const FString Header = FString::Printf(TEXT("ANIM METRICS  [%s]  #%d%s"),
		Summary.SessionTag.IsEmpty() ? TEXT("live") : *Summary.SessionTag,
		Summary.Frames,
		bSessionActive ? TEXT(" REC") : TEXT(""));
	DrawText(Header, Gold, PadX, Y, 10, true);
	Y += RowStep + 2.f * S;

	const FString SkateLine = FString::Printf(TEXT("SKATE   %.1f / p95 %.1f cm/s  (L:%d R:%d n=%d)"),
		Summary.FootSkateMeanCmS, Summary.FootSkateP95CmS,
		Last.bFootLContact ? 1 : 0, Last.bFootRContact ? 1 : 0, Summary.ContactSamples);
	DrawText(SkateLine, SkateCol, PadX, Y, 10, true);
	Y += RowStep;

	const FString PopBoneText = Summary.MaxBoneDeltaBone.IsNone() ? TEXT("-") : Summary.MaxBoneDeltaBone.ToString();
	const FString PopLine = FString::Printf(TEXT("POPS    %d  (peak %.1f cm %s)"),
		Summary.PosePops, Summary.MaxBoneDeltaCm, *PopBoneText);
	DrawText(PopLine, PopCol, PadX, Y, 10, true);
	Y += RowStep;

	const FString LatLine = FString::Printf(TEXT("LATENCY %.1f / max %df  (jog90 %.1ff n=%d)"),
		Summary.LatencyMeanFrames, Summary.LatencyMaxFrames, Summary.Jog90LatencyMeanFrames, Summary.LatencyEvents);
	DrawText(LatLine, LatCol, PadX, Y, 10, true);
	Y += RowStep;

	const FString DbLine = FString::Printf(TEXT("DB COST %.2f / p95 %.2f  (now %.2f)"),
		Summary.DbCostMean, Summary.DbCostP95, Last.MatchCost);
	DrawText(DbLine, White, PadX, Y, 10, false);
	Y += RowStep;

	const FString AnimLine = FString::Printf(TEXT("ANIM MS %.2f / p95 %.2f  (30p %.2f n=%.0f)"),
		Summary.AnimMsMean, Summary.AnimMsP95, Summary.Anim30pEquivMsMean, Summary.ActiveHurlersMean);
	DrawText(AnimLine, AnimCol, PadX, Y, 10, true);
}

// -------------------------------------------------------------------------------------------------------------------
// Unit Test: Hurling.Anim.MetricsCore
// -------------------------------------------------------------------------------------------------------------------

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlAnimMetricsCoreTest, "Hurling.Anim.MetricsCore",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlAnimMetricsCoreTest::RunTest(const FString&)
{
	constexpr float Dt = 1.f / 60.f;

	// ---- 1. Foot skate mean & p95 + sole calibration (ball_l/ball_r + ankle offset) + vertical speed gate ----
	{
		FHurlAnimMetricsRecorder Rec;
		Rec.Reset(TEXT("unit_skate"), true);

		FHurlAnimMetricsSampleInput Base;
		Base.bHasPelvis = true;
		Base.bHasHandL = true;
		Base.bHasHandR = true;
		Base.bHasFootL = true;
		Base.bHasFootR = true;
		Base.bHasBallL = true;
		Base.bHasBallR = true;
		Base.AnkleOffsetLCm = 8.0f;
		Base.AnkleOffsetRCm = 8.0f;
		Base.GroundZ = 0.f;
		Base.DeltaSeconds = Dt;
		Base.bConsumeStaticAnimTimings = false;

		// Frame 0: establish initial pose; left foot planted flat (ball=1.5, foot=9.5), right foot in air (ball=18, foot=26).
		Base.FootLWorld = FVector(0.0, 0.0, 9.5);
		Base.BallLWorld = FVector(12.0, 0.0, 1.5);
		Base.FootRWorld = FVector(0.0, 20.0, 26.0);
		Base.BallRWorld = FVector(12.0, 20.0, 18.0);
		Rec.Sample(Base);

		// Frames 1..20: Left foot slides horizontally at 1, 2, ..., 20 cm/s while planted.
		// On even frames, lift ball_l to 6.5 cm (heel strike!) so SoleZ = Min(6.5, 9.5 - 8.0) = 1.5 cm < 4.0 cm still counts!
		// Right foot stays in swing (18 cm high) and moves fast horizontally (must NOT be counted!).
		double FootLX = 0.0;
		for (int32 Step = 1; Step <= 20; ++Step)
		{
			FootLX += static_cast<double>(Step) * static_cast<double>(Dt);
			Base.FootLWorld = FVector(FootLX, 0.0, 9.5);
			Base.BallLWorld = FVector(FootLX + 12.0, 0.0, (Step % 2 == 0) ? 6.5 : 1.5);
			Base.FootRWorld = FVector(FootLX * 10.0, 20.0, 26.0);
			Base.BallRWorld = FVector(FootLX * 10.0 + 12.0, 20.0, 18.0);
			const FHurlAnimMetricsFrame& F = Rec.Sample(Base);
			TestTrue(TEXT("Planted left foot is in contact"), F.bFootLContact);
			TestFalse(TEXT("Airborne right foot is not in contact"), F.bFootRContact);
		}

		// Frame 21: Left foot drops rapidly vertically (-30 cm/s, exceeding 10 cm/s gate) -> must NOT count as contact!
		FootLX += 50.0 * static_cast<double>(Dt);
		Base.FootLWorld = FVector(FootLX, 0.0, 9.5 - 30.0 * static_cast<double>(Dt));
		Base.BallLWorld = FVector(FootLX + 12.0, 0.0, 1.0);
		const FHurlAnimMetricsFrame& DropFrame = Rec.Sample(Base);
		TestFalse(TEXT("Fast vertical foot motion fails contact gate"), DropFrame.bFootLContact);

		const FHurlAnimMetricsSummary Sum = Rec.BuildSummary();
		TestEqual(TEXT("Exact contact sample count"), Sum.ContactSamples, 20);
		TestNearlyEqual(TEXT("Foot skate mean matches 1..20 average (10.5)"), Sum.FootSkateMeanCmS, 10.5f, 0.05f);
		TestNearlyEqual(TEXT("Foot skate p95 matches linear-interpolated 19.05"), Sum.FootSkateP95CmS, 19.05f, 0.05f);
	}

	// ---- 2. Pose pops (> 8 cm excess move beyond root displacement, ignoring frame 0 and teleports) ----
	{
		FHurlAnimMetricsRecorder Rec;
		Rec.Reset(TEXT("unit_pops"), true);

		FHurlAnimMetricsSampleInput In;
		In.bHasPelvis = In.bHasHandL = In.bHasHandR = In.bHasFootL = In.bHasFootR = true;
		In.DeltaSeconds = Dt;
		In.bConsumeStaticAnimTimings = false;

		auto SetPose = [&](const FVector& Root, const FVector& HandROffset)
		{
			In.ActorLocation = Root;
			In.PelvisWorld = Root + FVector(0.0, 0.0, 95.0);
			In.HandLWorld = Root + FVector(15.0, -25.0, 110.0);
			In.HandRWorld = Root + FVector(15.0, 25.0, 110.0) + HandROffset;
			In.FootLWorld = Root + FVector(0.0, -10.0, 9.0);
			In.FootRWorld = Root + FVector(0.0, 10.0, 9.0);
		};

		// Frame 0: initial position far from origin (must NOT count as pop).
		SetPose(FVector(1000.0, 200.0, 0.0), FVector::ZeroVector);
		Rec.Sample(In);

		// Frame 1: fast sprint root move (+12 cm) + normal 3 cm hand swing -> excess = 3 cm <= 8 cm (no pop).
		SetPose(FVector(1012.0, 200.0, 0.0), FVector(3.0, 0.0, 0.0));
		const FHurlAnimMetricsFrame& SmoothFrame = Rec.Sample(In);
		TestFalse(TEXT("3 cm bone move beyond root delta is not a pose pop"), SmoothFrame.bPosePop);
		TestNearlyEqual(TEXT("Smooth excess delta is 3 cm"), SmoothFrame.MaxBoneDeltaCm, 3.0f, 0.05f);

		// Frame 2: root moves +10 cm while hand_r jumps an extra +11.5 cm relative to root -> POSE POP!
		SetPose(FVector(1022.0, 200.0, 0.0), FVector(14.5, 0.0, 0.0));
		const FHurlAnimMetricsFrame& PopFrame = Rec.Sample(In);
		TestTrue(TEXT("11.5 cm bone jump beyond root delta is a pose pop"), PopFrame.bPosePop);
		TestNearlyEqual(TEXT("Pop delta is 11.5 cm"), PopFrame.MaxBoneDeltaCm, 11.5f, 0.05f);
		TestEqual(TEXT("Offending bone is hand_r"), PopFrame.OffendingBone, FName(TEXT("hand_r")));

		// Frame 3: teleport reset (+500 cm root jump + arbitrary pose reset) -> ignored!
		SetPose(FVector(1522.0, 200.0, 0.0), FVector::ZeroVector);
		const FHurlAnimMetricsFrame& TeleportFrame = Rec.Sample(In);
		TestFalse(TEXT("Teleport frame is ignored for pose pop"), TeleportFrame.bPosePop);

		const FHurlAnimMetricsSummary Sum = Rec.BuildSummary();
		TestEqual(TEXT("Exactly 1 pose pop recorded"), Sum.PosePops, 1);
		TestNearlyEqual(TEXT("Summary max bone delta records 11.5 cm"), Sum.MaxBoneDeltaCm, 11.5f, 0.05f);
		TestEqual(TEXT("Summary offending bone is hand_r"), Sum.MaxBoneDeltaBone, FName(TEXT("hand_r")));
	}

	// ---- 3. Input-to-motion latency (>45 deg stick cut to 50% velocity turn, jog90, fresh flick) ----
	{
		FHurlAnimMetricsRecorder Rec;
		Rec.Reset(TEXT("unit_latency"), true);

		auto MakeDir = [](double Deg) { return FVector(FMath::Cos(FMath::DegreesToRadians(Deg)), FMath::Sin(FMath::DegreesToRadians(Deg)), 0.0); };
		auto Step = [&](const FVector& StickDir, double VelAngleDeg, double SpeedCmS)
		{
			FHurlAnimMetricsSampleInput In;
			In.DesiredStickWorldDir = StickDir;
			In.Velocity = MakeDir(VelAngleDeg) * SpeedCmS;
			In.DeltaSeconds = Dt;
			In.bConsumeStaticAnimTimings = false;
			Rec.Sample(In);
		};

		// Steady jog East (0 deg) at 350 cm/s.
		Step(MakeDir(0.0), 0.0, 350.0);
		Step(MakeDir(0.0), 0.0, 350.0);

		// Cut 1: 90 deg North cut at 350 cm/s (qualifies for Jog90!). Reaches >=45 deg on 4th frame after cut.
		Step(MakeDir(90.0), 0.0, 350.0);  // StartFrame = 2
		Step(MakeDir(90.0), 15.0, 340.0); // +1
		Step(MakeDir(90.0), 30.0, 330.0); // +2
		Step(MakeDir(90.0), 42.0, 330.0); // +3 (42 < 45)
		Step(MakeDir(90.0), 48.0, 340.0); // +4 (48 >= 45 -> DONE in 4 frames!)
		Step(MakeDir(90.0), 90.0, 350.0);

		// Cut 2: Fresh flick from deadzone while moving North (90 deg) at 300 cm/s -> flick East (0 deg).
		Step(FVector::ZeroVector, 90.0, 300.0); // deadzone
		Step(MakeDir(0.0), 90.0, 300.0);        // fresh flick StartFrame
		Step(MakeDir(0.0), 65.0, 290.0);        // +1 (25 deg turned)
		Step(MakeDir(0.0), 44.0, 290.0);        // +2 (46 deg turned >= 45 -> DONE in 2 frames!)
		Step(MakeDir(0.0), 0.0, 750.0);         // accelerate to sprint 750 cm/s

		// Cut 3: Sprint 60 deg cut at 750 cm/s (outside Jog90 speed & angle) -> completes in 6 frames.
		Step(MakeDir(60.0), 0.0, 750.0);  // StartFrame
		Step(MakeDir(60.0), 5.0, 740.0);  // +1
		Step(MakeDir(60.0), 10.0, 730.0); // +2
		Step(MakeDir(60.0), 15.0, 720.0); // +3
		Step(MakeDir(60.0), 20.0, 710.0); // +4
		Step(MakeDir(60.0), 25.0, 710.0); // +5 (25 < 30)
		Step(MakeDir(60.0), 32.0, 710.0); // +6 (32 >= 30 -> DONE in 6 frames!)

		const FHurlAnimMetricsSummary Sum = Rec.BuildSummary();
		TestEqual(TEXT("Three cut events recorded"), Sum.LatencyEvents, 3);
		TestNearlyEqual(TEXT("Mean latency is (4+2+6)/3 = 4.0 frames"), Sum.LatencyMeanFrames, 4.0f, 0.01f);
		TestEqual(TEXT("Max latency is 6 frames"), Sum.LatencyMaxFrames, 6);
		TestEqual(TEXT("Two jog90 events recorded"), Sum.Jog90LatencyEvents, 2);
		TestNearlyEqual(TEXT("Jog90 mean latency is (4+2)/2 = 3.0 frames"), Sum.Jog90LatencyMeanFrames, 3.0f, 0.01f);

		// Verify 60-frame timeout when velocity never turns toward stick.
		FHurlAnimMetricsRecorder TimeoutRec;
		TimeoutRec.Reset(TEXT("unit_latency_timeout"), true);
		auto StepTimeout = [&](const FVector& StickDir, double VelAngleDeg, double SpeedCmS)
		{
			FHurlAnimMetricsSampleInput In;
			In.DesiredStickWorldDir = StickDir;
			In.Velocity = MakeDir(VelAngleDeg) * SpeedCmS;
			In.DeltaSeconds = Dt;
			In.bConsumeStaticAnimTimings = false;
			TimeoutRec.Sample(In);
		};
		StepTimeout(MakeDir(0.0), 0.0, 350.0);
		StepTimeout(MakeDir(90.0), 0.0, 350.0); // StartFrame = 1
		for (int32 F = 0; F < 60; ++F)
		{
			StepTimeout(MakeDir(90.0), 0.0, 350.0);
		}
		const FHurlAnimMetricsSummary TimeoutSum = TimeoutRec.BuildSummary();
		TestEqual(TEXT("Timed-out cut records 1 event"), TimeoutSum.LatencyEvents, 1);
		TestEqual(TEXT("Timed-out cut caps at 60 frames"), TimeoutSum.LatencyMaxFrames, 60);
	}

	// ---- 4. Atomic anim timings, DB cost, and CSV + JSON summary export ----
	{
		UHurlAnimMetricsSubsystem::ResetPendingAnimTimings();
		FHurlAnimMetricsRecorder Rec;
		Rec.Reset(TEXT("unit_export"), true);

		for (int32 Idx = 0; Idx < 4; ++Idx)
		{
			UHurlAnimMetricsSubsystem::RecordAnimGameThreadMs(0.40);
			UHurlAnimMetricsSubsystem::RecordAnimEvalMs(0.25);
			UHurlAnimMetricsSubsystem::RecordAnimEvalMs(0.35);

			FHurlAnimMetricsSampleInput In;
			In.ActorLocation = FVector(100.0 + Idx * 5.0, -50.0, 0.0);
			In.ActorYawDeg = 45.f;
			In.Velocity = FVector(300.0, 0.0, 0.0);
			In.MatchCost = 0.5f * static_cast<float>(Idx + 1); // 0.5, 1.0, 1.5, 2.0
			In.ActiveHurlers = 15;
			In.DeltaSeconds = Dt;
			In.bConsumeStaticAnimTimings = true;
			Rec.Sample(In);
		}

		FHurlAnimMetricsSummary Sum = Rec.BuildSummary();
		TestNearlyEqual(TEXT("Anim total ms mean is 1.0 ms"), Sum.AnimMsMean, 1.0f, 0.01f);
		TestNearlyEqual(TEXT("Anim 30-player equiv mean is 2.0 ms"), Sum.Anim30pEquivMsMean, 2.0f, 0.01f);
		TestNearlyEqual(TEXT("Active hurlers mean is 15.0"), Sum.ActiveHurlersMean, 15.0f, 0.01f);
		TestNearlyEqual(TEXT("DB cost mean is 1.25"), Sum.DbCostMean, 1.25f, 0.01f);
		TestNearlyEqual(TEXT("DB cost p95 is 1.925"), Sum.DbCostP95, 1.925f, 0.01f);

		const FString TestCsvPath = FPaths::Combine(
			FPaths::ProjectSavedDir(), TEXT("AnimMetrics"), TEXT("_UnitTest_MetricsCore.csv"));
		const bool bExported = Rec.ExportToFiles(TestCsvPath, Sum);
		TestTrue(TEXT("CSV and JSON summary exported cleanly"), bExported);
		TestTrue(TEXT("CSV file exists on disk"), IFileManager::Get().FileExists(*Sum.CsvPath));
		TestTrue(TEXT("Summary JSON file exists on disk"), IFileManager::Get().FileExists(*Sum.JsonPath));

		FString CsvContent;
		TestTrue(TEXT("CSV reads back cleanly"), FFileHelper::LoadFileToString(CsvContent, *Sum.CsvPath));
		TArray<FString> CsvLines;
		CsvContent.ParseIntoArrayLines(CsvLines, true);
		TestEqual(TEXT("CSV has header + 4 frame rows"), CsvLines.Num(), 5);
		if (!CsvLines.IsEmpty())
		{
			TestEqual(TEXT("CSV header matches Phase 3 Pose Search schema"), CsvLines[0],
				FString(TEXT("frame,time_s,pos_x,pos_y,pos_z,yaw_deg,speed_cm_s,foot_l_z,foot_r_z,foot_l_contact,foot_r_contact,foot_l_skate_cm_s,foot_r_skate_cm_s,max_bone_delta_cm,pose_pop,match_cost,anim_total_ms,active_hurlers,pose_search_db,pose_search_anim,pivot_window,pivot_db_hit")));
		}

		FString JsonContent;
		TestTrue(TEXT("JSON reads back cleanly"), FFileHelper::LoadFileToString(JsonContent, *Sum.JsonPath));
		TSharedPtr<FJsonObject> Root;
		const bool bParsed = FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonContent), Root) && Root.IsValid();
		TestTrue(TEXT("Summary JSON deserializes cleanly"), bParsed);
		if (bParsed)
		{
			static const TCHAR* const RequiredFields[] = {
				TEXT("session_tag"), TEXT("frames"), TEXT("end_location"), TEXT("end_yaw_deg"),
				TEXT("foot_skate_mean_cm_s"), TEXT("foot_skate_p95_cm_s"), TEXT("contact_samples"),
				TEXT("pose_pops"), TEXT("max_bone_delta_cm"), TEXT("latency_events"),
				TEXT("latency_mean_frames"), TEXT("latency_max_frames"), TEXT("jog90_latency_mean_frames"),
				TEXT("db_cost_mean"), TEXT("db_cost_p95"), TEXT("anim_ms_mean"), TEXT("anim_ms_p95"),
				TEXT("anim_30p_equiv_ms_mean"), TEXT("active_hurlers_mean"),
				TEXT("pivot_flick_events"), TEXT("pivot_db_hit_events"), TEXT("pivot_hit_pct"),
				TEXT("last_pose_search_db")
			};
			for (const TCHAR* Field : RequiredFields)
			{
				TestTrue(FString::Printf(TEXT("Summary JSON contains required field '%s'"), Field),
					Root->HasField(Field));
			}
			TestEqual(TEXT("JSON session_tag matches"), Root->GetStringField(TEXT("session_tag")), FString(TEXT("unit_export")));
			TestEqual(TEXT("JSON frames matches"), static_cast<int32>(Root->GetNumberField(TEXT("frames"))), 4);
			TestNearlyEqual(TEXT("JSON anim_30p_equiv_ms_mean matches"),
				static_cast<float>(Root->GetNumberField(TEXT("anim_30p_equiv_ms_mean"))), 2.0f, 0.01f);
		}

		IFileManager::Get().Delete(*Sum.CsvPath, false, true, true);
		IFileManager::Get().Delete(*Sum.JsonPath, false, true, true);
	}

	// ---- 5. Phase 3 Pose Search pivot DB hit tracking ----
	{
		FHurlAnimMetricsRecorder Rec;
		Rec.Reset(TEXT("unit_pivots"), true);

		auto SamplePS = [&](const TCHAR* DbName, const TCHAR* AnimName, float Cost, bool bPivotWin)
		{
			FHurlAnimMetricsSampleInput In;
			In.DeltaSeconds = Dt;
			In.bConsumeStaticAnimTimings = false;
			In.MatchCost = Cost;
			In.PoseSearchDatabase = DbName;
			In.PoseSearchAnim = AnimName;
			In.bHasPoseSearchResult = true;
			In.bPivotWindowActive = bPivotWin;
			Rec.Sample(In);
		};

		// Steady run -> flick 1 (hits PSD_Pivots on frame 2 of window) -> run -> flick 2 (misses) -> flick 3 (hits)
		SamplePS(TEXT("PSD_Loops"), TEXT("A_Run_Fwd"), 0.2f, false);
		SamplePS(TEXT("PSD_Loops"), TEXT("A_Run_Fwd"), 0.3f, true);
		SamplePS(TEXT("PSD_Pivots"), TEXT("A_Pivot_90_L"), 0.15f, true);
		SamplePS(TEXT("PSD_Pivots"), TEXT("A_Pivot_90_L"), 0.14f, true);
		SamplePS(TEXT("PSD_Loops"), TEXT("A_Run_Fwd"), 0.2f, false);
		SamplePS(TEXT("PSD_Loops"), TEXT("A_Run_Fwd"), 0.4f, true);
		SamplePS(TEXT("PSD_Loops"), TEXT("A_Run_Fwd"), 0.4f, false);
		SamplePS(TEXT("PSD_Pivots"), TEXT("A_Pivot_180"), 0.18f, true);
		SamplePS(TEXT("PSD_Loops"), TEXT("A_Run_Fwd"), 0.2f, false);

		const FHurlAnimMetricsSummary Sum = Rec.BuildSummary();
		TestEqual(TEXT("Three distinct pivot flick windows counted"), Sum.PivotFlickEvents, 3);
		TestEqual(TEXT("Two pivot DB hit windows counted"), Sum.PivotDBHitEvents, 2);
		TestNearlyEqual(TEXT("Pivot hit percentage is 66.67%"), Sum.PivotHitPct, 66.6667f, 0.05f);
	}

	return true;
}

#endif
