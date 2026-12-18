#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraActor.h"
#include "CineCameraActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlCameraMetrics.h"
#include "HurlCameraTuning.h"
#include "HurlDeadBallCameraRig.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlPlayerCameraManager.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingReplaySubsystem.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "MatchCameraDirector.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "SliotarPredictor.h"
#include "SliotarStateComponent.h"

// Blind regression tests for review-1 follow-up fixes (HurlingGame.RF.NeonBlind.*):
//  1. GaitPhaseInvariance: running hurley Strike overlays hold posed grip/bas within 5 cm across 4 gait phases and
//     within 22 cm of the launch origin.
//  2. ArrivalRingExternalAndReplayReset: arrival ring clears on dead-ball cine camera and replay start, and re-arms
//     on return if the pass is still live.
//  3. WeakSideCancelledLeftOverlay: a cancelled left Strike overlay within 0.6 s before a right-side scoring strike
//     must not flip the striker's-view replay to the right shoulder.
//  4. ArrivalRingPostBounceAndVerticalLob: switching to Pro right after a bounce never arms the ring; on a
//     near-vertical lob, mid-flight time-left comes from the descending half.

namespace HurlNeonBlindFix1
{
	using namespace HurlingPractice;

	constexpr double BlindFixedDt = 1.0 / 60.0;
	constexpr double BlindProZ = CapsuleHalfHeight + 2.0;
	constexpr double BlindGaitSpreadLimitCm = 5.0;
	constexpr double BlindLaunchGapLimitCm = 22.0;
	constexpr double BlindRunUpSpeedCmS = 400.0;
	constexpr double BlindReleaseBudgetSec = 2.0;
	constexpr double BlindRingCatchTolCm = 30.0;
	constexpr double BlindRingTimeTolSec = 0.1;
	constexpr double BlindLobTimeTolSec = 0.15;
	constexpr int32 BlindReplayRecordFps = 60;
	constexpr double BlindReplayGravityCmS2 = 980.0;
	constexpr double BlindReplayParkY = -3900.0;
	constexpr double BlindReplayParkStartX = -6000.0;
	constexpr double BlindReplayParkStepX = 400.0;

