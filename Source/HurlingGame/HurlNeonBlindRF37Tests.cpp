#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 7: UHurlStrikeComponent
// Written strictly from rf3-spec.md (v2) §3.4, §11.0, §11.8.
// =============================================================================

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlPlayerShared.h"
#include "HurlStrikeComponent.h"
#include "HurlerAnim.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF3_7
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

	class FStrikeCmd final : public IAutomationLatentCommand
	{
	public:
		FStrikeCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
		{
		}

		~FStrikeCmd() override
		{
			UnfreezeMeshes();
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			if (!M || !Controller)
			{
				Test.AddError(TEXT("World handles invalidated during RF3.PR7.Strike."));
				return true;
			}

			AHurlingPlayer* Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
			AHurlingSliotar* Ball = M->GetSliotar();
			if (!Cap || !Ball)
			{
				return true;
			}
			UHurlStrikeComponent* Strike = Cap->GetStrike();
			if (!Test.TestNotNull(TEXT("Captain GetStrike() non-null"), Strike))
			{
				return true;
			}

			const FVector AttackDir(Cap->AttackEnd(), 0.0, 0.0);

			switch (Phase)
			{
			case 0:
			{
				// Live-mesh shot lifecycle + release frame F (§11.8).
				M->SetDrill(*Controller, EPracticeDrill::Solo);
				Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
				if (!Cap)
				{
					return true;
				}
				Strike = Cap->GetStrike();
				Cap->ResetAt(FTransform(AttackDir.Rotation(), FVector(-1500.0 * Cap->AttackEnd(), 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*Cap);
				ShotsBefore = Ball->GetLastShot().Number;
				Test.TestTrue(TEXT("TryAIShot accepted"), Cap->TryAIShot(AttackDir, 0.6f, false));
				Frame = 0;
				PrevAge = 0.f;
				PrevContactAt = 0.f;
				Phase = 1;
				return false;
			}
			case 1:
			{
				++Frame;
				if (Frame == 1)
				{
					Test.TestEqual(TEXT("GetSwing == Shot"), Strike->GetSwing(), EHurlSwing::Shot);
					Test.TestTrue(TEXT("IsReleasePending true"), Strike->IsReleasePending());
					Test.TestEqual(TEXT("GetSwingClip differential"), Cap->GetSwingClip(), Strike->GetSwingClip());
					Test.TestTrue(TEXT("GetSwingClip != None"), Strike->GetSwingClip() != EHurlerClip::None);
					Test.TestEqual(TEXT("GetTossWindowSec differential"), Cap->GetTossWindowSec(), Strike->GetTossWindowSec());
					Test.TestTrue(TEXT("TossWindowSec in [0.26, 0.34]"),
						Strike->GetTossWindowSec() >= 0.26f && Strike->GetTossWindowSec() <= 0.34f);
				}

				Test.TestEqual(TEXT("IsTossingSliotar differential"), Cap->IsTossingSliotar(), Strike->IsTossingSliotar());
				Test.TestEqual(TEXT("GetStrikeTimeToContactSec differential"),
					Cap->GetStrikeTimeToContactSec(), Strike->GetStrikeTimeToContactSec());

				if (Ball->GetLastShot().Number > ShotsBefore)
				{
					LiveReleaseFrame = Frame;
					Test.TestFalse(TEXT("On release frame F, IsReleasePending == false"), Strike->IsReleasePending());
					Test.TestTrue(TEXT("On release frame F, StrikeAge >= StrikeContactAt"),
						Strike->GetStrikeAge() >= Strike->GetStrikeContactAt());
					Test.TestTrue(TEXT("On F-1, StrikeAge < StrikeContactAt"), PrevAge < PrevContactAt);
					Phase = 2;
					return false;
				}
				PrevAge = Strike->GetStrikeAge();
				PrevContactAt = Strike->GetStrikeContactAt();
				if (Frame > 120)
				{
					Test.AddError(TEXT("Timed out waiting for live strike release."));
					return true;
				}
				return false;
			}
			case 2:
			{
				// Wait for swing to end and verify FinishStrike reset (§11.8).
				if (Strike->GetSwing() == EHurlSwing::None)
				{
					Test.TestEqual(TEXT("FinishStrike resets SwingClip == None"), Strike->GetSwingClip(), EHurlerClip::None);
					Test.TestFalse(TEXT("FinishStrike resets IsPopUpStrike == false"), Strike->IsPopUpStrike());

					// Repeat with frozen skeletal meshes: same release frame F (±0) (§11.8).
					Cap->ResetAt(FTransform(AttackDir.Rotation(), FVector(-1500.0 * Cap->AttackEnd(), 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
					Ball->GiveTo(*Cap);
					TArray<USkeletalMeshComponent*> Meshes;
					Cap->GetComponents<USkeletalMeshComponent>(Meshes);
					for (USkeletalMeshComponent* Mesh : Meshes)
					{
						Mesh->SetComponentTickEnabled(false);
						FrozenMeshes.Add(Mesh);
					}
					ShotsBefore = Ball->GetLastShot().Number;
					Cap->TryAIShot(AttackDir, 0.6f, false);
					Frame = 0;
					Phase = 3;
					return false;
				}
				if (++Frame > 180)
				{
					Test.AddError(TEXT("Timed out waiting for swing to end."));
					return true;
				}
				return false;
			}
			case 3:
			{
				++Frame;
				if (Ball->GetLastShot().Number > ShotsBefore)
				{
					Test.TestEqual(TEXT("Frozen-mesh release frame equals live release frame"), Frame, LiveReleaseFrame);
					UnfreezeMeshes();

					// ReceiveContact mid-swing stops strike travel (§11.8).
					Cap->ResetAt(FTransform(AttackDir.Rotation(), FVector(-1500.0 * Cap->AttackEnd(), 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
					Ball->GiveTo(*Cap);
					Cap->TryAIShot(AttackDir, 0.6f, false);
					Phase = 4;
					return false;
				}
				if (Frame > 120)
				{
					Test.AddError(TEXT("Timed out waiting for frozen-mesh strike release."));
					return true;
				}
				return false;
			}
			case 4:
			{
				// One frame into swing: if travel started, ReceiveContact clears StrikeTravelId and StrikeTravelEndAt.
				if (Strike->GetStrikeTravelId() != 0)
				{
					Cap->ReceiveContact(FVector(0.0, 200.0, 0.0), 0.3f);
					Test.TestEqual(TEXT("ReceiveContact mid-swing clears StrikeTravelId"), static_cast<int32>(Strike->GetStrikeTravelId()), 0);
					Test.TestEqual(TEXT("ReceiveContact mid-swing clears StrikeTravelEndAt"), Strike->GetStrikeTravelEndAt(), 0.f);
				}

				// Match AI goal draw-site reach (§11.8 S6).
				M->SetDrill(*Controller, EPracticeDrill::Match);
				AIStriker = nullptr;
				Frame = 0;
				Phase = 5;
				return false;
			}
			case 5:
			{
				// Wait for throw-in to finish so play is live and CanSwing() accepts TryAIShot.
				if (M->IsPlayStopped())
				{
					if (++Frame > 240)
					{
						Test.AddError(TEXT("Timed out waiting for Match play to become live."));
						return true;
					}
					return false;
				}
				for (AHurlingPlayer* P : M->GetMatchTeam(true))
				{
					if (IsValid(P) && !P->IsPlayerControlled() && !P->IsKeeper())
					{
						AIStriker = P;
						break;
					}
				}
				if (!AIStriker.IsValid())
				{
					return true;
				}
				AHurlingPlayer* AI = AIStriker.Get();
				const FVector AIAttack(AI->AttackEnd(), 0.0, 0.0);
				AI->ResetAt(FTransform(AIAttack.Rotation(), FVector(AI->AttackEnd() * 3500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Ball->GiveTo(*AI);
				ShotsBefore = Ball->GetLastShot().Number;
				Test.TestTrue(TEXT("Match AI TryAIShot accepted in live play"), AI->TryAIShot(AIAttack, 0.7f, /*bGoal=*/true));
				Frame = 0;
				Phase = 6;
				return false;
			}
			case 6:
			{
				if (Ball->GetLastShot().Number > ShotsBefore)
				{
					Test.TestEqual(TEXT("Match AI goal shot puts ball in Shot state"), Ball->GetState(), ESliotarState::Shot);
					return true;
				}
				if (++Frame > 120)
				{
					Test.AddError(TEXT("Timed out waiting for match AI goal shot release."));
					return true;
				}
				return false;
			}
			default:
				return true;
			}
		}

	private:
		void UnfreezeMeshes()
		{
			for (const TWeakObjectPtr<USkeletalMeshComponent>& Mesh : FrozenMeshes)
			{
				if (Mesh.IsValid())
				{
					Mesh->SetComponentTickEnabled(true);
				}
			}
			FrozenMeshes.Reset();
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingGameState> GS;
		TWeakObjectPtr<AHurlingPlayer> AIStriker;
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> FrozenMeshes;
		int32 ShotsBefore = 0;
		int32 Frame = 0;
		int32 LiveReleaseFrame = 0;
		float PrevAge = 0.f;
		float PrevContactAt = 0.f;
		int32 Phase = 0;
		TUniquePtr<FRestoreGuard> Guard;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_7_Strike,
	"HurlingGame.RF.NeonBlind.RF3.PR7.Strike",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_7_Strike::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_7;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FStrikeCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
