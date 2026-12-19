#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 6: UHurlBallCarryComponent
// Written strictly from rf3-spec.md (v2) §3.4, §11.0, §11.7.
// =============================================================================

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlBallCarryComponent.h"
#include "HurlerAnim.h"
#include "HurlerMotionTable.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF3_6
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

	class FBallCarryCmd final : public IAutomationLatentCommand
	{
	public:
		FBallCarryCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
		{
		}

		~FBallCarryCmd() override
		{
			for (const TWeakObjectPtr<USkeletalMeshComponent>& M : FrozenMeshes)
			{
				if (M.IsValid())
				{
					M->SetComponentTickEnabled(true);
				}
			}
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			if (!M || !Controller)
			{
				Test.AddError(TEXT("World handles invalidated during RF3.PR6.BallCarry."));
				return true;
			}

			AHurlingPlayer* Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
			AHurlingSliotar* Ball = M->GetSliotar();
			if (!Cap || !Ball)
			{
				return true;
			}
			UHurlBallCarryComponent* Carry = Cap->GetBallCarry();
			if (!Test.TestNotNull(TEXT("Captain GetBallCarry() non-null"), Carry))
			{
				return true;
			}

			constexpr float Dt = 1.f / 60.f;
			const float SoloRelease = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("release"), .08f);
			const float SoloBalance = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("balance"), .23f);
			const float SoloCatch = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("catch"), .48f);

			auto CheckDifferentials = [&]()
			{
				Test.TestEqual(TEXT("CarryPosition differential"), Cap->CarryPosition(), Carry->CarryPosition());
				Test.TestEqual(TEXT("GetCarryHandWorld differential"), Cap->GetCarryHandWorld(), Carry->GetCarryHandWorld());
				Test.TestEqual(TEXT("GetHurleyBasWorld differential"), Cap->GetHurleyBasWorld(), Carry->GetHurleyBasWorld());
				Test.TestEqual(TEXT("GetHurleyGripWorld differential"), Cap->GetHurleyGripWorld(), Carry->GetHurleyGripWorld());
				Test.TestEqual(TEXT("GetTackleBallState differential"), Cap->GetTackleBallState(), Carry->GetTackleBallState());
				Test.TestEqual(TEXT("GetTimeToBasContactSec differential"), Cap->GetTimeToBasContactSec(), Carry->GetTimeToBasContactSec());
				Test.TestEqual(TEXT("IsSoloing differential"), Cap->IsSoloing(), Carry->IsSoloing());
				Test.TestEqual(TEXT("GetSoloBalanceSec differential"), Cap->GetSoloBalanceSec(), Carry->GetSoloBalanceSec());
			};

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
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*Cap);
				FrameCounter = 0;
				Phase = 1;
				return false;
			}
			case 1:
			{
				// After one carry frame with meshes enabled, sliotar sits at CarryPosition within 0.01 cm (§11.7).
				const double SnapErr = FVector::Dist(Ball->GetActorLocation(), Cap->CarryPosition());
				Test.TestTrue(*FString::Printf(TEXT("SnapBallToHand keeps sliotar within 0.01 cm (err=%.4f)"), SnapErr), SnapErr <= 0.01);

				// Start solo (§11.7).
				if (!Test.TestTrue(TEXT("TrySolo() succeeds"), Cap->TrySolo()))
				{
					return true;
				}
				Test.TestTrue(TEXT("Pawn IsSoloing"), Cap->IsSoloing());
				Test.TestTrue(TEXT("BallCarry IsSoloing"), Carry->IsSoloing());
				Test.TestTrue(TEXT("GetSoloAge is set"), Carry->GetSoloAge().IsSet());
				if (Carry->GetSoloAge().IsSet())
				{
					Test.TestEqual(TEXT("Initial SoloAge == 0"), Carry->GetSoloAge().GetValue(), 0.f);
				}
				Test.TestEqual(TEXT("Initial SoloBalanceSec == 0"), Carry->GetSoloBalanceSec(), 0.f);
				CheckDifferentials();

				Cap->ApplyDriveInput(FVector2D(1.0, 0.0), 0.f, false, Dt, /*bSolo=*/true);
				Test.TestTrue(TEXT("IsSoloInputHeld true while bSolo held"), Carry->IsSoloInputHeld());
				bSawOnHurley = false;
				bReachedBalance = false;
				FrameCounter = 0;
				Phase = 2;
				return false;
			}
			case 2:
			{
				CheckDifferentials();
				if (Carry->GetSoloAge().IsSet())
				{
					const float Age = Carry->GetSoloAge().GetValue();
					if (Age >= SoloRelease && Age < SoloCatch)
					{
						bSawOnHurley = true;
						Test.TestEqual(TEXT("BallState == OnHurley in [Release, Catch)"),
							Carry->GetTackleBallState(), EHurlTackleBallState::OnHurley);
					}
					if (FMath::IsNearlyEqual(Age, SoloBalance, 1e-4f))
					{
						bReachedBalance = true;
					}
				}

				if (bReachedBalance && ++FrameCounter >= 5)
				{
					// Held at Balance; now release solo input and wait for completion.
					Cap->ApplyDriveInput(FVector2D(1.0, 0.0), 0.f, false, Dt, /*bSolo=*/false);
					FrameCounter = 0;
					Phase = 3;
					return false;
				}

				if (++FrameCounter > 90)
				{
					Test.AddError(TEXT("Timed out waiting for solo to reach Balance."));
					return true;
				}
				Cap->ApplyDriveInput(FVector2D(1.0, 0.0), 0.f, false, Dt, /*bSolo=*/true);
				return false;
			}
			case 3:
			{
				CheckDifferentials();
				if (!Carry->IsSoloing())
				{
					Test.TestTrue(TEXT("Saw OnHurley during solo"), bSawOnHurley);
					Test.TestTrue(TEXT("Reached Balance during solo"), bReachedBalance);

					// LoseSliotar resets solo state (§11.7).
					Cap->TrySolo();
					Cap->LoseSliotar();
					Test.TestFalse(TEXT("LoseSliotar clears IsSoloing"), Carry->IsSoloing());
					Test.TestFalse(TEXT("LoseSliotar clears IsSoloSuppressedUntilRelease"), Carry->IsSoloSuppressedUntilRelease());
					Test.TestFalse(TEXT("LoseSliotar resets SoloRhythm.bActive"), Carry->GetSoloRhythm().bActive);

					// Frozen skeletal meshes: pending strike still releases (§11.7).
					Ball->GiveTo(*Cap);
					TArray<USkeletalMeshComponent*> Meshes;
					Cap->GetComponents<USkeletalMeshComponent>(Meshes);
					for (USkeletalMeshComponent* Mesh : Meshes)
					{
						Mesh->SetComponentTickEnabled(false);
						FrozenMeshes.Add(Mesh);
					}
					ShotsBefore = Ball->GetLastShot().Number;
					Cap->TryAIShot(FVector(Cap->AttackEnd(), 0.0, 0.0), 0.5f, false);
					FrameCounter = 0;
					Phase = 4;
					return false;
				}
				if (++FrameCounter > 90)
				{
					Test.AddError(TEXT("Timed out waiting for solo to finish after release."));
					return true;
				}
				return false;
			}
			case 4:
			{
				if (Ball->GetLastShot().Number > ShotsBefore)
				{
					return true;
				}
				if (++FrameCounter > 120)
				{
					Test.AddError(TEXT("Strike failed to release with skeletal meshes frozen."));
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
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> FrozenMeshes;
		bool bSawOnHurley = false;
		bool bReachedBalance = false;
		int32 ShotsBefore = 0;
		int32 FrameCounter = 0;
		int32 Phase = 0;
		TUniquePtr<FRestoreGuard> Guard;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_6_BallCarry,
	"HurlingGame.RF.NeonBlind.RF3.PR6.BallCarry",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_6_BallCarry::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_6;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FBallCarryCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
