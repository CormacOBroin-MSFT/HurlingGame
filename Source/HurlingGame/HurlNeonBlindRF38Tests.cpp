#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 8: UHurlStrikeIntentComponent
// Written strictly from rf3-spec.md (v2) §3.4, §11.0, §11.9.
// =============================================================================

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlPassingTuning.h"
#include "HurlPlayerShared.h"
#include "HurlStrikeComponent.h"
#include "HurlStrikeIntentComponent.h"
#include "HurlStrikeTuning.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF3_8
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

	class FStrikeIntentCmd final : public IAutomationLatentCommand
	{
	public:
		FStrikeIntentCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			if (!M || !Controller)
			{
				Test.AddError(TEXT("World handles invalidated during RF3.PR8.StrikeIntent."));
				return true;
			}

			AHurlingPlayer* Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
			AHurlingSliotar* Ball = M->GetSliotar();
			if (!Cap || !Ball)
			{
				return true;
			}
			UHurlStrikeIntentComponent* Intent = Cap->GetStrikeIntent();
			UHurlStrikeComponent* Strike = Cap->GetStrike();
			if (!Test.TestNotNull(TEXT("Captain GetStrikeIntent() non-null"), Intent)
				|| !Test.TestNotNull(TEXT("Captain GetStrike() non-null"), Strike))
			{
				return true;
			}

			switch (Phase)
			{
			case 0:
			{
				M->SetDrill(*Controller, EPracticeDrill::Solo);
				Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
				if (!Cap)
				{
					return true;
				}
				Intent = Cap->GetStrikeIntent();
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*Cap);

				// Address equality for FeintState (§11.9).
				Test.TestEqual(TEXT("&Pawn::GetFeintState == &Intent::GetFeintState"),
					&Cap->GetFeintState(), &Intent->GetFeintState());

				// Charge + Cancel (§11.9).
				Cap->BeginShot();
				Test.TestTrue(TEXT("Pawn IsChargingShot"), Cap->IsChargingShot());
				Test.TestTrue(TEXT("Intent IsChargingShot"), Intent->IsChargingShot());
				Test.TestEqual(TEXT("GetShotPower differential at start"), Cap->GetShotPower(), Intent->GetShotPower());

				Cap->CancelShotCharge();
				Test.TestFalse(TEXT("Pawn IsChargingShot false after cancel"), Cap->IsChargingShot());
				Test.TestFalse(TEXT("Intent IsChargingShot false after cancel"), Intent->IsChargingShot());

				// Begin shot and hold for k = 10 frames before EndShot (§11.9).
				Cap->BeginShot();
				FrameCounter = 0;
				Phase = 1;
				return false;
			}
			case 1:
			{
				if (++FrameCounter >= 10)
				{
					// Live charge formula check (§11.9).
					if (Intent->GetShotStartedAt().IsSet())
					{
						const double HeldSec = Cap->GetWorld()->GetTimeSeconds() - Intent->GetShotStartedAt().GetValue();
						const float ExpectedPower = UHurlStrikeTuning::GetDefault().ChargeFromHeldSeconds(HeldSec);
						Test.TestEqual(TEXT("Pawn GetShotPower matches ChargeFromHeldSeconds"), Cap->GetShotPower(), ExpectedPower);
						Test.TestEqual(TEXT("Intent GetShotPower matches ChargeFromHeldSeconds"), Intent->GetShotPower(), ExpectedPower);
					}

					// EndShot queues Shot, latches ShotPower, and zeroes live GetShotPower (S3, §11.9).
					Cap->EndShot();
					Test.TestEqual(TEXT("EndShot QueuedSwing == Shot"), Intent->GetQueuedSwing(), EHurlSwing::Shot);
					Test.TestTrue(TEXT("EndShot GetLatchedShotPower() > 0"), Intent->GetLatchedShotPower() > 0.f);
					Test.TestEqual(TEXT("EndShot Pawn GetShotPower() == 0"), Cap->GetShotPower(), 0.f);
					Test.TestEqual(TEXT("EndShot Intent GetShotPower() == 0"), Intent->GetShotPower(), 0.f);
					Phase = 2;
				}
				return false;
			}
			case 2:
			{
				// Next frame: Strike consumes the queue (§11.9).
				Test.TestEqual(TEXT("Next frame Strike::GetSwing == Shot"), Strike->GetSwing(), EHurlSwing::Shot);
				Test.TestEqual(TEXT("Next frame Intent::GetQueuedSwing == None"), Intent->GetQueuedSwing(), EHurlSwing::None);

				// LoseSliotar clears intent fields to defaults (§11.9).
				Cap->LoseSliotar();
				Test.TestEqual(TEXT("LoseSliotar QueuedSwing == None"), Intent->GetQueuedSwing(), EHurlSwing::None);
				Test.TestFalse(TEXT("LoseSliotar ShotStartedAt unset"), Intent->GetShotStartedAt().IsSet());
				Test.TestFalse(TEXT("LoseSliotar ThroughStartedAt unset"), Intent->GetThroughStartedAt().IsSet());
				Test.TestFalse(TEXT("LoseSliotar QueuedShotAim unset"), Intent->GetQueuedShotAim().IsSet());
				Test.TestFalse(TEXT("LoseSliotar QueuedPassTarget unset"), Intent->GetQueuedPassTarget().IsValid());
				Test.TestEqual(TEXT("LoseSliotar QueuedPassKind == Standard"), Intent->GetQueuedPassKind(), EHurlPassKind::Standard);

				// AI pass + self-reject (§11.9).
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*Cap);
				Test.TestFalse(TEXT("TryAIPassTo(*Self) returns false"), Cap->TryAIPassTo(*Cap));

				AHurlingPlayer* Mate = nullptr;
				for (AHurlingPlayer* P : M->GetMatchTeam(Cap->IsHome()))
				{
					if (IsValid(P) && P != Cap)
					{
						Mate = P;
						break;
					}
				}
				if (Mate)
				{
					Test.TestTrue(TEXT("TryAIPassTo(Mate) returns true"), Cap->TryAIPassTo(*Mate));
					Test.TestEqual(TEXT("TryAIPassTo QueuedSwing == Pass"), Intent->GetQueuedSwing(), EHurlSwing::Pass);
					Test.TestEqual(TEXT("TryAIPassTo QueuedPassTarget == Mate"), Intent->GetQueuedPassTarget().Get(), Mate);
					const FVector ExpectedAim = FVector(Mate->GetActorLocation().X - Cap->GetActorLocation().X,
						Mate->GetActorLocation().Y - Cap->GetActorLocation().Y, 0.0).GetSafeNormal2D();
					if (Test.TestTrue(TEXT("TryAIPassTo QueuedShotAim is set"), Intent->GetQueuedShotAim().IsSet()))
					{
						Test.TestEqual(TEXT("TryAIPassTo QueuedShotAim == normalised 2D(Mate - Self)"),
							Intent->GetQueuedShotAim().GetValue(), ExpectedAim);
					}
					Cap->LoseSliotar();
				}

				// Clearance (§11.9).
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*Cap);
				const FVector Dest(1200.0, 600.0, 0.0);
				Cap->ClearToward(Dest);
				Test.TestEqual(TEXT("ClearToward QueuedSwing == Clearance"), Intent->GetQueuedSwing(), EHurlSwing::Clearance);
				const FVector ExpectedClearDir = (Dest - Cap->GetActorLocation()).GetSafeNormal2D();
				Test.TestEqual(TEXT("ClearToward DriveDirection"), Cap->GetDriveDirection(), ExpectedClearDir);
				Cap->LoseSliotar();

				// Feint (§11.9).
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*Cap);
				Cap->ApplyDriveInput(FVector2D(0.0, 1.0), 0.f, false, 1.f / 60.f, false);
				Cap->BeginShot();
				if (Cap->TryStrikeFeint())
				{
					Test.TestFalse(TEXT("TryStrikeFeint cancels shot charge"), Intent->IsChargingShot());
					Test.TestEqual(TEXT("FeintState address equality"), &Cap->GetFeintState(), &Intent->GetFeintState());
				}
				else
				{
					Test.AddInfo(TEXT("TryStrikeFeint conditions did not hold in this pose; skipping feint cancel assertion per §11.9."));
				}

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
		int32 FrameCounter = 0;
		int32 Phase = 0;
		TUniquePtr<FRestoreGuard> Guard;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_8_StrikeIntent,
	"HurlingGame.RF.NeonBlind.RF3.PR8.StrikeIntent",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_8_StrikeIntent::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_8;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FStrikeIntentCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
