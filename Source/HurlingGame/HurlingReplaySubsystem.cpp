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
#include "HurlingSkillChooser.h"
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
		TEXT("Select replay camera angle: broadcast | low | behindgoal | striker | auto"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (Args.IsEmpty())
			{
				const FString Current = GReplayCamOverride.IsSet()
					? FString(UHurlingReplaySubsystem::GetReplayCameraAngleName(*GReplayCamOverride))
					: TEXT("Auto (scores open on Striker's View; otherwise cycles Broadcast / LowTracking / BehindGoal)");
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
				UE_LOG(LogHurlingGame, Display, TEXT("hurl.Replay.Camera -> Auto (scores open on Striker's View; otherwise the 3-angle cycle)."));
				return;
			}

			EHurlReplayCamAngle Parsed = EHurlReplayCamAngle::LowTracking;
			if (!UHurlingReplaySubsystem::ParseReplayCameraAngle(Token, Parsed))
			{
				UE_LOG(LogHurlingGame, Warning, TEXT("hurl.Replay.Camera: unknown angle '%s'. Use broadcast | low | behindgoal | striker | auto."), *Token);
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
		Out.bKeeperGoalStance = Alpha < 0.5f ? A.bKeeperGoalStance : B.bKeeperGoalStance;
		Out.KeeperStanceAlpha = FMath::Lerp(A.KeeperStanceAlpha, B.KeeperStanceAlpha, Alpha);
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
		return FReplayOfficialsSnapshot::Blend(A, B, Alpha);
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
			Dest.SkillOverlayId = SnapB && Alpha >= 0.5f ? SnapB->SkillOverlayId : SnapA.SkillOverlayId;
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

	/** The auto angle cycle used by replays without a striker's view (StrikerView is never in it). */
	constexpr int32 ReplayFallbackCycleAngleCount = static_cast<int32>(EHurlReplayCamAngle::BehindGoal) + 1;

	/** Centred (zero-lag) Gaussian smoothing with a renormalised kernel at the ends; Sigma is in samples. */
	template <typename T>
	void ReplaySmoothCentredGaussian(TArray<T>& Values, double SigmaSamples)
	{
		if (Values.Num() < 3 || SigmaSamples <= UE_SMALL_NUMBER)
		{
			return;
		}
		const int32 Radius = FMath::Max(1, FMath::CeilToInt(3.0 * SigmaSamples));
		TArray<double> Kernel;
		Kernel.SetNumUninitialized(Radius + 1);
		for (int32 K = 0; K <= Radius; ++K)
		{
			Kernel[K] = FMath::Exp(-0.5 * FMath::Square(static_cast<double>(K) / SigmaSamples));
		}
		const TArray<T> Source = Values;
		for (int32 I = 0; I < Source.Num(); ++I)
		{
			T Sum = T(0);
			double WeightSum = 0.0;
			for (int32 K = -Radius; K <= Radius; ++K)
			{
				const int32 J = I + K;
				if (!Source.IsValidIndex(J))
				{
					continue;
				}
				const double W = Kernel[FMath::Abs(K)];
				Sum += Source[J] * W;
				WeightSum += W;
			}
			Values[I] = Sum * (1.0 / WeightSum);
		}
	}

	/** Running maximum over +-Radius samples, so smoothing a required lens width never dips below it. */
	void ReplayDilateMax(TArray<double>& Values, int32 Radius)
	{
		if (Radius <= 0)
		{
			return;
		}
		const TArray<double> Source = Values;
		for (int32 I = 0; I < Source.Num(); ++I)
		{
			double Max = Source[I];
			for (int32 J = FMath::Max(0, I - Radius); J <= FMath::Min(Source.Num() - 1, I + Radius); ++J)
			{
				Max = FMath::Max(Max, Source[J]);
			}
			Values[I] = Max;
		}
	}

	template <typename T>
	T ReplaySampleCatmullRom(const TArray<T>& Values, int32 Index, double Alpha)
	{
		const int32 Last = Values.Num() - 1;
		const T& P0 = Values[FMath::Clamp(Index - 1, 0, Last)];
		const T& P1 = Values[FMath::Clamp(Index, 0, Last)];
		const T& P2 = Values[FMath::Clamp(Index + 1, 0, Last)];
		const T& P3 = Values[FMath::Clamp(Index + 2, 0, Last)];
		const double A2 = Alpha * Alpha;
		const double A3 = A2 * Alpha;
		return (P1 * 2.0 + (P2 - P0) * Alpha + (P0 * 2.0 - P1 * 5.0 + P2 * 4.0 - P3) * A2 + (P1 * 3.0 - P0 - P2 * 3.0 + P3) * A3) * 0.5;
	}

	bool ReplayIsHeldState(ESliotarState State)
	{
		return State == ESliotarState::Carried || State == ESliotarState::Solo;
	}

	/** Quintic ease (zero velocity and acceleration at both ends). */
	double ReplaySmootherStep(double A, double B, double X)
	{
		const double U = B > A ? FMath::Clamp((X - A) / (B - A), 0.0, 1.0) : (X >= B ? 1.0 : 0.0);
		return U * U * U * (U * (U * 6.0 - 15.0) + 10.0);
	}

	/** The required lens width is widened over this many smoothing sigmas before it is smoothed. */
	constexpr double ReplayFovDilateSigmas = 2.5;

	/** Lens occluders for one character: capsule centre and upper chest. */
	void ReplayAddCapsuleOccluders(const AHurlingPlayer* Player, const FVector& Center, TArray<FVector>& OutOccluders)
	{
		const double HalfHeight = Player && Player->GetCapsuleComponent()
			? static_cast<double>(Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())
			: HurlingPractice::CapsuleHalfHeight;
		OutOccluders.Add(Center);
		OutOccluders.Add(Center + FVector(0.0, 0.0, HalfHeight * 0.85));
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
	PendingScore.Reset();
	StrikerShot = {};
	StrikerTrack.Reset();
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
	CancelPendingScoreReplay();
	StrikerShot = {};
	StrikerTrack.Reset();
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
			Snap.SkillOverlayId = Player->GetActiveSkillId();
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
		// A locked StrikerView needs the recorded strike; without one (or in a tackle replay) it degrades to Broadcast.
		const EHurlReplayCamAngle Locked = (LockedCameraAngle == EHurlReplayCamAngle::StrikerView && !StrikerShot.bValid)
			? EHurlReplayCamAngle::Broadcast : LockedCameraAngle;
		ShotPlan.Add({0.f, ReplayTotalDuration, Locked});
		ActiveCameraAngle = Locked;
		return;
	}

	if (StrikerShot.bValid)
	{
		BuildStrikerShotPlan();
		ActiveCameraAngle = ShotPlan[0].Angle;
		return;
	}

	// Pick starting angle from the 3-angle cycle so consecutive replays showcase all 3 angles cleanly.
	constexpr int32 AngleCount = ReplayFallbackCycleAngleCount;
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

void UHurlingReplaySubsystem::BuildStrikerShotPlan()
{
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const float MinShot = FMath::Max(2.0f, Tuning.ReplayMinShotDurationSec);
	const float CrossSec = static_cast<float>(
		(StrikerShot.CrossingTimestamp - ReplayStartTimestamp) / static_cast<double>(ReplayActiveTimeScale));

	// StrikerView opens and carries the score. The crossing is a scoring-moment exception to the strike/catch-only cut
	// rule: BehindGoal takes over there only when both shots last >= MinShot; otherwise StrikerView holds through the tail.
	if (CrossSec >= MinShot && ReplayTotalDuration - CrossSec >= MinShot)
	{
		ShotPlan.Add({0.f, CrossSec, EHurlReplayCamAngle::StrikerView});
		ShotPlan.Add({CrossSec, ReplayTotalDuration, EHurlReplayCamAngle::BehindGoal});
	}
	else
	{
		ShotPlan.Add({0.f, ReplayTotalDuration, EHurlReplayCamAngle::StrikerView});
	}
}

void UHurlingReplaySubsystem::TriggerScoreReplay(bool bGoal, double ScoringEnd, const FVector& FocusPoint,
	float ReplayDuration, float TimeScale)
{
	StartReplay(bGoal, ScoringEnd, FocusPoint, ReplayDuration, TimeScale, TOptional<double>(), true);
}

void UHurlingReplaySubsystem::QueueScoreReplay(bool bGoal, double ScoringEnd, const FVector& FocusPoint)
{
	if (bPlayingReplay || IsReplayBypassed() || PendingScore.IsSet())
	{
		return;
	}
	FPendingScoreReplay Pending;
	Pending.bGoal = bGoal;
	Pending.ScoringEnd = ScoringEnd;
	Pending.FocusPoint = FocusPoint;
	Pending.CrossingTimestamp = LiveRecordClock;
	PendingScore = Pending;
	if (UHurlCameraTuning::GetDefault().StrikerViewTailSec <= 0.f)
	{
		TickPendingScoreReplay(0.f);
	}
}

void UHurlingReplaySubsystem::TickPendingScoreReplay(float RealDeltaSeconds)
{
	if (!PendingScore.IsSet())
	{
		return;
	}
	if (bPlayingReplay || IsReplayBypassed())
	{
		PendingScore.Reset();
		return;
	}
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	PendingScore->WaitedSec += FMath::Max(0.f, RealDeltaSeconds);
	const double SampleInterval = 1.0 / static_cast<double>(FMath::Max(1.f, Tuning.ReplayRecordHz));
	const double Newest = BufferedCount > 0 ? FrameAtLogicalIndex(BufferedCount - 1).Timestamp : 0.0;
	// The hook fires before the crossing frame is recorded: find the crossing itself once it is in the buffer.
	const double End = PendingScore->ScoringEnd >= 0.0 ? 1.0 : -1.0;
	TOptional<double> Crossing;
	for (int32 I = FMath::Max(1, FindFrameIndexAtOrBefore(PendingScore->CrossingTimestamp)); I < BufferedCount; ++I)
	{
		const FReplayFrame& A = FrameAtLogicalIndex(I - 1);
		const FReplayFrame& B = FrameAtLogicalIndex(I);
		const double XA = A.BallTransform.GetLocation().X * End;
		const double XB = B.BallTransform.GetLocation().X * End;
		if (XB >= HurlingPractice::GoalLine)
		{
			const double Alpha = XA < HurlingPractice::GoalLine
				? FMath::Clamp((HurlingPractice::GoalLine - XA) / FMath::Max(XB - XA, UE_SMALL_NUMBER), 0.0, 1.0) : 0.0;
			Crossing = FMath::Lerp(A.Timestamp, B.Timestamp, Alpha);
			break;
		}
	}
	const bool bTailRecorded = Crossing.IsSet()
		&& Newest >= *Crossing + static_cast<double>(Tuning.StrikerViewTailSec) - 1e-3 * SampleInterval;
	const bool bGuardElapsed = PendingScore->WaitedSec >= Tuning.StrikerViewTailSec + Tuning.StrikerViewPendingGraceSec;
	if (!bTailRecorded && !bGuardElapsed)
	{
		return;
	}
	const FPendingScoreReplay Pending = *PendingScore;
	PendingScore.Reset();
	StartReplay(Pending.bGoal, Pending.ScoringEnd, Pending.FocusPoint, -1.f, -1.f, Pending.CrossingTimestamp, true);
}

void UHurlingReplaySubsystem::CancelPendingScoreReplay()
{
	PendingScore.Reset();
}

void UHurlingReplaySubsystem::StartReplay(bool bGoal, double ScoringEnd, const FVector& FocusPoint,
	float ReplayDuration, float TimeScale, TOptional<double> CrossingHint, bool bAllowStrikerView)
{
	if (bPlayingReplay || IsReplayBypassed() || BufferedCount < 2)
	{
		return;
	}

	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const FReplayFrame& Oldest = FrameAtLogicalIndex(0);
	const FReplayFrame& Newest = FrameAtLogicalIndex(BufferedCount - 1);
	const double AvailableSpan = Newest.Timestamp - Oldest.Timestamp;
	if (AvailableSpan <= 0.05)
	{
		return;
	}

	const double End = FMath::IsNearlyZero(ScoringEnd) ? (FocusPoint.X >= 0.0 ? 1.0 : -1.0) : FMath::Sign(ScoringEnd);
	StrikerShot = {};
	StrikerTrack.Reset();
	if (bAllowStrikerView)
	{
		AnalyzeStrikerShot(bGoal, End, CrossingHint, StrikerShot);
	}

	if (StrikerShot.bValid)
	{
		// PT P8c: [contact - lead, crossing + tail], capped by the buffer, at one constant speed: real time by default, slowed
		// so a short score lasts StrikerViewMinPlaybackSec and sped up (to StrikerViewMaxTimeScale) past StrikerViewMaxPlaybackSec.
		const double SpanStart = FMath::Max3(Oldest.Timestamp,
			StrikerShot.ContactTimestamp - static_cast<double>(Tuning.StrikerViewLeadSec),
			Newest.Timestamp - static_cast<double>(Tuning.ReplayBufferSeconds));
		const double SpanEnd = FMath::Min(Newest.Timestamp, StrikerShot.CrossingTimestamp + static_cast<double>(Tuning.StrikerViewTailSec));
		const double Span = FMath::Max(SpanEnd - SpanStart, 1.0 / static_cast<double>(FMath::Max(1.f, Tuning.ReplayRecordHz)));
		double Scale = static_cast<double>(Tuning.StrikerViewTimeScale);
		if (Span / Scale < static_cast<double>(Tuning.StrikerViewMinPlaybackSec))
		{
			Scale = Span / static_cast<double>(Tuning.StrikerViewMinPlaybackSec);
		}
		else if (Span / Scale > static_cast<double>(Tuning.StrikerViewMaxPlaybackSec))
		{
			Scale = FMath::Min(static_cast<double>(Tuning.StrikerViewMaxTimeScale), Span / static_cast<double>(Tuning.StrikerViewMaxPlaybackSec));
		}
		Scale = FMath::Clamp(Scale, static_cast<double>(UE_KINDA_SMALL_NUMBER), static_cast<double>(Tuning.StrikerViewMaxTimeScale));
		ReplayStartTimestamp = SpanStart;
		ReplayEndTimestamp = SpanStart + Span;
		ReplayActiveTimeScale = static_cast<float>(Scale);
		ReplayTotalDuration = static_cast<float>(Span / Scale);
	}
	else
	{
		const float ResolvedDuration = ReplayDuration > 0.f ? ReplayDuration : Tuning.ReplayDefaultDurationSec;
		const float ResolvedScale = TimeScale > 0.f ? TimeScale : Tuning.ReplayDefaultTimeScale;
		const float ClampedScale = FMath::Clamp(ResolvedScale, 0.1f, 2.0f);
		const float ClampedDuration = FMath::Clamp(ResolvedDuration, 0.5f, 24.f);
		const double DesiredSpan = FMath::Min(MaxBufferedSeconds, static_cast<double>(ClampedDuration) * static_cast<double>(ClampedScale));
		const double ActualSpan = FMath::Min(AvailableSpan, DesiredSpan);

		ReplayEndTimestamp = Newest.Timestamp;
		ReplayStartTimestamp = ReplayEndTimestamp - ActualSpan;
		ReplayTotalDuration = FMath::Max(0.4f, static_cast<float>(ActualSpan / static_cast<double>(ClampedScale)));
		ReplayActiveTimeScale = ClampedScale;
	}
	ReplayElapsed = 0.f;
	bReplayGoal = bGoal;
	ReplayScoringEnd = End;
	ReplayFocusPoint = FocusPoint;
	CameraSideSign = FocusPoint.Y >= 0.0 ? -1.0 : 1.0;

	// A StrikerView console override never applies to a tackle replay (its caller has already locked Broadcast).
	if (GReplayCamOverride.IsSet() && (bAllowStrikerView || *GReplayCamOverride != EHurlReplayCamAngle::StrikerView))
	{
		ActiveCameraAngle = *GReplayCamOverride;
		LockedCameraAngle = *GReplayCamOverride;
		bCameraAngleLocked = true;
	}
	BuildShotPlan(ReplayActiveTimeScale);
	if (StrikerShot.bValid)
	{
		BuildStrikerTrack();
	}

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

int32 UHurlingReplaySubsystem::FindFrameIndexAtOrBefore(double Timestamp) const
{
	if (BufferedCount <= 0 || Timestamp <= FrameAtLogicalIndex(0).Timestamp)
	{
		return 0;
	}
	if (Timestamp >= FrameAtLogicalIndex(BufferedCount - 1).Timestamp)
	{
		return BufferedCount - 1;
	}
	int32 Low = 0;
	int32 High = BufferedCount - 1;
	while (Low + 1 < High)
	{
		const int32 Mid = (Low + High) / 2;
		if (FrameAtLogicalIndex(Mid).Timestamp <= Timestamp)
		{
			Low = Mid;
		}
		else
		{
			High = Mid;
		}
	}
	return Low;
}

FVector UHurlingReplaySubsystem::SampleRecordedBall(double Timestamp) const
{
	const int32 IndexA = FindFrameIndexAtOrBefore(Timestamp);
	const int32 IndexB = FMath::Min(IndexA + 1, BufferedCount - 1);
	const FReplayFrame& A = FrameAtLogicalIndex(IndexA);
	const FReplayFrame& B = FrameAtLogicalIndex(IndexB);
	const double Span = B.Timestamp - A.Timestamp;
	const double Alpha = Span > UE_SMALL_NUMBER ? FMath::Clamp((Timestamp - A.Timestamp) / Span, 0.0, 1.0) : 0.0;
	return FMath::Lerp(A.BallTransform.GetLocation(), B.BallTransform.GetLocation(), Alpha);
}

bool UHurlingReplaySubsystem::SampleRecordedPlayer(const AHurlingPlayer* Player, double Timestamp, FVector& OutLocation) const
{
	if (!Player || BufferedCount <= 0)
	{
		return false;
	}
	const int32 IndexA = FindFrameIndexAtOrBefore(Timestamp);
	const int32 IndexB = FMath::Min(IndexA + 1, BufferedCount - 1);
	const FReplayFrame& A = FrameAtLogicalIndex(IndexA);
	const FReplayFrame& B = FrameAtLogicalIndex(IndexB);
	const FReplayPlayerSnapshot* SnapA = FindMatchingSnapshot(A.Players, INDEX_NONE, Player);
	const FReplayPlayerSnapshot* SnapB = FindMatchingSnapshot(B.Players, INDEX_NONE, Player);
	if (SnapA && SnapB)
	{
		const double Span = B.Timestamp - A.Timestamp;
		const double Alpha = Span > UE_SMALL_NUMBER ? FMath::Clamp((Timestamp - A.Timestamp) / Span, 0.0, 1.0) : 0.0;
		OutLocation = FMath::Lerp(SnapA->Transform.GetLocation(), SnapB->Transform.GetLocation(), Alpha);
		return true;
	}
	if (SnapA || SnapB)
	{
		OutLocation = (SnapA ? SnapA : SnapB)->Transform.GetLocation();
		return true;
	}
	return false;
}

bool UHurlingReplaySubsystem::AnalyzeStrikerShot(bool bGoal, double ScoringEnd, TOptional<double> CrossingHint,
	FReplayStrikerShot& Out) const
{
	using namespace HurlingPractice;
	Out = {};
	if (BufferedCount < 2)
	{
		return false;
	}
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double End = ScoringEnd >= 0.0 ? 1.0 : -1.0;
	const double Newest = FrameAtLogicalIndex(BufferedCount - 1).Timestamp;
	const double SearchEnd = CrossingHint.IsSet()
		? FMath::Min(Newest, *CrossingHint + static_cast<double>(Tuning.StrikerViewTailSec))
		: Newest;

	// The goal-line crossing: the last frame pair (up to the search end) where the ball goes over the line.
	int32 BeforeCross = INDEX_NONE;
	for (int32 I = FindFrameIndexAtOrBefore(SearchEnd); I >= 1; --I)
	{
		const double XPrev = FrameAtLogicalIndex(I - 1).BallTransform.GetLocation().X * End;
		const double XCur = FrameAtLogicalIndex(I).BallTransform.GetLocation().X * End;
		if (XPrev < GoalLine && XCur >= GoalLine)
		{
			BeforeCross = I - 1;
			break;
		}
	}
	double Crossing = 0.0;
	if (BeforeCross != INDEX_NONE)
	{
		const FReplayFrame& A = FrameAtLogicalIndex(BeforeCross);
		const FReplayFrame& B = FrameAtLogicalIndex(BeforeCross + 1);
		const double XA = A.BallTransform.GetLocation().X * End;
		const double XB = B.BallTransform.GetLocation().X * End;
		const double Alpha = FMath::Clamp((GoalLine - XA) / FMath::Max(XB - XA, UE_SMALL_NUMBER), 0.0, 1.0);
		Crossing = FMath::Lerp(A.Timestamp, B.Timestamp, Alpha);
	}
	else
	{
		Crossing = CrossingHint.IsSet() ? FMath::Min(*CrossingHint, Newest) : Newest;
		BeforeCross = FindFrameIndexAtOrBefore(Crossing);
	}

	// The scorer launched it and nobody held it since; walk back through the flight to the frame he last held it.
	const FReplayFrame& AtCross = FrameAtLogicalIndex(BeforeCross);
	AHurlingPlayer* Scorer = AtCross.BallLauncher.Get();
	if (!IsValid(Scorer) || AtCross.BallCarrier.IsValid() || ReplayIsHeldState(AtCross.BallState))
	{
		return false;
	}
	int32 Held = BeforeCross;
	while (Held >= 0)
	{
		const FReplayFrame& F = FrameAtLogicalIndex(Held);
		if (F.BallCarrier.IsValid() || ReplayIsHeldState(F.BallState))
		{
			break;
		}
		if (F.BallLauncher.Get() != Scorer)
		{
			return false;
		}
		--Held;
	}
	if (Held < 0 || Held >= BeforeCross || FrameAtLogicalIndex(Held).BallCarrier.Get() != Scorer)
	{
		return false;
	}

	// A deflection (a post, a hurley or a keeper's parry) turns the flight sharply: it plays as a loose score instead.
	const double CosMaxTurn = FMath::Cos(FMath::DegreesToRadians(static_cast<double>(Tuning.StrikerViewDeflectionTurnDeg)));
	const double MinStepCm = static_cast<double>(Tuning.StrikerViewDeflectionMinSpeedCmS)
		/ static_cast<double>(FMath::Max(1.f, Tuning.ReplayRecordHz));
	FVector PrevStep = FVector::ZeroVector;
	for (int32 I = Held + 2; I <= BeforeCross + 1 && I < BufferedCount; ++I)
	{
		const FVector Step = (FrameAtLogicalIndex(I).BallTransform.GetLocation()
			- FrameAtLogicalIndex(I - 1).BallTransform.GetLocation()) * FVector(1.0, 1.0, 0.0);
		if (Step.Size() < MinStepCm)
		{
			continue;
		}
		if (!PrevStep.IsZero() && FVector::DotProduct(PrevStep.GetSafeNormal(), Step.GetSafeNormal()) < CosMaxTurn)
		{
			return false;
		}
		PrevStep = Step;
	}

	const FReplayFrame& HeldFrame = FrameAtLogicalIndex(Held);
	const FReplayFrame& FirstFlight = FrameAtLogicalIndex(Held + 1);
	Out.Scorer = Scorer;
	Out.ContactTimestamp = 0.5 * (HeldFrame.Timestamp + FirstFlight.Timestamp);
	Out.CrossingTimestamp = FMath::Max(Crossing, Out.ContactTimestamp);
	if (!SampleRecordedPlayer(Scorer, HeldFrame.Timestamp, Out.ContactScorerPos))
	{
		return false;
	}

	const FVector GoalCentre(End * GoalLine, 0.0, 0.0);
	const FVector LaunchFrom = FirstFlight.BallTransform.GetLocation();
	const FVector LaunchTo = SampleRecordedBall(FMath::Min(
		FirstFlight.Timestamp + static_cast<double>(Tuning.StrikerViewLaunchDirSampleSec), Out.CrossingTimestamp));
	FVector Dir = (LaunchTo - LaunchFrom).GetSafeNormal2D();
	if (Dir.IsNearlyZero())
	{
		Dir = (GoalCentre - Out.ContactScorerPos).GetSafeNormal2D();
	}
	if (Dir.IsNearlyZero())
	{
		Dir = FVector(End, 0.0, 0.0);
	}
	Out.LaunchDir = Dir;

	// A weak-side strike is one the game played with a left Strike skill overlay (AHurlingPlayer::BeginStrike). The
	// overlay is read from the snapshot nearest contact (the last held frame on a tie); only if that one has none, from the
	// nearest frame with one inside a tight pre-contact window.
	const auto OverlayAt = [this, Scorer](int32 Index) -> FName
	{
		const FReplayPlayerSnapshot* Snap = FindMatchingSnapshot(FrameAtLogicalIndex(Index).Players, INDEX_NONE, Scorer);
		return Snap ? Snap->SkillOverlayId : NAME_None;
	};
	const int32 NearestContact = FMath::Abs(FirstFlight.Timestamp - Out.ContactTimestamp)
		< FMath::Abs(HeldFrame.Timestamp - Out.ContactTimestamp) ? Held + 1 : Held;
	FName StrikeOverlay = OverlayAt(NearestContact);
	const double WeakWindow = static_cast<double>(Tuning.StrikerViewWeakSideWindowSec);
	for (int32 I = NearestContact == Held ? Held - 1 : Held; StrikeOverlay.IsNone() && I >= 0
		&& FrameAtLogicalIndex(I).Timestamp >= Out.ContactTimestamp - WeakWindow; --I)
	{
		StrikeOverlay = OverlayAt(I);
	}
	const FHurlingSkillEntry* Skill = StrikeOverlay.IsNone() ? nullptr : FHurlingSkillLibrary::Get().FindById(StrikeOverlay);
	Out.bWeakSideStrike = Skill && Skill->Category == TEXT("Strike") && Skill->SideEnum == EHurlingSkillSide::Left;
	Out.ShoulderSign = Out.bWeakSideStrike ? 1.0 : -1.0;
	Out.PostTarget = FVector(End * GoalLine, 0.0,
		static_cast<double>(bGoal ? Tuning.StrikerViewGoalTargetHeightCm : Tuning.StrikerViewPointTargetHeightCm));
	Out.bValid = true;
	return true;
}

FVector UHurlingReplaySubsystem::StrikerLensRawPosition(double ShoulderSign, double T) const
{
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	FVector ScorerPos = StrikerShot.ContactScorerPos;
	if (T < StrikerShot.ContactTimestamp)
	{
		SampleRecordedPlayer(StrikerShot.Scorer.Get(), T, ScorerPos);
	}
	const FVector& Dir = StrikerShot.LaunchDir;
	const FVector Right(-Dir.Y, Dir.X, 0.0);
	FVector Lens = ScorerPos - Dir * static_cast<double>(Tuning.StrikerViewDistanceCm)
		+ Right * (ShoulderSign * static_cast<double>(Tuning.StrikerViewShoulderOffsetCm));
	Lens.Z = static_cast<double>(Tuning.StrikerViewHeightCm);
	return Lens;
}

void UHurlingReplaySubsystem::GatherRecordedOccluders(double Timestamp, TArray<FVector>& OutOccluders) const
{
	OutOccluders.Reset();
	if (BufferedCount <= 0)
	{
		return;
	}
	const FReplayFrame& Frame = FrameAtLogicalIndex(FindFrameIndexAtOrBefore(Timestamp));
	for (const FReplayPlayerSnapshot& Snap : Frame.Players)
	{
		ReplayAddCapsuleOccluders(Snap.Player.Get(), Snap.Transform.GetLocation(), OutOccluders);
	}
	if (Frame.Officials.bHasReferee)
	{
		OutOccluders.Add(Frame.Officials.RefereeTransform.GetLocation());
	}
	for (const FReplayOfficialUmpirePose& Umpire : Frame.Officials.Umpires)
	{
		OutOccluders.Add(Umpire.Root.GetLocation());
	}
}

double UHurlingReplaySubsystem::PlannedLensClearance(double ShoulderSign, double StartT, double EndT) const
{
	double MinClear = TNumericLimits<double>::Max();
	TArray<FVector> Occluders;
	for (int32 I = FindFrameIndexAtOrBefore(StartT); I < BufferedCount && FrameAtLogicalIndex(I).Timestamp <= EndT; ++I)
	{
		const double T = FrameAtLogicalIndex(I).Timestamp;
		const FVector Lens = StrikerLensRawPosition(ShoulderSign, T);
		GatherRecordedOccluders(T, Occluders);
		for (const FVector& Occ : Occluders)
		{
			MinClear = FMath::Min(MinClear, FVector::Dist(Lens, Occ));
		}
	}
	return MinClear;
}

void UHurlingReplaySubsystem::ChooseStrikerShoulder(double StartT, double EndT)
{
	// Left shoulder by default (away from a right-handed swing); right for a weak-side strike. Flip only to clear a capsule.
	const double MinClear = static_cast<double>(UHurlCameraTuning::GetDefault().ReplayMinLensClearanceCm);
	const double Default = StrikerShot.bWeakSideStrike ? 1.0 : -1.0;
	const double DefaultClear = PlannedLensClearance(Default, StartT, EndT);
	StrikerShot.ShoulderSign = Default;
	StrikerShot.MinPlannedClearanceCm = DefaultClear;
	StrikerShot.bFlippedForOcclusion = false;
	if (DefaultClear >= MinClear)
	{
		return;
	}
	const double OtherClear = PlannedLensClearance(-Default, StartT, EndT);
	if (OtherClear > DefaultClear)
	{
		StrikerShot.ShoulderSign = -Default;
		StrikerShot.MinPlannedClearanceCm = OtherClear;
		StrikerShot.bFlippedForOcclusion = true;
	}
}

void UHurlingReplaySubsystem::BuildStrikerTrack()
{
	using namespace HurlingPractice;
	StrikerTrack.Reset();
	if (!StrikerShot.bValid)
	{
		return;
	}
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double Dt = 1.0 / static_cast<double>(FMath::Max(1.f, Tuning.ReplayRecordHz));
	const double StartT = ReplayStartTimestamp;
	const double EndT = ReplayEndTimestamp;
	const int32 Count = FMath::Max(2, FMath::CeilToInt((EndT - StartT) / Dt) + 1);
	StrikerTrack.StartTimestamp = StartT;
	StrikerTrack.SampleInterval = Dt;

	ChooseStrikerShoulder(StartT, EndT);
	const double Contact = StrikerShot.ContactTimestamp;
	const double Cross = StrikerShot.CrossingTimestamp;
	const double Sign = StrikerShot.ShoulderSign;

	// The lens dollies behind the run-up, eases to a stop and is planted from contact (no chase of the ball).
	const FVector Planted = StrikerLensRawPosition(Sign, Contact);
	TArray<double> Times;
	TArray<FVector> Delta;
	TArray<FVector> Balls;
	Times.Reserve(Count);
	Delta.Reserve(Count);
	Balls.Reserve(Count);
	for (int32 I = 0; I < Count; ++I)
	{
		const double T = FMath::Min(StartT + static_cast<double>(I) * Dt, EndT);
		Times.Add(T);
		Delta.Add(StrikerLensRawPosition(Sign, T) - Planted);
		Balls.Add(SampleRecordedBall(T));
	}
	ReplaySmoothCentredGaussian(Delta, static_cast<double>(Tuning.StrikerViewPathSmoothingSec) / Dt);
	const double EaseStart = Contact - static_cast<double>(Tuning.StrikerViewDollyEaseSec);
	StrikerTrack.CamPos.SetNum(Count);
	for (int32 I = 0; I < Count; ++I)
	{
		StrikerTrack.CamPos[I] = Planted + Delta[I] * (1.0 - ReplaySmootherStep(EaseStart, Contact, Times[I]));
	}

	// Fallback when both shoulders pass within the lens clearance: the existing guard, then the same zero-lag smoothing.
	if (StrikerShot.MinPlannedClearanceCm < static_cast<double>(Tuning.ReplayMinLensClearanceCm))
	{
		TArray<FVector> Occluders;
		for (int32 I = 0; I < Count; ++I)
		{
			GatherRecordedOccluders(Times[I], Occluders);
			StrikerTrack.CamPos[I] = ResolveLensOcclusion(StrikerTrack.CamPos[I], Balls[I], Occluders);
		}
		ReplaySmoothCentredGaussian(StrikerTrack.CamPos, static_cast<double>(Tuning.StrikerViewPathSmoothingSec) / Dt);
	}

	// Aim: the ball, pulled toward the posts (more so into the crossing), then a zero-lag tilt through the launch and apex.
	const double PostsBlendStart = Cross - static_cast<double>(Tuning.StrikerViewPostsBlendSec);
	StrikerTrack.YawDeg.Reserve(Count);
	StrikerTrack.PitchDeg.Reserve(Count);
	for (int32 I = 0; I < Count; ++I)
	{
		const FVector& Lens = StrikerTrack.CamPos[I];
		const FVector ToBall = (Balls[I] - Lens).GetSafeNormal();
		const FVector ToPosts = (StrikerShot.PostTarget - Lens).GetSafeNormal();
		const double PostsWeight = FMath::Lerp(static_cast<double>(Tuning.StrikerViewGoalBias), static_cast<double>(Tuning.StrikerViewEndPostsBias),
			FMath::SmoothStep(PostsBlendStart, Cross, Times[I]));
		FVector Aim = FMath::Lerp(ToBall, ToPosts, PostsWeight).GetSafeNormal();
		if (Aim.IsNearlyZero())
		{
			Aim = StrikerShot.LaunchDir;
		}
		const FRotator AimRot = Aim.Rotation();
		const double Yaw = StrikerTrack.YawDeg.IsEmpty()
			? static_cast<double>(AimRot.Yaw)
			: StrikerTrack.YawDeg.Last() + FMath::FindDeltaAngleDegrees(StrikerTrack.YawDeg.Last(), static_cast<double>(AimRot.Yaw));
		StrikerTrack.YawDeg.Add(Yaw);
		StrikerTrack.PitchDeg.Add(FMath::Clamp(static_cast<double>(AimRot.Pitch),
			static_cast<double>(Tuning.StrikerViewMinPitchDeg), static_cast<double>(Tuning.StrikerViewMaxPitchDeg)));
	}
	ReplaySmoothCentredGaussian(StrikerTrack.YawDeg, static_cast<double>(Tuning.StrikerViewAimSmoothingSec) / Dt);
	ReplaySmoothCentredGaussian(StrikerTrack.PitchDeg, static_cast<double>(Tuning.StrikerViewAimSmoothingSec) / Dt);

	// Lens: narrows slowly into the posts, widened wherever the ball, the scorer around contact or the posts at the end need it.
	const double MaxFov = static_cast<double>(FMath::Min(Tuning.StrikerViewMaxFovDeg, Tuning.GlobalMaxFovDeg));
	const double MinFov = FMath::Min(static_cast<double>(Tuning.StrikerViewMinFovDeg), MaxFov);
	const double Ndc = static_cast<double>(Tuning.StrikerViewFramingNdc);
	const double GoalX = StrikerShot.PostTarget.X;
	const double PostLowZ = bReplayGoal ? 0.0 : CrossbarHeight;
	const double PostHighZ = bReplayGoal ? CrossbarHeight : static_cast<double>(Tuning.StrikerViewPointTargetHeightCm);
	const FVector PostPoints[4] = {
		FVector(GoalX, -PostOffset, PostLowZ), FVector(GoalX, PostOffset, PostLowZ),
		FVector(GoalX, -PostOffset, PostHighZ), FVector(GoalX, PostOffset, PostHighZ),
	};
	const double ScorerUntil = Contact + static_cast<double>(Tuning.StrikerViewScorerFrameSec);
	const double PostsFrom = EndT - static_cast<double>(Tuning.StrikerViewPostsFrameSec);
	StrikerTrack.FovDeg.Reserve(Count);
	for (int32 I = 0; I < Count; ++I)
	{
		const FVector& Lens = StrikerTrack.CamPos[I];
		const FRotator Rot(StrikerTrack.PitchDeg[I], StrikerTrack.YawDeg[I], 0.0);
		double Required = static_cast<double>(ComputeRequiredReplayFov(Lens, Rot, Balls[I], Ndc));
		FVector ScorerPos;
		if (Times[I] <= ScorerUntil && SampleRecordedPlayer(StrikerShot.Scorer.Get(), Times[I], ScorerPos))
		{
			Required = FMath::Max(Required, static_cast<double>(ComputeRequiredReplayFov(Lens, Rot, ScorerPos, Ndc)));
		}
		if (Times[I] >= PostsFrom)
		{
			for (const FVector& Post : PostPoints)
			{
				Required = FMath::Max(Required, static_cast<double>(ComputeRequiredReplayFov(Lens, Rot, Post, Ndc)));
			}
		}
		const double Base = FMath::Lerp(static_cast<double>(Tuning.StrikerViewFovStartDeg), static_cast<double>(Tuning.StrikerViewFovEndDeg),
			FMath::SmoothStep(PostsBlendStart, Cross, Times[I]));
		StrikerTrack.FovDeg.Add(FMath::Clamp(FMath::Max(Base, Required), MinFov, MaxFov));
	}
	const double FovSigma = static_cast<double>(Tuning.StrikerViewFovSmoothingSec) / Dt;
	ReplayDilateMax(StrikerTrack.FovDeg, FMath::CeilToInt(ReplayFovDilateSigmas * FovSigma));
	ReplaySmoothCentredGaussian(StrikerTrack.FovDeg, FovSigma);
	for (double& Fov : StrikerTrack.FovDeg)
	{
		Fov = FMath::Clamp(Fov, MinFov, MaxFov);
	}
}

bool UHurlingReplaySubsystem::SampleStrikerTrack(double SampleTime, FVector& OutPos, FRotator& OutRot, float& OutFov) const
{
	if (!StrikerTrack.IsValid())
	{
		return false;
	}
	const int32 Last = StrikerTrack.CamPos.Num() - 1;
	const double U = FMath::Clamp((SampleTime - StrikerTrack.StartTimestamp) / StrikerTrack.SampleInterval, 0.0, static_cast<double>(Last));
	const int32 Index = FMath::Min(FMath::FloorToInt(U), Last - 1);
	const double Alpha = U - static_cast<double>(Index);
	OutPos = ReplaySampleCatmullRom(StrikerTrack.CamPos, Index, Alpha);
	OutRot = FRotator(ReplaySampleCatmullRom(StrikerTrack.PitchDeg, Index, Alpha), ReplaySampleCatmullRom(StrikerTrack.YawDeg, Index, Alpha), 0.0);
	OutFov = static_cast<float>(ReplaySampleCatmullRom(StrikerTrack.FovDeg, Index, Alpha));
	return true;
}

double UHurlingReplaySubsystem::GetReplaySampleTimestamp() const
{
	return FMath::Lerp(ReplayStartTimestamp, ReplayEndTimestamp, static_cast<double>(GetReplayProgress()));
}

void UHurlingReplaySubsystem::TriggerTackleReplay(const FVector& FocusPoint, const FString& Label)
{
	if (bPlayingReplay || IsReplayBypassed() || BufferedCount < 2)
	{
		return;
	}
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	// Side-on from the stand, never from behind a goal or the scorer: the tackle is the subject. A console override still
	// wins, except StrikerView, which needs a scorer.
	const bool bWasLocked = bCameraAngleLocked;
	const EHurlReplayCamAngle PrevLocked = LockedCameraAngle;
	const bool bOverrideApplies = GReplayCamOverride.IsSet() && *GReplayCamOverride != EHurlReplayCamAngle::StrikerView;
	if (!bOverrideApplies)
	{
		ActiveCameraAngle = EHurlReplayCamAngle::Broadcast;
		LockedCameraAngle = EHurlReplayCamAngle::Broadcast;
		bCameraAngleLocked = true;
	}
	StartReplay(false, FocusPoint.X >= 0.0 ? 1.0 : -1.0, FocusPoint, Tackle.TackleReplayDurationSec, Tackle.TackleReplayTimeScale,
		TOptional<double>(), false);
	bCameraAngleLocked = GReplayCamOverride.IsSet() || bWasLocked;
	if (bWasLocked && !GReplayCamOverride.IsSet())
	{
		LockedCameraAngle = PrevLocked;
	}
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
	if (bLockOverride)
	{
		LockedCameraAngle = ActiveCameraAngle;
	}
}

void UHurlingReplaySubsystem::ClearReplayCameraOverride()
{
	bCameraAngleLocked = false;
}

EHurlReplayCamAngle UHurlingReplaySubsystem::CycleReplayCameraAngle()
{
	// The manual cycle visits all four angles; the auto cycle for replays without a scorer stays on the first three.
	constexpr int32 AngleCount = static_cast<int32>(EHurlReplayCamAngle::Count);
	ActiveCameraAngle = static_cast<EHurlReplayCamAngle>((static_cast<int32>(ActiveCameraAngle) + 1) % AngleCount);
	NextCycleAngleIndex = (static_cast<int32>(ActiveCameraAngle) + 1) % AngleCount % ReplayFallbackCycleAngleCount;
	if (bCameraAngleLocked)
	{
		LockedCameraAngle = ActiveCameraAngle;
	}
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
	case EHurlReplayCamAngle::StrikerView: return TEXT("STRIKER'S VIEW");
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
	if (Token.Equals(TEXT("striker"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("strikerview"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("striker_view"), ESearchCase::IgnoreCase)
		|| Token.Equals(TEXT("3")))
	{
		OutAngle = EHurlReplayCamAngle::StrikerView;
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
	// StrikerView is solved from the recorded strike (BuildStrikerTrack); without one it stands where Broadcast does.
	case EHurlReplayCamAngle::StrikerView:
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
		ReplayAddCapsuleOccluders(Player, Player->GetActorLocation(), OutOccluders);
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

	if (ActiveCameraAngle == EHurlReplayCamAngle::StrikerView && StrikerTrack.IsValid())
	{
		// PT P8c: the striker's-eye lens was solved over the whole recording when the replay started (zero-lag tilt through the
		// launch, apex and posts), so it is sampled, not sprung, and the live central-60% FOV assist is bypassed.
		FVector LensPos = ReplayCamPos;
		FRotator LensRot(ReplayPitchDeg, ReplayYawDeg, 0.0);
		float LensFov = ReplayFovDeg;
		SampleStrikerTrack(FMath::Lerp(ReplayStartTimestamp, ReplayEndTimestamp, static_cast<double>(Progress)), LensPos, LensRot, LensFov);
		ReplayCamPos = LensPos;
		ReplayCamVel = FVector::ZeroVector;
		PreFilteredReplayCamPos = LensPos;
		PreFilteredReplayCamVel = FVector::ZeroVector;
		SmoothedCamFocus = BallPos;
		SmoothedCamFocusVel = FVector::ZeroVector;
		CamAvoidanceOffset = FVector::ZeroVector;
		CamAvoidanceVel = FVector::ZeroVector;
		ReplayYawDeg = static_cast<double>(LensRot.Yaw);
		ReplayYawVelDegS = 0.0;
		ReplayPitchDeg = static_cast<double>(LensRot.Pitch);
		ReplayPitchVelDegS = 0.0;
		ReplayFovDeg = LensFov;
		ReplayFovVel = 0.f;
		PrevSampleBallPos = BallPos;
		PrevSampleStrikerPos = StrikerPos;
		PrevSampleSubjectPos = PrimarySubjectPos;
		PrevSampleProgress = Progress;
		bCamRigInitialized = true;
		ApplyReplayCameraPose(DeltaSeconds);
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
		case EHurlReplayCamAngle::StrikerView:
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

	ApplyReplayCameraPose(DeltaSeconds);
}

void UHurlingReplaySubsystem::ApplyReplayCameraPose(float DeltaSeconds)
{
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
