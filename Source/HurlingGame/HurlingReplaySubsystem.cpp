#include "HurlingReplaySubsystem.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HurlCameraTuning.h"
#include "HurlingCameraOptics.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingSidelineCast.h"
#include "MatchCameraDirector.h"
#include "Misc/App.h"

namespace
{
	TOptional<EHurlReplayCamAngle> GReplayCamOverride;

	FAutoConsoleCommandWithWorldAndArgs GTackleReplayConsoleCmd(
		TEXT("hurl.Replay.TackleSlowMo"),
		TEXT("Slow-motion replays of whistled tackles: on | off | 1 | 0 (no argument prints the setting)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UHurlingReplaySubsystem* Sub = World ? World->GetSubsystem<UHurlingReplaySubsystem>() : nullptr;
			if (!Sub)
			{
				return;
			}
			if (!Args.IsEmpty())
			{
				const FString Token = Args[0].TrimStartAndEnd();
				if (Token.Equals(TEXT("on"), ESearchCase::IgnoreCase) || Token == TEXT("1"))
				{
					Sub->SetTackleReplaysEnabled(true);
				}
				else if (Token.Equals(TEXT("off"), ESearchCase::IgnoreCase) || Token == TEXT("0"))
				{
					Sub->SetTackleReplaysEnabled(false);
				}
				else
				{
					UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Replay.TackleSlowMo: unknown value '%s'. Use on | off | 1 | 0."), *Token);
					return;
				}
			}
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.TackleSlowMo = %s"), Sub->AreTackleReplaysEnabled() ? TEXT("on") : TEXT("off"));
		}));

	FAutoConsoleCommand GReplayCamConsoleCmd(
		TEXT("hurl.Replay.Camera"),
		TEXT("Select replay camera angle: broadcast | low | behindgoal | auto"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (Args.IsEmpty())
			{
				const FString Current = GReplayCamOverride.IsSet()
					? FString(UHurlingReplaySubsystem::GetReplayCameraAngleName(*GReplayCamOverride))
					: TEXT("Auto (cycles Broadcast / LowTracking / BehindGoal)");
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.Camera = %s"), *Current);
				return;
			}

			const FString& Token = Args[0];
			if (Token.Equals(TEXT("auto"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("cycle"), ESearchCase::IgnoreCase))
			{
				GReplayCamOverride.Reset();
				if (GEngine)
				{
					for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
					{
						if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
						{
							if (UHurlingReplaySubsystem* Sub = W->GetSubsystem<UHurlingReplaySubsystem>())
							{
								Sub->ClearReplayCameraOverride();
							}
						}
					}
				}
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.Camera -> Auto cycling across all 3 angles."));
				return;
			}

			EHurlReplayCamAngle Parsed = EHurlReplayCamAngle::LowTracking;
			if (!UHurlingReplaySubsystem::ParseReplayCameraAngle(Token, Parsed))
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Replay.Camera: unknown angle '%s'. Use broadcast | low | behindgoal | auto."), *Token);
				return;
			}

			GReplayCamOverride = Parsed;
			if (GEngine)
			{
				for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
				{
					if (UWorld* W = Ctx.World(); W && W->IsGameWorld())
					{
						if (UHurlingReplaySubsystem* Sub = W->GetSubsystem<UHurlingReplaySubsystem>())
						{
							Sub->SetReplayCameraAngle(Parsed, true);
						}
					}
				}
			}
			UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.Camera -> %s"), UHurlingReplaySubsystem::GetReplayCameraAngleName(Parsed));
		}));

	float LerpCyclicPhase(float A, float B, float Alpha)
	{
		float Delta = B - A;
		if (Delta < -0.5f)
		{
			Delta += 1.f;
		}
		else if (Delta > 0.5f)
		{
			Delta -= 1.f;
		}
		float Result = FMath::Fmod(A + Delta * Alpha, 1.f);
		return Result < 0.f ? Result + 1.f : Result;
	}

	FHurlerPoseInput BlendPoseInput(const FHurlerPoseInput& A, const FHurlerPoseInput& B, float Alpha)
	{
		FHurlerPoseInput Out;
		Out.Speed = FMath::Lerp(A.Speed, B.Speed, Alpha);
		Out.MoveLocal = FMath::Lerp(A.MoveLocal, B.MoveLocal, Alpha);
		Out.GaitPhase = LerpCyclicPhase(A.GaitPhase, B.GaitPhase, Alpha);
		Out.GuardPhase = LerpCyclicPhase(A.GuardPhase, B.GuardPhase, Alpha);
		Out.IdlePhase = LerpCyclicPhase(A.IdlePhase, B.IdlePhase, Alpha);
		Out.CarryAlpha = FMath::Lerp(A.CarryAlpha, B.CarryAlpha, Alpha);
		Out.GuardAlpha = FMath::Lerp(A.GuardAlpha, B.GuardAlpha, Alpha);
		Out.bKeeper = Alpha < 0.5f ? A.bKeeper : B.bKeeper;
		if (A.Action == B.Action)
		{
			Out.Action = A.Action;
			Out.ActionTime = FMath::Lerp(A.ActionTime, B.ActionTime, Alpha);
		}
		else
		{
			const FHurlerPoseInput& Pick = Alpha < 0.5f ? A : B;
			Out.Action = Pick.Action;
			Out.ActionTime = Pick.ActionTime;
		}
		Out.ActionWeight = FMath::Lerp(A.ActionWeight, B.ActionWeight, Alpha);
		Out.ActionLower = FMath::Lerp(A.ActionLower, B.ActionLower, Alpha);
		Out.StrikeForwardCorrection = FMath::Lerp(A.StrikeForwardCorrection, B.StrikeForwardCorrection, Alpha);
		Out.LookLocal = FMath::Lerp(A.LookLocal, B.LookLocal, Alpha);
		Out.LookWeight = FMath::Lerp(A.LookWeight, B.LookWeight, Alpha);
		Out.LeanForward = FMath::Lerp(A.LeanForward, B.LeanForward, Alpha);
		Out.LeanRight = FMath::Lerp(A.LeanRight, B.LeanRight, Alpha);
		return Out;
	}

	FTransform BlendTransform(const FTransform& A, const FTransform& B, float Alpha)
	{
		FTransform Out;
		Out.SetLocation(FMath::Lerp(A.GetLocation(), B.GetLocation(), static_cast<double>(Alpha)));
		Out.SetRotation(FQuat::Slerp(A.GetRotation(), B.GetRotation(), static_cast<double>(Alpha)).GetNormalized());
		Out.SetScale3D(FMath::Lerp(A.GetScale3D(), B.GetScale3D(), static_cast<double>(Alpha)));
		return Out;
	}

	const FReplayPlayerSnapshot* FindMatchingSnapshot(const TArray<FReplayPlayerSnapshot>& Snapshots,
		int32 HintIndex, const AHurlingPlayer* Target)
	{
		if (Snapshots.IsValidIndex(HintIndex) && Snapshots[HintIndex].Player.Get() == Target)
		{
			return &Snapshots[HintIndex];
		}
		for (const FReplayPlayerSnapshot& Entry : Snapshots)
		{
			if (Entry.Player.Get() == Target)
			{
				return &Entry;
			}
		}
		return nullptr;
	}

	FReplayOfficialsSnapshot BlendOfficialsSnapshot(const FReplayOfficialsSnapshot& A, const FReplayOfficialsSnapshot& B, float Alpha)
	{
		FReplayOfficialsSnapshot Out;
		Out.bHasReferee = A.bHasReferee || B.bHasReferee;
		Out.RefereeTransform = (A.bHasReferee && B.bHasReferee)
			? BlendTransform(A.RefereeTransform, B.RefereeTransform, Alpha)
			: (A.bHasReferee ? A.RefereeTransform : B.RefereeTransform);

		const int32 Count = FMath::Max(A.Umpires.Num(), B.Umpires.Num());
		Out.Umpires.Reserve(Count);
		for (int32 I = 0; I < Count; ++I)
		{
			if (A.Umpires.IsValidIndex(I) && B.Umpires.IsValidIndex(I))
			{
				FReplayOfficialUmpirePose& Pose = Out.Umpires.AddDefaulted_GetRef();
				Pose.Root = BlendTransform(A.Umpires[I].Root, B.Umpires[I].Root, Alpha);
				Pose.WhiteFlag = BlendTransform(A.Umpires[I].WhiteFlag, B.Umpires[I].WhiteFlag, Alpha);
				Pose.GreenFlag = BlendTransform(A.Umpires[I].GreenFlag, B.Umpires[I].GreenFlag, Alpha);
			}
			else if (A.Umpires.IsValidIndex(I))
			{
				Out.Umpires.Add(A.Umpires[I]);
			}
			else
			{
				Out.Umpires.Add(B.Umpires[I]);
			}
		}
		return Out;
	}

	FReplayFrame BlendReplayFrames(const FReplayFrame& A, const FReplayFrame& B, float Alpha, double SampleTimestamp)
	{
		FReplayFrame Out;
		Out.Timestamp = SampleTimestamp;
		Out.BallTransform = BlendTransform(A.BallTransform, B.BallTransform, Alpha);
		const FReplayFrame& Nearest = (Alpha < 0.5f) ? A : B;
		Out.BallState = Nearest.BallState;
		Out.BallCarrier = Nearest.BallCarrier;
		Out.BallLauncher = Nearest.BallLauncher;
		Out.Officials = BlendOfficialsSnapshot(A.Officials, B.Officials, Alpha);
		Out.Players.Reserve(A.Players.Num());
		for (int32 Idx = 0; Idx < A.Players.Num(); ++Idx)
		{
			const FReplayPlayerSnapshot& SnapA = A.Players[Idx];
			const AHurlingPlayer* Player = SnapA.Player.Get();
			if (!Player)
			{
				continue;
			}
			const FReplayPlayerSnapshot* SnapB = FindMatchingSnapshot(B.Players, Idx, Player);
			FReplayPlayerSnapshot& Dest = Out.Players.AddDefaulted_GetRef();
			Dest.Player = SnapA.Player;
			Dest.Transform = SnapB ? BlendTransform(SnapA.Transform, SnapB->Transform, Alpha) : SnapA.Transform;
			Dest.PoseInput = SnapB ? BlendPoseInput(SnapA.PoseInput, SnapB->PoseInput, Alpha) : SnapA.PoseInput;
		}
		return Out;
	}

	bool IsSubjectInCentral60(const FVector& CamPos, const FRotator& CamRot, float HorizontalFovDeg, const FVector& SubjectWorld)
	{
		const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
		const FVector Local = CamRot.UnrotateVector(SubjectWorld - CamPos);
		if (Local.X <= 80.0)
		{
			return false;
		}
		constexpr double Aspect = 16.0 / 9.0;
		const double HalfFovX = FMath::DegreesToRadians(static_cast<double>(HorizontalFovDeg) * 0.5);
		const double HalfFovY = FMath::Atan(FMath::Tan(HalfFovX) / Aspect);
		const double TanHalfY = FMath::Tan(HalfFovY);
		const double TanHalfX = TanHalfY * Aspect;
		if (TanHalfX <= UE_SMALL_NUMBER || TanHalfY <= UE_SMALL_NUMBER)
		{
			return false;
		}
		const double NdcX = Local.Y / (Local.X * TanHalfX);
		const double NdcY = Local.Z / (Local.X * TanHalfY);
		const double Limit = static_cast<double>(Tuning.ReplayCentralFramingFrac);
		return FMath::Abs(NdcX) <= Limit && FMath::Abs(NdcY) <= Limit;
	}

	float ComputeRequiredReplayFov(const FVector& CamPos, const FRotator& CamRot, const FVector& SubjectWorld, double TargetNdcLimit)
	{
		const FVector Local = CamRot.UnrotateVector(SubjectWorld - CamPos);
		if (Local.X <= 80.0)
		{
			return UHurlCameraTuning::GetDefault().GlobalMaxFovDeg;
		}
		constexpr double Aspect = 16.0 / 9.0;
		const double SafeLim = FMath::Clamp(TargetNdcLimit, 0.20, 0.85);
		const double ReqTanH = FMath::Abs(Local.Y) / (Local.X * SafeLim);
		const double ReqTanV = (FMath::Abs(Local.Z) * Aspect) / (Local.X * SafeLim);
		return static_cast<float>(FMath::RadiansToDegrees(2.0 * FMath::Atan(FMath::Max(ReqTanH, ReqTanV))));
	}
}

