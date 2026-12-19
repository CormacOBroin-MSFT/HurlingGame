#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 4: UHurlTackleComponent
// Written strictly from rf3-spec.md (v2) §3.4, §11.0, §11.5.
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlAnimDriverComponent.h"
#include "HurlTackleComponent.h"
#include "HurlTackleTuning.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF3_4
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

	void SendKeyInput(APlayerController& Controller, const FKey& Key, EInputEvent Event)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, Event, Event == IE_Released ? 0.f : 1.f, false, FPlatformTime::Cycles64()));
	}

	class FTackleCmd final : public IAutomationLatentCommand
	{
	public:
		FTackleCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Captain(InH.Captain)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
		{
		}

		~FTackleCmd() override
		{
			if (bJockeyKeyHeld)
			{
				if (AHurlingPracticeController* Controller = PC.Get())
				{
					SendKeyInput(*Controller, EKeys::LeftControl, IE_Released);
				}
				bJockeyKeyHeld = false;
			}
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			if (!M || !Controller)
			{
				Test.AddError(TEXT("World handles invalidated during RF3.PR4.Tackle."));
				return true;
			}

			AHurlingPlayer* Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
			if (!Cap)
			{
				return true;
			}
			UHurlTackleComponent* TackleComp = Cap->GetTackle();
			UHurlAnimDriverComponent* AnimComp = Cap->GetAnimDriver();
			if (!Test.TestNotNull(TEXT("Captain GetTackle() non-null"), TackleComp)
				|| !Test.TestNotNull(TEXT("Captain GetAnimDriver() non-null"), AnimComp))
			{
				return true;
			}

			constexpr float Dt = 1.f / 60.f;
			const UHurlTackleTuning& Tuning = UHurlTackleTuning::GetDefault();

			switch (Phase)
			{
			case 0:
			{
				M->SetDrill(*Controller, EPracticeDrill::Contact);
				Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
				if (!Cap)
				{
					return true;
				}
				TackleComp = Cap->GetTackle();

				// Address equality for JostleState (§11.5).
				Test.TestEqual(TEXT("&Pawn::GetJostleState == &Tackle::GetJostleState"),
					&Cap->GetJostleState(), &TackleComp->GetJostleState());

				// Put Captain off the ball in clear space and start shoulder.
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				if (AHurlingSliotar* Ball = M->GetSliotar())
				{
					Ball->KnockLoose(FVector(1500.0, 1500.0, HurlingPractice::BallRadius), FVector::ZeroVector, nullptr);
				}

				Cap->PressShoulder();
				Test.TestEqual(TEXT("PressShoulder Contact == Shoulder"), TackleComp->GetContact(), HurlingPractice::EContact::Shoulder);
				Test.TestTrue(TEXT("PressShoulder IsContactPending"), TackleComp->IsContactPending());
				Test.TestEqual(TEXT("PressShoulder ContactAge == 0"), TackleComp->GetContactAge(), 0.f);

				ExpectedAge = 0.f;
				bSawResolved = false;
				Phase = 1;
				return false;
			}
			case 1:
			{
				// Step shoulder lifecycle until Contact returns to None (§11.5).
				ExpectedAge += Dt;
				if (ExpectedAge < Tuning.ContactDelaySec)
				{
					Test.TestTrue(TEXT("Shoulder still pending before ContactDelaySec"), TackleComp->IsContactPending());
				}
				else if (!bSawResolved)
				{
					bSawResolved = true;
					Test.TestFalse(TEXT("Shoulder pending false at/after ContactDelaySec"), TackleComp->IsContactPending());
				}

				if (ExpectedAge >= Tuning.ActionSec)
				{
					Test.TestEqual(TEXT("Shoulder ends at/after ActionSec"), TackleComp->GetContact(), HurlingPractice::EContact::None);
					// Move to jockey lifecycle (§11.5): inject LeftControl through controller input so PlayerTick sets bJockeyInput.
					SendKeyInput(*Controller, EKeys::LeftControl, IE_Pressed);
					bJockeyKeyHeld = true;
					ExpectedJockey = 0.f;
					Phase = 2;
				}
				return false;
			}
			case 2:
			{
				// Jockey held grows by dt each frame; IsJockeySet true once >= JockeySetSec.
				ExpectedJockey += Dt;
				Test.TestEqual(TEXT("JockeyHeldSec accumulates by dt"), TackleComp->GetJockeyHeldSec(), ExpectedJockey);
				Test.TestEqual(TEXT("IsJockeySet differential"), Cap->IsJockeySet(), TackleComp->IsJockeySet());
				if (ExpectedJockey >= Tuning.JockeySetSec)
				{
					Test.TestTrue(TEXT("IsJockeySet true at/after JockeySetSec"), TackleComp->IsJockeySet());
					SendKeyInput(*Controller, EKeys::LeftControl, IE_Released);
					bJockeyKeyHeld = false;
					Phase = 3;
					return false;
				}
				return false;
			}
			case 3:
			{
				// Releasing jockey resets JockeyHeldSec to 0 the next frame.
				Test.TestEqual(TEXT("JockeyHeldSec resets to 0 on release"), TackleComp->GetJockeyHeldSec(), 0.f);
				Test.TestFalse(TEXT("IsJockeySet false on release"), TackleComp->IsJockeySet());

				// Differentials with a rival carrier in reach after Scoop() (§11.5).
				AHurlingPlayer* Rival = nullptr;
				for (AHurlingPlayer* P : M->GetMatchTeam(!Cap->IsHome()))
				{
					if (IsValid(P) && !P->IsKeeper())
					{
						Rival = P;
						break;
					}
				}
				if (Rival && M->GetSliotar())
				{
					const FVector CapPos(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
					Cap->ResetAt(FTransform(FRotator::ZeroRotator, CapPos));
					Rival->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), CapPos + FVector(100.0, 0.0, 0.0)));
					M->GetSliotar()->GiveTo(*Rival);

					const AHurlingPlayer* PawnTarget = nullptr;
					bool bPawnInReach = false;
					const EHurlTackleKind PawnKind = Cap->PreviewStickTackle(PawnTarget, bPawnInReach);

					const AHurlingPlayer* PartTarget = nullptr;
					bool bPartInReach = false;
					const EHurlTackleKind PartKind = TackleComp->PreviewStickTackle(PartTarget, bPartInReach);

					Test.TestEqual(TEXT("PreviewStickTackle kind differential"), PawnKind, PartKind);
					Test.TestEqual(TEXT("PreviewStickTackle target differential"), PawnTarget, PartTarget);
					Test.TestEqual(TEXT("PreviewStickTackle in-reach differential"), bPawnInReach, bPartInReach);

					Cap->Scoop();
					Test.TestEqual(TEXT("GetContactTarget differential"), Cap->GetContactTarget(), TackleComp->GetContactTarget());
					Test.TestEqual(TEXT("GetContactTackleKind differential"), Cap->GetContactTackleKind(), TackleComp->GetContactTackleKind());
					Test.TestEqual(TEXT("WasContactFromJockey differential"), Cap->WasContactFromJockey(), TackleComp->WasContactFromJockey());
				}

				// ReceiveContact golden: lateral hit vs frontal hit (§11.5).
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Cap->ReceiveContact(FVector(0.0, 300.0, 0.0), 0.5f);
				Test.TestEqual(TEXT("ReceiveContact lateral HitAge == 0"), AnimComp->GetHitAge(), 0.f);
				Test.TestEqual(TEXT("ReceiveContact lateral HitSide == 1"), AnimComp->GetHitSide(), 1.f);

				Cap->ReceiveContact(FVector(300.0, 0.0, 0.0), 0.5f);
				Test.TestEqual(TEXT("ReceiveContact frontal HitAge == 0"), AnimComp->GetHitAge(), 0.f);
				Test.TestEqual(TEXT("ReceiveContact frontal HitSide == 0"), AnimComp->GetHitSide(), 0.f);

				return true;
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
		float ExpectedAge = 0.f;
		float ExpectedJockey = 0.f;
		bool bSawResolved = false;
		bool bJockeyKeyHeld = false;
		int32 Phase = 0;
		TUniquePtr<FRestoreGuard> Guard;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_4_Tackle,
	"HurlingGame.RF.NeonBlind.RF3.PR4.Tackle",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_4_Tackle::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_4;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FTackleCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
