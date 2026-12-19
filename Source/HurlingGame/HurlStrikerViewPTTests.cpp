#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlCameraMetrics.h"
#include "HurlCameraTuning.h"
#include "HurlPlayerCameraManager.h"
#include "HurlTackleTuning.h"
#include "HurlerAnim.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"

// PT P8c: the striker's-eye replay (HurlingGame.PT.Replay.StrikerView.*). Each test records a scripted score through the real
// replay subsystem: the scorer is given the sliotar (GiveTo) and carries it, strikes it for real (Strike, so the launcher and
// the strike are recorded), and the sliotar is flown on a gravity parabola through the goal line, where the match's score
// hook (QueueScoreReplay) is called. The replay is then played back through the real camera manager frame by frame.
// Contact and crossing are the script's own times, so both builds are judged against the same ground truth.
//
// Built with HURL_PT8C_LEGACY_RED 1 these tests compile against cbd6981 (P8b), which has no striker's view: the score hook
// there is TriggerScoreReplay at the crossing, and the replay window is its fixed ReplayDefaultDurationSec x TimeScale span.
#ifndef HURL_PT8C_LEGACY_RED
#define HURL_PT8C_LEGACY_RED 0
#endif

namespace HurlP8cStriker
{
	using namespace HurlingPractice;

#if HURL_PT8C_LEGACY_RED
	/** cbd6981 has no StrikerView; Count is never a shot's angle there. */
	constexpr EHurlReplayCamAngle P8cStrikerAngle = EHurlReplayCamAngle::Count;
#else
	constexpr EHurlReplayCamAngle P8cStrikerAngle = EHurlReplayCamAngle::StrikerView;
#endif

	/** Recording and default playback rate (Hz). */
	constexpr int32 P8cRecordFps = 60;
	constexpr int32 P8cFrameRates[] = {30, 60, 144};
	/** The scorer carries the sliotar this long before contact (s). */
	constexpr double P8cPreRollSec = 1.4;
	/** After the crossing the recording runs at most this long waiting for the replay (s). */
	constexpr double P8cMaxWaitSec = 2.0;
	constexpr double P8cZ = CapsuleHalfHeight + 2.0;
	constexpr double P8cGravityCmS2 = 980.0;
	/** A goal's sliotar stops in the net this far behind the line (cm). */
	constexpr double P8cNetDepthCm = 150.0;
	/** A deflection turns the flight through this (deg, past the 30 deg tuning). */
	constexpr double P8cDeflectTurnDeg = 40.0;
	/** Plan v2 bars. */
	constexpr double P8cLeadMinSec = 0.6;          // replay starts at or before contact - 0.6 s
	constexpr double P8cTailSec = 0.5;             // ... and shows the crossing + 0.5 s
	constexpr double P8cMinShotSec = 2.0;
	constexpr double P8cRestartDelaySec = 1.65;    // QueueMatchRestart after a score
	constexpr double P8cMinBehindCm = 350.0;
	constexpr double P8cMaxBehindCm = 500.0;
	constexpr double P8cMaxOffAxisDeg = 15.0;
	constexpr double P8cMinHeightCm = 180.0;
	constexpr double P8cMaxHeightCm = 250.0;
	constexpr double P8cMaxPlantedDriftCm = 5.0;
	constexpr double P8cMinFovDeg = 40.0;
	constexpr double P8cMaxFovDeg = 55.0;
	constexpr double P8cBallSafeMinPct = 99.0;
	constexpr double P8cLensClearanceCm = 150.0;
	/** Occlusion marker: on the default shoulder, this far outside the planned lens (cm). */
	constexpr double P8cMarkerOutsideCm = 80.0;
	/** A weak-side strike is aimed this far left of the scorer's facing (deg; the game's weak side is past -28)... */
	constexpr double P8cWeakSideAimDeg = -55.0;
	/** ... begun this long before the nominal contact (s), and must reach the game's own release within this (s). */
	constexpr double P8cWeakSideWindupSec = 0.6;
	constexpr double P8cWeakSideMaxSwingSec = 1.2;
	/** Players not in the scene stand along the far touchline, here (cm). */
	constexpr double P8cParkY = -3900.0;
	constexpr double P8cParkStartX = -6000.0;
	constexpr double P8cParkStepX = 400.0;

	/** The P8c tunables the tests read (cbd6981 has none: the plan's values stand in). */
	struct FP8cTunables
	{
		double PointTargetHeightCm = 600.0;
		double ShoulderOffsetCm = 70.0;
		double DistanceCm = 420.0;
		float TailSec = 0.5f;
		float PendingGraceSec = 0.25f;
	};

	FP8cTunables P8cTunables()
	{
		FP8cTunables Out;
#if !HURL_PT8C_LEGACY_RED
		const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
		Out.PointTargetHeightCm = Tuning.StrikerViewPointTargetHeightCm;
		Out.ShoulderOffsetCm = Tuning.StrikerViewShoulderOffsetCm;
		Out.DistanceCm = Tuning.StrikerViewDistanceCm;
		Out.TailSec = Tuning.StrikerViewTailSec;
		Out.PendingGraceSec = Tuning.StrikerViewPendingGraceSec;
#endif
		return Out;
	}

