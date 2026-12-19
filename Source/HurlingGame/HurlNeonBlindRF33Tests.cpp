#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 3: UHurlAnimDriverComponent
// Written strictly from rf3-spec.md (v2) §3.4, §11.0, §11.4.
// =============================================================================

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HurlAnimDriverComponent.h"
#include "HurlStrikeTuning.h"
#include "HurlerAnim.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF3_3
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

	class FAnimDriverCmd final : public IAutomationLatentCommand
	{
	public:
		FAnimDriverCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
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
			AHurlingPlayer* Cap = Captain.Get();
			if (!M || !Cap)
			{
				Test.AddError(TEXT("World handles invalidated during RF3.PR3.AnimDriver."));
				return true;
			}

			UHurlAnimDriverComponent* Driver = Cap->GetAnimDriver();
			if (!Test.TestNotNull(TEXT("Captain GetAnimDriver() non-null"), Driver))
			{
				return true;
			}

			constexpr float Dt = 1.f / 60.f;

			switch (Phase)
			{
			case 0:
			{
				// Address equality + pose input mirror (§11.4).
				Test.TestEqual(TEXT("&Pawn::GetMotionMatcherState == &Driver::GetMotionMatcherState"),
					&Cap->GetMotionMatcherState(), &Driver->GetMotionMatcherState());

				if (const UHurlerAnimInstance* Anim = Cast<UHurlerAnimInstance>(Cap->GetMesh()->GetAnimInstance()))
				{
					const FHurlerPoseInput& In = Anim->GetInput();
					Test.TestEqual(TEXT("PoseInput.GaitPhase == Driver"), In.GaitPhase, Driver->GetGaitPhase());
					Test.TestEqual(TEXT("PoseInput.GuardPhase == Driver"), In.GuardPhase, Driver->GetGuardPhase());
					Test.TestEqual(TEXT("PoseInput.IdlePhase == Driver"), In.IdlePhase, Driver->GetIdlePhase());
					Test.TestEqual(TEXT("PoseInput.CarryAlpha == Driver"), In.CarryAlpha, Driver->GetCarryBlend());
					Test.TestEqual(TEXT("PoseInput.GuardAlpha == Driver"), In.GuardAlpha, Driver->GetGuardBlend());
					Test.TestEqual(TEXT("PoseInput.Action == Driver"), In.Action, Driver->GetActionClip());
					Test.TestEqual(TEXT("PoseInput.ActionTime == Driver"), In.ActionTime, Driver->GetActionTime());
					Test.TestEqual(TEXT("PoseInput.ActionWeight == Driver"), In.ActionWeight, Driver->GetActionBlend());
					Test.TestEqual(TEXT("PoseInput.ActionLower == Driver"), In.ActionLower, Driver->GetActionLower());
					Test.TestEqual(TEXT("PoseInput.LookWeight == Driver"), In.LookWeight, Driver->GetLookBlend());
					Test.TestEqual(TEXT("PoseInput.KeeperStanceAlpha == Driver"), In.KeeperStanceAlpha, Driver->GetKeeperStanceBlend());
				}

				// Reactions golden (§11.4).
				Cap->CelebrateScore(true);
				Test.TestEqual(TEXT("CelebrateScore(true) ReactionClip"), Driver->GetReactionClip(), EHurlerClip::CelebrateGoal);
				Test.TestEqual(TEXT("CelebrateScore(true) ReactionAge == 0"), Driver->GetReactionAge(), 0.f);

				Cap->Concede();
				Test.TestEqual(TEXT("Concede() ReactionClip"), Driver->GetReactionClip(), EHurlerClip::Dejected);

				const FVector ContactPt = Cap->GetActorLocation() + FVector(0.0, 50.0, 40.0);
				Cap->ReactToSave(ContactPt, +1.0);
				const double ExpSaveSide = Cap->GetActorQuat().UnrotateVector(FVector(0.0, 1.0, 0.0)).Y < 0.0 ? -1.0 : 1.0;
				const double ExpSaveHeight = FMath::Clamp(ContactPt.Z - Cap->GetActorLocation().Z - 30.0, -40.0, 48.0);
				Test.TestEqual(TEXT("ReactToSave SaveTime == 0.66f"), Driver->GetSaveTime(), 0.66f);
				Test.TestEqual(TEXT("ReactToSave SaveSide"), Driver->GetSaveSide(), ExpSaveSide);
				Test.TestEqual(TEXT("ReactToSave SaveHeight"), Driver->GetSaveHeight(), ExpSaveHeight);

				ExpectedSaveTime = 0.66f;
				StepCount = 0;
				Phase = 1;
				return false;
			}
			case 1:
			{
				// Step 5 frames and verify SaveTime float decay (§11.4).
				ExpectedSaveTime = FMath::Max(0.f, ExpectedSaveTime - Dt);
				if (++StepCount >= 5)
				{
					Test.TestEqual(TEXT("SaveTime after 5 frames"), Driver->GetSaveTime(), ExpectedSaveTime);

					// ResetAt golden (§11.4).
					const FTransform Start(FRotator(0.0, 37.5, 0.0), FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0));
					Cap->ResetAt(Start);
					Test.TestEqual(TEXT("ResetAt ReactionAge == 10"), Driver->GetReactionAge(), 10.f);
					Test.TestEqual(TEXT("ResetAt HitAge == 10"), Driver->GetHitAge(), 10.f);
					Test.TestEqual(TEXT("ResetAt SaveTime == 0"), Driver->GetSaveTime(), 0.f);
					Test.TestEqual(TEXT("ResetAt ActionClip == None"), Driver->GetActionClip(), EHurlerClip::None);
					Test.TestEqual(TEXT("ResetAt ActiveSkillId == NAME_None"), Driver->GetActiveSkillId(), NAME_None);
					Test.TestEqual(TEXT("ResetAt PreviousYaw"), Driver->GetPreviousYaw(), static_cast<float>(Start.Rotator().Yaw));

					// Skill overlay differential (§11.4).
					// Switch to Solo drill so play is immediately live and CanSwing() accepts TryAIShot.
					AHurlingPracticeController* Controller = PC.Get();
					if (Controller)
					{
						M->SetDrill(*Controller, EPracticeDrill::Solo);
						Cap = Cast<AHurlingPlayer>(Controller->GetPawn());
						Captain = Cap;
					}
					FHurlingSkillQuery Q;
					Q.Category = TEXT("Strike");
					if (Cap)
					{
						if (const FHurlingSkillEntry* StrikeSkill = FHurlingSkillLibrary::Get().ChooseSkill(Q))
						{
							ChosenSkillId = StrikeSkill->Id;
							if (AHurlingSliotar* Ball = M->GetSliotar())
							{
								Cap->ResetAt(Start);
								Ball->GiveTo(*Cap);
								Cap->SetStrikeOverlayOverrideForTest(ChosenSkillId);
								Test.TestTrue(TEXT("TryAIShot accepted for overlay differential"),
									Cap->TryAIShot(FVector(Cap->AttackEnd(), 0.0, 0.0), 0.6f, false));
							}
						}
					}
					Phase = 2;
				}
				return false;
			}
			case 2:
			{
				if (!ChosenSkillId.IsNone())
				{
					Test.TestEqual(TEXT("Pawn GetActiveSkillId == chosen"), Cap->GetActiveSkillId(), ChosenSkillId);
					Test.TestEqual(TEXT("Driver GetActiveSkillId == chosen"), Driver->GetActiveSkillId(), ChosenSkillId);
					Test.TestEqual(TEXT("ActiveSkillAge differential"), Cap->GetActiveSkillAge(), Driver->GetActiveSkillAge());
					Cap->SetStrikeOverlayOverrideForTest(NAME_None);
				}

				// Keeper stance lifecycle (§11.4) — return to Match so the keeper is active.
				if (AHurlingPracticeController* Controller = PC.Get())
				{
					M->SetDrill(*Controller, EPracticeDrill::Match);
				}
				if (!M->GetMatchTeam(true).IsEmpty())
				{
					Keeper = M->GetMatchTeam(true)[0];
				}
				if (!Keeper.IsValid())
				{
					return true;
				}
				const UHurlStrikeTuning& StrikeTuning = UHurlStrikeTuning::GetDefault();
				ResumeWaitFrames = FMath::CeilToInt(StrikeTuning.KeeperStanceResumeSec / Dt) + 2;
				BlendWaitFrames = FMath::CeilToInt(StrikeTuning.KeeperStanceBlendSec / Dt) + 2;
				StepCount = 0;
				Phase = 3;
				return false;
			}
			case 3:
			{
				AHurlingPlayer* K = Keeper.Get();
				if (!K)
				{
					return true;
				}
				if (++StepCount >= ResumeWaitFrames)
				{
					UHurlAnimDriverComponent* KDriver = K->GetAnimDriver();
					if (Test.TestNotNull(TEXT("Keeper GetAnimDriver() non-null"), KDriver))
					{
						if (!K->IsKeeperOnTheBall())
						{
							Test.TestTrue(TEXT("Keeper IsInKeeperGoalStance on pawn"), K->IsInKeeperGoalStance());
							Test.TestTrue(TEXT("Keeper IsInKeeperGoalStance on driver"), KDriver->IsInKeeperGoalStance());
						}
					}
					StepCount = 0;
					Phase = 4;
				}
				return false;
			}
			case 4:
			{
				AHurlingPlayer* K = Keeper.Get();
				if (!K)
				{
					return true;
				}
				if (++StepCount >= BlendWaitFrames)
				{
					UHurlAnimDriverComponent* KDriver = K->GetAnimDriver();
					if (KDriver && K->IsInKeeperGoalStance())
					{
						Test.TestEqual(TEXT("KeeperStanceBlend reaches 1"), KDriver->GetKeeperStanceBlend(), 1.f);
					}
					if (AHurlingSliotar* Ball = M->GetSliotar())
					{
						Ball->GiveTo(*K);
					}
					Phase = 5;
				}
				return false;
			}
			case 5:
			{
				if (AHurlingPlayer* K = Keeper.Get())
				{
					UHurlAnimDriverComponent* KDriver = K->GetAnimDriver();
					if (KDriver && K->HasSliotar())
					{
						Test.TestTrue(TEXT("Keeper IsKeeperOnTheBall after GiveTo"), KDriver->IsKeeperOnTheBall());
						Test.TestFalse(TEXT("Keeper IsInKeeperGoalStance false after GiveTo"), KDriver->IsInKeeperGoalStance());
					}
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
		TWeakObjectPtr<AHurlingPlayer> Captain;
		TWeakObjectPtr<AHurlingPlayer> Keeper;
		FName ChosenSkillId = NAME_None;
		float ExpectedSaveTime = 0.f;
		int32 StepCount = 0;
		int32 ResumeWaitFrames = 0;
		int32 BlendWaitFrames = 0;
		int32 Phase = 0;
		TUniquePtr<FRestoreGuard> Guard;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_3_AnimDriver,
	"HurlingGame.RF.NeonBlind.RF3.PR3.AnimDriver",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_3_AnimDriver::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_3;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FAnimDriverCmd(*this, H));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