bool UHurlingReplaySubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* WorldObj = Cast<UWorld>(Outer);
	return WorldObj && WorldObj->IsGameWorld();
}

void UHurlingReplaySubsystem::Deinitialize()
{
	if (bPlayingReplay)
	{
		RestoreLiveState(CachedController.Get());
		bPlayingReplay = false;
	}
	if (IsValid(ReplayCamera))
	{
		ReplayCamera->Destroy();
	}
	ReplayCamera = nullptr;
	RingBuffer.Reset();
	EventMarkers.Reset();
	ShotPlan.Reset();
	SavedPlayers.Reset();
	SavedBall = {};
	HeadCursor = 0;
	BufferedCount = 0;
	WriteCursor = 0;
	bHasPrevLiveSample = false;
	Super::Deinitialize();
}

bool UHurlingReplaySubsystem::IsReplayBypassed() const
{
	if (bAllowInAutomation)
	{
		return false;
	}
	return GIsAutomationTesting || IsRunningCommandlet() || !FApp::CanEverRender();
}

void UHurlingReplaySubsystem::ResetBuffer()
{
	if (bPlayingReplay)
	{
		SkipReplay();
	}
	RingBuffer.Reset();
	EventMarkers.Reset();
	ShotPlan.Reset();
	HeadCursor = 0;
	WriteCursor = 0;
	BufferedCount = 0;
	LiveRecordClock = 0.0;
	NextSampleTimestamp = 0.0;
	bHasPrevLiveSample = false;
	PrevLiveSample = {};
	PrevRecordedBallState = ESliotarState::Loose;
	bReplayCutThisFrame = false;
}

const FReplayFrame& UHurlingReplaySubsystem::FrameAtLogicalIndex(int32 LogicalIndex) const
{
	const int32 PhysicalIndex = (HeadCursor + LogicalIndex) % MaxFrames;
	return RingBuffer[PhysicalIndex];
}

double UHurlingReplaySubsystem::GetBufferedDurationSeconds() const
{
	if (BufferedCount < 2)
	{
		return 0.0;
	}
	return FMath::Max(0.0, FrameAtLogicalIndex(BufferedCount - 1).Timestamp - FrameAtLogicalIndex(0).Timestamp);
}

bool UHurlingReplaySubsystem::GetRecordedFrameTimestamps(TArray<double>& OutTimestamps) const
{
	OutTimestamps.Reset(BufferedCount);
	for (int32 I = 0; I < BufferedCount; ++I)
	{
		OutTimestamps.Add(FrameAtLogicalIndex(I).Timestamp);
	}
	return !OutTimestamps.IsEmpty();
}

bool UHurlingReplaySubsystem::HasRecordedOfficials() const
{
	for (int32 I = 0; I < BufferedCount; ++I)
	{
		const FReplayOfficialsSnapshot& Off = FrameAtLogicalIndex(I).Officials;
		if (Off.bHasReferee || !Off.Umpires.IsEmpty())
		{
			return true;
		}
	}
	return false;
}

void UHurlingReplaySubsystem::PushRingFrame(const FReplayFrame& Frame)
{
	if (RingBuffer.Num() < MaxFrames)
	{
		RingBuffer.SetNum(MaxFrames);
	}
	RingBuffer[WriteCursor] = Frame;
	if (BufferedCount == MaxFrames)
	{
		HeadCursor = (HeadCursor + 1) % MaxFrames;
	}
	else
	{
		++BufferedCount;
	}
	WriteCursor = (WriteCursor + 1) % MaxFrames;

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double WindowLimit = static_cast<double>(Tuning.ReplayBufferSeconds) + 0.02;
	while (BufferedCount > 2 && (Frame.Timestamp - RingBuffer[HeadCursor].Timestamp) > WindowLimit)
	{
		HeadCursor = (HeadCursor + 1) % MaxFrames;
		--BufferedCount;
	}

	const double OldestKeep = BufferedCount > 0 ? RingBuffer[HeadCursor].Timestamp : 0.0;
	EventMarkers.RemoveAll([OldestKeep](const FReplayEventMarker& M) { return M.Timestamp < OldestKeep; });
}

void UHurlingReplaySubsystem::NotifyReplayEvent(EHurlReplayEventType EventType)
{
	if (bPlayingReplay || IsReplayBypassed())
	{
		return;
	}
	// Debounce duplicate events within 0.12 s
	if (!EventMarkers.IsEmpty() && EventMarkers.Last().Type == EventType && (LiveRecordClock - EventMarkers.Last().Timestamp) < 0.12)
	{
		return;
	}
	FReplayEventMarker Marker;
	Marker.Timestamp = LiveRecordClock;
	Marker.Type = EventType;
	EventMarkers.Add(Marker);
}

