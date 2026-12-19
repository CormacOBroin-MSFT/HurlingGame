#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlHandlingTuning.h"
#include "HurlMatchRules.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlerAnim.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPlayerState.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSidelineCast.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "SkeletalMeshComponentBudgeted.h"
#include "SliotarStateComponent.h"

// Refactor RF1: the strike release is gameplay, the mode ticks before the hurlers, and the two ball states agree.
// fix-ref-legs: strike skill overlays launch from their own posed bas, and the match referee's legs animate.

namespace HurlRFTests
{
	constexpr double RFTestReleaseBudgetSec = 2.0;
	constexpr float RFTestShotPower = .2f;
	constexpr double RFTestHandPassGapCm = 600.0;

	AHurlingPracticeController* PrepareRFWorld(FAutomationTestBase& Test, EPracticeDrill Drill)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld() && World->HasBegunPlay())
			{
				auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
				auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
				if (Mode && Controller && Mode->GetSliotar())
				{
					Mode->SetDrill(*Controller, Drill);
					Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
					return Controller;
				}
			}
		}
		Test.AddError(TEXT("Run this refactor test in the game's standalone client."));
		return nullptr;
	}

	void SendRFInput(APlayerController& Controller, const FKey& Key, EInputEvent Event)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Pressed ? 1.f : 0.f, false, FPlatformTime::Cycles64()));
	}

	void ClearRFArea(AHurlingPracticeMode& Mode, const AHurlingPlayer* KeepA, const AHurlingPlayer* KeepB)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && Other != KeepA && Other != KeepB)
				{
					Other->ResetAt(FTransform(FVector(4200 + 150 * (Index++ % 16), bHome ? 3500 : -3500,
						HurlingPractice::CapsuleHalfHeight + 2.0)));
				}
			}
		}
	}

	/** Strikes with every skeletal mesh on the striker frozen, so no bone-finalized callback can ever fire. */
	class FCheckReleaseWithoutPose final : public IAutomationLatentCommand
	{
	public:
		FCheckReleaseWithoutPose(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 40.0)
		{
		}

		~FCheckReleaseWithoutPose() override
		{
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendRFInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
			}
			for (const TWeakObjectPtr<USkeletalMeshComponent>& Mesh : Frozen)
			{
				if (Mesh.IsValid())
				{
					Mesh->SetComponentTickEnabled(true);
				}
			}
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Captain = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Captain || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("The release test timed out."));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);
			switch (Phase)
			{
			case 0:
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				if (!Mate.IsValid())
				{
					for (AHurlingPlayer* Candidate : Mode->GetMatchTeam(Captain->IsHome()))
					{
						if (IsValid(Candidate) && Candidate != Captain && !Candidate->IsKeeper())
						{
							Mate = Candidate;
							break;
						}
					}
					if (!Mate.IsValid())
					{
						Test.AddError(TEXT("No teammate to receive the hand pass."));
						return true;
					}
					TArray<USkeletalMeshComponent*> Meshes;
					Captain->GetComponents<USkeletalMeshComponent>(Meshes);
					for (USkeletalMeshComponent* Mesh : Meshes)
					{
						Mesh->SetComponentTickEnabled(false);
						Frozen.Add(Mesh);
					}
					Test.TestTrue(TEXT("The striker's skeletal meshes are frozen"), !Frozen.IsEmpty());
				}
				{
					ClearRFArea(*Mode, Captain, Mate.Get());
					const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
					Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
					Mate->ResetAt(FTransform(Attack.Rotation(), Mark + Attack * RFTestHandPassGapCm));
					Ball.GiveTo(*Captain);
				}
				bSawPopUp = false;
				At = Now;
				Phase = 1;
				break;
			case 1:
				if (Now - At < .35)
				{
					return false;
				}
				ShotsBefore = Ball.GetLastShot().Number;
				if (Case == 0)
				{
					Test.TestTrue(TEXT("The hurley strike is accepted"), Captain->TryAIShot(Attack, RFTestShotPower, false));
				}
				else if (Case == 1)
				{
					SendRFInput(*PC, EKeys::Gamepad_RightShoulder, IE_Pressed);
				}
				else
				{
					Test.TestTrue(TEXT("The hand pass is accepted"), Captain->TryAIPassTo(*Mate));
				}
				At = Now;
				Phase = Case == 1 ? 2 : 3;
				break;
			case 2:
				// Off the solo: the strike is queued while the sliotar is balanced on the bas, so it pops up first.
				if (Now - At < .7)
				{
					return false;
				}
				Test.TestTrue(TEXT("The striker is soloing before the pop-up strike"), Captain->IsSoloing());
				Test.TestTrue(TEXT("The pop-up strike is accepted"), Captain->TryAIShot(Attack, RFTestShotPower, false));
				SendRFInput(*PC, EKeys::Gamepad_RightShoulder, IE_Released);
				At = Now;
				Phase = 3;
				break;
			case 3:
			{
				bSawPopUp |= Captain->IsStrikingOffHurley();
				const bool bLaunched = Ball.GetLauncher() == Captain
					&& (Ball.GetState() == ESliotarState::Shot || Ball.GetState() == ESliotarState::Pass);
				if (!bLaunched && Now - At < RFTestReleaseBudgetSec)
				{
					return false;
				}
				static const TCHAR* const Names[] = {TEXT("hurley strike"), TEXT("pop-up strike off the solo"), TEXT("hand pass")};
				Test.TestTrue(FString::Printf(TEXT("The %s leaves the hurler with no bone callback (%.2f s)"), Names[Case], Now - At), bLaunched);
				if (Case == 0)
				{
					Test.TestTrue(TEXT("The hurley strike is a shot"), Ball.GetLastShot().Number == ShotsBefore + 1);
				}
				else if (Case == 1)
				{
					Test.TestTrue(TEXT("The shot came off the hurley after a pop-up"), bSawPopUp && Ball.GetLastShot().Number == ShotsBefore + 1);
				}
				else
				{
					Test.TestTrue(TEXT("The pass was a hand pass"), Ball.WasHandPassed() && Ball.GetState() == ESliotarState::Pass);
				}
				if (++Case == 3)
				{
					return true;
				}
				Phase = 0;
				break;
			}
			default:
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPlayer> Mate;
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> Frozen;
		const double Deadline;
		double At = 0.0;
		int32 Phase = 0;
		int32 Case = 0;
		int32 ShotsBefore = 0;
		bool bSawPopUp = false;
	};

	class FCheckModeTicksFirst final : public IAutomationLatentCommand
	{
	public:
		FCheckModeTicksFirst(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Start(FPlatformTime::Seconds())
		{
		}

		bool Update() override
		{
			if (FPlatformTime::Seconds() - Start < .5)
			{
				return false;
			}
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Test.TestNotNull(TEXT("The practice mode is running"), Mode))
			{
				return true;
			}
			const AHurlingPlayer* Captain = Cast<AHurlingPlayer>(PC->GetPawn());
			int32 Pawns = 0;
			int32 Ordered = 0;
			bool bCaptainOrdered = false;
			for (TActorIterator<AHurlingPlayer> It(PC->GetWorld()); It; ++It)
			{
				AHurlingPlayer* Player = *It;
				++Pawns;
				const bool bAfterMode = Player->PrimaryActorTick.GetPrerequisites().ContainsByPredicate(
					[Mode](const FTickPrerequisite& Prerequisite)
					{
						return Prerequisite.PrerequisiteObject.Get() == Mode && Prerequisite.Get() == &Mode->PrimaryActorTick;
					});
				Ordered += bAfterMode ? 1 : 0;
				bCaptainOrdered |= bAfterMode && Player == Captain;
			}
			Test.TestTrue(FString::Printf(TEXT("The match has the captain and spawned hurlers (%d)"), Pawns), Captain && Pawns > 1);
			Test.TestTrue(TEXT("The captain ticks after the mode"), bCaptainOrdered);
			Test.TestEqual(TEXT("Every hurler ticks after the mode"), Ordered, Pawns);
			return true;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Start;
	};

	/** Walks the ball through every gameplay transition and checks the documented ESliotarState/ESliotarAuthState pairs. */
	class FCheckBallStateMapping final : public IAutomationLatentCommand
	{
	public:
		FCheckBallStateMapping(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 15.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Player = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Player || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("The ball state test timed out."));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			USliotarStateComponent* Auth = Ball.GetStateComponent();
			if (!Test.TestNotNull(TEXT("The sliotar has its state component"), Auth))
			{
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Mark(0.0, 2000.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			const FVector Away(2500.0, -1500.0, 60.0);
			const auto Expect = [&](const TCHAR* Step, ESliotarState Gameplay, std::initializer_list<ESliotarAuthState> Allowed)
			{
				const ESliotarAuthState Actual = Auth->GetBallState();
				bool bAllowed = false;
				for (const ESliotarAuthState State : Allowed)
				{
					bAllowed |= State == Actual;
				}
				Test.TestTrue(FString::Printf(TEXT("%s: gameplay %d (want %d), auth %s"), Step, static_cast<int32>(Ball.GetState()),
					static_cast<int32>(Gameplay), USliotarStateComponent::GetBallStateName(Actual)),
					Ball.GetState() == Gameplay && bAllowed);
			};
			using EAuth = ESliotarAuthState;
			switch (Phase)
			{
			case 0:
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				Player->ResetAt(FTransform(Mark));
				Ball.GiveTo(*Player);
				Expect(TEXT("Catch into the hand"), ESliotarState::Carried, {EAuth::InHand});
				Ball.MoveWithCarrier(*Player, true);
				Expect(TEXT("Solo on the hurley"), ESliotarState::Solo, {EAuth::OnHurley});
				Ball.MoveWithCarrier(*Player, false);
				Expect(TEXT("Solo back to the hand"), ESliotarState::Carried, {EAuth::InHand});
				Ball.Pass(FVector(900.0, 0.0, 300.0));
				Expect(TEXT("Pass"), ESliotarState::Pass, {EAuth::InFlight});
				Ball.GiveTo(*Player);
				Expect(TEXT("Pass caught"), ESliotarState::Carried, {EAuth::InHand});
				Ball.Strike(FVector(2000.0, 0.0, 800.0), .5f, false);
				Expect(TEXT("Strike"), ESliotarState::Shot, {EAuth::InFlight});
				Ball.ParryShot(Away, FVector(0.0, 600.0, 300.0));
				Expect(TEXT("Parried rebound"), ESliotarState::Loose, {EAuth::InFlight});
				At = Now;
				Phase = 1;
				break;
			case 1:
				if (Now - At < AHurlingSliotar::ThirdPartyPickupDelay + .05)
				{
					return false;
				}
				Test.TestTrue(TEXT("The parried rebound is collectable while the camera still tracks its flight"), Ball.CanCollect(*Player));
				Ball.KnockLoose(Away, FVector::ZeroVector);
				Expect(TEXT("Knocked loose on the ground"), ESliotarState::Loose, {EAuth::Loose, EAuth::Contested});
				Auth->NotifyDeadBall(HurlingMatch::ERestart::Free, Mark, Player->IsHome(), Player);
				Ball.GiveTo(*Player);
				Expect(TEXT("Set-piece taker holds the dead ball"), ESliotarState::Carried, {EAuth::DeadBall});
				Ball.MoveWithCarrier(*Player, true);
				Expect(TEXT("Dead ball on the hurley"), ESliotarState::Solo, {EAuth::DeadBall});
				Ball.MoveWithCarrier(*Player, false);
				Ball.Strike(FVector(2000.0, 0.0, 800.0), .5f, false);
				Expect(TEXT("Free struck"), ESliotarState::Shot, {EAuth::InFlight});
				Auth->NotifyScore(false, Player->AttackEnd());
				Expect(TEXT("Scored while the flight carries on"), ESliotarState::Shot, {EAuth::Scored});
				Ball.GiveTo(*Player);
				Expect(TEXT("Back in hand after the score"), ESliotarState::Carried, {EAuth::InHand});
				Ball.Pass(FVector(0.0, 0.0, -500.0));
				Ball.SetActorLocation(Away - FVector(0.0, 0.0, 400.0), false, nullptr, ETeleportType::TeleportPhysics);
				At = Now;
				Phase = 2;
				break;
			case 2:
				if (Ball.GetState() == ESliotarState::Pass && Now - At < 1.0)
				{
					return false;
				}
				Expect(TEXT("Out of bounds below the pitch"), ESliotarState::Loose, {EAuth::Loose, EAuth::Contested});
				Player->ResetAt(FTransform(Mark));
				Ball.GiveTo(*Player);
				return true;
			default:
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Deadline;
		double At = 0.0;
		int32 Phase = 0;
	};

	// ---- fix-ref-legs: strike-overlay contact and the referee's legs ----

	constexpr double RFTestOverlayGapCm = 22.0;
	// Standing strikes launch from the re-measured standing rows (PR A), so the posed bas sits on the table's contact. The rows
	// are the captain's (hurley scale 0.973). The second archetype (1.016) measured 3.7-5.7 cm, a deterministic BodyScale3D
	// anisotropy offset, so it keeps < 6.0 cm per prA-spec.md v3 Amendment (Carbon decision R4, 19 Dec 2026).
	constexpr double RFTestStandingOverlayGapCm = 2.0;
	constexpr double RFTestSecondArchetypeStandingGapCm = 6.0;
	constexpr float RFTestOverlayAgeToleranceSec = .025f;
	constexpr double RFTestRunUpSpeed = 400.0;
	constexpr double RFTestPressureCm = 150.0;
	/** A natural pressured strike: a shoulder lands as the swing begins, leaving him this long to recover (s). */
	constexpr float RFTestContactRecoverySec = .3f;
	/** The second archetype's hurley scale differs from the captain's by at least this. */
	constexpr float RFTestMinHurleyScaleDiff = .03f;
	constexpr double RFTestRefereeRunSpeed = 200.0;
	constexpr double RFTestRefereeStrideCm = 30.0;
	constexpr double RFTestRefereeFacingDeg = 35.0;
	constexpr double RFTestRefereeStillCm = 8.0;
	// The off-ball hurley carry holds the right hand about 18 cm below the swinging left (measured); free arms match.
	constexpr double RFTestRefereeArmCm = 8.0;

	void SendRFAxis(APlayerController& Controller, const FKey& Key, float Value)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, IE_Axis, Value, false, FPlatformTime::Cycles64()));
	}

	/** Freezes every hurler except Keep, so nobody chases or tackles while a test stages a moment; Thaw undoes it. */
	struct FRFFrozenHurlers
	{
		TArray<TWeakObjectPtr<AHurlingPlayer>> Frozen;

		void Freeze(AHurlingPracticeMode& Mode, const AHurlingPlayer* Keep)
		{
			for (const bool bHome : {true, false})
			{
				for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
				{
					if (IsValid(Other) && Other != Keep && !Frozen.Contains(Other))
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
			for (const TWeakObjectPtr<AHurlingPlayer>& Player : Frozen)
			{
				if (Player.IsValid())
				{
					Player->SetActorTickEnabled(true);
					Player->GetCharacterMovement()->SetComponentTickEnabled(true);
				}
			}
			Frozen.Reset();
		}
	};

	/**
	 * Plays every Strike skill overlay (forced through the test override, plus two chooser-picked weak-side strikes)
	 * standing and running, unpressured and pressured, at low and high power, and checks that the ball leaves from the
	 * posed bas with the overlay at its own contact. A natural pressured strike (a shoulder landing as the swing begins) picks
	 * its overlay through the pressured chooser, and a subset of rows replays on a second hurler whose archetype carries a
	 * different hurley scale. Logs each contact in the rig's table form (grip + bas per hurley scale).
	 */
	class FCheckStrikeOverlayContacts final : public IAutomationLatentCommand
	{
	public:
		FCheckStrikeOverlayContacts(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 540.0)
		{
			struct FOverlay
			{
				const TCHAR* Skill;
				float AngleDeg;
			};
			// Weak-side (aim < -28 deg) strikes pick Power/RunLeft; every overlay can come from the pressured chooser, and the
			// Ground, SidelineCut and AerialPull overlays only from that pressured from-hand chooser (the forced cases here).
			static const FOverlay Overlays[] = {
				{TEXT("Skill_Strike_PowerRight"), 45.f}, {TEXT("Skill_Strike_PowerLeft"), -55.f},
				{TEXT("Skill_Strike_RunRight"), 45.f}, {TEXT("Skill_Strike_RunLeft"), -55.f},
				{TEXT("Skill_Strike_GroundRight"), 45.f}, {TEXT("Skill_Strike_GroundLeft"), -55.f},
				{TEXT("Skill_Strike_SidelineCut"), 45.f}, {TEXT("Skill_Strike_AerialPullRight"), 45.f},
				{TEXT("Skill_Strike_AerialPullLeft"), -55.f}, {TEXT("Skill_Strike_OffBalance"), 0.f},
			};
			// Point strikes standing and off a run-up, in both toss windows at low and high power; then goal strikes.
			for (const FOverlay& Overlay : Overlays)
			{
				for (const bool bRun : {false, true})
				{
					for (const bool bPressured : {false, true})
					{
						for (const float Power : {.35f, 1.f})
						{
							Cases.Add({FName(Overlay.Skill), Overlay.AngleDeg, Power, bRun, bPressured, false, false});
						}
					}
				}
			}
			Cases.Add({FName(TEXT("Skill_Strike_PowerLeft")), -55.f, .6f, false, false, true, false});
			Cases.Add({FName(TEXT("Skill_Strike_RunLeft")), -55.f, .6f, true, false, true, false});
			// A straight-ahead run under a shoulder: the pressured chooser picks the weak-side run strike.
			Cases.Add({FName(TEXT("Skill_Strike_RunLeft")), 0.f, .6f, true, true, true, false});
			for (const FOverlay& Overlay : Overlays)
			{
				for (const bool bRun : {false, true})
				{
					Cases.Add({FName(Overlay.Skill), Overlay.AngleDeg, .6f, bRun, false, false, true});
				}
			}
			// The same contacts on a second archetype (another hurley scale): forced rows across the families, both
			// toss windows and a goal, then the chooser's weak-side and pressured picks.
			Cases.Add({FName(TEXT("Skill_Strike_PowerRight")), 45.f, 1.f, false, false, false, false, true});
			Cases.Add({FName(TEXT("Skill_Strike_RunLeft")), -55.f, .35f, true, true, false, false, true});
			Cases.Add({FName(TEXT("Skill_Strike_GroundLeft")), -55.f, 1.f, false, true, false, false, true});
			Cases.Add({FName(TEXT("Skill_Strike_AerialPullRight")), 45.f, .6f, true, false, false, true, true});
			Cases.Add({FName(TEXT("Skill_Strike_OffBalance")), 0.f, 1.f, true, true, false, false, true});
			Cases.Add({FName(TEXT("Skill_Strike_PowerLeft")), -55.f, .6f, false, false, true, false, true});
			Cases.Add({FName(TEXT("Skill_Strike_RunLeft")), 0.f, .6f, true, true, true, false, true});
		}

		~FCheckStrikeOverlayContacts() override
		{
			Frozen.Thaw();
			if (AHurlingPracticeMode* FrozenClockMode = FrozenMode.Get())
			{
				FrozenClockMode->SetMatchClockFrozenForTest(bPrevClockFrozen);
			}
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendRFAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
				if (auto* Captain = Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					Captain->SetStrikeOverlayOverrideForTest(NAME_None);
				}
				if (FirstCaptain.IsValid() && PC->GetPawn() != FirstCaptain.Get())
				{
					PC->SelectHurler(*FirstCaptain, false);
				}
			}
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Captain = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Captain || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("The strike overlay test timed out at case %d of %d."), CaseIndex, Cases.Num()));
				return true;
			}
			UHurlMetaHumanRigComponent* Rig = Captain->GetMetaHumanRig();
			if (!Rig || !Rig->IsActive() || !Rig->GetMetaHumanBody())
			{
				Test.AddWarning(TEXT("The MetaHuman rig is not active, so the measured strike-contact table does not apply."));
				return true;
			}
			if (!bClockFreezeTaken)
			{
				// The live clock must not run down: a long run would otherwise reach half- or full-time between cases.
				FrozenMode = Mode;
				bPrevClockFrozen = Mode->IsMatchClockFrozenForTest();
				FrozenClock = Mode->GetMatchTimeLeft();
				Mode->SetMatchClockFrozenForTest(true);
				bClockFreezeTaken = true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const FCase& Case = Cases[CaseIndex];
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);
			switch (Phase)
			{
			case 0:
			{
				if (Mode->GetMatchRestart() == HurlingMatch::ERestart::FullTime || (Mode->GetMatchHalf() == 2 && Mode->GetMatchTimeLeft() <= 0.f))
				{
					Test.AddError(FString::Printf(TEXT("The match is at full-time (or about to be: half %d, clock %.2f s); the strike overlay test needs live play."),
						Mode->GetMatchHalf(), Mode->GetMatchTimeLeft()));
					return true;
				}
				if (Mode->IsPlayStopped())
				{
					// Half-time resets the clock when it is taken, so the frozen value is read again once play is live.
					bRereadFrozenClock |= Mode->GetMatchRestart() == HurlingMatch::ERestart::Halftime;
					return false;
				}
				if (Mode->GetMatchHalf() == 1 && Mode->GetMatchTimeLeft() <= 0.f)
				{
					// The first half's clock is out but half-time is only queued on the next match tick: wait for it.
					bRereadFrozenClock = true;
					return false;
				}
				if (bRereadFrozenClock)
				{
					FrozenClock = Mode->GetMatchTimeLeft();
					bRereadFrozenClock = false;
				}
				if (!FirstCaptain.IsValid())
				{
					FirstCaptain = Captain;
				}
				if (Case.bSecondArchetype && Captain == FirstCaptain.Get())
				{
					AHurlingPlayer* Second = FindSecondArchetype(*Mode, *Captain);
					const float Diff = Second ? FMath::Abs(HurleyScaleOf(*Second) - HurleyScaleOf(*Captain)) : 0.f;
					if (!Test.TestTrue(FString::Printf(TEXT("A second archetype's hurley scale differs from the captain's %.3f by >= %.2f (%.3f)"),
						HurleyScaleOf(*Captain), RFTestMinHurleyScaleDiff, Diff), Second && Diff >= RFTestMinHurleyScaleDiff))
					{
						return true;
					}
					UE_LOG(LogTemp, Display, TEXT("[RF] StrikeOverlayContact: second archetype %s (archetype %d, hurley scale %.3f) after %s (archetype %d, %.3f)"),
						*Second->GetName(), Second->GetMetaHumanRig()->GetPlayerProfile().ArchetypeIndex, HurleyScaleOf(*Second), *Captain->GetName(),
						Rig->GetPlayerProfile().ArchetypeIndex, HurleyScaleOf(*Captain));
					Captain->SetStrikeOverlayOverrideForTest(NAME_None);
					Frozen.Thaw();
					PC->SelectHurler(*Second, false);
					return false;
				}
				ClearRFArea(*Mode, Captain, nullptr);
				Frozen.Freeze(*Mode, Captain);
				if (!Opponent.IsValid())
				{
					for (AHurlingPlayer* Other : Mode->GetMatchTeam(!Captain->IsHome()))
					{
						if (IsValid(Other) && !Other->IsKeeper())
						{
							Opponent = Other;
							break;
						}
					}
				}
				const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
				Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
				// Each case starts from a fresh animation state (driver Motion Matching mesh and MetaHuman body), so the previous
				// case's turn or follow-through cannot leak into this one.
				Captain->ResetForNewMatch();
				ResetFrame = GFrameCounter;
				Ball.GiveTo(*Captain);
				Captain->SetStrikeOverlayOverrideForTest(Case.bNatural ? NAME_None : Case.Skill);
				At = Now;
				Phase = 1;
				break;
			}
			case 1:
				if (GFrameCounter - ResetFrame < 2 || Now - At < .35)
				{
					return false;
				}
				if (Case.bRun)
				{
					SendRFAxis(*PC, EKeys::Gamepad_LeftX, 1.f);
				}
				At = Now;
				Phase = 2;
				break;
			case 2:
			{
				const double Speed = Captain->GetVelocity().Size2D();
				if (Case.bRun && Speed < RFTestRunUpSpeed && Now - At < 2.5)
				{
					return false;
				}
				if (Case.bRun)
				{
					Test.TestTrue(FString::Printf(TEXT("%s: the run-up reaches %.0f cm/s (%.0f)"), *Label(Case), RFTestRunUpSpeed, Speed),
						Speed >= RFTestRunUpSpeed);
				}
				if (Case.bPressured && Opponent.IsValid())
				{
					const FVector Beside = Captain->GetActorLocation() - Captain->GetActorRightVector() * RFTestPressureCm;
					Opponent->ResetAt(FTransform((Captain->GetActorLocation() - Beside).Rotation(), Beside));
				}
				else if (Opponent.IsValid())
				{
					Opponent->ResetAt(FTransform(FVector(4000.0, 3000.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				}
				const FVector Aim = Captain->GetActorForwardVector().RotateAngleAxis(Case.AngleDeg, FVector::UpVector);
				ShotsBefore = Ball.GetLastShot().Number;
				SpeedAtShot = Speed;
				bReleaseLiveChecked = false;
				if (!Test.TestFalse(FString::Printf(TEXT("%s: play is live at the strike (restart %d, clock %.1f s)"), *Label(Case),
					static_cast<int32>(Mode->GetMatchRestart()), Mode->GetMatchTimeLeft()), Mode->IsPlayStopped()))
				{
					SendRFAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
					if (++CaseIndex == Cases.Num())
					{
						return true;
					}
					Phase = 0;
					break;
				}
				Test.TestTrue(FString::Printf(TEXT("%s: the strike is accepted"), *Label(Case)), Captain->TryAIShot(Aim, Case.Power, Case.bGoal));
				if (Case.bNatural && Case.bPressured)
				{
					// The shoulder lands before the swing begins, so the strike is chosen under pressure.
					Captain->ReceiveContact(FVector::ZeroVector, RFTestContactRecoverySec);
				}
				At = Now;
				Phase = 3;
				break;
			}
			case 3:
			{
				const bool bLaunched = Ball.GetLauncher() == Captain && Ball.GetLastShot().Number > ShotsBefore;
				if (bLaunched && !bReleaseLiveChecked)
				{
					bReleaseLiveChecked = true;
					Test.TestFalse(FString::Printf(TEXT("%s: play is live at the release (restart %d, clock %.1f s)"), *Label(Case),
						static_cast<int32>(Mode->GetMatchRestart()), Mode->GetMatchTimeLeft()), Mode->IsPlayStopped());
				}
				if (!bLaunched && Now - At < RFTestReleaseBudgetSec)
				{
					return false;
				}
				if (Test.TestTrue(FString::Printf(TEXT("%s: the strike launches (play stopped: %s, restart %d, clock %.1f s)"), *Label(Case),
					Mode->IsPlayStopped() ? TEXT("yes") : TEXT("no"), static_cast<int32>(Mode->GetMatchRestart()), Mode->GetMatchTimeLeft()), bLaunched))
				{
					CheckRelease(Case, *Captain, *Rig, Ball);
				}
				SendRFAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
				if (++CaseIndex == Cases.Num())
				{
					UE_LOG(LogTemp, Display, TEXT("[RF] StrikeOverlayContact: %d cases, worst gap %.1f cm, worst overlay-age error %.3f s"),
						Cases.Num(), WorstGap, WorstAgeError);
					Test.TestEqual(TEXT("the match clock stayed frozen through the test"), Mode->GetMatchTimeLeft(), FrozenClock);
					return true;
				}
				Phase = 0;
				break;
			}
			default:
				break;
			}
			return false;
		}

	private:
		struct FCase
		{
			FName Skill;
			float AngleDeg;
			float Power;
			bool bRun;
			bool bPressured;
			bool bNatural;
			bool bGoal;
			bool bSecondArchetype = false;
		};

		FString Label(const FCase& Case) const
		{
			return FString::Printf(TEXT("%s %s%s %s power %.2f%s%s"), *Case.Skill.ToString(), Case.bRun ? TEXT("run") : TEXT("stand"), Case.bGoal ? TEXT(" goal") : TEXT(""),
				Case.bPressured ? TEXT("pressured") : TEXT("unpressured"), Case.Power, Case.bNatural ? TEXT(" (chooser)") : TEXT(""),
				Case.bSecondArchetype ? TEXT(" [second archetype]") : TEXT(""));
		}

		static float HurleyScaleOf(const AHurlingPlayer& Player)
		{
			const UHurlMetaHumanRigComponent* Rig = Player.GetMetaHumanRig();
			return Rig ? Rig->GetPlayerProfile().GetHurleyScale() : 0.f;
		}

		/** The captain's outfield team-mate (on a live MetaHuman rig) whose archetype and hurley scale differ most from his. */
		AHurlingPlayer* FindSecondArchetype(AHurlingPracticeMode& Mode, const AHurlingPlayer& First) const
		{
			const UHurlMetaHumanRigComponent* FirstRig = First.GetMetaHumanRig();
			const int32 FirstArchetype = FirstRig ? FirstRig->GetPlayerProfile().ArchetypeIndex : INDEX_NONE;
			AHurlingPlayer* Best = nullptr;
			float BestDiff = 0.f;
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(First.IsHome()))
			{
				const UHurlMetaHumanRigComponent* Rig = IsValid(Other) && Other != &First && !Other->IsKeeper() ? Other->GetMetaHumanRig() : nullptr;
				if (!Rig || !Rig->IsActive() || !Rig->GetMetaHumanBody() || Rig->GetPlayerProfile().ArchetypeIndex == FirstArchetype)
				{
					continue;
				}
				const float Diff = FMath::Abs(HurleyScaleOf(*Other) - HurleyScaleOf(First));
				if (Diff > BestDiff)
				{
					BestDiff = Diff;
					Best = Other;
				}
			}
			return Best;
		}

		void CheckRelease(const FCase& Case, const AHurlingPlayer& Captain, const UHurlMetaHumanRigComponent& Rig, const AHurlingSliotar& Ball)
		{
			const FName Skill = Captain.GetActiveSkillId();
			Test.TestEqual(FString::Printf(TEXT("%s: the overlay plays through the release"), *Label(Case)), Skill, Case.Skill);
			const FHurlingSkillEntry* Entry = FHurlingSkillLibrary::Get().FindById(Skill);
			const float AgeError = Entry ? FMath::Abs(Captain.GetActiveSkillAge() - Entry->ContactTime) : 1.f;
			WorstAgeError = FMath::Max(WorstAgeError, AgeError);
			Test.TestTrue(FString::Printf(TEXT("%s: the overlay is at its own contact on release (age %.3f s, contact %.3f s)"),
				*Label(Case), Captain.GetActiveSkillAge(), Entry ? Entry->ContactTime : -1.f), AgeError <= RFTestOverlayAgeToleranceSec);

			const double Gap = FVector::Dist(Ball.GetShotOrigin(), Captain.GetHurleyBasWorld());
			WorstGap = FMath::Max(WorstGap, Gap);
			Test.TestTrue(FString::Printf(TEXT("%s: launches from the posed bas (gap %.1f cm)"), *Label(Case), Gap), Gap < RFTestOverlayGapCm);
			if (!Case.bRun)
			{
				const double StandingGapCm = Case.bSecondArchetype ? RFTestSecondArchetypeStandingGapCm : RFTestStandingOverlayGapCm;
				Test.TestTrue(FString::Printf(TEXT("%s: a standing strike launches within %.1f cm of the posed bas (gap %.2f cm)"), *Label(Case),
					StandingGapCm, Gap), Gap < StandingGapCm);
			}

			// Measurement in the table's form: MetaHumanBody space, less the strike-travel correction the release adds.
			const FTransform BodyTx = Rig.GetMetaHumanBody()->GetComponentTransform();
			FVector Row = FVector::ZeroVector;
			Rig.GetStrikeContactLocal(Captain.GetSwingClip(), Skill, Row);
			const FVector Correction = BodyTx.InverseTransformPosition(Ball.GetShotOrigin()) - Row;
			const FVector Grip = BodyTx.InverseTransformPosition(Captain.GetHurleyGripWorld()) - Correction;
			const FVector Bas = BodyTx.InverseTransformPosition(Captain.GetHurleyBasWorld()) - Correction;
			const float Scale = FMath::Max(Rig.GetPlayerProfile().GetHurleyScale(), .1f);
			const FVector PerScale = (Bas - Grip) / Scale;
			UE_LOG(LogTemp, Display,
				TEXT("[RF] StrikeOverlayContact %s %s%s %s power %.2f speed %.0f scale %.3f: grip=(%.2f, %.2f, %.2f) basPerScale=(%.2f, %.2f, %.2f) gap=%.1f age=%.3f/%.3f"),
				*Skill.ToString(), Case.bRun ? TEXT("run") : TEXT("stand"), Case.bGoal ? TEXT("-goal") : TEXT(""),
				Case.bPressured ? TEXT("pressured") : TEXT("unpressured"), Case.Power, SpeedAtShot, Scale, Grip.X, Grip.Y, Grip.Z, PerScale.X, PerScale.Y, PerScale.Z, Gap,
				Captain.GetActiveSkillAge(), Entry ? Entry->ContactTime : -1.f);
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPlayer> Opponent;
		TWeakObjectPtr<AHurlingPlayer> FirstCaptain;
		TWeakObjectPtr<AHurlingPracticeMode> FrozenMode;
		FRFFrozenHurlers Frozen;
		TArray<FCase> Cases;
		const double Deadline;
		double At = 0.0;
		double SpeedAtShot = 0.0;
		double WorstGap = 0.0;
		float WorstAgeError = 0.f;
		float FrozenClock = 0.f;
		uint64 ResetFrame = 0;
		bool bPrevClockFrozen = false;
		bool bClockFreezeTaken = false;
		bool bRereadFrozenClock = false;
		bool bReleaseLiveChecked = false;
		int32 CaseIndex = 0;
		int32 Phase = 0;
		int32 ShotsBefore = 0;
	};

	/** Puts the ball with the captain at the far end from the referee, with everyone else frozen out of the way. */
	AHurlingSidelineCast* StageRefereeRun(FAutomationTestBase& Test, AHurlingPracticeMode& Mode, AHurlingPlayer& Captain,
		FRFFrozenHurlers& Frozen)
	{
		AHurlingSidelineCast* Officials = Mode.GetPitch() ? Mode.GetPitch()->GetSidelineCast() : nullptr;
		if (!Test.TestNotNull(TEXT("The match has its sideline cast"), Officials))
		{
			return nullptr;
		}
		ClearRFArea(Mode, &Captain, nullptr);
		Frozen.Freeze(Mode, &Captain);
		const double FarX = Officials->GetRefereeLocation().X > 0.0 ? -5000.0 : 5000.0;
		Captain.ResetAt(FTransform(FVector(FarX, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
		Mode.GetSliotar()->GiveTo(Captain);
		return Officials;
	}

	/** The referee runs a long way across the pitch: its legs stride and alternate, it runs facing its travel, and it stands still once there. */
	class FCheckRefereeLegs final : public IAutomationLatentCommand
	{
	public:
		FCheckRefereeLegs(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 60.0)
		{
		}

		~FCheckRefereeLegs() override
		{
			Frozen.Thaw();
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Captain = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Captain || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("The referee legs test timed out in phase %d."), Phase));
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			switch (Phase)
			{
			case 0:
			{
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				Officials = StageRefereeRun(Test, *Mode, *Captain, Frozen);
				if (!Officials.IsValid())
				{
					return true;
				}
				USkeletalMeshComponent* Body = Cast<USkeletalMeshComponent>(Officials->GetRefereeBody());
				const auto* Anim = Body ? Cast<UHurlerAnimInstance>(Body->GetAnimInstance()) : nullptr;
				Test.TestTrue(TEXT("The referee's body is a skeletal mesh on the hurler locomotion"), Anim && Anim->HasClips());
				if (!Anim)
				{
					return true;
				}
				int32 Hidden = 0;
				int32 Gear = 0;
				for (const TCHAR* Slot : {TEXT("Hurley"), TEXT("HurleyGrip"), TEXT("HurleyBand"), TEXT("Helmet"), TEXT("HelmetTrim"),
					TEXT("Cage"), TEXT("Numbers")})
				{
					const int32 Material = Body->GetMaterialIndex(Slot);
					if (Material != INDEX_NONE)
					{
						++Gear;
						Hidden += Body->IsMaterialSectionShown(Material, 0) ? 0 : 1;
					}
				}
				Test.TestTrue(FString::Printf(TEXT("The referee carries no hurley, helmet or number (%d of %d hidden)"), Hidden, Gear),
					Gear > 0 && Hidden == Gear);
				RefBody = Body;
				At = Now;
				Phase = 1;
				break;
			}
			case 1:
			{
				USkeletalMeshComponent* Body = RefBody.Get();
				if (!Body || !Officials.IsValid())
				{
					return true;
				}
				const FVector Velocity = Officials->GetRefereeVelocity();
				const double Speed = Velocity.Size2D();
				if (Speed < RFTestRefereeRunSpeed)
				{
					if (Samples == 0 && Now - At > 10.0)
					{
						Test.AddError(FString::Printf(TEXT("The referee never ran (%.0f cm/s)."), Speed));
						return true;
					}
					return false;
				}
				if (Samples++ == 0)
				{
					At = Now;
				}
				const FVector Travel = Velocity.GetSafeNormal2D();
				const double Stride = FVector::DotProduct(Body->GetSocketLocation(TEXT("foot_l")) - Body->GetSocketLocation(TEXT("foot_r")), Travel);
				MaxStride = FMath::Max(MaxStride, FMath::Abs(Stride));
				const int32 Sign = Stride > 5.0 ? 1 : Stride < -5.0 ? -1 : 0;
				if (Sign != 0 && Sign != LastSign)
				{
					SignChanges += LastSign != 0 ? 1 : 0;
					LastSign = Sign;
				}
				const FVector Facing = Body->GetAttachParent()->GetForwardVector().GetSafeNormal2D();
				const double FacingDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Facing, Travel), -1.0, 1.0)));
				if (Speed > 250.0)
				{
					WorstFacingDeg = FMath::Max(WorstFacingDeg, FacingDeg);
				}
				const double Pelvis = Body->GetSocketLocation(TEXT("pelvis")).Z;
				HandRSum += Body->GetSocketLocation(TEXT("hand_r")).Z - Pelvis;
				HandLSum += Body->GetSocketLocation(TEXT("hand_l")).Z - Pelvis;
				if (Now - At < 2.0)
				{
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("The referee's running stride opens (%.0f cm)"), MaxStride), MaxStride > RFTestRefereeStrideCm);
				Test.TestTrue(FString::Printf(TEXT("The referee's legs alternate (%d crossings in 2 s)"), SignChanges), SignChanges >= 2);
				Test.TestTrue(FString::Printf(TEXT("The referee runs facing its travel (worst %.0f deg)"), WorstFacingDeg),
					WorstFacingDeg < RFTestRefereeFacingDeg);
				const double HandR = HandRSum / Samples;
				const double HandL = HandLSum / Samples;
				Test.TestTrue(FString::Printf(TEXT("The referee's right arm swings free, not in the hurley carry (hands %.1f and %.1f cm above the pelvis)"),
					HandR, HandL), FMath::Abs(HandR - HandL) < RFTestRefereeArmCm);
				UE_LOG(LogTemp, Display, TEXT("[RF] RefereeRun: stride %.1f cm, %d crossings, facing within %.1f deg, hands above pelvis R %.1f L %.1f cm"),
					MaxStride, SignChanges, WorstFacingDeg, HandR, HandL);
				At = Now;
				Phase = 2;
				break;
			}
			case 2:
			{
				USkeletalMeshComponent* Body = RefBody.Get();
				if (!Body || !Officials.IsValid())
				{
					return true;
				}
				if (Officials->GetRefereeVelocity().Size2D() > 5.0)
				{
					if (Now - At > 20.0)
					{
						Test.AddError(TEXT("The referee never settled."));
						return true;
					}
					return false;
				}
				if (!StillFrom)
				{
					StillFrom = Now;
					StillFootL = Body->GetSocketLocation(TEXT("foot_l"));
					StillFootR = Body->GetSocketLocation(TEXT("foot_r"));
				}
				StillDrift = FMath::Max(StillDrift, FMath::Max(FVector::Dist(Body->GetSocketLocation(TEXT("foot_l")), StillFootL),
					FVector::Dist(Body->GetSocketLocation(TEXT("foot_r")), StillFootR)));
				if (Now - *StillFrom < .5)
				{
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("The settled referee's feet stay planted (%.1f cm in 0.5 s)"), StillDrift),
					StillDrift < RFTestRefereeStillCm);
				return true;
			}
			default:
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingSidelineCast> Officials;
		TWeakObjectPtr<USkeletalMeshComponent> RefBody;
		FRFFrozenHurlers Frozen;
		const double Deadline;
		double At = 0.0;
		double MaxStride = 0.0;
		double WorstFacingDeg = 0.0;
		double HandRSum = 0.0;
		double HandLSum = 0.0;
		double StillDrift = 0.0;
		TOptional<double> StillFrom;
		FVector StillFootL = FVector::ZeroVector;
		FVector StillFootR = FVector::ZeroVector;
		int32 Samples = 0;
		int32 SignChanges = 0;
		int32 LastSign = 0;
		int32 Phase = 0;
	};

	/** Replay frames carry the referee's gait, and applying a blended frame drives its animation from it. */
	class FCheckRefereeReplayGait final : public IAutomationLatentCommand
	{
	public:
		FCheckRefereeReplayGait(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 30.0)
		{
		}

		~FCheckRefereeReplayGait() override
		{
			if (Officials.IsValid())
			{
				Officials->SetReplayControlEnabled(false);
			}
			Frozen.Thaw();
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Captain = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Captain || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("The referee replay test timed out in phase %d."), Phase));
				return true;
			}
			const double Now = PC->GetWorld()->GetTimeSeconds();
			switch (Phase)
			{
			case 0:
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				Officials = StageRefereeRun(Test, *Mode, *Captain, Frozen);
				if (!Officials.IsValid())
				{
					return true;
				}
				At = Now;
				Phase = 1;
				break;
			case 1:
				if (Officials->GetRefereeVelocity().Size2D() < RFTestRefereeRunSpeed)
				{
					if (Now - At > 10.0)
					{
						Test.AddError(TEXT("The referee never ran."));
						return true;
					}
					return false;
				}
				Officials->CaptureOfficialsSnapshot(A);
				At = Now;
				Phase = 2;
				break;
			case 2:
			{
				if (Now - At < .25)
				{
					return false;
				}
				Officials->CaptureOfficialsSnapshot(B);
				Test.TestTrue(FString::Printf(TEXT("A replay frame records the running referee's speed (%.0f cm/s)"), A.RefereeSpeed),
					A.RefereeSpeed > RFTestRefereeRunSpeed);
				Test.TestTrue(FString::Printf(TEXT("The recorded gait advances between frames (%.3f -> %.3f)"), A.RefereeGaitPhase, B.RefereeGaitPhase),
					!FMath::IsNearlyEqual(A.RefereeGaitPhase, B.RefereeGaitPhase, 1e-3f));

				FReplayOfficialsSnapshot Wrap0 = A;
				FReplayOfficialsSnapshot Wrap1 = A;
				Wrap0.RefereeGaitPhase = .95f;
				Wrap1.RefereeGaitPhase = .05f;
				const float Wrapped = FReplayOfficialsSnapshot::Blend(Wrap0, Wrap1, .5f).RefereeGaitPhase;
				Test.TestTrue(FString::Printf(TEXT("The gait phase blends the short way round the cycle (%.3f)"), Wrapped),
					FMath::Min(Wrapped, 1.f - Wrapped) < 1e-3f);

				Officials->SetReplayControlEnabled(true);
				Officials->ApplyInterpolatedOfficialsSnapshot(A, B, .5f);
				const FReplayOfficialsSnapshot Mid = FReplayOfficialsSnapshot::Blend(A, B, .5f);
				FHurlerPoseInput Input;
				const bool bAnimated = Officials->GetRefereeAnimInput(Input);
				Test.TestTrue(TEXT("The replayed referee's animation is driven by the recorded frame"), bAnimated
					&& FMath::IsNearlyEqual(Input.Speed, Mid.RefereeSpeed, .5f)
					&& FMath::IsNearlyEqual(Input.GaitPhase, Mid.RefereeGaitPhase, 1e-3f)
					&& FMath::IsNearlyEqual(Input.IdlePhase, Mid.RefereeIdlePhase, 1e-3f)
					&& FMath::IsNearlyEqual(Input.LookWeight, Mid.RefereeLookWeight, 1e-3f)
					&& Input.LookLocal.Equals(Mid.RefereeLookLocal, .1));
				Officials->SetReplayControlEnabled(false);
				const bool bRestored = Officials->GetRefereeAnimInput(Input);
				Test.TestTrue(TEXT("Leaving the replay restores the live referee's gait"), bRestored
					&& FMath::IsNearlyEqual(Input.Speed, B.RefereeSpeed, .5f) && FMath::IsNearlyEqual(Input.GaitPhase, B.RefereeGaitPhase, 1e-3f));
				return true;
			}
			default:
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingSidelineCast> Officials;
		FRFFrozenHurlers Frozen;
		FReplayOfficialsSnapshot A;
		FReplayOfficialsSnapshot B;
		const double Deadline;
		double At = 0.0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_StrikeContactOverlays, "HurlingGame.RF.StrikeContact.Overlays",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_StrikeContactOverlays::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckStrikeOverlayContacts(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_RefereeLegsAnimate, "HurlingGame.RF.Referee.LegsAnimate",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_RefereeLegsAnimate::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckRefereeLegs(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_RefereeReplayGait, "HurlingGame.RF.Referee.ReplayGait",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_RefereeReplayGait::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckRefereeReplayGait(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_BallReleaseNotFromAnimCallback, "HurlingGame.RF.BallRelease.NotFromAnimCallback",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_BallReleaseNotFromAnimCallback::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckReleaseWithoutPose(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_TickOrderModeBeforePawns, "HurlingGame.RF.TickOrder.ModeBeforePawns",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_TickOrderModeBeforePawns::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Match))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckModeTicksFirst(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF_BallStateConsistency, "HurlingGame.RF.BallState.Consistency",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF_BallStateConsistency::RunTest(const FString&)
{
	if (auto* PC = HurlRFTests::PrepareRFWorld(*this, EPracticeDrill::Solo))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRFTests::FCheckBallStateMapping(*this, *PC));
		return true;
	}
	return false;
}

// ================================================================================================================
// RF2a: the match state lives on AHurlingGameState (with atomic phase and score events), the human's identity and Be a Pro
// ledger on AHurlingPlayerState, and the carry, foul and restart decisions in the pure HurlMatchRules.
// ================================================================================================================
namespace HurlRF2Tests
{
	constexpr float RF2TestSimHalfSec = 8.f;
	constexpr int32 RF2TestSeed = 120600;
	constexpr double RF2TestTimeoutSec = 150.0;
	constexpr double RF2TestStartDelaySec = .5;
	constexpr double RF2TestOvercarryJumpCm = 1500.0;
	constexpr int32 RF2TestLiveWindowFrames = 120;

	AHurlingPracticeController* FindRF2Controller(FAutomationTestBase& Test)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld() && World->HasBegunPlay())
			{
				auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
				auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
				if (Mode && Controller && Mode->GetSliotar())
				{
					return Controller;
				}
			}
		}
		Test.AddError(TEXT("Run this refactor test in the game's standalone client."));
		return nullptr;
	}

	/** Puts back what the scripted tests change in the shared session: the sim clock, Be a Pro and the activity. */
	class FRF2SessionRestore
	{
	public:
		FRF2SessionRestore() = default;
		FRF2SessionRestore(const FRF2SessionRestore&) = delete;
		FRF2SessionRestore& operator=(const FRF2SessionRestore&) = delete;
		~FRF2SessionRestore() { Restore(); }

		void Capture(AHurlingPracticeMode& InMode, AHurlingPracticeController& InController, const AHurlingGameState& State)
		{
			Mode = &InMode;
			Controller = &InController;
			Activity = State.GetActivity();
			bBeAPro = State.GetMatchOptions().bBeAPro;
			ProShirt = State.GetMatchOptions().ProShirt;
			bCaptured = true;
		}

		void Restore()
		{
			if (!bCaptured)
			{
				return;
			}
			bCaptured = false;
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* C = Controller.Get();
			const AHurlingGameState* S = M ? M->GetWorld()->GetGameState<AHurlingGameState>() : nullptr;
			if (!M || !C || !S)
			{
				return;
			}
			M->StopSimMatch();
			if (S->GetMatchOptions().bBeAPro != bBeAPro || S->GetMatchOptions().ProShirt != ProShirt)
			{
				M->SetBeAPro(*C, bBeAPro, ProShirt);
			}
			M->SetDrill(*C, Activity);
		}

	private:
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		EPracticeDrill Activity = EPracticeDrill::Match;
		bool bBeAPro = false;
		int32 ProShirt = 11;
		bool bCaptured = false;
	};

	/** Resolves the mode, the game state and the player state, failing cleanly (no crash) on a base without them. */
	bool ResolveRF2(FAutomationTestBase& Test, AHurlingPracticeController* PC, AHurlingPracticeMode*& OutMode,
		AHurlingGameState*& OutState, AHurlingPlayerState*& OutPlayer)
	{
		OutMode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
		OutState = PC ? PC->GetWorld()->GetGameState<AHurlingGameState>() : nullptr;
		OutPlayer = PC ? PC->GetPlayerState<AHurlingPlayerState>() : nullptr;
		return Test.TestNotNull(TEXT("The practice mode is running"), OutMode)
			&& Test.TestNotNull(TEXT("The world's game state is an AHurlingGameState"), OutState)
			&& Test.TestNotNull(TEXT("The human's player state is an AHurlingPlayerState"), OutPlayer);
	}

	FString RestartMessage(const AHurlingGameState& State) { return State.GetMatchMessage(); }

	class FCheckStateClasses final : public IAutomationLatentCommand
	{
	public:
		FCheckStateClasses(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Start(FPlatformTime::Seconds())
		{
		}

		bool Update() override
		{
			if (FPlatformTime::Seconds() - Start < RF2TestStartDelaySec)
			{
				return false;
			}
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = nullptr;
			AHurlingGameState* State = nullptr;
			AHurlingPlayerState* Player = nullptr;
			if (!ResolveRF2(Test, PC, Mode, State, Player))
			{
				return true;
			}
			Test.TestTrue(TEXT("The game state shares the mode's venue actors"),
				State->GetSliotar() == Mode->GetSliotar() && State->GetPitch() == Mode->GetPitch()
				&& State->GetPortraitRig() == Mode->GetPortraitRig() && State->GetSliotar() != nullptr);
			Test.TestFalse(TEXT("The game state never ticks"), State->PrimaryActorTick.bCanEverTick);
			Test.TestTrue(TEXT("The mode's squads are the game state's squads"),
				&Mode->GetMatchTeam(true) == &State->GetTeam(true) && &Mode->GetMatchTeam(false) == &State->GetTeam(false));
			Test.TestTrue(TEXT("The mode's activity is the game state's"),
				Mode->IsMatch() == State->IsMatch() && Mode->IsSetup() == State->IsSetup() && Mode->IsContactDrill() == State->IsContactDrill());
			int32 GameStates = 0;
			int32 PlayerStates = 0;
			for (TActorIterator<AGameStateBase> It(PC->GetWorld()); It; ++It)
			{
				++GameStates;
			}
			for (TActorIterator<APlayerState> It(PC->GetWorld()); It; ++It)
			{
				++PlayerStates;
			}
			Test.TestEqual(TEXT("Still one game state actor"), GameStates, 1);
			Test.TestEqual(TEXT("Still one player state actor (AI hurlers have none)"), PlayerStates, 1);
			return true;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Start;
	};

	/** A short seeded half through the throw-in, a point, an overcarry free, a sideline, half-time and full-time. */
	class FCheckMatchFlow final : public IAutomationLatentCommand
	{
	public:
		FCheckMatchFlow(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Start(FPlatformTime::Seconds())
		{
		}

		bool Update() override
		{
			using namespace HurlingMatch;
			using namespace HurlingPractice;
			const double Now = FPlatformTime::Seconds();
			if (Now - Start < RF2TestStartDelaySec)
			{
				return false;
			}
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = nullptr;
			AHurlingGameState* State = nullptr;
			AHurlingPlayerState* Player = nullptr;
			if (!ResolveRF2(Test, PC, Mode, State, Player))
			{
				return true;
			}
			if (Now - Start > RF2TestTimeoutSec)
			{
				Test.AddError(FString::Printf(TEXT("The scripted match stalled at step %d (phase %d, restart %d)"),
					Step, static_cast<int32>(State->GetPhase()), static_cast<int32>(State->GetRestart())));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const auto& Home = State->GetTeam(true);
			const FOptions& Options = State->GetMatchOptions();
			const bool bLive = State->GetPhase() == EHurlMatchPhase::Live && State->GetReadySetPiece() == ERestart::None;
			if (Step == 0)
			{
				Restore.Capture(*Mode, *PC, *State);
				if (Options.bBeAPro)
				{
					Mode->SetBeAPro(*PC, false, Options.ProShirt);
				}
				Mode->SetDrill(*PC, EPracticeDrill::Match);
				Test.TestTrue(TEXT("A new match opens on the throw-in stoppage in the first half with a full clock and no score"),
					State->GetPhase() == EHurlMatchPhase::Stoppage && State->GetRestart() == ERestart::ThrowIn
					&& State->GetMatchHalf() == 1 && State->GetMatchTimeLeft() == State->GetMatchHalfLength()
					&& State->GetScore(true).Total() == 0 && State->GetScore(false).Total() == 0);
				Test.TestEqual(TEXT("The throw-in message"), RestartMessage(*State), FString(TEXT("First half - win the throw-in")));
				Test.TestTrue(TEXT("Both squads are on the game state in shirt order, with the human's pawn as home #11"),
					State->GetTeam(true).Num() == TeamSize && State->GetTeam(false).Num() == TeamSize
					&& Home[10] && Home[10]->GetShirtNumber() == 11 && Home[0]->IsKeeper());
				if (!Test.TestTrue(TEXT("The seeded short half starts"), Mode->StartSimMatch(RF2TestSimHalfSec, FVector2D::ZeroVector, RF2TestSeed)))
				{
					return true;
				}
				Test.TestTrue(TEXT("The sim half length is the game state's clock"),
					State->GetMatchHalfLength() == RF2TestSimHalfSec && State->GetMatchTimeLeft() == RF2TestSimHalfSec);
				++Step;
			}
			else if (Step == 1 && bLive)
			{
				Ball.PlaceLoose(FVector(GoalLine - 400.0, 0.0, BallRadius));
				Mode->ObserveMatchBall(FVector(7150, -180, 400), FVector(7430, -160, 340));
				Test.TestEqual(TEXT("A first-half point over the +X bar is the home side's"), State->GetScore(true).Points, 1);
				Test.TestTrue(TEXT("The point stops play for the away puck-out"),
					State->GetPhase() == EHurlMatchPhase::Stoppage && State->GetRestart() == ERestart::PuckOut && !State->IsHomeRestart());
				Test.TestEqual(TEXT("The point message"), RestartMessage(*State),
					FString::Printf(TEXT("%s point - %s puck-out"), Options.Club(true).Name, Options.Club(false).Name));
				++Step;
			}
			else if (Step == 2 && bLive)
			{
				Carrier = Home[5];
				Carrier->SetActorLocation(FVector(-1000.0, 0.0, CapsuleHalfHeight + 2.0), false, nullptr, ETeleportType::TeleportPhysics);
				Ball.GiveTo(*Carrier);
				++Step;
			}
			else if (Step == 3)
			{
				AHurlingPlayer* Held = Carrier.Get();
				if (!Held || Ball.GetCarrier() != Held || State->GetPhase() != EHurlMatchPhase::Live)
				{
					Step = 2;
					return false;
				}
				if (State->GetLedgerCarrier() != Held)
				{
					return false;
				}
				const int32 Allowed = UHurlHandlingTuning::GetDefault().Rules.AllowedHandReturns(EHurlPossessionStart::Caught);
				Test.TestTrue(TEXT("The carry ledger registers the new carrier with a fresh budget"),
					State->GetHandReturnsLeft(*Held) == Allowed && Mode->GetHandReturnsLeft(*Held) == Allowed
					&& State->GetCarryFraction() < 1.f && Mode->GetCarryFraction() == State->GetCarryFraction());
				Jump = Held->GetActorLocation() + FVector(RF2TestOvercarryJumpCm, 0.0, 0.0);
				Held->SetActorLocation(Jump, false, nullptr, ETeleportType::TeleportPhysics);
				++Step;
			}
			else if (Step == 4 && State->GetRestart() != ERestart::None)
			{
				Test.TestTrue(TEXT("Carrying past the allowance awards the away side a free where he stood"),
					State->GetRestart() == ERestart::Free && !State->IsHomeRestart() && State->GetPhase() == EHurlMatchPhase::Stoppage
					&& FVector::Dist2D(State->GetRestartAt(), Jump) < 60.0);
				Test.TestTrue(TEXT("The overcarry message"), RestartMessage(*State).StartsWith(TEXT("Overcarrying - ")));
				++Step;
			}
			else if (Step == 5 && bLive)
			{
				Ball.PlaceLoose(FVector(600.0, Touchline - 100.0, BallRadius));
				Mode->ObserveMatchBall(FVector(600, Touchline - 30, 80), FVector(620, Touchline + 30, 82));
				Test.TestTrue(TEXT("An untouched ball over the sideline is a home cut"),
					State->GetRestart() == ERestart::Sideline && State->IsHomeRestart());
				Test.TestEqual(TEXT("The sideline message"), RestartMessage(*State), FString::Printf(TEXT("%s sideline cut"), Options.Club(true).Name));
				++Step;
			}
			else if (Step == 6 && State->GetPhase() == EHurlMatchPhase::HalfTime)
			{
				Test.TestTrue(TEXT("The first half ends on a stopped clock"),
					State->GetRestart() == ERestart::Halftime && State->GetMatchTimeLeft() == 0.f && State->GetMatchHalf() == 1);
				Test.TestEqual(TEXT("The half-time message"), RestartMessage(*State), FString(TEXT("HALF-TIME - switching ends")));
				++Step;
			}
			else if (Step == 7 && State->GetMatchHalf() == 2 && State->GetPhase() == EHurlMatchPhase::Live)
			{
				Test.TestTrue(TEXT("The second half switches ends, resets the clock and keeps the score"),
					State->AttackEnd(true) == -1.0 && State->AttackEnd(false) == 1.0
					&& State->GetMatchTimeLeft() <= RF2TestSimHalfSec && State->GetScore(true).Points >= 1);
				++Step;
			}
			else if (Step == 8 && State->GetPhase() == EHurlMatchPhase::FullTime)
			{
				Test.TestTrue(TEXT("Full-time stops the clock with a result"),
					State->GetRestart() == ERestart::FullTime && State->GetMatchTimeLeft() == 0.f
					&& RestartMessage(*State).StartsWith(TEXT("FULL-TIME - ")) && Mode->IsPlayStopped());
				Restore.Restore();
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Start;
		int32 Step = 0;
		TWeakObjectPtr<AHurlingPlayer> Carrier;
		FVector Jump = FVector::ZeroVector;
		FRF2SessionRestore Restore;
	};

	/** OnPhaseChanged and OnScoreChanged fire once per settled transition, never on a half-applied one. */
	class FCheckStateEvents final : public IAutomationLatentCommand
	{
	public:
		FCheckStateEvents(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Start(FPlatformTime::Seconds())
		{
		}

		virtual ~FCheckStateEvents() override
		{
			if (AHurlingGameState* State = BoundState.Get())
			{
				State->OnPhaseChanged.Remove(PhaseHandle);
				State->OnScoreChanged.Remove(ScoreHandle);
			}
		}

		bool Update() override
		{
			using namespace HurlingMatch;
			using namespace HurlingPractice;
			const double Now = FPlatformTime::Seconds();
			if (Now - Start < RF2TestStartDelaySec)
			{
				return false;
			}
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = nullptr;
			AHurlingGameState* State = nullptr;
			AHurlingPlayerState* Player = nullptr;
			if (!ResolveRF2(Test, PC, Mode, State, Player))
			{
				return true;
			}
			if (Now - Start > RF2TestTimeoutSec)
			{
				Test.AddError(FString::Printf(TEXT("The event script stalled at step %d"), Step));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const bool bLive = State->GetPhase() == EHurlMatchPhase::Live && State->GetReadySetPiece() == ERestart::None;
			if (Step == 0)
			{
				Restore.Capture(*Mode, *PC, *State);
				if (State->GetMatchOptions().bBeAPro)
				{
					Mode->SetBeAPro(*PC, false, State->GetMatchOptions().ProShirt);
				}
				Bind(*State);
				const EHurlMatchPhase Before = State->GetPhase();
				Mode->SetDrill(*PC, EPracticeDrill::Setup);
				ExpectPhases(TEXT("Entering setup"), Before == EHurlMatchPhase::Setup ? TArray<EHurlMatchPhase>{}
					: TArray<EHurlMatchPhase>{Before, EHurlMatchPhase::Setup});
				Mode->SetDrill(*PC, EPracticeDrill::Solo);
				ExpectPhases(TEXT("Setup to a drill"), {EHurlMatchPhase::Setup, EHurlMatchPhase::Drill});
				Mode->SetDrill(*PC, EPracticeDrill::Match);
				ExpectPhases(TEXT("A drill to a match is one event straight to the throw-in (never a transient Live)"),
					{EHurlMatchPhase::Drill, EHurlMatchPhase::Stoppage});
				Test.TestTrue(TEXT("Score events from a match reset only report cleared scores"),
					Scores.FindByPredicate([](const FScoreEvent& E) { return E.Goals != 0 || E.Points != 0 || E.bGoal; }) == nullptr);
				Scores.Reset();
				Test.TestTrue(TEXT("The seeded short half starts"), Mode->StartSimMatch(RF2TestSimHalfSec, FVector2D::ZeroVector, RF2TestSeed));
				ExpectPhases(TEXT("Restarting a match at its throw-in changes no phase"), {});
				Test.TestEqual(TEXT("Restarting a scoreless match raises no score event"), Scores.Num(), 0);
				++Step;
			}
			else if (Step == 1 && State->GetPhase() == EHurlMatchPhase::Live)
			{
				ExpectPhases(TEXT("The throw-in is taken"), {EHurlMatchPhase::Stoppage, EHurlMatchPhase::Live});
				LastSeen = State->GetPhase();
				Frames = 0;
				++Step;
			}
			else if (Step == 2)
			{
				// Live play: the AI may stop play itself; each observed change must be exactly one real event.
				if (State->GetPhase() != LastSeen)
				{
					++ObservedChanges;
					LastSeen = State->GetPhase();
				}
				if (++Frames >= RF2TestLiveWindowFrames)
				{
					Test.TestEqual(TEXT("Over live play, phase events match the observed phase changes"), Phases.Num() / 2, ObservedChanges);
					Phases.Reset();
					++Step;
				}
			}
			else if (Step == 3 && bLive)
			{
				const int32 PointsBefore = State->GetScore(true).Points;
				const double End = State->AttackEnd(true);
				Ball.PlaceLoose(FVector(End * (GoalLine - 400.0), 0.0, BallRadius));
				Mode->ObserveMatchBall(FVector(End * 7150, -180, 400), FVector(End * 7430, -160, 340));
				Test.TestTrue(TEXT("A point raises one home score event"),
					Scores.Num() == 1 && Scores[0].bHome && !Scores[0].bGoal && Scores[0].Points == PointsBefore + 1);
				ExpectPhases(TEXT("A point stops play once"), {EHurlMatchPhase::Live, EHurlMatchPhase::Stoppage});
				Test.TestTrue(TEXT("The score event comes before the phase event"), Scores.Num() == 1 && Scores[0].Order < LastPhaseOrder);
				Test.TestTrue(TEXT("Listeners of the stoppage see the point already counted"), PointsAtLastPhase == PointsBefore + 1);
				Scores.Reset();
				++Step;
			}
			else if (Step == 4 && bLive)
			{
				Test.TestTrue(TEXT("The puck-out is a Stoppage-to-Live event"),
					Phases.Num() >= 2 && Phases[0] == EHurlMatchPhase::Stoppage && Phases[1] == EHurlMatchPhase::Live);
				Phases.Reset();
				Mode->RecordMatchShot(*State->GetTeam(true)[3]);
				Test.TestEqual(TEXT("A shot attempt is not a score event"), Scores.Num(), 0);
				const int32 GoalsBefore = State->GetScore(true).Goals;
				const double End = State->AttackEnd(true);
				Ball.PlaceLoose(FVector(End * (GoalLine - 400.0), 0.0, BallRadius));
				Mode->ObserveMatchBall(FVector(End * (GoalLine - 25), 0, 105), FVector(End * (GoalLine + 25), 0, 105));
				Test.TestTrue(TEXT("A goal raises one home goal event"),
					Scores.Num() == 1 && Scores[0].bHome && Scores[0].bGoal && Scores[0].Goals == GoalsBefore + 1);
				++Step;
			}
			else if (Step == 5 && State->GetMatchHalf() == 2 && State->GetPhase() == EHurlMatchPhase::Live)
			{
				Test.TestTrue(TEXT("Half-time came and went as phase events"), bSawHalfTime && bSawSecondHalfEvent);
				Restore.Restore();
				return true;
			}
			return false;
		}

	private:
		struct FScoreEvent
		{
			bool bHome = false;
			bool bGoal = false;
			int32 Goals = 0;
			int32 Points = 0;
			int32 Order = 0;
		};

		void Bind(AHurlingGameState& State)
		{
			BoundState = &State;
			PhaseHandle = State.OnPhaseChanged.AddLambda([this](EHurlMatchPhase Old, EHurlMatchPhase New)
			{
				AHurlingGameState* S = BoundState.Get();
				if (!S)
				{
					return;
				}
				Phases.Add(Old);
				Phases.Add(New);
				LastPhaseOrder = ++Order;
				PointsAtLastPhase = S->GetScore(true).Points;
				Test.TestTrue(TEXT("A phase event always reports a change"), Old != New);
				Test.TestTrue(TEXT("Listeners see the settled phase"),
					S->GetPhase() == New && HurlMatchRules::DerivePhase(S->GetActivity(), S->GetRestart()) == New);
				if (New == EHurlMatchPhase::Stoppage)
				{
					LastStoppage = S->GetRestart();
					Test.TestTrue(TEXT("A stoppage arrives with its restart and message"),
						LastStoppage != HurlingMatch::ERestart::None && !S->GetMatchMessage().IsEmpty());
				}
				if (New == EHurlMatchPhase::Live && Old == EHurlMatchPhase::Stoppage && LastStoppage != HurlingMatch::ERestart::ThrowIn)
				{
					Test.TestTrue(FString::Printf(TEXT("A taken set piece (%d) is Live only once its taker holds the sliotar (ready %d)"),
						static_cast<int32>(LastStoppage), static_cast<int32>(S->GetReadySetPiece())), S->GetReadySetPiece() == LastStoppage);
				}
				bSawHalfTime |= New == EHurlMatchPhase::HalfTime;
				if (New == EHurlMatchPhase::Live && Old == EHurlMatchPhase::HalfTime)
				{
					bSawSecondHalfEvent = true;
					Test.TestTrue(TEXT("The second half is Live only with the ends switched and a full clock"),
						S->GetMatchHalf() == 2 && S->AttackEnd(true) == -1.0 && S->GetMatchTimeLeft() == S->GetMatchHalfLength());
				}
			});
			ScoreHandle = State.OnScoreChanged.AddLambda([this](bool bHome, const HurlingMatch::FScore& Score, bool bGoal)
			{
				Scores.Add({bHome, bGoal, Score.Goals, Score.Points, ++Order});
				if (const AHurlingGameState* S = BoundState.Get())
				{
					Test.TestTrue(TEXT("Score listeners see the settled phase"),
						S->GetPhase() == HurlMatchRules::DerivePhase(S->GetActivity(), S->GetRestart()));
				}
			});
		}

		void ExpectPhases(const TCHAR* What, const TArray<EHurlMatchPhase>& Expected)
		{
			Test.TestTrue(FString::Printf(TEXT("%s (%d phase entries)"), What, Phases.Num()), Phases == Expected);
			Phases.Reset();
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Start;
		int32 Step = 0;
		TWeakObjectPtr<AHurlingGameState> BoundState;
		FDelegateHandle PhaseHandle;
		FDelegateHandle ScoreHandle;
		TArray<EHurlMatchPhase> Phases;
		TArray<FScoreEvent> Scores;
		int32 Order = 0;
		int32 LastPhaseOrder = 0;
		int32 PointsAtLastPhase = 0;
		HurlingMatch::ERestart LastStoppage = HurlingMatch::ERestart::None;
		bool bSawSecondHalfEvent = false;
		bool bSawHalfTime = false;
		EHurlMatchPhase LastSeen = EHurlMatchPhase::Setup;
		int32 Frames = 0;
		int32 ObservedChanges = 0;
		FRF2SessionRestore Restore;
	};

	/** The human's player state: his side, the shirt he controls (every select path) and the Be a Pro ledger. */
	class FCheckProPlayerState final : public IAutomationLatentCommand
	{
	public:
		FCheckProPlayerState(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Start(FPlatformTime::Seconds())
		{
		}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (Now - Start < RF2TestStartDelaySec)
			{
				return false;
			}
			AHurlingPracticeController* PC = Controller.Get();
			AHurlingPracticeMode* Mode = nullptr;
			AHurlingGameState* State = nullptr;
			AHurlingPlayerState* Player = nullptr;
			if (!ResolveRF2(Test, PC, Mode, State, Player))
			{
				return true;
			}
			if (Now - Start > RF2TestTimeoutSec)
			{
				Test.AddError(FString::Printf(TEXT("The Be a Pro script stalled at step %d"), Step));
				return true;
			}
			if (Step == 0)
			{
				Restore.Capture(*Mode, *PC, *State);
				if (State->GetMatchOptions().bBeAPro)
				{
					Mode->SetBeAPro(*PC, false, State->GetMatchOptions().ProShirt);
				}
				Mode->SetDrill(*PC, EPracticeDrill::Match);
				Test.TestTrue(TEXT("The human plays the home side"), Player->IsHomeSide());
				Test.TestEqual(TEXT("Team play hands the human midfield #8 at the throw-in"), Player->GetControlledShirt(), 8);
				Player->SetControlledShirt(INDEX_NONE);
				if (AHurlingPlayer* Current = Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					PC->SelectHurler(*Current, false);
				}
				Test.TestEqual(TEXT("Re-selecting the hurler he already controls records the shirt"), Player->GetControlledShirt(), 8);
				Mode->SetBeAPro(*PC, true, 11);
				Test.TestEqual(TEXT("Be a Pro puts the human on his chosen shirt"), Player->GetControlledShirt(), 11);
				Test.TestTrue(TEXT("The mode's pro ledger is the player state's"),
					&Mode->GetProStats() == &Player->GetProStats() && &Mode->GetProCall() == &Player->GetProCall()
					&& &Mode->GetProIndicator() == &Player->GetProIndicator());
				Test.TestEqual(TEXT("A new Be a Pro match starts with no calls"), Player->GetProStats().CallsMade, 0);
				++Step;
			}
			else if (Step == 1 && State->GetPhase() == EHurlMatchPhase::Live)
			{
				AHurlingPlayer* Pro = Mode->GetProHurler();
				if (!Test.TestNotNull(TEXT("The pro hurler"), Pro))
				{
					Restore.Restore();
					return true;
				}
				if (Pro->HasSliotar())
				{
					return false;
				}
				Test.TestTrue(TEXT("The pro calls for the sliotar"), Mode->CallForPass(*Pro));
				Test.TestTrue(TEXT("The call lands in the player state"),
					Player->GetProStats().CallsMade == 1 && Player->GetProCall().bActive && Player->GetProCall().Caller.Get() == Pro);
				Test.TestEqual(TEXT("The pro rating reads the same ledger"), Player->GetProRating(), Mode->GetProRating());
				Mode->ResetDrill(*PC, false);
				Test.TestTrue(TEXT("A match reset clears the player state's ledger"),
					Player->GetProStats().CallsMade == 0 && !Player->GetProCall().bActive);
				Test.TestEqual(TEXT("The reset keeps the human on his pro"), Player->GetControlledShirt(), 11);
				if (Test.TestTrue(TEXT("The seeded sim starts"), Mode->StartSimMatch(RF2TestSimHalfSec, FVector2D::ZeroVector, RF2TestSeed)))
				{
					Test.TestEqual(TEXT("The sim spectator controls no hurler"), Player->GetControlledShirt(), static_cast<int32>(INDEX_NONE));
					Mode->StopSimMatch();
					Test.TestEqual(TEXT("Leaving the sim puts the human back on his pro"), Player->GetControlledShirt(), 11);
				}
				Restore.Restore();
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		const double Start;
		int32 Step = 0;
		FRF2SessionRestore Restore;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF2_StateClasses, "HurlingGame.RF.State.Classes",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF2_StateClasses::RunTest(const FString&)
{
	if (auto* PC = HurlRF2Tests::FindRF2Controller(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRF2Tests::FCheckStateClasses(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF2_StateMatchFlow, "HurlingGame.RF.State.MatchFlow",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF2_StateMatchFlow::RunTest(const FString&)
{
	if (auto* PC = HurlRF2Tests::FindRF2Controller(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRF2Tests::FCheckMatchFlow(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF2_StateEvents, "HurlingGame.RF.State.Events",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF2_StateEvents::RunTest(const FString&)
{
	if (auto* PC = HurlRF2Tests::FindRF2Controller(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRF2Tests::FCheckStateEvents(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF2_StateProPlayerState, "HurlingGame.RF.State.ProPlayerState",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlRF2_StateProPlayerState::RunTest(const FString&)
{
	if (auto* PC = HurlRF2Tests::FindRF2Controller(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlRF2Tests::FCheckProPlayerState(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF2_RulesRestarts, "HurlingGame.RF.Rules.Restarts",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlRF2_RulesRestarts::RunTest(const FString&)
{
	using namespace HurlMatchRules;
	using HurlingPractice::EResult;
	using HurlingPractice::GoalLine;
	using HurlingPractice::Touchline;
	const auto Exit = [](const FVector& At, double End, EResult Score) { return FExit{At, End, Score}; };
	const FExit Sideline = Exit(FVector(600, Touchline, 80), 0.0, EResult::Unresolved);
	for (const int32 Touch : {0, 1, 2})
	{
		const FBoundaryDecision Cut = DecideBoundaryRestart(Sideline, 1.0, Touch != 0, Touch == 1, false, false);
		TestTrue(FString::Printf(TEXT("A sideline cut goes against the last touch (touch %d)"), Touch),
			Cut.Kind == EBoundaryKind::Sideline && Cut.Restart == ERestart::Sideline && Cut.Place.Equals(Sideline.At)
			&& Cut.bHomeRestarts == (Touch != 1) && Cut.Delay == DefaultRestartDelay);
	}
	const FBoundaryDecision HomePoint = DecideBoundaryRestart(Exit(FVector(GoalLine, -170, 370), 1.0, EResult::Point), 1.0, false, false, false, false);
	TestTrue(TEXT("A first-half point at +X is the home side's, with an away puck-out after the score delay"),
		HomePoint.Kind == EBoundaryKind::Point && HomePoint.Restart == ERestart::PuckOut && HomePoint.bAttackHome
		&& !HomePoint.bHomeRestarts && HomePoint.Place.Equals(FVector(GoalLine - 320.0, 0, 0)) && HomePoint.Delay == ScoreRestartDelay);
	const FBoundaryDecision AwayGoal = DecideBoundaryRestart(Exit(FVector(-GoalLine, 40, 100), -1.0, EResult::Goal), 1.0, true, false, false, false);
	TestTrue(TEXT("A first-half goal at -X is the away side's"),
		AwayGoal.Kind == EBoundaryKind::Goal && !AwayGoal.bAttackHome && AwayGoal.bHomeRestarts
		&& AwayGoal.Place.Equals(FVector(-(GoalLine - 320.0), 0, 0)));
	const FBoundaryDecision SecondHalfGoal = DecideBoundaryRestart(Exit(FVector(-GoalLine, 40, 100), -1.0, EResult::Goal), -1.0, true, true, false, false);
	TestTrue(TEXT("In the second half the home side attacks -X"), SecondHalfGoal.Kind == EBoundaryKind::Goal && SecondHalfGoal.bAttackHome);
	const FBoundaryDecision SixtyFive = DecideBoundaryRestart(Exit(FVector(GoalLine, 1850, 90), 1.0, EResult::Unresolved), 1.0, true, false, false, false);
	TestTrue(TEXT("A defender's touch over his own end line is a 65 for the attack"),
		SixtyFive.Kind == EBoundaryKind::SixtyFive && SixtyFive.Restart == ERestart::SixtyFive && SixtyFive.bHomeRestarts
		&& SixtyFive.Place.Equals(FVector(GoalLine - 6500.0, 1850, 0)) && SixtyFive.Delay == DefaultRestartDelay);
	const FBoundaryDecision NearWide = DecideBoundaryRestart(Exit(FVector(GoalLine, 500, 90), 1.0, EResult::Unresolved), 1.0, true, true, false, false);
	const FBoundaryDecision FarWide = DecideBoundaryRestart(Exit(FVector(GoalLine, 1850, 90), 1.0, EResult::Unresolved), 1.0, true, true, false, false);
	TestTrue(TEXT("An attacker's wide is a defending puck-out, a near miss close to the posts"),
		NearWide.Kind == EBoundaryKind::Wide && NearWide.Restart == ERestart::PuckOut && !NearWide.bHomeRestarts && NearWide.bNearMiss
		&& NearWide.Place.Equals(FVector(GoalLine - 320.0, 0, 0)) && FarWide.Kind == EBoundaryKind::Wide && !FarWide.bNearMiss);
	const FBoundaryDecision HandPass = DecideBoundaryRestart(Exit(FVector(GoalLine, 0, 300), 1.0, EResult::Point), 1.0, true, true, false, true);
	TestTrue(TEXT("A direct attacking hand pass over the bar does not score"),
		HandPass.Kind == EBoundaryKind::HandPassNoScore && HandPass.Restart == ERestart::PuckOut && !HandPass.bHomeRestarts
		&& HandPass.Delay == DefaultRestartDelay);
	const FBoundaryDecision DefendersHandPass = DecideBoundaryRestart(Exit(FVector(GoalLine, 0, 300), 1.0, EResult::Point), 1.0, true, false, false, true);
	TestTrue(TEXT("A defender's hand pass over his own bar still counts"), DefendersHandPass.Kind == EBoundaryKind::Point);
	const FBoundaryDecision Carried = DecideBoundaryRestart(Exit(FVector(GoalLine, 0, 100), 1.0, EResult::Goal), 1.0, false, false, true, false);
	TestTrue(TEXT("A ball carried over the line does not score"), Carried.Kind == EBoundaryKind::Wide && Carried.Restart == ERestart::PuckOut);

	// Fouls: a home offender (home attacks +X), so the away side attacks -X.
	const FFoulDecision Midfield = DecideFoulRestart(1.0, FVector(0, 500, 0), true);
	TestTrue(TEXT("A foul outside the 20 is a free where it happened"),
		Midfield.Restart == ERestart::Free && !Midfield.bPenalty && Midfield.Spot.Equals(FVector(0, 500, 0)));
	const FFoulDecision Wing = DecideFoulRestart(1.0, FVector(-6000, 2000, 0), true);
	TestTrue(TEXT("A foul inside the 20 but outside the rectangle comes out to the 20"),
		Wing.Restart == ERestart::Free && Wing.Spot.Equals(FVector(-(GoalLine - HurlingPractice::TwentyMetreLine), 2000, 0)));
	const FFoulDecision Rectangle = DecideFoulRestart(1.0, FVector(-6500, 300, 0), false);
	const FFoulDecision Aggressive = DecideFoulRestart(1.0, FVector(-6500, 300, 0), true);
	TestTrue(TEXT("A foul in the rectangle is a free on the centre of the 20; an aggressive one is a penalty"),
		Rectangle.Restart == ERestart::Free && !Rectangle.bPenalty
		&& Rectangle.Spot.Equals(FVector(-(GoalLine - HurlingPractice::TwentyMetreLine), 0, 0))
		&& Aggressive.Restart == ERestart::Penalty && Aggressive.bPenalty && Aggressive.Spot.Equals(Rectangle.Spot));

	TestTrue(TEXT("The clock running out is half-time, then full-time"),
		HalfExpiryRestart(1) == ERestart::Halftime && HalfExpiryRestart(2) == ERestart::FullTime);
	const TOptional<FVector> Origin(FVector::ZeroVector);
	TestTrue(TEXT("A puck-out is protected for the same side until it travels the puck-out distance"),
		!CanPlayPuckOut(true, Origin, true, true, false, FVector(1299, 0, 0)) && CanPlayPuckOut(true, Origin, true, true, false, FVector(1300, 0, 0))
		&& CanPlayPuckOut(true, Origin, false, true, false, FVector(10, 0, 0)) && CanPlayPuckOut(true, Origin, true, true, true, FVector(10, 0, 0))
		&& CanPlayPuckOut(false, Origin, true, true, false, FVector(10, 0, 0)) && CanPlayPuckOut(true, {}, true, true, false, FVector(10, 0, 0)));
	TestTrue(TEXT("Restarts are placed inside the pitch, and a sideline cut on the line"),
		RestartPlace(ERestart::Sideline, FVector(600, 4300, 0)).Equals(FVector(600, Touchline - HurlingPractice::BallRadius, 0))
		&& RestartPlace(ERestart::Sideline, FVector(600, -4300, 0)).Equals(FVector(600, -(Touchline - HurlingPractice::BallRadius), 0))
		&& RestartPlace(ERestart::Free, FVector(7300, 0, 0)).Equals(FVector(GoalLine - FieldMargin, 0, 0))
		&& InsidePitch(FVector(9000, -9000, 5)).Equals(FVector(GoalLine - FieldMargin, -(Touchline - FieldMargin), 5)));
	TestTrue(TEXT("Ends switch at half-time in a match and never in a drill"),
		AttackEnd(false, false, 2) == 1.0 && AttackEnd(true, true, 1) == 1.0 && AttackEnd(true, false, 1) == -1.0
		&& AttackEnd(true, true, 2) == -1.0 && AttackEnd(true, false, 2) == 1.0);
	for (const ERestart Restart : {ERestart::None, ERestart::ThrowIn, ERestart::PuckOut, ERestart::Sideline, ERestart::SixtyFive,
		ERestart::Free, ERestart::Penalty, ERestart::Halftime, ERestart::FullTime})
	{
		const EHurlMatchPhase Expected = Restart == ERestart::None ? EHurlMatchPhase::Live
			: Restart == ERestart::Halftime ? EHurlMatchPhase::HalfTime
			: Restart == ERestart::FullTime ? EHurlMatchPhase::FullTime : EHurlMatchPhase::Stoppage;
		TestTrue(FString::Printf(TEXT("Phase for restart %d"), static_cast<int32>(Restart)),
			DerivePhase(EPracticeDrill::Match, Restart) == Expected && DerivePhase(EPracticeDrill::Setup, Restart) == EHurlMatchPhase::Setup
			&& DerivePhase(EPracticeDrill::FirstTouch, Restart) == EHurlMatchPhase::Drill
			&& DerivePhase(EPracticeDrill::Contact, Restart) == EHurlMatchPhase::Drill
			&& DerivePhase(EPracticeDrill::Solo, Restart) == EHurlMatchPhase::Drill);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlRF2_RulesHandReturns, "HurlingGame.RF.Rules.HandReturns",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlRF2_RulesHandReturns::RunTest(const FString&)
{
	using namespace HurlMatchRules;
	for (const bool bLiftSpends : {false, true})
	{
		FHurlHandlingRules Rules;
		Rules.bLiftCountsAsHandTake = bLiftSpends;
		const int32 CaughtAllowance = Rules.AllowedHandReturns(EHurlPossessionStart::Caught);
		for (const EHurlPossessionStart Start : {EHurlPossessionStart::Caught, EHurlPossessionStart::LiftedFromGround})
		{
			FCarry Carry;
			Carry.Begin(Start, Rules);
			const int32 Allowed = Rules.AllowedHandReturns(Start);
			TestEqual(TEXT("Outside a match hand returns are unlimited"), HandReturnsLeft(false, true, Carry, Rules), INDEX_NONE);
			TestEqual(TEXT("An unregistered carrier starts as a caught possession"), HandReturnsLeft(true, false, Carry, Rules), CaughtAllowance);
			TestEqual(TEXT("A registered carrier has his possession's allowance"), HandReturnsLeft(true, true, Carry, Rules), Allowed);
			for (int32 Return = 1; Return <= Allowed + 1; ++Return)
			{
				Carry.Advance(0.0, 0.f, false);
				Carry.Advance(0.0, 0.f, true);
				TestEqual(FString::Printf(TEXT("Returns left after %d returns"), Return),
					HandReturnsLeft(true, true, Carry, Rules), FMath::Max(0, Allowed - Return));
			}
		}
	}
	return true;
}

#endif
