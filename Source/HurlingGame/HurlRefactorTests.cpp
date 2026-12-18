#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlerAnim.h"
#include "HurlingMatch.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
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
			if (AnimResetFor.Get() != Captain)
			{
				// Each hurler starts from a fresh animation state, so earlier tests' locomotion history cannot leak in.
				Rig->ResetAnimState();
				AnimResetFor = Captain;
				return false;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const FCase& Case = Cases[CaseIndex];
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);
			switch (Phase)
			{
			case 0:
			{
				if (Mode->IsPlayStopped())
				{
					return false;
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
				Ball.GiveTo(*Captain);
				Captain->SetStrikeOverlayOverrideForTest(Case.bNatural ? NAME_None : Case.Skill);
				At = Now;
				Phase = 1;
				break;
			}
			case 1:
				if (Now - At < .35)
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
				if (!bLaunched && Now - At < RFTestReleaseBudgetSec)
				{
					return false;
				}
				if (Test.TestTrue(FString::Printf(TEXT("%s: the strike launches"), *Label(Case)), bLaunched))
				{
					CheckRelease(Case, *Captain, *Rig, Ball);
				}
				SendRFAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
				if (++CaseIndex == Cases.Num())
				{
					UE_LOG(LogTemp, Display, TEXT("[RF] StrikeOverlayContact: %d cases, worst gap %.1f cm, worst overlay-age error %.3f s"),
						Cases.Num(), WorstGap, WorstAgeError);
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
		TWeakObjectPtr<AHurlingPlayer> AnimResetFor;
		FRFFrozenHurlers Frozen;
		TArray<FCase> Cases;
		const double Deadline;
		double At = 0.0;
		double SpeedAtShot = 0.0;
		double WorstGap = 0.0;
		float WorstAgeError = 0.f;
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

#endif