	UWorld* FindBlindWorld()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (UWorld* World = Context.World(); World && World->IsGameWorld() && World->HasBegunPlay())
			{
				return World;
			}
		}
		return nullptr;
	}

	AHurlingPracticeController* PrepareBlindMatchWorld(FAutomationTestBase& Test)
	{
		if (UWorld* World = FindBlindWorld())
		{
			auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
			auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
			if (Mode && Controller && Mode->GetSliotar())
			{
				Mode->SetDrill(*Controller, EPracticeDrill::Match);
				Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
				Controller->SetCameraView(EHurlingCameraView::Broadcast);
				return Controller;
			}
		}
		Test.AddError(TEXT("Run this blind test in the game's standalone client."));
		return nullptr;
	}

	void SendBlindAxis(APlayerController& Controller, const FKey& Key, float Value)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, IE_Axis, Value, false, FPlatformTime::Cycles64()));
	}

	void ClearBlindArea(AHurlingPracticeMode& Mode, const AHurlingPlayer* Keep)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && Other != Keep)
				{
					Other->ResetAt(FTransform(FVector(4200.0 + 150.0 * (Index++ % 16), bHome ? 3500.0 : -3500.0, BlindProZ)));
				}
			}
		}
	}

	struct FBlindFrozenHurlers
	{
		TArray<TWeakObjectPtr<AHurlingPlayer>> Frozen;

		void Freeze(AHurlingPracticeMode& Mode, const AHurlingPlayer* Keep)
		{
			for (const bool bHome : {true, false})
			{
				for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
				{
					if (IsValid(Other) && Other != Keep && Other->IsActorTickEnabled())
					{
						Other->SetActorTickEnabled(false);
						Other->GetCharacterMovement()->SetComponentTickEnabled(false);
						Frozen.Add(Other);
					}
				}
			}
		}

		void Thaw()
		{
			for (const TWeakObjectPtr<AHurlingPlayer>& Entry : Frozen)
			{
				if (AHurlingPlayer* Player = Entry.Get())
				{
					Player->SetActorTickEnabled(true);
					Player->GetCharacterMovement()->SetComponentTickEnabled(true);
				}
			}
			Frozen.Reset();
		}
	};

	struct FBlindCameraRig
	{
		AHurlingPracticeController* PC = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlPlayerCameraManager* CamMgr = nullptr;
		UMatchCameraDirector* Director = nullptr;
		UHurlingReplaySubsystem* Replay = nullptr;
		AHurlingSliotar* Ball = nullptr;
		USliotarStateComponent* State = nullptr;
		AHurlingPlayer* Pro = nullptr;
		AHurlingPlayer* Mate = nullptr;
		double Attack = 1.0;
	};

	bool GetBlindCameraRig(FAutomationTestBase& Test, FBlindCameraRig& Out)
	{
		UWorld* World = FindBlindWorld();
		Out.PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
		Out.Mode = World ? World->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		Out.CamMgr = Out.PC ? Cast<AHurlPlayerCameraManager>(Out.PC->PlayerCameraManager) : nullptr;
		Out.Director = World ? World->GetSubsystem<UMatchCameraDirector>() : nullptr;
		Out.Replay = World ? World->GetSubsystem<UHurlingReplaySubsystem>() : nullptr;
		Out.Ball = Out.Mode ? Out.Mode->GetSliotar() : nullptr;
		Out.State = Out.Ball ? Out.Ball->GetStateComponent() : nullptr;
		if (Out.Mode && Out.PC && Out.Mode->GetMatchTeam(true).Num() < 11)
		{
			Out.Mode->SetDrill(*Out.PC, EPracticeDrill::Match);
		}
		const auto& Home = Out.Mode ? Out.Mode->GetMatchTeam(true) : TArray<TObjectPtr<AHurlingPlayer>>();
		Out.Pro = Home.Num() > 10 ? Home[10].Get() : nullptr;
		Out.Mate = Home.Num() > 7 ? Home[7].Get() : nullptr;
		Out.Attack = Out.Pro && Out.Pro->AttackEnd() < 0.0 ? -1.0 : 1.0;
		return Test.TestTrue(TEXT("Blind camera rig: world, controller, camera manager, director, replay, sliotar and hurlers"),
			Out.PC && Out.Mode && Out.CamMgr && Out.Director && Out.Replay && Out.Ball && Out.State && Out.Pro && Out.Mate);
	}

	void PlaceBlindHurler(AHurlingPlayer& Player, const FVector& Pos, double Yaw = 0.0)
	{
		Player.SetActorLocationAndRotation(Pos, FRotator(0.0, Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
		if (auto* Move = Player.GetCharacterMovement())
		{
			Move->Velocity = FVector::ZeroVector;
		}
	}

	void StageBlindProPass(FBlindCameraRig& Rig, const FVector& ProPos, const FVector& MatePos, const FVector& BallPos,
		float Dt, EHurlingCameraView View)
	{
		PlaceBlindHurler(*Rig.Pro, ProPos);
		PlaceBlindHurler(*Rig.Mate, MatePos);
		Rig.PC->SetCameraView(View);
		Rig.PC->SetCameraCloseness(View, 2);
		Rig.PC->SelectHurler(*Rig.Pro, false);
		Rig.PC->SetViewTarget(Rig.Pro);
		Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
		Rig.Director->BindToSliotar(Rig.Ball);
		Rig.State->ResetState();
		Rig.State->NotifyPossessionGained(Rig.Mate, true);
		Rig.State->UpdatePostPhysicsState(BallPos, FVector::ZeroVector, Dt);
		Rig.Director->ResetDirector(true);
		Rig.CamMgr->ResetCameraRig();
	}

	void RestoreBlindCameraRig(FBlindCameraRig& Rig)
	{
		Rig.CamMgr->SetBallFocusHeld(false);
		Rig.PC->SetViewTarget(Rig.Pro);
		Rig.PC->SetCameraCloseness(EHurlingCameraView::BeAPro, 2);
		Rig.PC->SetCameraView(EHurlingCameraView::Broadcast);
		Rig.State->ResetState();
		Rig.CamMgr->ResetCameraRig();
	}

	void SimulateBlindWindyFlight(const FVector& Origin, const FVector& Vel0, const FVector& Wind, double GravityZ,
		double ElapsedSec, FVector& OutPos, FVector& OutVel)
	{
		constexpr double SubDt = 1.0 / 1440.0;
		const int32 Steps = FMath::Max(0, FMath::RoundToInt(ElapsedSec / SubDt));
		FVector Pos = Origin;
		FVector Vel = Vel0;
		for (int32 I = 0; I < Steps; ++I)
		{
			const double Speed = Vel.Size();
			const FVector Drag = Speed > 1e-3 ? (-FSliotarPredictor::DefaultQuadraticDragCm * Speed * Vel) : FVector::ZeroVector;
			Vel += (FVector(0.0, 0.0, GravityZ) + Wind + Drag - 0.015 * Vel) * SubDt;
			Pos += Vel * SubDt;
		}
		OutPos = Pos;
		OutVel = Vel;
	}

	bool FindBlindChestCrossing(const FVector& Origin, const FVector& Vel0, const FVector& Wind, double GravityZ,
		double ChestZ, FVector& OutAt, double& OutSec, double& OutApexSec)
	{
		constexpr double SubDt = 1.0 / 1440.0;
		FVector Pos = Origin;
		FVector Vel = Vel0;
		double BestZ = Origin.Z;
		OutApexSec = 0.0;
		for (int32 I = 1; I <= FMath::RoundToInt(5.0 / SubDt); ++I)
		{
			const FVector Prev = Pos;
			const double Speed = Vel.Size();
			const FVector Drag = Speed > 1e-3 ? (-FSliotarPredictor::DefaultQuadraticDragCm * Speed * Vel) : FVector::ZeroVector;
			Vel += (FVector(0.0, 0.0, GravityZ) + Wind + Drag - 0.015 * Vel) * SubDt;
			Pos += Vel * SubDt;
			if (Pos.Z > BestZ)
			{
				BestZ = Pos.Z;
				OutApexSec = I * SubDt;
			}
			if (Vel.Z < 0.0 && Prev.Z >= ChestZ && Pos.Z < ChestZ)
			{
				const double Alpha = (Prev.Z - ChestZ) / FMath::Max(Prev.Z - Pos.Z, 1e-9);
				OutAt = FMath::Lerp(Prev, Pos, Alpha);
				OutSec = (I - 1 + Alpha) * SubDt;
				return true;
			}
		}
		return false;
	}

	// ---- Test 1 latent command: gait-phase invariance across 4 phases under a fixed 60 Hz timestep ----
	class FBlindCheckGaitPhaseInvariance final : public IAutomationLatentCommand
	{
	public:
		FBlindCheckGaitPhaseInvariance(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest)
			, Controller(&InController)
			, Deadline(FPlatformTime::Seconds() + 180.0)
			, bSavedUseFixedTimeStep(FApp::UseFixedTimeStep())
			, SavedFixedDeltaTime(FApp::GetFixedDeltaTime())
		{
			FApp::SetUseFixedTimeStep(true);
			FApp::SetFixedDeltaTime(BlindFixedDt);
			Overlays.Add(FName(TEXT("Skill_Strike_GroundRight")));
			Overlays.Add(FName(TEXT("Skill_Strike_RunRight")));
		}

		~FBlindCheckGaitPhaseInvariance() override
		{
			Frozen.Thaw();
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendBlindAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
				if (auto* Captain = Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					Captain->SetStrikeOverlayOverrideForTest(NAME_None);
				}
			}
			FApp::SetUseFixedTimeStep(bSavedUseFixedTimeStep);
			FApp::SetFixedDeltaTime(SavedFixedDeltaTime);
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC && PC->GetWorld() ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Captain = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Captain || !Mode->GetSliotar() || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("GaitPhaseInvariance timed out at overlay %d, extra-frame phase %d."),
					OverlayIndex, ExtraFrames));
				return true;
			}
			UHurlMetaHumanRigComponent* Rig = Captain->GetMetaHumanRig();
			if (!Rig || !Rig->IsActive() || !Rig->GetMetaHumanBody())
			{
				Test.AddWarning(TEXT("MetaHuman rig is not active; gait-phase strike contact check skipped."));
				return true;
			}

			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const FName Skill = Overlays[OverlayIndex];
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);

			switch (Stage)
			{
			case 0:
			{
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				PC->SetCameraView(EHurlingCameraView::Broadcast);
				ClearBlindArea(*Mode, Captain);
				Frozen.Freeze(*Mode, Captain);
				const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, BlindProZ);
				Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
				Ball.GiveTo(*Captain);
				Captain->SetStrikeOverlayOverrideForTest(Skill);
				WaitTicks = 0;
				Stage = 1;
				break;
			}
			case 1:
				if (++WaitTicks < 21)
				{
					return false;
				}
				SendBlindAxis(*PC, EKeys::Gamepad_LeftX, 1.f);
				StageAt = Now;
				ExtraTicksHeld = 0;
				Stage = 2;
				break;
			case 2:
			{
				const double Speed = Captain->GetVelocity().Size2D();
				if (Speed < BlindRunUpSpeedCmS && Now - StageAt < 2.5)
				{
					return false;
				}
				if (ExtraTicksHeld < ExtraFrames)
				{
					++ExtraTicksHeld;
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("%s (+%d frames): run-up reaches %.0f cm/s (%.0f)"),
					*Skill.ToString(), ExtraFrames, BlindRunUpSpeedCmS, Speed), Speed >= BlindRunUpSpeedCmS);
				const FVector Aim = Captain->GetActorForwardVector().RotateAngleAxis(45.f, FVector::UpVector);
				ShotsBefore = Ball.GetLastShot().Number;
				Test.TestTrue(FString::Printf(TEXT("%s (+%d frames): strike accepted"), *Skill.ToString(), ExtraFrames),
					Captain->TryAIShot(Aim, 0.35f, false));
				StageAt = Now;
				Stage = 3;
				break;
			}
			case 3:
			{
				const bool bLaunched = Ball.GetLauncher() == Captain && Ball.GetLastShot().Number > ShotsBefore;
				if (!bLaunched && Now - StageAt < BlindReleaseBudgetSec)
				{
					return false;
				}
				if (Test.TestTrue(FString::Printf(TEXT("%s (+%d frames): strike launches"), *Skill.ToString(), ExtraFrames), bLaunched))
				{
					const double GapCm = FVector::Dist(Ball.GetShotOrigin(), Captain->GetHurleyBasWorld());
					Test.TestTrue(FString::Printf(TEXT("%s (+%d frames): bas within %.0f cm of launch origin (%.1f cm)"),
						*Skill.ToString(), ExtraFrames, BlindLaunchGapLimitCm, GapCm), GapCm < BlindLaunchGapLimitCm);

					const FTransform BodyTx = Rig->GetMetaHumanBody()->GetComponentTransform();
					FVector Row = FVector::ZeroVector;
					Rig->GetStrikeContactLocal(Captain->GetSwingClip(), Skill, Row);
					const FVector Correction = BodyTx.InverseTransformPosition(Ball.GetShotOrigin()) - Row;
					PhaseGrips.Add(BodyTx.InverseTransformPosition(Captain->GetHurleyGripWorld()) - Correction);
					PhaseBas.Add(BodyTx.InverseTransformPosition(Captain->GetHurleyBasWorld()) - Correction);
				}
				SendBlindAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
				if (++ExtraFrames == 4)
				{
					CheckPhaseSpread(Skill);
					PhaseGrips.Reset();
					PhaseBas.Reset();
					ExtraFrames = 0;
					if (++OverlayIndex == Overlays.Num())
					{
						return true;
					}
				}
				Stage = 0;
				break;
			}
			default:
				break;
			}
			return false;
		}

	private:
		void CheckPhaseSpread(FName Skill)
		{
			double MaxGripCm = 0.0;
			double MaxBasCm = 0.0;
			for (int32 A = 0; A < PhaseGrips.Num(); ++A)
			{
				for (int32 B = A + 1; B < PhaseGrips.Num(); ++B)
				{
					MaxGripCm = FMath::Max(MaxGripCm, FVector::Dist(PhaseGrips[A], PhaseGrips[B]));
					MaxBasCm = FMath::Max(MaxBasCm, FVector::Dist(PhaseBas[A], PhaseBas[B]));
				}
			}
			Test.AddInfo(FString::Printf(TEXT("[NeonBlind] %s across %d gait phases: grip spread %.1f cm, bas spread %.1f cm"),
				*Skill.ToString(), PhaseGrips.Num(), MaxGripCm, MaxBasCm));
			Test.TestEqual(FString::Printf(TEXT("%s: captured all 4 gait phases"), *Skill.ToString()), PhaseGrips.Num(), 4);
			Test.TestTrue(FString::Printf(TEXT("%s: posed grip stays within %.0f cm across 4 gait phases (%.1f cm)"),
				*Skill.ToString(), BlindGaitSpreadLimitCm, MaxGripCm), MaxGripCm <= BlindGaitSpreadLimitCm);
			Test.TestTrue(FString::Printf(TEXT("%s: posed bas stays within %.0f cm across 4 gait phases (%.1f cm)"),
				*Skill.ToString(), BlindGaitSpreadLimitCm, MaxBasCm), MaxBasCm <= BlindGaitSpreadLimitCm);
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		FBlindFrozenHurlers Frozen;
		TArray<FName> Overlays;
		TArray<FVector> PhaseGrips;
		TArray<FVector> PhaseBas;
		const double Deadline;
		const bool bSavedUseFixedTimeStep;
		const double SavedFixedDeltaTime;
		int32 OverlayIndex = 0;
		int32 ExtraFrames = 0;
		int32 WaitTicks = 0;
		int32 ExtraTicksHeld = 0;
		int32 Stage = 0;
		int32 ShotsBefore = 0;
		double StageAt = 0.0;
	};

	// ---- Test 3 latent command: wait for live play, then record cancelled left overlay before right-side strike ----
	class FBlindCheckCancelledLeftOverlay final : public IAutomationLatentCommand
	{
	public:
		explicit FBlindCheckCancelledLeftOverlay(FAutomationTestBase& InTest)
			: Test(InTest), Deadline(FPlatformTime::Seconds() + 30.0)
		{
		}

		bool Update() override
		{
			UWorld* World = FindBlindWorld();
			auto* Mode = World ? World->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
			if (Mode && PC && Mode->IsMatch() && !Mode->IsPlayStopped())
			{
				RunScenario(*World, *Mode, *PC);
				return true;
			}
			if (FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("WeakSideCancelledLeftOverlay: match never entered live play."));
				return true;
			}
			return false;
		}

	private:
		void RunScenario(UWorld& World, AHurlingPracticeMode& Mode, AHurlingPracticeController& PC)
		{
			auto* CamMgr = Cast<AHurlPlayerCameraManager>(PC.PlayerCameraManager);
			auto* Replay = World.GetSubsystem<UHurlingReplaySubsystem>();
			AHurlingSliotar* Ball = Mode.GetSliotar();
			const auto& Home = Mode.GetMatchTeam(true);
			const auto& Away = Mode.GetMatchTeam(false);
			AHurlingPlayer* Scorer = Home.Num() > 13 ? Home[13].Get() : nullptr;
			if (!Test.TestTrue(TEXT("WeakSideCancelledLeftOverlay rig: camera manager, replay, sliotar and scorer"),
				CamMgr && Replay && Ball && Scorer))
			{
				return;
			}

			TArray<AHurlingPlayer*> All;
			TArray<FTransform> Saved;
			for (const bool bHome : {true, false})
			{
				for (AHurlingPlayer* Player : Mode.GetMatchTeam(bHome))
				{
					if (IsValid(Player))
					{
						All.Add(Player);
						Saved.Add(Player->GetActorTransform());
					}
				}
			}

			const bool bPrevAllow = Replay->GetAllowInAutomation();
			Replay->SetAllowInAutomation(true);
			Replay->SkipReplay();
			Replay->ResetBuffer();
			Replay->ClearReplayCameraOverride();

			// Park everyone else along the far touchline so no occluder forces a shoulder flip.
			int32 ParkIdx = 0;
			for (AHurlingPlayer* Player : All)
			{
				if (Player != Scorer)
				{
					PlaceBlindHurler(*Player, FVector(BlindReplayParkStartX + (ParkIdx++) * BlindReplayParkStepX,
						BlindReplayParkY, BlindProZ));
				}
			}

			const FVector ContactPos(GoalLine - 4500.0, 0.0, BlindProZ);
			const FVector CrossAt(GoalLine, 0.0, 420.0);
			const FVector RunVel(350.0, 0.0, 0.0);
			const double FlightSec = 1.75;
			const double PreRollSec = 1.25;
			const float Dt = 1.f / static_cast<float>(BlindReplayRecordFps);
			const double StepSec = 1.0 / static_cast<double>(BlindReplayRecordFps);
			const int32 StrikeStep = FMath::RoundToInt(PreRollSec * BlindReplayRecordFps);
			// Cancel a left Strike overlay 0.40 s before contact (inside the 0.6 s window), then start a right Strike.
			const int32 LeftStartStep = StrikeStep - FMath::RoundToInt(0.45 * BlindReplayRecordFps);
			const int32 LeftCancelStep = StrikeStep - FMath::RoundToInt(0.40 * BlindReplayRecordFps);
			const int32 RightStartStep = StrikeStep - FMath::RoundToInt(0.25 * BlindReplayRecordFps);
			const int32 MaxSteps = FMath::CeilToInt((PreRollSec + FlightSec + 2.5) * BlindReplayRecordFps);
			const FVector Gravity(0.0, 0.0, -BlindReplayGravityCmS2);

			Scorer->SetStrikeOverlayOverrideForTest(NAME_None);
			Scorer->ResetAt(FTransform(FRotator::ZeroRotator, ContactPos - RunVel * PreRollSec));
			Ball->PlaceLoose(Scorer->GetActorLocation() + FVector(40.0, 0.0, 0.0));
			Ball->GiveTo(*Scorer);

			FName LeftRecordedId = NAME_None;
			FName RightAtContactId = NAME_None;
			FVector Origin = FVector::ZeroVector;
			FVector Vel0 = FVector::ZeroVector;
			FVector LaunchDir = FVector::ForwardVector;
			FVector ScorerAtContact = ContactPos;
			bool bQueued = false;

			for (int32 Step = 0; Step < MaxSteps; ++Step)
			{
				const double FromContact = (Step - StrikeStep) * StepSec;
				const double PaceScale = FromContact <= 0.0 ? 1.0 : (1.0 / 3.0);
				PlaceBlindHurler(*Scorer, ContactPos + RunVel * (FromContact * PaceScale), 0.0);

				if (Step < StrikeStep)
				{
					Ball->MoveWithCarrier(*Scorer, false);
					if (Step == LeftStartStep)
					{
						Scorer->SetStrikeOverlayOverrideForTest(FName(TEXT("Skill_Strike_PowerLeft")));
						Scorer->TryAIShot(FVector::ForwardVector, 1.f, false);
						static_cast<AActor*>(Scorer)->Tick(Dt);
						PlaceBlindHurler(*Scorer, ContactPos + RunVel * (FromContact * PaceScale), 0.0);
						Ball->MoveWithCarrier(*Scorer, false);
						LeftRecordedId = Scorer->GetActiveSkillId();
					}
					else if (Step == LeftCancelStep)
					{
						Scorer->SetStrikeOverlayOverrideForTest(NAME_None);
						Scorer->ResetAt(Scorer->GetActorTransform());
						Ball->GiveTo(*Scorer);
						Ball->MoveWithCarrier(*Scorer, false);
					}
					else if (Step == RightStartStep)
					{
						Scorer->SetStrikeOverlayOverrideForTest(FName(TEXT("Skill_Strike_PowerRight")));
						Scorer->TryAIShot(FVector::ForwardVector, 1.f, false);
						static_cast<AActor*>(Scorer)->Tick(Dt);
						PlaceBlindHurler(*Scorer, ContactPos + RunVel * (FromContact * PaceScale), 0.0);
						Ball->MoveWithCarrier(*Scorer, false);
					}
				}
				else if (Step == StrikeStep)
				{
					Ball->MoveWithCarrier(*Scorer, false);
					Origin = Ball->GetActorLocation();
					Vel0 = (CrossAt - Origin) / FlightSec - Gravity * (0.5 * FlightSec);
					LaunchDir = Vel0.GetSafeNormal2D();
					ScorerAtContact = Scorer->GetActorLocation();
					RightAtContactId = Scorer->GetActiveSkillId();
					Ball->Strike(Vel0, 1.f, false);
				}
				else
				{
					FVector Pos = Origin + Vel0 * FromContact + Gravity * (0.5 * FromContact * FromContact);
					Pos.Z = FMath::Max(Pos.Z, BallRadius);
					Ball->SetActorLocation(Pos, false, nullptr, ETeleportType::TeleportPhysics);
				}

				if (!bQueued && Step > StrikeStep && Ball->GetActorLocation().X >= GoalLine)
				{
					bQueued = true;
					Replay->QueueScoreReplay(false, 1.0, FVector(GoalLine, 0.0, 420.0));
				}
				Replay->RecordFrame(Dt, Ball, Home, Away);
				if (bQueued)
				{
					Replay->TickPendingScoreReplay(Dt);
					if (Replay->IsPlayingReplay())
					{
						break;
					}
				}
			}

			Test.TestEqual(TEXT("Cancelled left strike overlay was recorded before contact"),
				LeftRecordedId, FName(TEXT("Skill_Strike_PowerLeft")));
			Test.TestEqual(TEXT("Right-side strike overlay was active at contact"),
				RightAtContactId, FName(TEXT("Skill_Strike_PowerRight")));
			Test.TestTrue(TEXT("Score replay started"), Replay->IsPlayingReplay());

			if (Replay->IsPlayingReplay())
			{
				const FReplayStrikerShot& Shot = Replay->GetStrikerShot();
				Test.TestTrue(TEXT("Striker's-view analysis is valid"), Shot.bValid);
				Test.TestFalse(TEXT("Cancelled left Strike overlay within 0.6 s does not mark a right-side strike weak-side"),
					Shot.bWeakSideStrike);
				Test.TestTrue(FString::Printf(TEXT("Striker's-view stays on left shoulder (ShoulderSign %.1f < 0)"), Shot.ShoulderSign),
					Shot.ShoulderSign < 0.0);

				PC.UpdateCameraManager(Dt);
				const FMinimalViewInfo& POV = CamMgr->GetCameraCacheView();
				const FVector RightAxis(-LaunchDir.Y, LaunchDir.X, 0.0);
				const double LateralCm = FVector::DotProduct(POV.Location - ScorerAtContact, RightAxis);
				Test.TestTrue(FString::Printf(TEXT("Replay lens opens over the scorer's left shoulder (lateral %.0f cm < 0)"), LateralCm),
					LateralCm < 0.0);
			}

			// Restore clean state.
			Scorer->SetStrikeOverlayOverrideForTest(NAME_None);
			Scorer->ResetAt(Scorer->GetActorTransform());
			Replay->SkipReplay();
			Replay->ResetBuffer();
			Replay->SetAllowInAutomation(bPrevAllow);
			Ball->PlaceLoose(FVector(0.0, 0.0, BallRadius));
			for (int32 I = 0; I < All.Num(); ++I)
			{
				All[I]->SetActorTransform(Saved[I], false, nullptr, ETeleportType::TeleportPhysics);
			}
		}

		FAutomationTestBase& Test;
		const double Deadline;
	};
}

