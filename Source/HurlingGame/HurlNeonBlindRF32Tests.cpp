#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 2: UHurlLocomotionComponent
// Written strictly from rf3-spec.md (v2) §3.4, §11.0, §11.3.
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlLocomotionComponent.h"
#include "HurlMovementTuning.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF3_2
{
	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		AHurlingPlayer* Captain = nullptr;
	};

	bool AcquireWorld(FAutomationTestBase& Test, FWorldHandles& Out)
	{
		if (!GEngine)
		{
			Test.AddError(TEXT("GEngine is unavailable."));
			return false;
		}
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* Candidate = Context.World();
			if (Candidate && Candidate->IsGameWorld() && Candidate->HasBegunPlay())
			{
				auto* Mode = Candidate->GetAuthGameMode<AHurlingPracticeMode>();
				auto* PC = Candidate->GetFirstPlayerController<AHurlingPracticeController>();
				auto* GS = Candidate->GetGameState<AHurlingGameState>();
				auto* Cap = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
				if (Mode && PC && GS && Cap)
				{
					Out.World = Candidate;
					Out.Mode = Mode;
					Out.Controller = PC;
					Out.GameState = GS;
					Out.Captain = Cap;
					return true;
				}
			}
		}
		Test.AddError(TEXT("Run this RF3 test in the game's standalone client (TestPitch?QuickMatch)."));
		return false;
	}

	class FRestoreGuard final
	{
	public:
		FRestoreGuard(AHurlingPracticeMode& InMode, AHurlingPracticeController& InPC, const AHurlingGameState& InGS)
			: Mode(&InMode)
			, Controller(&InPC)
			, OriginalDrill(InGS.GetActivity())
			, OriginalDifficulty(InGS.GetMatchOptions().Difficulty)
			, bOriginalBeAPro(InGS.GetMatchOptions().bBeAPro)
			, OriginalProShirt(InGS.GetMatchOptions().ProShirt)
			, bPrevFixed(FApp::UseFixedTimeStep())
			, PrevFixedDt(FApp::GetFixedDeltaTime())
		{
			FApp::SetUseFixedTimeStep(true);
			FApp::SetFixedDeltaTime(1.0 / 60.0);
		}

		~FRestoreGuard() { Restore(); }

		void Restore()
		{
			if (bRestored)
			{
				return;
			}
			bRestored = true;
			FApp::SetUseFixedTimeStep(bPrevFixed);
			FApp::SetFixedDeltaTime(PrevFixedDt);
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* PC = Controller.Get();
			if (!M || !PC)
			{
				return;
			}
			M->StopSimMatch();
			const HurlingMatch::FOptions& Current = M->GetMatchOptions();
			if (Current.bBeAPro != bOriginalBeAPro || Current.ProShirt != OriginalProShirt)
			{
				M->SetBeAPro(*PC, bOriginalBeAPro, OriginalProShirt);
			}
			if (M->GetMatchOptions().Difficulty != OriginalDifficulty)
			{
				M->SetMatchDifficulty(OriginalDifficulty);
			}
			M->SetDrill(*PC, OriginalDrill);
		}

	private:
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		EPracticeDrill OriginalDrill = EPracticeDrill::Match;
		HurlingMatch::EDifficulty OriginalDifficulty = HurlingMatch::EDifficulty::Club;
		bool bOriginalBeAPro = false;
		int32 OriginalProShirt = 11;
		bool bPrevFixed = false;
		double PrevFixedDt = 1.0 / 60.0;
		bool bRestored = false;
	};

	class FLocomotionCmd final : public IAutomationLatentCommand
	{
	public:
		FLocomotionCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Captain(InH.Captain)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			AHurlingPlayer* Cap = Captain.Get();
			if (!M || !Controller || !Cap)
			{
				Test.AddError(TEXT("World handles invalidated during RF3.PR2.Locomotion."));
				return true;
			}

			UHurlLocomotionComponent* CapLoco = Cap->GetLocomotion();
			if (!Test.TestNotNull(TEXT("Captain GetLocomotion() non-null"), CapLoco))
			{
				return true;
			}

			constexpr float Dt = 1.f / 60.f;
			const UHurlMovementTuning& Tuning = UHurlMovementTuning::GetDefault();

			switch (Phase)
			{
			case 0:
			{
				// Differentials + address equality + ResetAt golden (§11.3).
				Test.TestEqual(TEXT("&Pawn::GetDriveDirection == &Loco::GetDriveDirection"),
					&Cap->GetDriveDirection(), &CapLoco->GetDriveDirection());

				Cap->SetStaminaForTest(0.4f, true);
				Test.TestEqual(TEXT("Pawn GetStamina == 0.4"), Cap->GetStamina(), 0.4f);
				Test.TestEqual(TEXT("Loco GetStamina == 0.4"), CapLoco->GetStamina(), 0.4f);
				Test.TestTrue(TEXT("Pawn IsStaminaExhausted"), Cap->IsStaminaExhausted());
				Test.TestTrue(TEXT("Loco IsStaminaExhausted"), CapLoco->IsStaminaExhausted());

				const float ExpExhaustedSpeed = Tuning.RunSpeed * Cap->GetAthleteProfile().TopSpeedScale;
				Test.TestEqual(TEXT("Exhausted GetMaxRunSpeed golden"), CapLoco->GetMaxRunSpeed(), ExpExhaustedSpeed);
				Test.TestEqual(TEXT("Exhausted GetMaxRunSpeed differential"), Cap->GetMaxRunSpeed(), CapLoco->GetMaxRunSpeed());

				Cap->SetStaminaForTest(1.f, false);
				const float ExpFreshSpeed = Tuning.SprintSpeed * Cap->GetAthleteProfile().TopSpeedScale;
				Test.TestEqual(TEXT("Fresh GetMaxRunSpeed golden"), CapLoco->GetMaxRunSpeed(), ExpFreshSpeed);
				Test.TestEqual(TEXT("Fresh GetMaxRunSpeed differential"), Cap->GetMaxRunSpeed(), CapLoco->GetMaxRunSpeed());
				Test.TestEqual(TEXT("IsGuarding differential"), Cap->IsGuarding(), CapLoco->IsGuarding());

				const FTransform Start(FRotator(0.0, 25.0, 0.0), FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0));
				Cap->ResetAt(Start);

				Test.TestEqual(TEXT("ResetAt DriveDirection"), CapLoco->GetDriveDirection(), Start.GetRotation().GetForwardVector());
				Test.TestEqual(TEXT("ResetAt SprintRamp == 0"), CapLoco->GetSprintRamp(), 0.f);
				Test.TestEqual(TEXT("ResetAt CutCommitRemaining == 0"), CapLoco->GetCutCommitRemaining(), 0.f);
				Test.TestEqual(TEXT("ResetAt CutExitBoostRemaining == 0"), CapLoco->GetCutExitBoostRemaining(), 0.f);
				Test.TestEqual(TEXT("ResetAt StickFlickHistoryNum == 0"), CapLoco->GetStickFlickHistoryNum(), 0);
				Test.TestTrue(TEXT("ResetAt DesiredMoveVelocity is zero"), CapLoco->GetDesiredMoveVelocity().IsZero());
				Test.TestFalse(TEXT("ResetAt IsGuardInput == false"), CapLoco->IsGuardInput());

				FHurlStaminaState DefaultStamina;
				DefaultStamina.Reset();
				Test.TestEqual(TEXT("ResetAt StaminaState.Value matches default"),
					CapLoco->GetStaminaState().Value, DefaultStamina.Value);
				Test.TestEqual(TEXT("ResetAt StaminaState.bExhausted matches default"),
					CapLoco->GetStaminaState().bExhausted, DefaultStamina.bExhausted);

				// Sprint ramp golden on AI away hurler (§11.3).
				for (AHurlingPlayer* P : M->GetMatchTeam(false))
				{
					if (IsValid(P) && !P->IsPlayerControlled() && !P->IsKeeper())
					{
						AIHurler = P;
						break;
					}
				}
				if (AHurlingPlayer* AI = AIHurler.Get())
				{
					UHurlLocomotionComponent* AILoco = AI->GetLocomotion();
					if (Test.TestNotNull(TEXT("AI GetLocomotion() non-null"), AILoco))
					{
						const FVector FarStart(3000.0, -2500.0, HurlingPractice::CapsuleHalfHeight + 2.0);
						AI->ResetAt(FTransform(FRotator::ZeroRotator, FarStart));
						AI->SetStaminaForTest(1.f, false);

						float ExpectedRamp = 0.f;
						const float RampStep = Dt / FMath::Max(Tuning.SprintRampSeconds, 0.1f);
						const FVector Dest = FarStart + FVector(3000.0, 0.0, 0.0);
						for (int32 i = 0; i < 6; ++i)
						{
							AI->GuideTo(Dest, 1.f, false, Dt, /*bWantsSprint=*/true);
							ExpectedRamp = FMath::Min(1.f, ExpectedRamp + RampStep);
						}
						Test.TestEqual(TEXT("AI SprintRamp after 6 GuideTo frames"), AILoco->GetSprintRamp(), ExpectedRamp);
					}
				}

				// Prepare human cut test: Contact drill, Captain possessed, open space.
				M->SetDrill(*Controller, EPracticeDrill::Contact);
				Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
				Captain = Cap;
				if (!Cap)
				{
					return true;
				}
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Cap->SetStaminaForTest(1.f, false);
				FrameCounter = 0;
				Phase = 1;
				return false;
			}
			case 1:
			{
				// Drive Captain along +X for 40 frames to exceed CutMinSpeedCmS.
				Cap->ApplyDriveInput(FVector2D(1.0, 0.0), 1.f, false, Dt, false);
				if (++FrameCounter >= 40)
				{
					// Reverse stick for one frame.
					Cap->ApplyDriveInput(FVector2D(-1.0, 0.0), 1.f, false, Dt, false);
					Test.TestTrue(TEXT("Human cut triggers CutCommitRemaining > 0"), CapLoco->GetCutCommitRemaining() > 0.f);

					// AI hurler reversing through GuideTo keeps CutCommitRemaining == 0.
					if (AHurlingPlayer* AI = AIHurler.Get(); IsValid(AI) && !AI->IsPlayerControlled())
					{
						const FVector AIStart = AI->GetActorLocation();
						AI->GuideTo(AIStart + FVector(-3000.0, 0.0, 0.0), 1.f, false, Dt, true);
						Test.TestEqual(TEXT("AI CutCommitRemaining stays 0"), AI->GetLocomotion()->GetCutCommitRemaining(), 0.f);
					}
					return true;
				}
				return false;
			}
			default:
				return true;
			}
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingGameState> GS;
		TWeakObjectPtr<AHurlingPlayer> Captain;
		TWeakObjectPtr<AHurlingPlayer> AIHurler;
		int32 Phase = 0;
		int32 FrameCounter = 0;
		TUniquePtr<FRestoreGuard> Guard;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_2_Locomotion,
	"HurlingGame.RF.NeonBlind.RF3.PR2.Locomotion",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_2_Locomotion::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_2;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLocomotionCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
