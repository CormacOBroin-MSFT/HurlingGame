#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 5: UHurlFieldingComponent
// Written strictly from rf3-spec.md (v2) §3.4, §11.0, §11.6.
// =============================================================================

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlAnimDriverComponent.h"
#include "HurlFieldingComponent.h"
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

namespace HurlNeonBlindRF3_5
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

	class FFieldingCmd final : public IAutomationLatentCommand
	{
	public:
		FFieldingCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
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
			if (!M || !Controller)
			{
				Test.AddError(TEXT("World handles invalidated during RF3.PR5.Fielding."));
				return true;
			}

			AHurlingPlayer* Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
			if (!Cap)
			{
				return true;
			}
			UHurlFieldingComponent* CapField = Cap->GetFielding();
			if (!Test.TestNotNull(TEXT("Captain GetFielding() non-null"), CapField))
			{
				return true;
			}

			constexpr float Dt = 1.f / 60.f;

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
				CapField = Cap->GetFielding();

				// Leap golden (§11.6).
				Cap->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				if (AHurlingSliotar* Ball = M->GetSliotar())
				{
					Ball->KnockLoose(FVector(2500.0, 2500.0, HurlingPractice::BallRadius), FVector::ZeroVector, nullptr);
				}

				Test.TestTrue(TEXT("TryJumpCatch succeeds on idle grounded hurler"), Cap->TryJumpCatch());
				Test.TestEqual(TEXT("HighFieldLeapRemaining == 0.72f"), CapField->GetHighFieldLeapRemaining(), 0.72f);
				Test.TestEqual(TEXT("JumpCatchCooldown == 0.95f"), CapField->GetJumpCatchCooldown(), 0.95f);
				Test.TestTrue(TEXT("Pawn IsHighFieldLeaping"), Cap->IsHighFieldLeaping());
				Test.TestTrue(TEXT("Fielding IsHighFieldLeaping"), CapField->IsHighFieldLeaping());
				Test.TestFalse(TEXT("Second TryJumpCatch rejected during cooldown"), Cap->TryJumpCatch());

				ExpectedLeap = 0.72f;
				ExpectedCooldown = 0.95f;
				StepCount = 0;
				Phase = 1;
				return false;
			}
			case 1:
			{
				ExpectedLeap = FMath::Max(0.f, ExpectedLeap - Dt);
				ExpectedCooldown = FMath::Max(0.f, ExpectedCooldown - Dt);
				if (++StepCount >= 6)
				{
					Test.TestEqual(TEXT("HighFieldLeapRemaining after 6 frames"), CapField->GetHighFieldLeapRemaining(), ExpectedLeap);
					Test.TestEqual(TEXT("JumpCatchCooldown after 6 frames"), CapField->GetJumpCatchCooldown(), ExpectedCooldown);

					// Ground lift golden on idle AI hurler (§11.6).
					for (AHurlingPlayer* P : M->GetMatchTeam(false))
					{
						if (IsValid(P) && !P->IsPlayerControlled() && !P->IsKeeper())
						{
							Collector = P;
							break;
						}
					}
					if (!Collector.IsValid())
					{
						Collector = Cap;
					}
					AHurlingPlayer* AI = Collector.Get();
					const FVector AIStart(1000.0, 1000.0, HurlingPractice::CapsuleHalfHeight + 2.0);
					AI->ResetAt(FTransform(FRotator::ZeroRotator, AIStart));
					if (AHurlingSliotar* Ball = M->GetSliotar())
					{
						const FVector LooseAt = AIStart + FVector(40.0, 0.0, HurlingPractice::BallRadius - HurlingPractice::CapsuleHalfHeight);
						Ball->KnockLoose(LooseAt, FVector::ZeroVector, nullptr);
					}
					WaitFrames = 0;
					Phase = 2;
				}
				return false;
			}
			case 2:
			{
				AHurlingPlayer* AI = Collector.Get();
				if (!AI || ++WaitFrames > 60)
				{
					Test.AddError(TEXT("Timed out waiting for AI ground lift collection."));
					return true;
				}
				if (AI->HasSliotar())
				{
					UHurlFieldingComponent* AIField = AI->GetFielding();
					if (Test.TestNotNull(TEXT("Collector GetFielding() non-null"), AIField))
					{
						Test.TestEqual(TEXT("Ground lift ScoopAge == 0 on collection frame"), AIField->GetScoopAge(), 0.f);
						Test.TestFalse(TEXT("Ground lift IsScoopRun == false at rest"), AIField->IsScoopRun());
						Test.TestFalse(TEXT("Ground lift ScoopOrigin recorded"), AIField->GetScoopOrigin().IsZero());
					}
					ExpectedScoopAge = 0.f;
					StepCount = 0;
					Phase = 3;
				}
				return false;
			}
			case 3:
			{
				AHurlingPlayer* AI = Collector.Get();
				if (!AI)
				{
					return true;
				}
				ExpectedScoopAge = FMath::Min(10.f, ExpectedScoopAge + Dt);
				if (++StepCount >= 5)
				{
					Test.TestEqual(TEXT("ScoopAge after 5 frames"), AI->GetFielding()->GetScoopAge(), ExpectedScoopAge);

					// Keeper GatherSliotar golden (§11.6).
					if (!M->GetMatchTeam(true).IsEmpty())
					{
						AHurlingPlayer* Keeper = M->GetMatchTeam(true)[0];
						if (IsValid(Keeper) && Keeper->IsKeeper())
						{
							Keeper->GatherSliotar();
							if (const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Keeper->GetMesh()->GetAnimInstance());
								Anim && Anim->CanPlay(EHurlerClip::KeeperGather))
							{
								Test.TestEqual(TEXT("Keeper GatherSliotar ReactionClip"),
									Keeper->GetAnimDriver()->GetReactionClip(), EHurlerClip::KeeperGather);
								Test.TestEqual(TEXT("Keeper GatherSliotar ScoopAge == 10"),
									Keeper->GetFielding()->GetScoopAge(), 10.f);
							}
						}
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
		TWeakObjectPtr<AHurlingPlayer> Collector;
		float ExpectedLeap = 0.f;
		float ExpectedCooldown = 0.f;
		float ExpectedScoopAge = 0.f;
		int32 StepCount = 0;
		int32 WaitFrames = 0;
		int32 Phase = 0;
		TUniquePtr<FRestoreGuard> Guard;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_5_Fielding,
	"HurlingGame.RF.NeonBlind.RF3.PR5.Fielding",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_5_Fielding::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_5;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FFieldingCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