	UWorld* P8cFindWorld()
	{
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (UWorld* W = Ctx.World(); W && W->IsGameWorld() && W->HasBegunPlay())
			{
				return W;
			}
		}
		return nullptr;
	}

	struct FP8cCase
	{
		const TCHAR* Name = TEXT("");
		bool bGoal = false;
		FVector ContactPos = FVector::ZeroVector;  // scorer at contact
		FVector RunVel = FVector::ZeroVector;      // his run-up
		FVector CrossAt = FVector::ZeroVector;     // where the sliotar crosses the goal line (+X end)
		double FlightSec = 1.0;
		double TurnAtSec = -1.0;                   // > 0: the flight is deflected this far into it
		bool bLoose = false;                       // the sliotar is let go loose (no strike, no launcher)
	};

	const FP8cCase& P8cGoal13()
	{
		static const FP8cCase Case{TEXT("13 m goal"), true, FVector(GoalLine - 1300.0, 150.0, P8cZ), FVector(450.0, 0.0, 0.0),
			FVector(GoalLine, -90.0, 110.0), 0.42};
		return Case;
	}
	const FP8cCase& P8cPoint45()
	{
		static const FP8cCase Case{TEXT("45 m point"), false, FVector(GoalLine - 4500.0, -900.0, P8cZ), FVector::ZeroVector,
			FVector(GoalLine, -60.0, 650.0), 1.7};
		return Case;
	}
	const FP8cCase& P8cPoint90()
	{
		static const FP8cCase Case{TEXT("90 m point"), false, FVector(GoalLine - 9000.0, 700.0, P8cZ), FVector(380.0, -40.0, 0.0),
			FVector(GoalLine, 80.0, 850.0), 3.2};
		return Case;
	}

	struct FP8cRig
	{
		AHurlingPracticeController* PC = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlPlayerCameraManager* CamMgr = nullptr;
		AHurlingSliotar* Ball = nullptr;
		UHurlingReplaySubsystem* Replay = nullptr;
		AHurlingPlayer* Scorer = nullptr;
		AHurlingPlayer* Marker = nullptr;
		TArray<AHurlingPlayer*> All;
		TArray<FTransform> Saved;
		bool bPrevAllow = false;
	};

	bool P8cGetRig(FAutomationTestBase& Test, FP8cRig& Out)
	{
		UWorld* W = P8cFindWorld();
		Out.PC = W ? W->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
		Out.Mode = W ? W->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		Out.CamMgr = Out.PC ? Cast<AHurlPlayerCameraManager>(Out.PC->PlayerCameraManager) : nullptr;
		Out.Ball = Out.Mode ? Out.Mode->GetSliotar() : nullptr;
		Out.Replay = W ? W->GetSubsystem<UHurlingReplaySubsystem>() : nullptr;
		if (Out.Mode && Out.PC && Out.Mode->GetMatchTeam(true).Num() < 11)
		{
			Out.Mode->SetDrill(*Out.PC, EPracticeDrill::Match);
		}
		if (Out.Mode)
		{
			for (bool bHome : {true, false})
			{
				for (AHurlingPlayer* P : Out.Mode->GetMatchTeam(bHome))
				{
					if (IsValid(P))
					{
						Out.All.Add(P);
						Out.Saved.Add(P->GetActorTransform());
					}
				}
			}
			const auto& Home = Out.Mode->GetMatchTeam(true);
			const auto& Away = Out.Mode->GetMatchTeam(false);
			Out.Scorer = Home.Num() > 13 ? Home[13].Get() : nullptr;
			Out.Marker = Away.Num() > 5 ? Away[5].Get() : nullptr;
		}
		if (!Test.TestTrue(TEXT("Striker's-view rig: world, controller, camera manager, sliotar, replay subsystem, scorer and marker"),
			Out.PC && Out.CamMgr && Out.Ball && Out.Replay && Out.Scorer && Out.Marker))
		{
			return false;
		}
		Out.bPrevAllow = Out.Replay->GetAllowInAutomation();
		Out.Replay->SetAllowInAutomation(true);
		Out.Replay->ResetBuffer();
		Out.Replay->ClearReplayCameraOverride();
		return true;
	}

	void P8cPlace(AHurlingPlayer& Player, const FVector& Pos, double Yaw = 0.0)
	{
		Player.SetActorLocationAndRotation(Pos, FRotator(0.0, Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
		if (auto* Move = Player.GetCharacterMovement())
		{
			Move->Velocity = FVector::ZeroVector;
		}
	}

	void P8cSetAction(AHurlingPlayer& Player, EHurlerClip Action)
	{
		if (USkeletalMeshComponent* MeshComp = Player.GetMesh())
		{
			if (UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(MeshComp->GetAnimInstance()))
			{
				FHurlerPoseInput Pose = Anim->GetInput();
				Pose.Action = Action;
				Pose.ActionWeight = Action == EHurlerClip::None ? 0.f : 1.f;
				Anim->SetInput(Pose);
			}
		}
	}

	/** A clean scorer: no strike, overlay, recovery or contact left from an earlier recording (the world does not tick
	 *  inside a test, so nothing else clears them). */
	void P8cClearStrike(AHurlingPlayer& Scorer)
	{
		Scorer.ResetAt(Scorer.GetActorTransform());
	}

	void P8cRestore(FP8cRig& Rig)
	{
		Rig.Replay->SkipReplay();
		Rig.Replay->ResetBuffer();
		Rig.Replay->SetAllowInAutomation(Rig.bPrevAllow);
		Rig.Ball->PlaceLoose(FVector(0.0, 0.0, BallRadius));
		P8cClearStrike(*Rig.Scorer);
		for (int32 I = 0; I < Rig.All.Num(); ++I)
		{
			P8cSetAction(*Rig.All[I], EHurlerClip::None);
			Rig.All[I]->SetActorTransform(Rig.Saved[I], false, nullptr, ETeleportType::TeleportPhysics);
		}
	}

	/** The replay's recording window; cbd6981 has no getters, so its fixed span ending at the trigger is rebuilt. */
	void P8cReplayWindow(const UHurlingReplaySubsystem& Replay, double& OutStart, double& OutEnd)
	{
#if HURL_PT8C_LEGACY_RED
		TArray<double> Stamps;
		Replay.GetRecordedFrameTimestamps(Stamps);
		const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
		OutEnd = Stamps.IsEmpty() ? 0.0 : Stamps.Last();
		const double Span = FMath::Min(OutEnd - (Stamps.IsEmpty() ? 0.0 : Stamps[0]),
			static_cast<double>(Tuning.ReplayDefaultDurationSec) * static_cast<double>(Tuning.ReplayDefaultTimeScale));
		OutStart = OutEnd - Span;
#else
		OutStart = Replay.GetReplayStartTimestamp();
		OutEnd = Replay.GetReplayEndTimestamp();
#endif
	}

	void P8cQueue(UHurlingReplaySubsystem& Replay, bool bGoal, const FVector& Focus)
	{
#if HURL_PT8C_LEGACY_RED
		Replay.TriggerScoreReplay(bGoal, 1.0, Focus);
#else
		Replay.QueueScoreReplay(bGoal, 1.0, Focus);
#endif
	}

	void P8cTickPending(UHurlingReplaySubsystem& Replay, float Dt)
	{
#if !HURL_PT8C_LEGACY_RED
		Replay.TickPendingScoreReplay(Dt);
#endif
	}

	bool P8cHasPending(const UHurlingReplaySubsystem& Replay)
	{
#if HURL_PT8C_LEGACY_RED
		return false;
#else
		return Replay.HasPendingScoreReplay();
#endif
	}

	enum class EP8cTrigger : uint8
	{
		Queue,       // the match's score hook at the crossing
		None,        // record only
	};

	struct FP8cRecording
	{
		double ContactT = 0.0;     // the strike, between the last held and the first flight sample (recording time)
		double CrossT = 0.0;       // the goal-line crossing
		FVector LaunchDir = FVector::ForwardVector;
		FVector ScorerAtContact = FVector::ZeroVector;
		double StartedAtT = -1.0;  // recording time when the replay began playing (-1 = never)
		bool bPlayedBeforeTail = false;
		FName StrikeSkill;         // the scorer's skill overlay at contact
		bool bStrikeAccepted = false;
		bool bReleasedByGame = false; // WeakSide: the game's own swing reached contact and launched the sliotar
	};

	FVector P8cScorerAt(const FP8cCase& Case, double TimeFromContact)
	{
		// He runs in, then follows through at a third of the pace.
		const double Scale = TimeFromContact <= 0.0 ? 1.0 : (1.0 / 3.0);
		return Case.ContactPos + Case.RunVel * (TimeFromContact * Scale);
	}

	/**
	 * Records Case at P8cRecordFps: carry, real strike at P8cPreRollSec, parabola through the line, then (Trigger = Queue) the
	 * score hook at the crossing and recording on until the replay starts. Everyone else is parked on the far touchline;
	 * Marker (if set) stands at MarkerPos throughout. WeakSide has the scorer begin a real strike P8cWeakSideWindupSec before
	 * the nominal contact, aimed P8cWeakSideAimDeg off his facing, so the game picks its weak-side skill overlay; he is then
	 * ticked through the swing, and the frame the game releases the sliotar is the contact (its flight stays scripted).
	 */
	FP8cRecording P8cRecord(FP8cRig& Rig, const FP8cCase& Case, EP8cTrigger Trigger, bool bWeakSide = false,
		const FVector* MarkerPos = nullptr, double MaxSec = -1.0)
	{
		FP8cRecording Rec;
		Rig.Replay->ResetBuffer();
		P8cClearStrike(*Rig.Scorer);
		for (int32 I = 0; I < Rig.All.Num(); ++I)
		{
			P8cSetAction(*Rig.All[I], EHurlerClip::None);
			if (Rig.All[I] != Rig.Scorer)
			{
				P8cPlace(*Rig.All[I], FVector(P8cParkStartX + P8cParkStepX * I, P8cParkY, P8cZ));
			}
		}
		if (MarkerPos)
		{
			P8cPlace(*Rig.Marker, *MarkerPos);
		}

		const double RunYaw = Case.RunVel.IsNearlyZero() ? (Case.CrossAt - Case.ContactPos).Rotation().Yaw : Case.RunVel.Rotation().Yaw;
		P8cPlace(*Rig.Scorer, P8cScorerAt(Case, -P8cPreRollSec), RunYaw);
		Rig.Ball->PlaceLoose(Rig.Scorer->GetActorLocation() + FVector(40.0, 0.0, 0.0));
		Rig.Ball->GiveTo(*Rig.Scorer);

		const auto& Home = Rig.Mode->GetMatchTeam(true);
		const auto& Away = Rig.Mode->GetMatchTeam(false);
		const float Dt = 1.f / static_cast<float>(P8cRecordFps);
		int32 StrikeStep = FMath::RoundToInt(P8cPreRollSec * P8cRecordFps);
		const int32 WindupStep = StrikeStep - FMath::RoundToInt(P8cWeakSideWindupSec * P8cRecordFps);
		const int32 LastSwingStep = WindupStep + FMath::RoundToInt(P8cWeakSideMaxSwingSec * P8cRecordFps);
		bool bSwinging = false;
		const double TotalSec = MaxSec > 0.0 ? MaxSec : P8cPreRollSec + Case.FlightSec + P8cMaxWaitSec;
		const int32 MaxSteps = FMath::CeilToInt(TotalSec * P8cRecordFps);
		const FVector Gravity(0.0, 0.0, -P8cGravityCmS2);
		FVector Origin = FVector::ZeroVector;
		FVector Vel0 = FVector::ZeroVector;
		bool bQueued = false;
		const double StepSec = 1.0 / static_cast<double>(P8cRecordFps);
		for (int32 Step = 0; Step < MaxSteps; ++Step)
		{
			const double T = Step * StepSec;
			const double FromContact = (Step - StrikeStep) * StepSec;
			P8cPlace(*Rig.Scorer, P8cScorerAt(Case, FromContact), RunYaw);
			if (bWeakSide && Step == WindupStep)
			{
				// The game's own strike: TryAIShot queues it, and ticking the hurler begins the swing (which picks the skill
				// overlay for the aim), tosses and releases the sliotar at the swing's contact.
				const FVector Aim = Rig.Scorer->GetActorForwardVector().RotateAngleAxis(P8cWeakSideAimDeg, FVector::UpVector);
				Rec.bStrikeAccepted = Rig.Scorer->TryAIShot(Aim, 1.f, Case.bGoal);
				bSwinging = Rec.bStrikeAccepted;
			}
			if (bSwinging)
			{
				static_cast<AActor*>(Rig.Scorer)->Tick(Dt);
				P8cPlace(*Rig.Scorer, P8cScorerAt(Case, FromContact), RunYaw);
				Rec.bReleasedByGame = Rig.Ball->GetCarrier() != Rig.Scorer && Rig.Ball->GetLauncher() == Rig.Scorer;
				if (Rec.bReleasedByGame || Step >= LastSwingStep)
				{
					bSwinging = false;
					StrikeStep = Step;
				}
				else if (Step >= StrikeStep)
				{
					StrikeStep = Step + 1;
				}
			}
			if (Step < StrikeStep)
			{
				if (!bSwinging)
				{
					Rig.Ball->MoveWithCarrier(*Rig.Scorer, false);
				}
			}
			else if (Step == StrikeStep)
			{
				if (!Rec.bReleasedByGame)
				{
					Rig.Ball->MoveWithCarrier(*Rig.Scorer, false);
				}
				Origin = Rig.Ball->GetActorLocation();
				Vel0 = (Case.CrossAt - Origin) / Case.FlightSec - Gravity * (0.5 * Case.FlightSec);
				Rec.ContactT = T - 0.5 * StepSec;
				Rec.CrossT = T + Case.FlightSec;
				Rec.LaunchDir = Vel0.GetSafeNormal2D();
				Rec.ScorerAtContact = Rig.Scorer->GetActorLocation();
				Rec.StrikeSkill = Rig.Scorer->GetActiveSkillId();
				if (Case.bLoose)
				{
					Rig.Ball->PlaceLoose(Origin);
				}
				else if (!Rec.bReleasedByGame)
				{
					Rig.Ball->Strike(Vel0, 1.f, Case.bGoal);
				}
			}
			else
			{
				double Flight = FromContact;
				FVector V = Vel0;
				FVector From = Origin;
				if (Case.TurnAtSec > 0.0 && Flight > Case.TurnAtSec)
				{
					// Deflected: the horizontal flight turns through P8cDeflectTurnDeg.
					From = Origin + Vel0 * Case.TurnAtSec + Gravity * (0.5 * Case.TurnAtSec * Case.TurnAtSec);
					const FVector VAt = Vel0 + Gravity * Case.TurnAtSec;
					const FVector H = FVector(VAt.X, VAt.Y, 0.0).RotateAngleAxis(P8cDeflectTurnDeg, FVector::UpVector);
					V = FVector(H.X, H.Y, VAt.Z);
					Flight -= Case.TurnAtSec;
				}
				FVector Pos = From + V * Flight + Gravity * (0.5 * Flight * Flight);
				if (Case.bGoal && Pos.X > GoalLine + P8cNetDepthCm)
				{
					Pos.X = GoalLine + P8cNetDepthCm;
				}
				Pos.Z = FMath::Max(Pos.Z, BallRadius);
				Rig.Ball->SetActorLocation(Pos, false, nullptr, ETeleportType::TeleportPhysics);
			}
			if (Trigger == EP8cTrigger::Queue && !bQueued && Step > StrikeStep && Rig.Ball->GetActorLocation().X >= GoalLine)
			{
				bQueued = true;
				P8cQueue(*Rig.Replay, Case.bGoal, FVector(GoalLine, 0.0, Case.bGoal ? 130.0 : 420.0));
				if (Rig.Replay->IsPlayingReplay())
				{
					Rec.StartedAtT = T;
					Rec.bPlayedBeforeTail = true;
					break;
				}
			}
			Rig.Replay->RecordFrame(Dt, Rig.Ball, Home, Away);
			if (bQueued)
			{
				P8cTickPending(*Rig.Replay, Dt);
				if (Rig.Replay->IsPlayingReplay())
				{
					Rec.StartedAtT = T;
					Rec.bPlayedBeforeTail = T < Rec.CrossT + P8cTailSec - StepSec;
					break;
				}
			}
		}
		return Rec;
	}

	struct FP8cSample
	{
		double PlayT = 0.0;
		double SampleT = 0.0;
		EHurlReplayCamAngle Angle = EHurlReplayCamAngle::Broadcast;
		FVector CamLoc = FVector::ZeroVector;
		FRotator CamRot = FRotator::ZeroRotator;
		float Fov = 0.f;
		float Aspect = 16.f / 9.f;
		bool bBallSafe = false;
		bool bScorerSafe = false;
		bool bPostsSafe = false;
		double MinClearCm = 0.0;
	};

	/** Plays the running replay at Fps through the camera manager, sampling every frame (and the telemetry for the metrics). */
	void P8cPlay(FP8cRig& Rig, const FP8cCase& Case, int32 Fps, TArray<FP8cSample>& Out,
		TArray<FHurlCameraTelemetrySample>* OutTelemetry = nullptr)
	{
		Out.Reset();
		double WinStart = 0.0, WinEnd = 0.0;
		P8cReplayWindow(*Rig.Replay, WinStart, WinEnd);
		const float Dt = 1.f / static_cast<float>(Fps);
		const double GoalX = GoalLine;
		const double LowZ = Case.bGoal ? 0.0 : CrossbarHeight;
		const double HighZ = Case.bGoal ? CrossbarHeight : P8cTunables().PointTargetHeightCm;
		const FVector Posts[4] = {
			FVector(GoalX, -PostOffset, LowZ), FVector(GoalX, PostOffset, LowZ), FVector(GoalX, -PostOffset, HighZ), FVector(GoalX, PostOffset, HighZ)};
		const int32 MaxFrames = FMath::CeilToInt(14.0 * Fps);
		EHurlReplayCamAngle PrevAngle = Rig.Replay->GetActiveReplayCameraAngle();
		for (int32 Frame = 0; Frame < MaxFrames && Rig.Replay->IsPlayingReplay(); ++Frame)
		{
			if (Frame > 0)
			{
				Rig.Replay->TickReplay(Dt, Rig.PC);
			}
			if (!Rig.Replay->IsPlayingReplay())
			{
				break;
			}
			Rig.PC->UpdateCameraManager(Dt);
			const FMinimalViewInfo& POV = Rig.CamMgr->GetCameraCacheView();
			FP8cSample S;
			S.PlayT = static_cast<double>(Frame) / Fps;
			S.SampleT = FMath::Lerp(WinStart, WinEnd, static_cast<double>(Rig.Replay->GetReplayProgress()));
			S.Angle = Rig.Replay->GetActiveReplayCameraAngle();
			S.CamLoc = POV.Location;
			S.CamRot = POV.Rotation;
			S.Fov = POV.FOV;
			S.Aspect = POV.bConstrainAspectRatio ? POV.AspectRatio : Rig.CamMgr->ResolveViewportAspectRatio();
			FVector2D UV;
			S.bBallSafe = HurlCameraMetrics::IsInsideSafeFrame(UV, AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
				Rig.Ball->GetActorLocation(), S.CamLoc, S.CamRot, S.Fov, S.Aspect, UV));
			S.bScorerSafe = HurlCameraMetrics::IsInsideSafeFrame(UV, AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
				Rig.Scorer->GetActorLocation(), S.CamLoc, S.CamRot, S.Fov, S.Aspect, UV));
			S.bPostsSafe = true;
			for (const FVector& Post : Posts)
			{
				S.bPostsSafe &= HurlCameraMetrics::IsInsideSafeFrame(UV, AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
					Post, S.CamLoc, S.CamRot, S.Fov, S.Aspect, UV));
			}
			S.MinClearCm = TNumericLimits<double>::Max();
			for (const AHurlingPlayer* P : Rig.All)
			{
				const FVector C = P->GetActorLocation();
				S.MinClearCm = FMath::Min(S.MinClearCm, FMath::Min(FVector::Dist(S.CamLoc, C),
					FVector::Dist(S.CamLoc, C + FVector(0.0, 0.0, CapsuleHalfHeight * 0.85))));
			}
			Out.Add(S);
			if (OutTelemetry)
			{
				FHurlCameraTelemetrySample T;
				T.TimeSec = S.PlayT;
				T.DeltaSec = Dt;
				T.Location = S.CamLoc;
				T.Rotation = S.CamRot;
				T.FovDeg = S.Fov;
				T.Aspect = S.Aspect;
				T.bReplay = true;
				T.bCut = Frame == 0 || S.Angle != PrevAngle;
				T.bBallInFront = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
					Rig.Ball->GetActorLocation(), S.CamLoc, S.CamRot, S.Fov, S.Aspect, T.BallUV);
				T.ReplayMinOccluderDistCm = static_cast<float>(S.MinClearCm);
				OutTelemetry->Add(T);
			}
			PrevAngle = S.Angle;
		}
	}

	/** The striker's-view samples (cbd6981 has none, so there every sample stands in for the report). */
	TArray<const FP8cSample*> P8cShotSamples(const TArray<FP8cSample>& Samples)
	{
		TArray<const FP8cSample*> Out;
		for (const FP8cSample& S : Samples)
		{
			if (S.Angle == P8cStrikerAngle || HURL_PT8C_LEGACY_RED)
			{
				Out.Add(&S);
			}
		}
		return Out;
	}

	const FP8cSample* P8cSampleNear(const TArray<const FP8cSample*>& Shot, double SampleT)
	{
		const FP8cSample* Best = nullptr;
		for (const FP8cSample* S : Shot)
		{
			if (!Best || FMath::Abs(S->SampleT - SampleT) < FMath::Abs(Best->SampleT - SampleT))
			{
				Best = S;
			}
		}
		return Best;
	}

	struct FP8cGeometry
	{
		double BehindCm = 0.0;
		double OffAxisDeg = 0.0;
		double HeightCm = 0.0;
		double LateralCm = 0.0;     // < 0: over his left shoulder
		double DriftCm = 0.0;       // lens movement from contact on
	};

	FP8cGeometry P8cMeasureLens(const FP8cRecording& Rec, const TArray<const FP8cSample*>& Shot)
	{
		FP8cGeometry G;
		const FP8cSample* AtContact = P8cSampleNear(Shot, Rec.ContactT);
		if (!AtContact)
		{
			return G;
		}
		const FVector ToScorer = (Rec.ScorerAtContact - AtContact->CamLoc) * FVector(1.0, 1.0, 0.0);
		const FVector Right(-Rec.LaunchDir.Y, Rec.LaunchDir.X, 0.0);
		G.BehindCm = FVector::DotProduct(ToScorer, Rec.LaunchDir);
		G.LateralCm = -FVector::DotProduct(ToScorer, Right);
		G.OffAxisDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(ToScorer.GetSafeNormal(), Rec.LaunchDir), -1.0, 1.0)));
		G.HeightCm = AtContact->CamLoc.Z;
		for (const FP8cSample* S : Shot)
		{
			if (S->SampleT >= Rec.ContactT)
			{
				G.DriftCm = FMath::Max(G.DriftCm, FVector::Dist(S->CamLoc, AtContact->CamLoc));
			}
		}
		return G;
	}

	/** Records Case with the score hook and plays it at Fps. False (with a failure) if the replay never started. */
	bool P8cRun(FAutomationTestBase& Test, FP8cRig& Rig, const FP8cCase& Case, int32 Fps, FP8cRecording& OutRec,
		TArray<FP8cSample>& OutSamples, bool bWeakSide = false, const FVector* MarkerPos = nullptr,
		TArray<FHurlCameraTelemetrySample>* OutTelemetry = nullptr)
	{
		OutRec = P8cRecord(Rig, Case, EP8cTrigger::Queue, bWeakSide, MarkerPos);
		if (!Test.TestTrue(FString::Printf(TEXT("%s: the score replay started"), Case.Name), Rig.Replay->IsPlayingReplay()))
		{
			return false;
		}
		P8cPlay(Rig, Case, Fps, OutSamples, OutTelemetry);
		return true;
	}
}