void UHurlingReplaySubsystem::RecordFrame(float DeltaSeconds, AHurlingSliotar* Ball,
	const TArray<TObjectPtr<AHurlingPlayer>>& Home,
	const TArray<TObjectPtr<AHurlingPlayer>>& Away)
{
	if (bPlayingReplay || IsReplayBypassed() || !IsValid(Ball) || DeltaSeconds <= 0.f)
	{
		return;
	}

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double SampleInterval = 1.0 / static_cast<double>(FMath::Max(1.f, Tuning.ReplayRecordHz));

	TrackedBall = Ball;
	if (!TrackedSidelineCast.IsValid())
	{
		if (UWorld* W = GetWorld())
		{
			for (TActorIterator<AHurlingSidelineCast> It(W); It; ++It)
			{
				if (IsValid(*It))
				{
					TrackedSidelineCast = *It;
					break;
				}
			}
		}
	}

	FReplayFrame LiveSample;
	LiveSample.BallTransform = Ball->GetActorTransform();
	LiveSample.BallState = Ball->GetState();
	LiveSample.BallCarrier = Ball->GetCarrier();
	LiveSample.BallLauncher = Ball->GetLauncher();
	LiveSample.Players.Reset(Home.Num() + Away.Num());

	const auto CaptureSquad = [&LiveSample](const TArray<TObjectPtr<AHurlingPlayer>>& Squad)
	{
		for (AHurlingPlayer* Player : Squad)
		{
			if (!IsValid(Player))
			{
				continue;
			}
			FReplayPlayerSnapshot& Snap = LiveSample.Players.AddDefaulted_GetRef();
			Snap.Player = Player;
			Snap.Transform = Player->GetActorTransform();
			if (const USkeletalMeshComponent* MeshComp = Player->GetMesh())
			{
				if (const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
				{
					Snap.PoseInput = Anim->GetInput();
				}
			}
		}
	};
	CaptureSquad(Home);
	CaptureSquad(Away);

	if (const AHurlingSidelineCast* Officials = TrackedSidelineCast.Get())
	{
		Officials->CaptureOfficialsSnapshot(LiveSample.Officials);
	}

	const double ClampedDt = static_cast<double>(FMath::Clamp(DeltaSeconds, 0.f, 0.25f));

	if (!bHasPrevLiveSample)
	{
		LiveRecordClock = 0.0;
		NextSampleTimestamp = SampleInterval;
		LiveSample.Timestamp = 0.0;
		PrevRecordedBallState = LiveSample.BallState;
		PushRingFrame(LiveSample);
		PrevLiveSample = MoveTemp(LiveSample);
		bHasPrevLiveSample = true;
		return;
	}

	const double PrevClock = LiveRecordClock;
	LiveRecordClock += ClampedDt;
	LiveSample.Timestamp = LiveRecordClock;

	// Detect strike & catch transitions for shot-cut planning (Phase 1.5: cut ONLY on strike/catch moments!).
	const bool bPrevHeld = (PrevRecordedBallState == ESliotarState::Carried || PrevRecordedBallState == ESliotarState::Solo);
	const bool bCurrFlight = (LiveSample.BallState == ESliotarState::Pass || LiveSample.BallState == ESliotarState::Shot);
	const bool bCurrHeld = (LiveSample.BallState == ESliotarState::Carried || LiveSample.BallState == ESliotarState::Solo);
	if (bPrevHeld && bCurrFlight)
	{
		NotifyReplayEvent(EHurlReplayEventType::Strike);
	}
	else if (!bPrevHeld && bCurrHeld)
	{
		NotifyReplayEvent(EHurlReplayEventType::Catch);
	}
	PrevRecordedBallState = LiveSample.BallState;

	// Fixed-60Hz uniform timestamp emission (interpolating across sub-60fps ticks or decimating >60fps ticks!).
	const double Span = LiveRecordClock - PrevClock;
	while (NextSampleTimestamp <= LiveRecordClock + 1e-6)
	{
		const float Alpha = Span > 1e-7
			? static_cast<float>(FMath::Clamp((NextSampleTimestamp - PrevClock) / Span, 0.0, 1.0))
			: 1.f;
		PushRingFrame(BlendReplayFrames(PrevLiveSample, LiveSample, Alpha, NextSampleTimestamp));
		NextSampleTimestamp += SampleInterval;
	}

	PrevLiveSample = MoveTemp(LiveSample);
}

void UHurlingReplaySubsystem::BuildShotPlan(float TimeScale)
{
	ShotPlan.Reset();
	ActiveShotIndex = 0;

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const float MinShot = FMath::Max(2.0f, Tuning.ReplayMinShotDurationSec);

	if (bCameraAngleLocked)
	{
		ShotPlan.Add({0.f, ReplayTotalDuration, ActiveCameraAngle});
		return;
	}

	// Pick starting angle from the 3-angle cycle so consecutive replays showcase all 3 angles cleanly.
	constexpr int32 AngleCount = static_cast<int32>(EHurlReplayCamAngle::Count);
	const EHurlReplayCamAngle StartAngle = static_cast<EHurlReplayCamAngle>(NextCycleAngleIndex % AngleCount);
	NextCycleAngleIndex = (NextCycleAngleIndex + 1) % AngleCount;

	// Collect candidate strike/catch cut times within playback window that leave >= MinShot on BOTH sides!
	TArray<float> ValidCutSecs;
	float LastCutSec = 0.f;
	for (const FReplayEventMarker& Marker : EventMarkers)
	{
		if (Marker.Timestamp <= ReplayStartTimestamp || Marker.Timestamp >= ReplayEndTimestamp)
		{
			continue;
		}
		const float PlaybackCutSec = static_cast<float>((Marker.Timestamp - ReplayStartTimestamp) / static_cast<double>(TimeScale));
		if (PlaybackCutSec - LastCutSec >= MinShot && (ReplayTotalDuration - PlaybackCutSec) >= MinShot)
		{
			ValidCutSecs.Add(PlaybackCutSec);
			LastCutSec = PlaybackCutSec;
		}
	}

	auto PickNextAngle = [](EHurlReplayCamAngle Prev, bool bFinalShot) -> EHurlReplayCamAngle
	{
		if (bFinalShot && Prev != EHurlReplayCamAngle::BehindGoal)
		{
			return EHurlReplayCamAngle::BehindGoal;
		}
		return static_cast<EHurlReplayCamAngle>((static_cast<int32>(Prev) + 1) % AngleCount);
	};

	if (ValidCutSecs.IsEmpty())
	{
		ShotPlan.Add({0.f, ReplayTotalDuration, StartAngle});
	}
	else
	{
		float SegStart = 0.f;
		EHurlReplayCamAngle CurAngle = StartAngle;
		for (int32 I = 0; I < ValidCutSecs.Num(); ++I)
		{
			ShotPlan.Add({SegStart, ValidCutSecs[I], CurAngle});
			SegStart = ValidCutSecs[I];
			CurAngle = PickNextAngle(CurAngle, I == ValidCutSecs.Num() - 1);
		}
		ShotPlan.Add({SegStart, ReplayTotalDuration, CurAngle});
	}

	ActiveCameraAngle = ShotPlan[0].Angle;
}

void UHurlingReplaySubsystem::TriggerScoreReplay(bool bGoal, double ScoringEnd, const FVector& FocusPoint,
	float ReplayDuration, float TimeScale)
{
	if (bPlayingReplay || IsReplayBypassed() || BufferedCount < 2)
	{
		return;
	}

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const float ResolvedDuration = ReplayDuration > 0.f ? ReplayDuration : Tuning.ReplayDefaultDurationSec;
	const float ResolvedScale = TimeScale > 0.f ? TimeScale : Tuning.ReplayDefaultTimeScale;

	const FReplayFrame& Oldest = FrameAtLogicalIndex(0);
	const FReplayFrame& Newest = FrameAtLogicalIndex(BufferedCount - 1);
	const double AvailableSpan = Newest.Timestamp - Oldest.Timestamp;
	if (AvailableSpan <= 0.05)
	{
		return;
	}

	const float ClampedScale = FMath::Clamp(ResolvedScale, 0.1f, 2.0f);
	const float ClampedDuration = FMath::Clamp(ResolvedDuration, 0.5f, 24.f);
	const double DesiredSpan = FMath::Min(MaxBufferedSeconds, static_cast<double>(ClampedDuration) * static_cast<double>(ClampedScale));
	const double ActualSpan = FMath::Min(AvailableSpan, DesiredSpan);

	ReplayEndTimestamp = Newest.Timestamp;
	ReplayStartTimestamp = ReplayEndTimestamp - ActualSpan;
	ReplayTotalDuration = FMath::Max(0.4f, static_cast<float>(ActualSpan / static_cast<double>(ClampedScale)));
	ReplayActiveTimeScale = ClampedScale;
	ReplayElapsed = 0.f;
	bReplayGoal = bGoal;
	ReplayScoringEnd = FMath::IsNearlyZero(ScoringEnd) ? (FocusPoint.X >= 0.0 ? 1.0 : -1.0) : FMath::Sign(ScoringEnd);
	ReplayFocusPoint = FocusPoint;
	CameraSideSign = FocusPoint.Y >= 0.0 ? -1.0 : 1.0;

	if (GReplayCamOverride.IsSet())
	{
		ActiveCameraAngle = *GReplayCamOverride;
		bCameraAngleLocked = true;
	}
	BuildShotPlan(ClampedScale);

	bCamRigInitialized = false;
	CamAvoidanceOffset = FVector::ZeroVector;
	CamAvoidanceVel = FVector::ZeroVector;
	bFailedOverToBroadcast = false;
	bReplayCutThisFrame = true;

	CaptureLiveState();
	EnsureReplayCamera();

	if (UWorld* WorldObj = GetWorld())
	{
		if (APlayerController* FirstPC = WorldObj->GetFirstPlayerController())
		{
			CachedController = FirstPC;
			SavedViewTarget = FirstPC->GetViewTarget();
			if (IsValid(ReplayCamera))
			{
				FirstPC->SetViewTarget(ReplayCamera);
			}
		}
	}

	bPlayingReplay = true;

	FVector InitialBallPos = FocusPoint;
	FVector InitialStrikerPos = FocusPoint;
	FVector InitialSubjectPos = FocusPoint;
	ApplyInterpolatedFrame(ReplayStartTimestamp, InitialBallPos, InitialStrikerPos, InitialSubjectPos);
	UpdateReplayCamera(0.f, InitialBallPos, InitialStrikerPos, InitialSubjectPos, 0.f, true);
}

void UHurlingReplaySubsystem::TriggerTackleReplay(const FVector& FocusPoint, const FString& Label)
{
	if (bPlayingReplay || IsReplayBypassed() || BufferedCount < 2)
	{
		return;
	}
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	// Side-on from the stand, never from behind a goal: the tackle is the subject. A console override still wins.
	const bool bWasLocked = bCameraAngleLocked;
	if (!GReplayCamOverride.IsSet())
	{
		ActiveCameraAngle = EHurlReplayCamAngle::Broadcast;
		bCameraAngleLocked = true;
	}
	TriggerScoreReplay(false, FocusPoint.X >= 0.0 ? 1.0 : -1.0, FocusPoint, Tackle.TackleReplayDurationSec, Tackle.TackleReplayTimeScale);
	bCameraAngleLocked = GReplayCamOverride.IsSet() || bWasLocked;
	bTackleReplay = bPlayingReplay;
	TackleReplayLabel = Label;
}

void UHurlingReplaySubsystem::SkipReplay()
{
	if (!bPlayingReplay)
	{
		return;
	}
	FinishReplay(CachedController.Get());
}

void UHurlingReplaySubsystem::TickReplay(float RealDeltaSeconds, APlayerController* PC)
{
	bReplayCutThisFrame = false;
	if (!bPlayingReplay)
	{
		return;
	}
	if (IsReplayBypassed())
	{
		FinishReplay(PC);
		return;
	}

	if (IsValid(PC))
	{
		if (!CachedController.IsValid())
		{
			CachedController = PC;
			SavedViewTarget = PC->GetViewTarget();
		}
		if (!bFailedOverToBroadcast && IsValid(ReplayCamera) && PC->GetViewTarget() != ReplayCamera)
		{
			PC->SetViewTarget(ReplayCamera);
		}
	}

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const float ClampedDt = FMath::Clamp(RealDeltaSeconds, 0.f, Tuning.MaxDeltaTimeSec);
	ReplayElapsed += ClampedDt;
	if (ReplayElapsed >= ReplayTotalDuration)
	{
		FinishReplay(IsValid(PC) ? PC : CachedController.Get());
		return;
	}

	// Check for planned strike/catch shot cut (always >= 2.0 s per shot!)
	bool bShotCut = false;
	if (ShotPlan.IsValidIndex(ActiveShotIndex + 1) && ReplayElapsed >= ShotPlan[ActiveShotIndex + 1].StartPlaybackSec)
	{
		while (ShotPlan.IsValidIndex(ActiveShotIndex + 1) && ReplayElapsed >= ShotPlan[ActiveShotIndex + 1].StartPlaybackSec)
		{
			++ActiveShotIndex;
		}
		if (ActiveCameraAngle != ShotPlan[ActiveShotIndex].Angle)
		{
			ActiveCameraAngle = ShotPlan[ActiveShotIndex].Angle;
			bShotCut = true;
			bReplayCutThisFrame = true;
		}
	}

	const float Progress = GetReplayProgress();
	const double SampleTime = FMath::Lerp(ReplayStartTimestamp, ReplayEndTimestamp, static_cast<double>(Progress));

	FVector BallPos = ReplayFocusPoint;
	FVector StrikerPos = ReplayFocusPoint;
	FVector PrimarySubjectPos = ReplayFocusPoint;
	ApplyInterpolatedFrame(SampleTime, BallPos, StrikerPos, PrimarySubjectPos);
	UpdateReplayCamera(Progress, BallPos, StrikerPos, PrimarySubjectPos, ClampedDt, bShotCut);
}

FString UHurlingReplaySubsystem::GetReplayBannerText() const
{
	if (!bPlayingReplay)
	{
		return FString();
	}
	if (bTackleReplay)
	{
		return FString::Printf(TEXT("TACKLE REPLAY  \u2022  %s  \u2022  SLOW-MO"), *TackleReplayLabel);
	}
	const TCHAR* EventLabel = bReplayGoal ? TEXT("GOAL") : TEXT("POINT");
	return FString::Printf(TEXT("INSTANT REPLAY  \u2022  %s  \u2022  %s"),
		EventLabel, GetReplayCameraAngleName(ActiveCameraAngle));
}

float UHurlingReplaySubsystem::GetReplayProgress() const
{
	if (!bPlayingReplay || ReplayTotalDuration <= UE_SMALL_NUMBER)
	{
		return 0.f;
	}
	return FMath::Clamp(ReplayElapsed / ReplayTotalDuration, 0.f, 1.f);
}

void UHurlingReplaySubsystem::SetReplayCameraAngle(EHurlReplayCamAngle Angle, bool bLockOverride)
{
	const int32 Clamped = FMath::Clamp(static_cast<int32>(Angle), 0, static_cast<int32>(EHurlReplayCamAngle::Count) - 1);
	ActiveCameraAngle = static_cast<EHurlReplayCamAngle>(Clamped);
	bCameraAngleLocked = bLockOverride;
}

void UHurlingReplaySubsystem::ClearReplayCameraOverride()
{
	bCameraAngleLocked = false;
}

EHurlReplayCamAngle UHurlingReplaySubsystem::CycleReplayCameraAngle()
{
	constexpr int32 AngleCount = static_cast<int32>(EHurlReplayCamAngle::Count);
	ActiveCameraAngle = static_cast<EHurlReplayCamAngle>((static_cast<int32>(ActiveCameraAngle) + 1) % AngleCount);
	NextCycleAngleIndex = (static_cast<int32>(ActiveCameraAngle) + 1) % AngleCount;
	return ActiveCameraAngle;
}

FVector UHurlingReplaySubsystem::GetReplayCameraLocation() const
{
	return IsValid(ReplayCamera) ? ReplayCamera->GetActorLocation() : FVector::ZeroVector;
}

FRotator UHurlingReplaySubsystem::GetReplayCameraRotation() const
{
	return IsValid(ReplayCamera) ? ReplayCamera->GetActorRotation() : FRotator::ZeroRotator;
}

const TCHAR* UHurlingReplaySubsystem::GetReplayCameraAngleName(EHurlReplayCamAngle Angle)
{
	switch (Angle)
	{
	case EHurlReplayCamAngle::Broadcast:   return TEXT("BROADCAST");
	case EHurlReplayCamAngle::LowTracking: return TEXT("LOW TRACKING");
	case EHurlReplayCamAngle::BehindGoal:  return TEXT("BEHIND GOAL");
	default:                               return TEXT("LOW TRACKING");
	}
}

bool UHurlingReplaySubsystem::ParseReplayCameraAngle(const FString& Token, EHurlReplayCamAngle& OutAngle)
{
	if (Token.Equals(TEXT("broadcast"), ESearchCase::IgnoreCase) || Token.Equals(TEXT("0")))
	{
		OutAngle = EHurlReplayCamAngle::Broadcast;
		return true;
	}
	if (Token.Equals(TEXT("low"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("lowtracking"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("low_tracking"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("1")))
	{
		OutAngle = EHurlReplayCamAngle::LowTracking;
		return true;
	}
	if (Token.Equals(TEXT("behindgoal"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("behind_goal"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("behind"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("goal"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("2")))
	{
		OutAngle = EHurlReplayCamAngle::BehindGoal;
		return true;
	}
	return false;
}

bool UHurlingReplaySubsystem::IsSubjectInCentral60Frame(
	const FVector& CamPos, const FRotator& CamRot, float HorizontalFovDeg, const FVector& SubjectWorld)
{
	return IsSubjectInCentral60(CamPos, CamRot, HorizontalFovDeg, SubjectWorld);
}

FVector UHurlingReplaySubsystem::ComputeReplayAnglePosition(
	EHurlReplayCamAngle Angle,
	float Progress,
	const FVector& BallPos,
	const FVector& StrikerPos,
	bool bGoal,
	double ScoringEnd,
	double SideSign)
{
	using namespace HurlingPractice;
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double Smooth = FMath::SmoothStep(0.0, 1.0, static_cast<double>(FMath::Clamp(Progress, 0.f, 1.f)));
	const double End = FMath::IsNearlyZero(ScoringEnd) ? 1.0 : FMath::Sign(ScoringEnd);
	const double GoalX = End * GoalLine;
	const double SignY = FMath::IsNearlyZero(SideSign) ? -1.0 : FMath::Sign(SideSign);

	switch (Angle)
	{
	case EHurlReplayCamAngle::Broadcast:
	{
		const double TrackX = FMath::Clamp(FMath::Lerp(StrikerPos.X, BallPos.X, Smooth), -GoalLine + 500.0, GoalLine - 500.0);
		const double HeightZ = static_cast<double>(Tuning.ReplayBroadcastElevationCm);
		const double StandY = Touchline + static_cast<double>(Tuning.ReplayBroadcastTouchlineDistCm);
		return FVector(TrackX - End * 220.0, StandY, HeightZ);
	}

	case EHurlReplayCamAngle::BehindGoal:
	{
		const double DepthBehindGoal = FMath::Lerp(
			static_cast<double>(Tuning.ReplayBehindGoalDepthStartCm),
			static_cast<double>(Tuning.ReplayBehindGoalDepthEndCm), Smooth);
		const double SweepY = FMath::Lerp(SignY * 260.0, -SignY * 180.0, Smooth);
		const double HeightZ = bGoal
			? FMath::Lerp(static_cast<double>(Tuning.ReplayBehindGoalHeightGoalStartCm), static_cast<double>(Tuning.ReplayBehindGoalHeightGoalEndCm), Smooth)
			: FMath::Lerp(static_cast<double>(Tuning.ReplayBehindGoalHeightPointStartCm), static_cast<double>(Tuning.ReplayBehindGoalHeightPointEndCm), Smooth);
		return FVector(GoalX + End * DepthBehindGoal, SweepY, HeightZ);
	}

	case EHurlReplayCamAngle::LowTracking:
	default:
	{
		// Smooth pitch-side telephoto tracking glide positioned cleanly ahead of the scorer toward the goal mouth
		// so high-speed shots cross the frame smoothly without whip-panning.
		const double LinearT = static_cast<double>(FMath::Clamp(Progress, 0.f, 1.f));
		const double SideOff = static_cast<double>(Tuning.ReplayLowTrackSideOffsetCm);
		const double StrikerClamped = End * FMath::Clamp(StrikerPos.X * End, -GoalLine + 600.0, GoalLine - 850.0);
		const double TrackStartX = FMath::Lerp(StrikerClamped, GoalX - End * 450.0, 0.45);
		const double TrackEndX = FMath::Lerp(TrackStartX, GoalX - End * 220.0, 0.72);
		const double ZStart = bGoal ? static_cast<double>(Tuning.ReplayLowTrackHeightGoalStartCm) : static_cast<double>(Tuning.ReplayLowTrackHeightPointStartCm);
		const double ZEnd = bGoal ? static_cast<double>(Tuning.ReplayLowTrackHeightGoalEndCm) : static_cast<double>(Tuning.ReplayLowTrackHeightPointEndCm);
		const double TrackX = FMath::Lerp(TrackStartX, TrackEndX, LinearT);
		const double TrackY = SignY * FMath::Lerp(SideOff, SideOff * 0.90, LinearT);
		const double TrackZ = FMath::Lerp(ZStart, ZEnd, LinearT);
		return FVector(TrackX, TrackY, TrackZ);
	}
	}
}

FVector UHurlingReplaySubsystem::ResolveLensOcclusionForTest(
	const FVector& DesiredCamPos, const FVector& FocusPos, const TArray<FVector>& Occluders) const
{
	return ResolveLensOcclusion(DesiredCamPos, FocusPos, Occluders);
}

void UHurlingReplaySubsystem::CaptureLiveState()
{
	SavedBall = {};
	SavedPlayers.Reset();

	if (AHurlingSliotar* Ball = TrackedBall.Get(); IsValid(Ball))
	{
		SavedBall.Ball = Ball;
		SavedBall.Transform = Ball->GetActorTransform();
		SavedBall.bActorTickEnabled = Ball->IsActorTickEnabled();
		if (UPrimitiveComponent* RootPrim = Cast<UPrimitiveComponent>(Ball->GetRootComponent()))
		{
			SavedBall.Collision = RootPrim->GetCollisionEnabled();
			SavedBall.bSimulatingPhysics = RootPrim->IsSimulatingPhysics();
			if (SavedBall.bSimulatingPhysics)
			{
				SavedBall.LinearVelocity = RootPrim->GetPhysicsLinearVelocity();
				SavedBall.AngularVelocity = RootPrim->GetPhysicsAngularVelocityInRadians();
			}
			RootPrim->SetSimulatePhysics(false);
			RootPrim->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		Ball->SetActorTickEnabled(false);
		SavedBall.bValid = true;
	}

	if (AHurlingSidelineCast* Officials = TrackedSidelineCast.Get(); IsValid(Officials))
	{
		Officials->SetReplayControlEnabled(true);
	}

	// Collect every distinct player present across the buffered replay window so all mutated actors are restored.
	TSet<AHurlingPlayer*> SeenPlayers;
	for (int32 LogicalIdx = 0; LogicalIdx < BufferedCount; ++LogicalIdx)
	{
		const FReplayFrame& Frame = FrameAtLogicalIndex(LogicalIdx);
		if (Frame.Timestamp < ReplayStartTimestamp - 0.1)
		{
			continue;
		}
		for (const FReplayPlayerSnapshot& Snap : Frame.Players)
		{
			AHurlingPlayer* Player = Snap.Player.Get();
			if (!IsValid(Player) || SeenPlayers.Contains(Player))
			{
				continue;
			}
			SeenPlayers.Add(Player);

			FSavedPlayerState& Saved = SavedPlayers.AddDefaulted_GetRef();
			Saved.Player = Player;
			Saved.Transform = Player->GetActorTransform();
			Saved.bActorTickEnabled = Player->IsActorTickEnabled();
			if (UCharacterMovementComponent* Movement = Player->GetCharacterMovement())
			{
				Saved.Velocity = Movement->Velocity;
				Saved.bMovementTickEnabled = Movement->IsComponentTickEnabled();
				Movement->Velocity = FVector::ZeroVector;
				Movement->SetComponentTickEnabled(false);
			}
			if (UCapsuleComponent* Capsule = Player->GetCapsuleComponent())
			{
				Saved.CapsuleCollision = Capsule->GetCollisionEnabled();
				Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			}
			if (const USkeletalMeshComponent* MeshComp = Player->GetMesh())
			{
				if (const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
				{
					Saved.PoseInput = Anim->GetInput();
				}
			}
			Player->SetActorTickEnabled(false);
		}
	}
}

void UHurlingReplaySubsystem::RestoreLiveState(APlayerController* PreferredPC)
{
	for (const FSavedPlayerState& Saved : SavedPlayers)
	{
		AHurlingPlayer* Player = Saved.Player.Get();
		if (!IsValid(Player))
		{
			continue;
		}
		Player->SetActorTransform(Saved.Transform, false, nullptr, ETeleportType::TeleportPhysics);
		if (UCapsuleComponent* Capsule = Player->GetCapsuleComponent())
		{
			Capsule->SetCollisionEnabled(Saved.CapsuleCollision);
		}
		if (UCharacterMovementComponent* Movement = Player->GetCharacterMovement())
		{
			Movement->Velocity = Saved.Velocity;
			Movement->SetComponentTickEnabled(Saved.bMovementTickEnabled);
		}
		if (USkeletalMeshComponent* MeshComp = Player->GetMesh())
		{
			if (UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
			{
				Anim->SetInput(Saved.PoseInput);
			}
			MeshComp->TickAnimation(0.f, false);
			MeshComp->RefreshBoneTransforms();
		}
		Player->SetActorTickEnabled(Saved.bActorTickEnabled);
	}
	SavedPlayers.Reset();

	if (SavedBall.bValid)
	{
		if (AHurlingSliotar* Ball = SavedBall.Ball.Get(); IsValid(Ball))
		{
			Ball->SetActorTransform(SavedBall.Transform, false, nullptr, ETeleportType::TeleportPhysics);
			if (UPrimitiveComponent* RootPrim = Cast<UPrimitiveComponent>(Ball->GetRootComponent()))
			{
				RootPrim->SetCollisionEnabled(SavedBall.Collision);
				RootPrim->SetSimulatePhysics(SavedBall.bSimulatingPhysics);
				if (SavedBall.bSimulatingPhysics)
				{
					RootPrim->SetPhysicsLinearVelocity(SavedBall.LinearVelocity);
					RootPrim->SetPhysicsAngularVelocityInRadians(SavedBall.AngularVelocity);
				}
			}
			Ball->SetActorTickEnabled(SavedBall.bActorTickEnabled);
		}
		SavedBall = {};
	}

	if (AHurlingSidelineCast* Officials = TrackedSidelineCast.Get(); IsValid(Officials))
	{
		Officials->SetReplayControlEnabled(false);
	}

	APlayerController* PC = IsValid(PreferredPC) ? PreferredPC : CachedController.Get();
	if (IsValid(PC))
	{
		AActor* Target = SavedViewTarget.Get();
		if (!IsValid(Target) || Target == ReplayCamera)
		{
			Target = PC->GetPawn();
		}
		if (IsValid(Target))
		{
			PC->SetViewTarget(Target);
		}
	}
	CachedController.Reset();
	SavedViewTarget.Reset();
}

void UHurlingReplaySubsystem::EnsureReplayCamera()
{
	if (IsValid(ReplayCamera))
	{
		return;
	}
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ReplayCamera = WorldObj->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
	if (IsValid(ReplayCamera))
	{
		if (UCameraComponent* Cam = ReplayCamera->GetCameraComponent())
		{
			const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
			Cam->SetFieldOfView(42.f);
			Cam->bConstrainAspectRatio = false;
			HurlingCameraOptics::ApplyBroadcastPostProcess(Cam->PostProcessSettings, Look, true, 1200.f);
			ReplayDofBlend = 1.f;
			ReplayDofFocusCm = 1200.f;
		}
	}
}

void UHurlingReplaySubsystem::ApplyInterpolatedFrame(double SampleTime, FVector& OutBallPos, FVector& OutStrikerPos,
	FVector& OutPrimarySubjectPos)
{
	int32 IndexA = 0;
	int32 IndexB = BufferedCount - 1;
	if (SampleTime <= FrameAtLogicalIndex(0).Timestamp)
	{
		IndexA = IndexB = 0;
	}
	else if (SampleTime >= FrameAtLogicalIndex(BufferedCount - 1).Timestamp)
	{
		IndexA = IndexB = BufferedCount - 1;
	}
	else
	{
		int32 Low = 0;
		int32 High = BufferedCount - 1;
		while (Low + 1 < High)
		{
			const int32 Mid = (Low + High) / 2;
			if (FrameAtLogicalIndex(Mid).Timestamp <= SampleTime)
			{
				Low = Mid;
			}
			else
			{
				High = Mid;
			}
		}
		IndexA = Low;
		IndexB = High;
	}

	const FReplayFrame& FrameA = FrameAtLogicalIndex(IndexA);
	const FReplayFrame& FrameB = FrameAtLogicalIndex(IndexB);
	const double Span = FrameB.Timestamp - FrameA.Timestamp;
	const float Alpha = Span > UE_SMALL_NUMBER
		? static_cast<float>(FMath::Clamp((SampleTime - FrameA.Timestamp) / Span, 0.0, 1.0))
		: 0.f;

	const FReplayFrame& ActiveFrame = Alpha < 0.5f ? FrameA : FrameB;
	const bool bBallCarried = (ActiveFrame.BallState == ESliotarState::Carried || ActiveFrame.BallState == ESliotarState::Solo)
		&& ActiveFrame.BallCarrier.IsValid();
	const AHurlingPlayer* Carrier = bBallCarried ? ActiveFrame.BallCarrier.Get() : nullptr;

	const AHurlingPlayer* Striker = FrameB.BallLauncher.Get();
	if (!Striker)
	{
		Striker = FrameA.BallLauncher.Get();
	}
	if (!Striker)
	{
		Striker = FrameA.BallCarrier.Get();
	}

	bool bFoundStriker = false;
	bool bFoundCarrier = false;
	FVector CarrierPos = FVector::ZeroVector;
	for (int32 Idx = 0; Idx < FrameA.Players.Num(); ++Idx)
	{
		const FReplayPlayerSnapshot& SnapA = FrameA.Players[Idx];
		AHurlingPlayer* Player = SnapA.Player.Get();
		if (!IsValid(Player))
		{
			continue;
		}
		const FReplayPlayerSnapshot* SnapB = FindMatchingSnapshot(FrameB.Players, Idx, Player);
		const FTransform BlendedXform = SnapB ? BlendTransform(SnapA.Transform, SnapB->Transform, Alpha) : SnapA.Transform;
		const FHurlerPoseInput BlendedPose = SnapB ? BlendPoseInput(SnapA.PoseInput, SnapB->PoseInput, Alpha) : SnapA.PoseInput;

		Player->SetActorTransform(BlendedXform, false, nullptr, ETeleportType::TeleportPhysics);
		if (USkeletalMeshComponent* MeshComp = Player->GetMesh())
		{
			if (UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
			{
				Anim->SetInput(BlendedPose);
			}
			MeshComp->TickAnimation(0.f, false);
			MeshComp->RefreshBoneTransforms();
		}
		if (Player == Striker)
		{
			OutStrikerPos = BlendedXform.GetLocation() + FVector(0.0, 0.0, 45.0);
			bFoundStriker = true;
		}
		if (Player == Carrier)
		{
			CarrierPos = BlendedXform.GetLocation() + FVector(0.0, 0.0, 45.0);
			bFoundCarrier = true;
		}
	}

	const FTransform BallXform = BlendTransform(FrameA.BallTransform, FrameB.BallTransform, Alpha);
	OutBallPos = BallXform.GetLocation();
	if (!bFoundStriker)
	{
		OutStrikerPos = ReplayFocusPoint;
	}

	if (bFoundCarrier)
	{
		OutPrimarySubjectPos = CarrierPos;
	}
	else if (TrackedBall.IsValid() && !OutBallPos.ContainsNaN())
	{
		OutPrimarySubjectPos = OutBallPos;
	}
	else
	{
		OutPrimarySubjectPos = OutStrikerPos;
	}

	// Interpolate recorded official transforms (referee + umpires + flags) at render time (Phase 1.5).
	if (AHurlingSidelineCast* Officials = TrackedSidelineCast.Get(); IsValid(Officials))
	{
		Officials->ApplyInterpolatedOfficialsSnapshot(FrameA.Officials, FrameB.Officials, Alpha);
	}

	// Place the sliotar after player bone transforms finalize so carrier hand-snap delegates cannot override it.
	if (AHurlingSliotar* Ball = TrackedBall.Get(); IsValid(Ball))
	{
		Ball->SetActorTransform(BallXform, false, nullptr, ETeleportType::TeleportPhysics);
	}
}

void UHurlingReplaySubsystem::GatherLensOccluders(TArray<FVector>& OutOccluders) const
{
	OutOccluders.Reset();
	UWorld* WorldObj = GetWorld();
	if (!WorldObj)
	{
		return;
	}

	for (TActorIterator<AHurlingPlayer> It(WorldObj); It; ++It)
	{
		const AHurlingPlayer* Player = *It;
		if (!IsValid(Player))
		{
			continue;
		}
		const FVector Center = Player->GetActorLocation();
		const double HalfHeight = Player->GetCapsuleComponent()
			? static_cast<double>(Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())
			: HurlingPractice::CapsuleHalfHeight;
		OutOccluders.Add(Center);
		OutOccluders.Add(Center + FVector(0.0, 0.0, HalfHeight * 0.85));
	}

	TArray<FVector> CastLocations;
	for (TActorIterator<AHurlingSidelineCast> It(WorldObj); It; ++It)
	{
		if (const AHurlingSidelineCast* CastActor = *It; IsValid(CastActor))
		{
			CastActor->GetCharacterLocations(CastLocations);
			OutOccluders.Append(CastLocations);
		}
	}
}

FVector UHurlingReplaySubsystem::ComputeSmoothOcclusionOffset(
	const FVector& DesiredCamPos,
	const FVector& FocusPos,
	const TArray<FVector>& Occluders) const
{
	if (Occluders.IsEmpty())
	{
		return FVector::ZeroVector;
	}

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double MinClear = static_cast<double>(Tuning.ReplayMinLensClearanceCm);
	const double InflStart = MinClear + static_cast<double>(Tuning.ReplayOcclusionRepulsionMarginCm);
	constexpr double ViewRayCheckCm = 210.0;

	const FVector ToFocus = FocusPos - DesiredCamPos;
	const double FocusDist = ToFocus.Size();
	const FVector ViewDir = FocusDist > UE_SMALL_NUMBER ? (ToFocus / FocusDist) : FVector::ForwardVector;
	const double RayLen = FMath::Min(ViewRayCheckCm, FMath::Max(0.0, FocusDist - MinClear));
	const FVector RayEnd = DesiredCamPos + ViewDir * RayLen;

	FVector TotalPush = FVector::ZeroVector;
	for (const FVector& Occ : Occluders)
	{
		const FVector ClosestOnRay = FMath::ClosestPointOnSegment(Occ, DesiredCamPos, RayEnd);
		const FVector Away = ClosestOnRay - Occ;
		const double Dist = Away.Size();
		if (Dist < InflStart)
		{
			const double Weight = FMath::SmoothStep(InflStart, MinClear * 0.85, Dist);
			FVector PushDir = Dist > 1.0 ? (Away / Dist) : FVector::UpVector;
			// Add gentle upward bias so the lens glides smoothly over blocking heads/shoulders
			PushDir = (PushDir + FVector(0.0, 0.0, 0.65)).GetSafeNormal();
			const double PushMag = (InflStart - Dist + 35.0) * Weight;
			TotalPush += PushDir * PushMag;
		}
	}

	if (DesiredCamPos.Z + TotalPush.Z < static_cast<double>(Tuning.MinCameraHeightCm))
	{
		TotalPush.Z = static_cast<double>(Tuning.MinCameraHeightCm) - DesiredCamPos.Z;
	}
	return TotalPush;
}

FVector UHurlingReplaySubsystem::ResolveLensOcclusion(const FVector& DesiredCamPos, const FVector& FocusPos,
	const TArray<FVector>& Occluders) const
{
	if (Occluders.IsEmpty())
	{
		return DesiredCamPos;
	}

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double TargetClearanceCm = static_cast<double>(Tuning.ReplayMinLensClearanceCm) + 25.0;
	constexpr double ViewRayCheckCm = 220.0;

	const auto EvalClearance = [&Occluders, TargetClearanceCm](const FVector& CandidatePos, const FVector& LookFocus,
		FVector& OutClosestOccluder) -> double
	{
		const FVector ToFocus = LookFocus - CandidatePos;
		const double FocusDist = ToFocus.Size();
		const FVector ViewDir = FocusDist > UE_SMALL_NUMBER ? (ToFocus / FocusDist) : FVector::ForwardVector;
		const double RayLen = FMath::Min(ViewRayCheckCm, FMath::Max(0.0, FocusDist - TargetClearanceCm));
		const FVector RayEnd = CandidatePos + ViewDir * RayLen;

		double MinDist = TNumericLimits<double>::Max();
		OutClosestOccluder = CandidatePos;
		for (const FVector& Occ : Occluders)
		{
			const double Dist = FMath::PointDistToSegment(Occ, CandidatePos, RayEnd);
			if (Dist < MinDist)
			{
				MinDist = Dist;
				OutClosestOccluder = Occ;
			}
		}
		return MinDist;
	};

	// First try smooth continuous repulsion offset; fall back to discrete clearance offsets only on initial cut if needed.
	FVector Candidate = DesiredCamPos + ComputeSmoothOcclusionOffset(DesiredCamPos, FocusPos, Occluders);
	FVector ClosestOccluder = Candidate;
	const double SmoothClear = EvalClearance(Candidate, FocusPos, ClosestOccluder);
	if (SmoothClear >= static_cast<double>(Tuning.ReplayMinLensClearanceCm))
	{
		return Candidate;
	}

	const FVector ViewDir = (FocusPos - DesiredCamPos).GetSafeNormal();
	FVector Fwd2D(ViewDir.X, ViewDir.Y, 0.0);
	if (!Fwd2D.Normalize())
	{
		Fwd2D = FVector::ForwardVector;
	}
	const FVector Right2D(-Fwd2D.Y, Fwd2D.X, 0.0);
	FVector Away2D(DesiredCamPos.X - ClosestOccluder.X, DesiredCamPos.Y - ClosestOccluder.Y, 0.0);
	if (!Away2D.Normalize())
	{
		Away2D = Right2D;
	}
	const double LateralSign = FVector::DotProduct(Away2D, Right2D) >= 0.0 ? 1.0 : -1.0;
	const FVector LateralAway = Right2D * LateralSign;

	const FVector CandidateOffsets[4] = {
		FVector(0.0, 0.0, 220.0) + Away2D * 140.0,
		Fwd2D * 200.0 + FVector(0.0, 0.0, 140.0),
		LateralAway * 220.0 + FVector(0.0, 0.0, 110.0),
		-LateralAway * 220.0 + Fwd2D * 190.0 + FVector(0.0, 0.0, 220.0),
	};

	FVector BestPos = Candidate;
	double BestClearance = SmoothClear;
	FVector UnusedOccluder = FVector::ZeroVector;
	for (int32 CandidateIdx = 0; CandidateIdx < UE_ARRAY_COUNT(CandidateOffsets); ++CandidateIdx)
	{
		FVector Alt = DesiredCamPos + CandidateOffsets[CandidateIdx];
		Alt.Z = FMath::Max(Alt.Z, static_cast<double>(Tuning.MinCameraHeightCm));
		const double CandidateClearance = EvalClearance(Alt, FocusPos, UnusedOccluder);
		if (CandidateClearance > BestClearance)
		{
			BestClearance = CandidateClearance;
			BestPos = Alt;
		}
		if (CandidateClearance >= TargetClearanceCm)
		{
			break;
		}
	}
	return BestPos;
}

void UHurlingReplaySubsystem::UpdateReplayCamera(float Progress, const FVector& BallPos, const FVector& StrikerPos,
	const FVector& PrimarySubjectPos, float DeltaSeconds, bool bShotCut)
{
	if (!IsValid(ReplayCamera))
	{
		return;
	}

	using namespace HurlingPractice;
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double End = ReplayScoringEnd;
	const double GoalX = End * GoalLine;
	const FVector GoalFocus(GoalX, 0.0, bReplayGoal ? 120.0 : CrossbarHeight + 135.0);

	GatherLensOccluders(OccluderScratch);

	const auto ComputeAngleTargets = [&](
		float SubProg,
		const FVector& SubBall,
		const FVector& SubStriker,
		const FVector& SubSubject,
		FVector& OutDesiredArcPos,
		FVector& OutDesiredFocus,
		float& OutDesiredFov)
	{
		const double Smooth = FMath::SmoothStep(0.0, 1.0, static_cast<double>(FMath::Clamp(SubProg, 0.f, 1.f)));
		OutDesiredArcPos = ComputeReplayAnglePosition(
			ActiveCameraAngle, SubProg, SubBall, SubStriker, bReplayGoal, End, CameraSideSign);

		// Keep PrimarySubject centered tightly (central 60% rule) with subtle blend toward ball/goal context.
		const double ContextWeight = (ActiveCameraAngle == EHurlReplayCamAngle::BehindGoal) ? 0.12 : 0.05;
		const FVector ContextPt = FMath::Lerp(SubBall, GoalFocus, FMath::Lerp(0.10, 0.35, Smooth));
		OutDesiredFocus = FMath::Lerp(SubSubject, ContextPt, ContextWeight);

		float BaseFov = Tuning.ReplayLowTrackFovStartDeg;
		switch (ActiveCameraAngle)
		{
		case EHurlReplayCamAngle::Broadcast:
			BaseFov = FMath::Lerp(Tuning.ReplayBroadcastFovStartDeg, Tuning.ReplayBroadcastFovEndDeg, static_cast<float>(Smooth));
			break;
		case EHurlReplayCamAngle::BehindGoal:
			BaseFov = FMath::Lerp(Tuning.ReplayBehindGoalFovStartDeg, Tuning.ReplayBehindGoalFovEndDeg, static_cast<float>(Smooth));
			break;
		case EHurlReplayCamAngle::LowTracking:
		default:
			BaseFov = FMath::Lerp(Tuning.ReplayLowTrackFovStartDeg, Tuning.ReplayLowTrackFovEndDeg, static_cast<float>(Smooth));
			break;
		}

		// Pre-spring central-60% framing solver (targets inner 46% so spring lag stays cleanly inside 60% with ZERO snap!).
		const FVector ClearPos = OutDesiredArcPos + ComputeSmoothOcclusionOffset(OutDesiredArcPos, OutDesiredFocus, OccluderScratch);
		const FRotator IdealRot = (OutDesiredFocus - ClearPos).GetSafeNormal().Rotation();
		const float ReqSubjectFov = ComputeRequiredReplayFov(ClearPos, IdealRot, SubSubject, static_cast<double>(Tuning.ReplaySolverFramingFrac));
		const float ReqBallFov = ComputeRequiredReplayFov(ClearPos, IdealRot, SubBall, static_cast<double>(Tuning.ReplayCentralFramingFrac));
		OutDesiredFov = FMath::Clamp(
			FMath::Max(BaseFov, FMath::Max(ReqSubjectFov, ReqBallFov)),
			Tuning.GlobalMinFovDeg,
			Tuning.GlobalMaxFovDeg);
	};

	const bool bInitCut = !bCamRigInitialized || bShotCut || DeltaSeconds <= UE_SMALL_NUMBER;
	if (bInitCut)
	{
		FVector InitArcPos, InitFocus;
		float InitFov = Tuning.ReplayLowTrackFovStartDeg;
		ComputeAngleTargets(Progress, BallPos, StrikerPos, PrimarySubjectPos, InitArcPos, InitFocus, InitFov);

		const FVector ClearedInitPos = ResolveLensOcclusion(InitArcPos, InitFocus, OccluderScratch);
		CamAvoidanceOffset = ClearedInitPos - InitArcPos;
		CamAvoidanceVel = FVector::ZeroVector;
		ReplayCamPos = ClearedInitPos;
		ReplayCamVel = FVector::ZeroVector;
		PreFilteredReplayCamPos = ClearedInitPos;
		PreFilteredReplayCamVel = FVector::ZeroVector;
		SmoothedCamFocus = InitFocus;
		SmoothedCamFocusVel = FVector::ZeroVector;

		const FRotator InitRot = (SmoothedCamFocus - ReplayCamPos).GetSafeNormal().Rotation();
		ReplayYawDeg = FMath::UnwindDegrees(static_cast<double>(InitRot.Yaw));
		ReplayYawVelDegS = 0.0;
		ReplayPitchDeg = static_cast<double>(InitRot.Pitch);
		ReplayPitchVelDegS = 0.0;
		ReplayFovDeg = InitFov;
		ReplayFovVel = 0.f;

		PrevSampleBallPos = BallPos;
		PrevSampleStrikerPos = StrikerPos;
		PrevSampleSubjectPos = PrimarySubjectPos;
		PrevSampleProgress = Progress;
		bCamRigInitialized = true;
	}
	else
	{
		// Sub-step unified springs at <= MaxSubstepSec (1/240 s) so 30 / 60 / 144 fps replay paths match within < 1 cm!
		const double MaxSubDt = FMath::Max(static_cast<double>(Tuning.MaxSubstepSec), 1e-4);
		const int32 Substeps = FMath::Max(1, FMath::CeilToInt(static_cast<double>(DeltaSeconds) / MaxSubDt));
		const double SubDt = static_cast<double>(DeltaSeconds) / static_cast<double>(Substeps);
		const float SubDtF = static_cast<float>(SubDt);

		for (int32 Step = 0; Step < Substeps; ++Step)
		{
			const double AlphaStep = (static_cast<double>(Step) + 0.5) / static_cast<double>(Substeps);
			const float SubProg = FMath::Lerp(PrevSampleProgress, Progress, static_cast<float>(AlphaStep));
			const FVector SubBall = FMath::Lerp(PrevSampleBallPos, BallPos, AlphaStep);
			const FVector SubStriker = FMath::Lerp(PrevSampleStrikerPos, StrikerPos, AlphaStep);
			const FVector SubSubject = FMath::Lerp(PrevSampleSubjectPos, PrimarySubjectPos, AlphaStep);

			FVector DesiredArcPos, DesiredFocus;
			float DesiredFov = ReplayFovDeg;
			ComputeAngleTargets(SubProg, SubBall, SubStriker, SubSubject, DesiredArcPos, DesiredFocus, DesiredFov);

			// Smooth spring occlusion avoidance (pull-in vs release half-lives — NEVER a 1-frame pop!).
			const FVector TargetAvoidance = ComputeSmoothOcclusionOffset(DesiredArcPos, DesiredFocus, OccluderScratch);
			const bool bPullIn = TargetAvoidance.SizeSquared() > CamAvoidanceOffset.SizeSquared();
			const double OccHL = bPullIn
				? static_cast<double>(Tuning.ReplayOcclusionPullInHalfLifeSec)
				: static_cast<double>(Tuning.ReplayOcclusionReleaseHalfLifeSec);
			UMatchCameraDirector::StepCriticallyDampedVector(CamAvoidanceOffset, CamAvoidanceVel, TargetAvoidance, OccHL, SubDt);

			const FVector FinalDesiredPos = DesiredArcPos + CamAvoidanceOffset;
			UMatchCameraDirector::StepCriticallyDampedVector(
				PreFilteredReplayCamPos, PreFilteredReplayCamVel, FinalDesiredPos,
				static_cast<double>(Tuning.ReplayCamPositionHalfLifeSec) * 0.45,
				SubDt);
			UMatchCameraDirector::StepBoundedSpringVector(
				ReplayCamPos, ReplayCamVel, PreFilteredReplayCamPos,
				static_cast<double>(Tuning.ReplayCamPositionHalfLifeSec),
				static_cast<double>(Tuning.MaxCameraSpeedCmS),
				static_cast<double>(Tuning.ReplayMaxAccelCmS2),
				SubDt);

			UMatchCameraDirector::StepBoundedSpringVector(
				SmoothedCamFocus, SmoothedCamFocusVel, DesiredFocus,
				static_cast<double>(Tuning.ReplayFocusHalfLifeSec),
				static_cast<double>(Tuning.MaxCameraSpeedCmS) * 2.0,
				0.0,
				SubDt);

			const FRotator AimRot = (SmoothedCamFocus - ReplayCamPos).GetSafeNormal().Rotation();
			UMatchCameraDirector::StepBoundedSpringAngleDeg(
				ReplayYawDeg, ReplayYawVelDegS, FMath::UnwindDegrees(static_cast<double>(AimRot.Yaw)),
				static_cast<double>(Tuning.ReplayRotationHalfLifeSec),
				static_cast<double>(Tuning.MaxYawSpeedDegPerSec),
				static_cast<double>(Tuning.ReplayMaxAngularAccelDegS2),
				SubDt);
			UMatchCameraDirector::StepBoundedSpringAngleDeg(
				ReplayPitchDeg, ReplayPitchVelDegS, FMath::Clamp(static_cast<double>(AimRot.Pitch), -60.0, 25.0),
				static_cast<double>(Tuning.ReplayRotationHalfLifeSec),
				static_cast<double>(Tuning.MaxPitchSpeedDegPerSec),
				static_cast<double>(Tuning.ReplayMaxAngularAccelDegS2),
				SubDt);

			// Live central-60% smooth FOV assist (within [28..55] deg and MaxZoomOutRateDegPerSec — zero pops!).
			const FRotator LiveRot(ReplayPitchDeg, ReplayYawDeg, 0.0);
			const float LiveSubjFov = ComputeRequiredReplayFov(ReplayCamPos, LiveRot, SubSubject, static_cast<double>(Tuning.ReplayCentralFramingFrac) - 0.06);
			DesiredFov = FMath::Clamp(FMath::Max(DesiredFov, LiveSubjFov), Tuning.GlobalMinFovDeg, Tuning.GlobalMaxFovDeg);
			UMatchCameraDirector::StepBoundedSpringFloat(
				ReplayFovDeg, ReplayFovVel, DesiredFov,
				Tuning.ReplayFovHalfLifeSec, Tuning.MaxZoomOutRateDegPerSec, Tuning.MaxZoomInRateDegPerSec, SubDtF);
			ReplayFovDeg = FMath::Clamp(ReplayFovDeg, Tuning.GlobalMinFovDeg, Tuning.GlobalMaxFovDeg);
		}

		PrevSampleBallPos = BallPos;
		PrevSampleStrikerPos = StrikerPos;
		PrevSampleSubjectPos = PrimarySubjectPos;
		PrevSampleProgress = Progress;
	}

	const FRotator FinalRot(static_cast<float>(ReplayPitchDeg), static_cast<float>(ReplayYawDeg), 0.f);
	ReplayCamera->SetActorLocationAndRotation(ReplayCamPos, FinalRot, false, nullptr, ETeleportType::TeleportPhysics);

	if (UCameraComponent* Cam = ReplayCamera->GetCameraComponent())
	{
		Cam->SetFieldOfView(ReplayFovDeg);
		const float FocusDist = static_cast<float>(FVector::Dist(ReplayCamPos, SmoothedCamFocus));
		HurlingCameraOptics::UpdateBroadcastDepthOfField(
			Cam->PostProcessSettings, true, FocusDist, DeltaSeconds, ReplayDofBlend, ReplayDofFocusCm);
	}
}

void UHurlingReplaySubsystem::FinishReplay(APlayerController* PreferredPC)
{
	bPlayingReplay = false;
	bTackleReplay = false;
	bReplayCutThisFrame = false;
	ReplayElapsed = 0.f;
	bCamRigInitialized = false;
	CamAvoidanceOffset = FVector::ZeroVector;
	CamAvoidanceVel = FVector::ZeroVector;
	bFailedOverToBroadcast = false;
	ShotPlan.Reset();
	ActiveShotIndex = 0;
	RestoreLiveState(PreferredPC);
}