// ============================================================================================================
// 1. GaitPhaseInvariance: running Strike overlays keep posed grip/bas within 5 cm across 4 gait phases and
//    within 22 cm of the launch origin.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlind_GaitPhaseInvariance, "HurlingGame.RF.NeonBlind.GaitPhaseInvariance",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlind_GaitPhaseInvariance::RunTest(const FString&)
{
	if (auto* PC = HurlNeonBlindFix1::PrepareBlindMatchWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindFix1::FBlindCheckGaitPhaseInvariance(*this, *PC));
		return true;
	}
	return false;
}

// ============================================================================================================
// 2. ArrivalRingExternalAndReplayReset: switching to a dead-ball cine camera or starting a replay mid-flight
//    resets the arrival ring (bVisible == false), and returning while the pass is still live re-arms it.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlind_ArrivalRingExternalAndReplayReset,
	"HurlingGame.RF.NeonBlind.ArrivalRingExternalAndReplayReset",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlind_ArrivalRingExternalAndReplayReset::RunTest(const FString&)
{
	using namespace HurlNeonBlindFix1;
	FBlindCameraRig Rig;
	if (!GetBlindCameraRig(*this, Rig))
	{
		return false;
	}

	constexpr float Dt = 1.f / 60.f;
	const double ChestZ = static_cast<double>(UHurlCameraTuning::GetDefault().ProArrivalCatchHeightCm);
	const FVector ProPos(0.0, 300.0, BlindProZ);
	const FVector MatePos = ProPos + FVector(-Rig.Attack * 2800.0, -900.0, 0.0);
	const FVector Origin = MatePos + FVector(0.0, 0.0, 40.0);
	const FVector NominalCatch = ProPos + FVector(0.0, 0.0, ChestZ - BlindProZ);
	const double NominalFlightSec = 2.0;
	const FVector Vel = (NominalCatch - Origin) / NominalFlightSec + FVector(0.0, 0.0, 0.5 * 980.0 * NominalFlightSec);
	const FVector Wind = WindAccelerationAt(Rig.Mode->GetBallWindTime());
	const double GravityZ = static_cast<double>(Rig.PC->GetWorld()->GetGravityZ());

	FVector WindyCatch = FVector::ZeroVector;
	double WindyCatchSec = 0.0;
	double ApexSec = 0.0;
	if (!TestTrue(TEXT("Pass descends through chest height"),
		FindBlindChestCrossing(Origin, Vel, Wind, GravityZ, ChestZ, WindyCatch, WindyCatchSec, ApexSec)))
	{
		RestoreBlindCameraRig(Rig);
		return true;
	}

	auto StepPassFrame = [&](double FlightSec)
	{
		PlaceBlindHurler(*Rig.Pro, ProPos);
		FVector BallPos = Origin;
		FVector BallVel = Vel;
		SimulateBlindWindyFlight(Origin, Vel, Wind, GravityZ, FlightSec, BallPos, BallVel);
		Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
		Rig.State->UpdatePostPhysicsState(BallPos, BallVel, Dt);
		Rig.PC->UpdateCameraManager(Dt);
	};

	// ---- Part A: External dead-ball cine camera mid-flight ----
	{
		StageBlindProPass(Rig, ProPos, MatePos, Origin, Dt, EHurlingCameraView::BeAPro);
		Rig.State->NotifyStrike(Rig.Mate, Rig.Pro, Origin, Vel, false, false);
		for (int32 I = 0; I < 20; ++I)
		{
			StepPassFrame(I * Dt);
		}
		TestTrue(TEXT("Dead-ball case: arrival ring is armed before external camera switch"),
			Rig.CamMgr->GetArrivalRing().bVisible);

		AHurlDeadBallCameraRig* DeadBall = Rig.CamMgr->GetOrCreateDeadBallRig();
		ACineCameraActor* CineCam = DeadBall
			? DeadBall->ActivateForRestart(Rig.PC, HurlingMatch::ERestart::Free, Rig.Mate, Origin, Rig.Attack) : nullptr;
		if (TestTrue(TEXT("Dead-ball cine camera activates"), CineCam != nullptr))
		{
			for (int32 I = 20; I < 30; ++I)
			{
				StepPassFrame(I * Dt);
			}
			TestFalse(TEXT("Dead-ball cine camera resets arrival ring (bVisible == false)"),
				Rig.CamMgr->GetArrivalRing().bVisible);

			Rig.PC->SetViewTarget(Rig.Pro);
			const double ReturnFlightSec = 30 * Dt;
			StepPassFrame(ReturnFlightSec);
			const FHurlArrivalRing& Ring = Rig.CamMgr->GetArrivalRing();
			TestTrue(TEXT("Returning to Pro mid-flight re-arms the arrival ring"), Ring.bVisible);
			if (Ring.bVisible)
			{
				const double CatchErrCm = FVector::Dist2D(Ring.CatchPoint, WindyCatch);
				const double TimeErrSec = FMath::Abs(static_cast<double>(Ring.TimeLeftSec) - (WindyCatchSec - ReturnFlightSec));
				TestTrue(FString::Printf(TEXT("Re-armed ring catch point accurate (%.1f cm <= %.0f)"), CatchErrCm, BlindRingCatchTolCm),
					CatchErrCm <= BlindRingCatchTolCm);
				TestTrue(FString::Printf(TEXT("Re-armed ring time-left accurate (%.3f s <= %.2f)"), TimeErrSec, BlindRingTimeTolSec),
					TimeErrSec <= BlindRingTimeTolSec);
			}
		}
	}

	// ---- Part B: Replay starts mid-flight ----
	{
		const bool bPrevAllow = Rig.Replay->GetAllowInAutomation();
		Rig.Replay->SetAllowInAutomation(true);
		Rig.Replay->SkipReplay();
		Rig.Replay->ResetBuffer();

		const auto& Home = Rig.Mode->GetMatchTeam(true);
		const auto& Away = Rig.Mode->GetMatchTeam(false);
		StageBlindProPass(Rig, ProPos, MatePos, Origin, Dt, EHurlingCameraView::BeAPro);
		for (int32 I = 0; I < 60; ++I)
		{
			Rig.Replay->RecordFrame(Dt, Rig.Ball, Home, Away);
		}

		Rig.State->NotifyStrike(Rig.Mate, Rig.Pro, Origin, Vel, false, false);
		for (int32 I = 0; I < 20; ++I)
		{
			StepPassFrame(I * Dt);
			Rig.Replay->RecordFrame(Dt, Rig.Ball, Home, Away);
		}
		TestTrue(TEXT("Replay case: arrival ring is armed before replay starts"),
			Rig.CamMgr->GetArrivalRing().bVisible);

		Rig.Replay->TriggerTackleReplay(ProPos, TEXT("BlindTest"));
		if (!Rig.Replay->IsPlayingReplay())
		{
			Rig.Replay->TriggerScoreReplay(false, Rig.Attack, FVector(Rig.Attack * GoalLine, 0.0, 420.0));
		}
		if (TestTrue(TEXT("Replay starts mid-flight"), Rig.Replay->IsPlayingReplay()))
		{
			for (int32 I = 20; I < 30; ++I)
			{
				StepPassFrame(I * Dt);
			}
			TestFalse(TEXT("Replay start resets arrival ring (bVisible == false)"),
				Rig.CamMgr->GetArrivalRing().bVisible);

			Rig.Replay->SkipReplay();
			Rig.PC->SetViewTarget(Rig.Pro);
			Rig.PC->SetCameraView(EHurlingCameraView::BeAPro);
			const double ReturnFlightSec = 30 * Dt;
			StepPassFrame(ReturnFlightSec);
			const FHurlArrivalRing& Ring = Rig.CamMgr->GetArrivalRing();
			TestTrue(TEXT("Returning from replay while pass is still live re-arms the arrival ring"), Ring.bVisible);
			if (Ring.bVisible)
			{
				const double CatchErrCm = FVector::Dist2D(Ring.CatchPoint, WindyCatch);
				const double TimeErrSec = FMath::Abs(static_cast<double>(Ring.TimeLeftSec) - (WindyCatchSec - ReturnFlightSec));
				TestTrue(FString::Printf(TEXT("Post-replay ring catch point accurate (%.1f cm <= %.0f)"), CatchErrCm, BlindRingCatchTolCm),
					CatchErrCm <= BlindRingCatchTolCm);
				TestTrue(FString::Printf(TEXT("Post-replay ring time-left accurate (%.3f s <= %.2f)"), TimeErrSec, BlindRingTimeTolSec),
					TimeErrSec <= BlindRingTimeTolSec);
			}
		}

		Rig.Replay->SkipReplay();
		Rig.Replay->ResetBuffer();
		Rig.Replay->SetAllowInAutomation(bPrevAllow);
	}

	RestoreBlindCameraRig(Rig);
	return true;
}