using namespace HurlP8cStriker;

// ============================================================================================================
// ShotPlan: a score with a recorded strike opens on StrikerView, from <= contact - 0.6 s through the crossing (+ tail);
// a short goal is slowed to >= 2 s; a loose or deflected score keeps the legacy plan.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8cStrikerShotPlanTest, "HurlingGame.PT.Replay.StrikerView.ShotPlan",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8cStrikerShotPlanTest::RunTest(const FString&)
{
	FP8cRig Rig;
	if (!P8cGetRig(*this, Rig))
	{
		return false;
	}
	for (const FP8cCase* Case : {&P8cGoal13(), &P8cPoint45(), &P8cPoint90()})
	{
		const FP8cRecording Rec = P8cRecord(Rig, *Case, EP8cTrigger::Queue);
		if (!TestTrue(FString::Printf(TEXT("%s: the score replay started"), Case->Name), Rig.Replay->IsPlayingReplay()))
		{
			continue;
		}
		double WinStart = 0.0, WinEnd = 0.0;
		P8cReplayWindow(*Rig.Replay, WinStart, WinEnd);
		const TArray<FReplayShotSegment> Plan = Rig.Replay->GetShotPlan();
		const double Scale = Rig.Replay->GetActiveTimeScale();
		const double Total = Plan.IsEmpty() ? 0.0 : Plan.Last().EndPlaybackSec;
		FString PlanText;
		for (const FReplayShotSegment& Seg : Plan)
		{
			PlanText += FString::Printf(TEXT("[%s %.2f-%.2f s] "), UHurlingReplaySubsystem::GetReplayCameraAngleName(Seg.Angle),
				Seg.StartPlaybackSec, Seg.EndPlaybackSec);
		}
		AddInfo(FString::Printf(TEXT("[P8c ShotPlan %s] contact %.3f s, crossing %.3f s (flight %.2f s); replay records %.3f-%.3f s "
			"(contact - %.2f s .. crossing + %.2f s), speed %.3fx, %.2f s long, started %.3f s after the crossing; plan %s"),
			Case->Name, Rec.ContactT, Rec.CrossT, Rec.CrossT - Rec.ContactT, WinStart, WinEnd, Rec.ContactT - WinStart, WinEnd - Rec.CrossT,
			Scale, Total, Rec.StartedAtT - Rec.CrossT, *PlanText));

		TestTrue(FString::Printf(TEXT("%s: the replay opens on Striker's View"), Case->Name),
			!Plan.IsEmpty() && Plan[0].Angle == P8cStrikerAngle);
		TestTrue(FString::Printf(TEXT("%s: the contact is shown (replay starts %.2f s before it, >= %.1f s)"), Case->Name,
			Rec.ContactT - WinStart, P8cLeadMinSec), WinStart <= Rec.ContactT - P8cLeadMinSec + 1e-3);
		TestTrue(FString::Printf(TEXT("%s: the tail is shown (replay ends %.2f s after the crossing, >= %.1f s)"), Case->Name,
			WinEnd - Rec.CrossT, P8cTailSec), WinEnd >= Rec.CrossT + P8cTailSec - 1.0 / P8cRecordFps);
		if (!Plan.IsEmpty())
		{
			const double CrossPlay = (Rec.CrossT - WinStart) / Scale;
			TestTrue(FString::Printf(TEXT("%s: Striker's View holds to the crossing (%.2f s, crossing at %.2f s)"), Case->Name,
				Plan[0].EndPlaybackSec, CrossPlay), Plan[0].EndPlaybackSec >= CrossPlay - 0.05);
			for (const FReplayShotSegment& Seg : Plan)
			{
				TestTrue(FString::Printf(TEXT("%s: shot %s lasts %.2f s >= %.1f s"), Case->Name,
					UHurlingReplaySubsystem::GetReplayCameraAngleName(Seg.Angle), Seg.EndPlaybackSec - Seg.StartPlaybackSec, P8cMinShotSec),
					Seg.EndPlaybackSec - Seg.StartPlaybackSec >= P8cMinShotSec - 1e-3);
			}
			if (Plan.Num() == 1)
			{
				TestTrue(FString::Printf(TEXT("%s: the sole Striker's View shot holds through the tail"), Case->Name),
					FMath::IsNearlyEqual(Plan[0].EndPlaybackSec, static_cast<float>(Total), 1e-3f));
			}
			else
			{
				TestTrue(FString::Printf(TEXT("%s: the only other shot is Behind Goal, cut at the crossing"), Case->Name),
					Plan.Num() == 2 && Plan[1].Angle == EHurlReplayCamAngle::BehindGoal && FMath::Abs(Plan[0].EndPlaybackSec - CrossPlay) < 0.05);
			}
		}
		TestTrue(FString::Printf(TEXT("%s: the replay waits for the tail and starts inside the %.2f s restart delay (%.2f s)"),
			Case->Name, P8cRestartDelaySec, Rec.StartedAtT - Rec.CrossT),
			!Rec.bPlayedBeforeTail && Rec.StartedAtT - Rec.CrossT < P8cRestartDelaySec);
		if (Case == &P8cGoal13())
		{
			TestTrue(FString::Printf(TEXT("13 m goal: a sole Striker's View shot of %.2f s >= %.1f s"), Total, P8cMinShotSec),
				Plan.Num() == 1 && Total >= P8cMinShotSec);
		}
		Rig.Replay->SkipReplay();
	}

	// A deflected score (the flight turns off a post or hurley) and a loose ball keep the legacy plan.
	FP8cCase Deflected = P8cPoint45();
	Deflected.Name = TEXT("deflected 45 m point");
	Deflected.TurnAtSec = 1.2;
	Deflected.CrossAt = FVector(GoalLine, -60.0, 650.0);
	P8cRecord(Rig, Deflected, EP8cTrigger::Queue);
	const bool bDeflectedPlays = Rig.Replay->IsPlayingReplay();
	bool bDeflectedLegacy = bDeflectedPlays;
	for (const FReplayShotSegment& Seg : Rig.Replay->GetShotPlan())
	{
		bDeflectedLegacy &= Seg.Angle != P8cStrikerAngle;
	}
	TestTrue(TEXT("A deflected score replays without Striker's View"), bDeflectedLegacy);
	Rig.Replay->SkipReplay();

	FP8cCase Loose = P8cPoint45();
	Loose.Name = TEXT("loose ball");
	Loose.bLoose = true;
	P8cRecord(Rig, Loose, EP8cTrigger::Queue);
	bool bLooseLegacy = Rig.Replay->IsPlayingReplay() && Rig.Replay->GetShotPlan().Num() >= 1;
	for (const FReplayShotSegment& Seg : Rig.Replay->GetShotPlan())
	{
		bLooseLegacy &= Seg.Angle != P8cStrikerAngle;
	}
	TestTrue(TEXT("A loose ball over the line (no launcher) replays without Striker's View"), bLooseLegacy);

	P8cRestore(Rig);
	return true;
}

// ============================================================================================================
// Placement: 3.5-5 m behind the scorer along the launch (within 15 deg), 1.8-2.5 m up, over his left shoulder, planted
// from contact.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8cStrikerPlacementTest, "HurlingGame.PT.Replay.StrikerView.Placement",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8cStrikerPlacementTest::RunTest(const FString&)
{
	FP8cRig Rig;
	if (!P8cGetRig(*this, Rig))
	{
		return false;
	}
	for (const FP8cCase* Case : {&P8cGoal13(), &P8cPoint45(), &P8cPoint90()})
	{
		FP8cRecording Rec;
		TArray<FP8cSample> Samples;
		if (!P8cRun(*this, Rig, *Case, P8cRecordFps, Rec, Samples))
		{
			continue;
		}
		const TArray<const FP8cSample*> Shot = P8cShotSamples(Samples);
		const FP8cGeometry G = P8cMeasureLens(Rec, Shot);
		AddInfo(FString::Printf(TEXT("[P8c Placement %s] lens at contact: %.0f cm behind, %.1f deg off the launch, %.0f cm up, "
			"%.0f cm %s of his line; drift from contact %.2f cm"), Case->Name, G.BehindCm, G.OffAxisDeg, G.HeightCm,
			FMath::Abs(G.LateralCm), G.LateralCm < 0.0 ? TEXT("left") : TEXT("right"), G.DriftCm));
		TestTrue(FString::Printf(TEXT("%s: Striker's View is on screen"), Case->Name),
			Samples.ContainsByPredicate([](const FP8cSample& S) { return S.Angle == P8cStrikerAngle; }));
		TestTrue(FString::Printf(TEXT("%s: lens %.0f cm behind the scorer (%.0f-%.0f)"), Case->Name, G.BehindCm, P8cMinBehindCm, P8cMaxBehindCm),
			G.BehindCm >= P8cMinBehindCm && G.BehindCm <= P8cMaxBehindCm);
		TestTrue(FString::Printf(TEXT("%s: lens %.1f deg off the launch (<= %.0f)"), Case->Name, G.OffAxisDeg, P8cMaxOffAxisDeg),
			G.OffAxisDeg <= P8cMaxOffAxisDeg);
		TestTrue(FString::Printf(TEXT("%s: lens %.0f cm up (%.0f-%.0f)"), Case->Name, G.HeightCm, P8cMinHeightCm, P8cMaxHeightCm),
			G.HeightCm >= P8cMinHeightCm && G.HeightCm <= P8cMaxHeightCm);
		TestTrue(FString::Printf(TEXT("%s: lens over his left shoulder (%.0f cm)"), Case->Name, G.LateralCm), G.LateralCm < 0.0);
		TestTrue(FString::Printf(TEXT("%s: lens planted from contact (drift %.2f cm <= %.0f)"), Case->Name, G.DriftCm, P8cMaxPlantedDriftCm),
			G.DriftCm <= P8cMaxPlantedDriftCm);
		Rig.Replay->SkipReplay();
	}
	P8cRestore(Rig);
	return true;
}