// ============================================================================================================
// 3. WeakSideCancelledLeftOverlay: a left Strike overlay cancelled within 0.6 s before a right-side scoring
//    strike must not flip the striker's-view replay to the right shoulder.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlind_WeakSideCancelledLeftOverlay,
	"HurlingGame.RF.NeonBlind.WeakSideCancelledLeftOverlay",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlind_WeakSideCancelledLeftOverlay::RunTest(const FString&)
{
	UWorld* World = HurlNeonBlindFix1::FindBlindWorld();
	auto* Mode = World ? World->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
	if (!Mode || !PC)
	{
		AddError(TEXT("Run this blind test in the game's standalone client."));
		return false;
	}
	if (!Mode->IsMatch() || Mode->GetMatchTeam(true).Num() < 11 || Mode->IsPlayStopped())
	{
		Mode->SetDrill(*PC, EPracticeDrill::Match);
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindFix1::FBlindCheckCancelledLeftOverlay(*this));
	return true;
}

// ============================================================================================================
// 4. ArrivalRingPostBounceAndVerticalLob:
//    (a) Switching to Pro straight after a bounce while the ball is still airborne must not arm the ring even
//        for one frame.
//    (b) Switching to Pro during the descending half of a near-vertical lob must compute time-left from the
//        descending half, not the coinciding rising half.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlind_ArrivalRingPostBounceAndVerticalLob,
	"HurlingGame.RF.NeonBlind.ArrivalRingPostBounceAndVerticalLob",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlind_ArrivalRingPostBounceAndVerticalLob::RunTest(const FString&)
{
	using namespace HurlNeonBlindFix1;
	FBlindCameraRig Rig;
	if (!GetBlindCameraRig(*this, Rig))
	{
		return false;
	}

	constexpr float Dt = 1.f / 60.f;
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double ChestZ = static_cast<double>(Tuning.ProArrivalCatchHeightCm);
	const double BounceZ = static_cast<double>(Tuning.ProArrivalBounceZCm);
	const FVector ProPos(0.0, 300.0, BlindProZ);
	const FVector Wind = WindAccelerationAt(Rig.Mode->GetBallWindTime());
	const double GravityZ = static_cast<double>(Rig.PC->GetWorld()->GetGravityZ());

	// ---- Part A: Switch to Pro straight after a bounce while ball is still marked airborne ----
	{
		const FVector MatePos = ProPos + FVector(-Rig.Attack * 2800.0, -900.0, 0.0);
		const FVector Origin = MatePos + FVector(0.0, 0.0, 40.0);
		const FVector NominalCatch = ProPos + FVector(0.0, 0.0, ChestZ - BlindProZ);
		const FVector Vel = (NominalCatch - Origin) / 2.0 + FVector(0.0, 0.0, 0.5 * 980.0 * 2.0);

		StageBlindProPass(Rig, ProPos, MatePos, Origin, Dt, EHurlingCameraView::Broadcast);
		Rig.State->NotifyStrike(Rig.Mate, Rig.Pro, Origin, Vel, false, false);

		// Fly briefly on Broadcast, then place the ball below ProArrivalBounceZCm (post-bounce) while still InFlight.
		for (int32 I = 0; I < 10; ++I)
		{
			FVector BallPos, BallVel;
			SimulateBlindWindyFlight(Origin, Vel, Wind, GravityZ, I * Dt, BallPos, BallVel);
			Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
			Rig.State->UpdatePostPhysicsState(BallPos, BallVel, Dt);
			Rig.PC->UpdateCameraManager(Dt);
		}

		// Switch to Pro on the exact post-bounce frame (Z < ProArrivalBounceZCm, ball still off screen and airborne).
		Rig.PC->SetCameraView(EHurlingCameraView::BeAPro);
		int32 ArmedFramesAfterBounce = 0;
		for (int32 I = 0; I < 5; ++I)
		{
			PlaceBlindHurler(*Rig.Pro, ProPos);
			const FVector PostBouncePos(Origin.X + Rig.Attack * (300.0 + 30.0 * I), Origin.Y, FMath::Max(BallRadius, BounceZ - 7.0 + 1.0 * I));
			const FVector PostBounceVel(Rig.Attack * 900.0, 200.0, 180.0);
			Rig.Ball->SetActorLocation(PostBouncePos, false, nullptr, ETeleportType::TeleportPhysics);
			Rig.State->UpdatePostPhysicsState(PostBouncePos, PostBounceVel, Dt);
			Rig.PC->UpdateCameraManager(Dt);
			if (Rig.CamMgr->GetArrivalRing().bVisible)
			{
				++ArmedFramesAfterBounce;
			}
		}
		TestEqual(TEXT("Switching to Pro straight after a bounce never arms the arrival ring (0 frames)"),
			ArmedFramesAfterBounce, 0);
	}

	// ---- Part B: Near-vertical lob — descending half time-left ----
	{
		const FVector MatePos = ProPos + FVector(-Rig.Attack * 1800.0, -400.0, 0.0);
		const FVector Origin = MatePos + FVector(0.0, 0.0, 60.0);
		// Cancel horizontal wind at apex (~1.35 s) so rising and descending paths overlap closely in 3D space.
		const FVector LobVel(-Wind.X * 1.35, -Wind.Y * 1.35, 1400.0);

		FVector LobCatch = FVector::ZeroVector;
		double LobCatchSec = 0.0;
		double LobApexSec = 0.0;
		if (TestTrue(TEXT("Near-vertical lob descends through chest height"),
			FindBlindChestCrossing(Origin, LobVel, Wind, GravityZ, ChestZ, LobCatch, LobCatchSec, LobApexSec)))
		{
			// Switch to Pro well into the descending half (~0.8 s after apex, ~0.5 s before chest crossing).
			const double SwitchFlightSec = FMath::Min(LobApexSec + 0.8, LobCatchSec - 0.35);
			StageBlindProPass(Rig, ProPos, MatePos, Origin, Dt, EHurlingCameraView::Broadcast);
			Rig.State->NotifyStrike(Rig.Mate, Rig.Pro, Origin, LobVel, false, false);

			// Tick on Broadcast up to SwitchFlightSec.
			for (int32 Step = 0; Step * Dt < SwitchFlightSec; ++Step)
			{
				PlaceBlindHurler(*Rig.Pro, ProPos);
				FVector BallPos, BallVel;
				SimulateBlindWindyFlight(Origin, LobVel, Wind, GravityZ, Step * Dt, BallPos, BallVel);
				Rig.Ball->SetActorLocation(BallPos, false, nullptr, ETeleportType::TeleportPhysics);
				Rig.State->UpdatePostPhysicsState(BallPos, BallVel, Dt);
				Rig.PC->UpdateCameraManager(Dt);
			}

			// Switch to Pro on the descending half.
			Rig.PC->SetCameraView(EHurlingCameraView::BeAPro);
			PlaceBlindHurler(*Rig.Pro, ProPos);
			FVector DescPos, DescVel;
			SimulateBlindWindyFlight(Origin, LobVel, Wind, GravityZ, SwitchFlightSec, DescPos, DescVel);
			TestTrue(TEXT("Near-vertical lob is descending at switch"), DescVel.Z < 0.0);
			Rig.Ball->SetActorLocation(DescPos, false, nullptr, ETeleportType::TeleportPhysics);
			Rig.State->UpdatePostPhysicsState(DescPos, DescVel, Dt);
			Rig.PC->UpdateCameraManager(Dt);

			const FHurlArrivalRing& Ring = Rig.CamMgr->GetArrivalRing();
			const double ExpectedTimeLeftSec = LobCatchSec - SwitchFlightSec;
			TestTrue(TEXT("Near-vertical lob arms the arrival ring on switch to Pro"), Ring.bVisible);
			if (Ring.bVisible)
			{
				const double TimeErrSec = FMath::Abs(static_cast<double>(Ring.TimeLeftSec) - ExpectedTimeLeftSec);
				AddInfo(FString::Printf(TEXT("[NeonBlind] VerticalLob: apex %.2f s, switch %.2f s, catch %.2f s, expected left %.3f s, ring left %.3f s (err %.3f s)"),
					LobApexSec, SwitchFlightSec, LobCatchSec, ExpectedTimeLeftSec, Ring.TimeLeftSec, TimeErrSec));
				TestTrue(FString::Printf(TEXT("Near-vertical lob ring time-left comes from descending half (%.3f s vs %.3f s, err <= %.2f s)"),
					Ring.TimeLeftSec, ExpectedTimeLeftSec, BlindLobTimeTolSec), TimeErrSec <= BlindLobTimeTolSec);
			}
		}
	}

	RestoreBlindCameraRig(Rig);
	return true;
}

#endif