// ============================================================================================================
// ArcFraming: the ball in the 85 % frame on >= 99 % of Striker's View frames, the scorer framed at contact, the posts
// framed at the end, the lens 40-55 deg.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8cStrikerArcFramingTest, "HurlingGame.PT.Replay.StrikerView.ArcFraming",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8cStrikerArcFramingTest::RunTest(const FString&)
{
	FP8cRig Rig;
	if (!P8cGetRig(*this, Rig))
	{
		return false;
	}
	for (const FP8cCase* Case : {&P8cGoal13(), &P8cPoint45(), &P8cPoint90()})
	{
		FP8cRecording Rec;
		TArray<FP8cSample> Samples;
		if (!P8cRun(*this, Rig, *Case, P8cRecordFps, Rec, Samples))
		{
			continue;
		}
		const TArray<const FP8cSample*> Shot = P8cShotSamples(Samples);
		int32 BallHits = 0;
		float MinFov = TNumericLimits<float>::Max(), MaxFov = 0.f;
		double MaxPitch = -90.0;
		for (const FP8cSample* S : Shot)
		{
			BallHits += S->bBallSafe ? 1 : 0;
			MinFov = FMath::Min(MinFov, S->Fov);
			MaxFov = FMath::Max(MaxFov, S->Fov);
			MaxPitch = FMath::Max(MaxPitch, static_cast<double>(S->CamRot.Pitch));
		}
		const double BallPct = Shot.IsEmpty() ? 0.0 : 100.0 * BallHits / Shot.Num();
		const FP8cSample* AtContact = P8cSampleNear(Shot, Rec.ContactT);
		const FP8cSample* AtEnd = Shot.IsEmpty() ? nullptr : Shot.Last();
		AddInfo(FString::Printf(TEXT("[P8c ArcFraming %s] %d Striker's View frames: ball in the 85%% frame %.2f%%, scorer framed at "
			"contact %s, posts framed at the end %s, lens %.1f-%.1f deg, highest tilt %.1f deg"), Case->Name, Shot.Num(), BallPct,
			AtContact && AtContact->bScorerSafe ? TEXT("yes") : TEXT("NO"), AtEnd && AtEnd->bPostsSafe ? TEXT("yes") : TEXT("NO"),
			MinFov, MaxFov, MaxPitch));
		TestTrue(FString::Printf(TEXT("%s: Striker's View is on screen"), Case->Name),
			Samples.ContainsByPredicate([](const FP8cSample& S) { return S.Angle == P8cStrikerAngle; }));
		TestTrue(FString::Printf(TEXT("%s: ball in the 85%% frame %.2f%% >= %.0f%%"), Case->Name, BallPct, P8cBallSafeMinPct),
			BallPct >= P8cBallSafeMinPct);
		TestTrue(FString::Printf(TEXT("%s: scorer framed at contact"), Case->Name), AtContact && AtContact->bScorerSafe);
		TestTrue(FString::Printf(TEXT("%s: posts framed at the end"), Case->Name), AtEnd && AtEnd->bPostsSafe);
		TestTrue(FString::Printf(TEXT("%s: lens %.1f-%.1f deg inside %.0f-%.0f"), Case->Name, MinFov, MaxFov, P8cMinFovDeg, P8cMaxFovDeg),
			MinFov >= P8cMinFovDeg - 0.01 && MaxFov <= P8cMaxFovDeg + 0.01);
		Rig.Replay->SkipReplay();
	}
	P8cRestore(Rig);
	return true;
}

// ============================================================================================================
// Occlusion: a marker on the default (left) shoulder flips the lens to the right and keeps >= 150 cm; a weak-side strike
// (the game's own swing aimed left, which plays a left strike overlay) starts on the right, and a marker there flips it back
// to the left. The game only swings in live play, so a restart left pending by an earlier test is taken first.
// ============================================================================================================
namespace HurlP8cStriker
{
	void P8cOcclusionScenes(FAutomationTestBase& Test)
	{
		FP8cRig Rig;
		if (!P8cGetRig(Test, Rig))
		{
			return;
		}
		Rig.Mode->TakePendingMatchRestartForTest(*Rig.PC);
		if (!Test.TestFalse(TEXT("The match is in live play"), Rig.Mode->IsPlayStopped()))
		{
			P8cRestore(Rig);
			return;
		}
		const FP8cTunables Tuning = P8cTunables();
		const FP8cCase& Case = P8cPoint45();
		const FVector Dir = (Case.CrossAt - Case.ContactPos).GetSafeNormal2D();
		const FVector Right(-Dir.Y, Dir.X, 0.0);
		const double Lateral = Tuning.ShoulderOffsetCm + P8cMarkerOutsideCm;
		const FVector Behind = Case.ContactPos - Dir * Tuning.DistanceCm;
		const FVector LeftMarker = Behind - Right * Lateral;
		const FVector RightMarker = Behind + Right * Lateral;

		struct FScene
		{
			const TCHAR* Name;
			bool bWeakSide;
			const FVector* Marker;
			bool bWantRight;
		};
		const FScene Scenes[] = {
			{TEXT("marker on the left shoulder"), false, &LeftMarker, true},
			{TEXT("weak-side strike"), true, nullptr, true},
			{TEXT("weak-side strike, marker on the right shoulder"), true, &RightMarker, false},
		};
		for (const FScene& Scene : Scenes)
		{
			FP8cRecording Rec;
			TArray<FP8cSample> Samples;
			if (!P8cRun(Test, Rig, Case, P8cRecordFps, Rec, Samples, Scene.bWeakSide, Scene.Marker))
			{
				continue;
			}
			const TArray<const FP8cSample*> Shot = P8cShotSamples(Samples);
			const FP8cGeometry G = P8cMeasureLens(Rec, Shot);
			if (Scene.bWeakSide)
			{
				const FHurlingSkillEntry* Skill = FHurlingSkillLibrary::Get().FindById(Rec.StrikeSkill);
				Test.TestTrue(FString::Printf(TEXT("%s: the game accepts the strike and its swing releases the sliotar (accepted %d, released %d)"),
					Scene.Name, Rec.bStrikeAccepted ? 1 : 0, Rec.bReleasedByGame ? 1 : 0), Rec.bStrikeAccepted && Rec.bReleasedByGame);
				Test.TestTrue(FString::Printf(TEXT("%s: a weak-side (left) strike overlay plays through the release (%s)"),
					Scene.Name, *Rec.StrikeSkill.ToString()),
					Skill && Skill->Category == TEXT("Strike") && Skill->SideEnum == EHurlingSkillSide::Left);
			}
			double MinClear = TNumericLimits<double>::Max();
			for (const FP8cSample* S : Shot)
			{
				MinClear = FMath::Min(MinClear, S->MinClearCm);
			}
			Test.AddInfo(FString::Printf(TEXT("[P8c Occlusion %s] lens %.0f cm %s of his line, %.0f cm behind; closest capsule %.0f cm"),
				Scene.Name, FMath::Abs(G.LateralCm), G.LateralCm < 0.0 ? TEXT("left") : TEXT("right"), G.BehindCm, MinClear));
			Test.TestTrue(FString::Printf(TEXT("%s: Striker's View is on screen"), Scene.Name),
				Samples.ContainsByPredicate([](const FP8cSample& S) { return S.Angle == P8cStrikerAngle; }));
			Test.TestTrue(FString::Printf(TEXT("%s: lens over his %s shoulder (%.0f cm)"), Scene.Name, Scene.bWantRight ? TEXT("right") : TEXT("left"),
				G.LateralCm), Scene.bWantRight ? G.LateralCm > 0.0 : G.LateralCm < 0.0);
			Test.TestTrue(FString::Printf(TEXT("%s: lens %.0f cm behind the scorer"), Scene.Name, G.BehindCm),
				G.BehindCm >= P8cMinBehindCm && G.BehindCm <= P8cMaxBehindCm);
			Test.TestTrue(FString::Printf(TEXT("%s: closest capsule %.0f cm >= %.0f cm"), Scene.Name, MinClear, P8cLensClearanceCm),
				!Shot.IsEmpty() && MinClear >= P8cLensClearanceCm);
			Rig.Replay->SkipReplay();
		}
		P8cRestore(Rig);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8cStrikerOcclusionTest, "HurlingGame.PT.Replay.StrikerView.Occlusion",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8cStrikerOcclusionTest::RunTest(const FString&)
{
	P8cOcclusionScenes(*this);
	return true;
}

// ============================================================================================================
// Jitter: Striker's View meets the Phase 1 smoothness bars at 30 / 60 / 144 fps, and the paths agree.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8cStrikerJitterTest, "HurlingGame.PT.Replay.StrikerView.Jitter",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8cStrikerJitterTest::RunTest(const FString&)
{
	using namespace HurlCameraMetrics;
	FP8cRig Rig;
	if (!P8cGetRig(*this, Rig))
	{
		return false;
	}
	for (const FP8cCase* Case : {&P8cGoal13(), &P8cPoint90()})
	{
		TArray<FHurlCameraTelemetrySample> Runs[UE_ARRAY_COUNT(P8cFrameRates)];
		for (int32 Idx = 0; Idx < UE_ARRAY_COUNT(P8cFrameRates); ++Idx)
		{
			const int32 Fps = P8cFrameRates[Idx];
			FP8cRecording Rec;
			TArray<FP8cSample> Samples;
			if (!P8cRun(*this, Rig, *Case, Fps, Rec, Samples, false, nullptr, &Runs[Idx]))
			{
				continue;
			}
			const FHurlCameraMetricsReport R = Evaluate(Runs[Idx], true);
			AddInfo(FString::Printf(TEXT("[P8c Jitter %s @ %dfps] %s"), Case->Name, Fps, *R.ToSummaryString()));
			TestTrue(FString::Printf(TEXT("%s @ %dfps: Striker's View is on screen"), Case->Name, Fps),
				Samples.ContainsByPredicate([](const FP8cSample& S) { return S.Angle == P8cStrikerAngle; }));
			TestTrue(FString::Printf(TEXT("%s @ %dfps: position jitter %.3f cm RMS (max %.3f) < %.1f (%.1f)"), Case->Name, Fps,
				R.PositionJitterRmsCm, R.PositionJitterMaxCm, TargetPosJitterRmsCm, TargetPosJitterMaxCm),
				R.SmoothnessEvaluatedSamples > 0 && R.PositionJitterRmsCm < TargetPosJitterRmsCm && R.PositionJitterMaxCm < TargetPosJitterMaxCm);
			TestTrue(FString::Printf(TEXT("%s @ %dfps: rotation jitter %.4f deg RMS (max %.4f) < %.2f (%.2f)"), Case->Name, Fps,
				R.RotationJitterRmsDeg, R.RotationJitterMaxDeg, TargetRotJitterRmsDeg, TargetRotJitterMaxDeg),
				R.SmoothnessEvaluatedSamples > 0 && R.RotationJitterRmsDeg < TargetRotJitterRmsDeg && R.RotationJitterMaxDeg < TargetRotJitterMaxDeg);
			TestTrue(FString::Printf(TEXT("%s @ %dfps: %.2f reversals/min < %.1f"), Case->Name, Fps, R.DirectionReversalsPerMin, TargetReversalsPerMin),
				R.DirectionReversalsPerMin < TargetReversalsPerMin);
			Rig.Replay->SkipReplay();
		}
		const FHurlPathComparisonResult Cmp = ComparePaths(Runs[0], Runs[2]);
		AddInfo(FString::Printf(TEXT("[P8c Jitter %s] 30 v 144 fps paths differ by %.3f cm"), Case->Name, Cmp.MaxDiffCm));
		TestTrue(FString::Printf(TEXT("%s: 30 v 144 fps paths differ by %.3f cm < %.1f"), Case->Name, Cmp.MaxDiffCm, TargetFrameTimeMatchCm),
			Cmp.ComparedSamples > 15 && Cmp.MaxDiffCm < TargetFrameTimeMatchCm);
	}
	P8cRestore(Rig);
	return true;
}

// ============================================================================================================
// DeferredStart: the score hook waits for the 0.5 s tail, then starts inside the restart delay; ResetBuffer cancels a
// waiting replay; the real-time guard starts it if the tail is never recorded.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8cStrikerDeferredStartTest, "HurlingGame.PT.Replay.StrikerView.DeferredStart",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8cStrikerDeferredStartTest::RunTest(const FString&)
{
	FP8cRig Rig;
	if (!P8cGetRig(*this, Rig))
	{
		return false;
	}
	const FP8cCase& Case = P8cPoint45();
	const FVector Focus(GoalLine, 0.0, 420.0);
	const FP8cRecording Rec = P8cRecord(Rig, Case, EP8cTrigger::Queue);
	AddInfo(FString::Printf(TEXT("[P8c DeferredStart] crossing %.3f s, replay started %.3f s after it"), Rec.CrossT, Rec.StartedAtT - Rec.CrossT));
	TestFalse(TEXT("The score replay does not start before the tail is recorded"), Rec.bPlayedBeforeTail);
	TestTrue(FString::Printf(TEXT("It starts once the tail is recorded (%.3f s after the crossing), inside the %.2f s restart delay"),
		Rec.StartedAtT - Rec.CrossT, P8cRestartDelaySec),
		Rec.StartedAtT >= Rec.CrossT + P8cTailSec - 2.0 / P8cRecordFps && Rec.StartedAtT - Rec.CrossT < P8cRestartDelaySec);
	Rig.Replay->SkipReplay();

	// ResetBuffer (match start / restart) cancels a waiting replay.
	P8cRecord(Rig, Case, EP8cTrigger::None, false, nullptr, P8cPreRollSec + Case.FlightSec + 0.1);
	P8cQueue(*Rig.Replay, false, Focus);
	const bool bWaiting = P8cHasPending(*Rig.Replay) && !Rig.Replay->IsPlayingReplay();
	Rig.Replay->ResetBuffer();
	P8cTickPending(*Rig.Replay, 1.f);
	TestTrue(TEXT("A queued score replay waits, and ResetBuffer cancels it"),
		bWaiting && !P8cHasPending(*Rig.Replay) && !Rig.Replay->IsPlayingReplay());
	Rig.Replay->SkipReplay();

	// No more frames recorded: the real-time guard (tail + grace) still starts it.
	const FP8cTunables Tuning = P8cTunables();
	P8cRecord(Rig, Case, EP8cTrigger::None, false, nullptr, P8cPreRollSec + Case.FlightSec + 0.1);
	P8cQueue(*Rig.Replay, false, Focus);
	const float Step = 1.f / P8cRecordFps;
	float Waited = 0.f;
	bool bEarly = Rig.Replay->IsPlayingReplay();
	while (!Rig.Replay->IsPlayingReplay() && Waited < 2.f)
	{
		P8cTickPending(*Rig.Replay, Step);
		Waited += Step;
		bEarly |= Rig.Replay->IsPlayingReplay() && Waited < Tuning.TailSec;
	}
	TestTrue(FString::Printf(TEXT("Without the tail, the guard starts it after %.2f s (tail %.2f + grace %.2f)"), Waited,
		Tuning.TailSec, Tuning.PendingGraceSec),
		!bEarly && Rig.Replay->IsPlayingReplay() && Waited <= Tuning.TailSec + Tuning.PendingGraceSec + Step);
	P8cRestore(Rig);
	return true;
}

// ============================================================================================================
// TackleReplayUnchanged: `hurl.Replay.Camera striker` applies to score replays only; a whistled tackle still replays
// side-on (one Broadcast shot) over the tackle tuning's span and speed.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlP8cStrikerTackleUnchangedTest, "HurlingGame.PT.Replay.StrikerView.TackleReplayUnchanged",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlP8cStrikerTackleUnchangedTest::RunTest(const FString&)
{
	FP8cRig Rig;
	if (!P8cGetRig(*this, Rig))
	{
		return false;
	}
	UWorld* W = Rig.PC->GetWorld();
	const UHurlTackleTuning& Tackle = UHurlTackleTuning::GetDefault();
	const FP8cCase& Case = P8cPoint45();
	const double RecordSec = P8cPreRollSec + Case.FlightSec + P8cTailSec;
	EHurlReplayCamAngle Parsed = EHurlReplayCamAngle::Broadcast;
	TestTrue(TEXT("`striker` parses as Striker's View"),
		UHurlingReplaySubsystem::ParseReplayCameraAngle(TEXT("striker"), Parsed) && Parsed == P8cStrikerAngle);

	for (const bool bOverride : {false, true})
	{
		GEngine->Exec(W, bOverride ? TEXT("hurl.Replay.Camera striker") : TEXT("hurl.Replay.Camera auto"));
		P8cRecord(Rig, Case, EP8cTrigger::None, false, nullptr, RecordSec);
		TArray<double> Stamps;
		Rig.Replay->GetRecordedFrameTimestamps(Stamps);
		const double Newest = Stamps.Last();
		const double WantSpan = FMath::Min(Newest - Stamps[0],
			static_cast<double>(Tackle.TackleReplayDurationSec) * static_cast<double>(Tackle.TackleReplayTimeScale));
		Rig.Replay->TriggerTackleReplay(FVector(Case.ContactPos.X, Case.ContactPos.Y, 0.0), TEXT("TEST"));
		const TArray<FReplayShotSegment> Plan = Rig.Replay->GetShotPlan();
		double WinStart = 0.0, WinEnd = 0.0;
		P8cReplayWindow(*Rig.Replay, WinStart, WinEnd);
		const TCHAR* Tag = bOverride ? TEXT("with `hurl.Replay.Camera striker`") : TEXT("auto");
		AddInfo(FString::Printf(TEXT("[P8c TackleReplay %s] %d shot(s), first %s, speed %.2fx, records %.3f-%.3f s"), Tag, Plan.Num(),
			Plan.IsEmpty() ? TEXT("-") : UHurlingReplaySubsystem::GetReplayCameraAngleName(Plan[0].Angle), Rig.Replay->GetActiveTimeScale(),
			WinStart, WinEnd));
		TestTrue(FString::Printf(TEXT("Tackle replay (%s): one Broadcast shot, slow motion at the tackle tuning's speed"), Tag),
			Rig.Replay->IsTackleReplay() && Plan.Num() == 1 && Plan[0].Angle == EHurlReplayCamAngle::Broadcast
			&& FMath::IsNearlyEqual(Rig.Replay->GetActiveTimeScale(), Tackle.TackleReplayTimeScale, 1e-4f));
		TestTrue(FString::Printf(TEXT("Tackle replay (%s): the tackle tuning's span ending now"), Tag),
			FMath::IsNearlyEqual(WinEnd, Newest, 1e-6) && FMath::IsNearlyEqual(WinEnd - WinStart, WantSpan, 1e-4));
		Rig.Replay->SkipReplay();

		// The same recording as a score: the override (or the auto plan) opens it on Striker's View.
		Rig.Replay->TriggerScoreReplay(false, 1.0, FVector(GoalLine, 0.0, 420.0));
		const TArray<FReplayShotSegment> ScorePlan = Rig.Replay->GetShotPlan();
		TestTrue(FString::Printf(TEXT("Score replay (%s) of that strike opens on Striker's View"), Tag),
			!ScorePlan.IsEmpty() && ScorePlan[0].Angle == P8cStrikerAngle);
		Rig.Replay->SkipReplay();
	}
	GEngine->Exec(W, TEXT("hurl.Replay.Camera auto"));
	P8cRestore(Rig);
	return true;
}

#endif
