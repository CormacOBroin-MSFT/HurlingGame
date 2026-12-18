#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSkillChooser.h"
#include "HurlingSliotar.h"
#include "Misc/AutomationTest.h"

// Blind regression tests for PR A (pre-5.9 determinism, spec v3):
//  1. MatchClockFreeze (A1, red->green): AHurlingPracticeMode::SetMatchClockFrozenForTest freezes live clock across > half length,
//     resumes cleanly when unfrozen, and restores prior state on scope exit.
//  2. OverlayCaseIsolation (A1, characterization test — green on BASE+stubs, A1, and A2): verifies that two identical
//     standing OffBalance cases driven through the §2.2 per-case ResetAt + ResetForNewMatch + >=2-frame wait sequence
//     (after a 135 deg re-face vs idle) produce [RF]-form grip and basPerScale equal within 0.05 cm, with live play
//     asserted at strike and release. (ResetForNewMatch already exists at BASE; A1's red->green proof is MatchClockFreeze
//     plus Repeat Overlays -Count 5.)
//  3. StandingOverlayBaseInvariance (A2): standing OffBalance, PowerRight, PowerLeft, GroundRight across base states
//     S0 (idle reset), S1 (+135 deg without anim reset), S2 (-90 deg without anim reset) keep [RF]-form Grip and
//     Bas-Grip spread <= 1.0 cm and world-space gap < 2.0 cm.
//  4. StandingOverlayRows (A2, red->green): all 10 standing Strike overlays on the captain across 2 powers (0.35, 1.0)
//     and both toss windows (unpressured, pressured) launch with world-space gap < 2.0 cm.

namespace HurlNeonBlindPrA
{
	using namespace HurlingPractice;

	constexpr double PrAZ = CapsuleHalfHeight + 2.0;
	constexpr double PrAReleaseBudgetSec = 2.0;
	constexpr double PrASettleSec = 1.0;
	constexpr double PrAWaitSec = 0.35;
	constexpr double PrAPressureCm = 180.0;
	constexpr double PrAIsolationTolCm = 0.05;
	constexpr double PrABaseSpreadLimitCm = 1.0;
	constexpr double PrAStandingGapLimitCm = 2.0;

	UWorld* FindPrAWorld()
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

	AHurlingPracticeController* PreparePrAMatchWorld(FAutomationTestBase& Test)
	{
		if (UWorld* World = FindPrAWorld())
		{
			auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
			auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
			if (Mode && Controller && Mode->GetSliotar())
			{
				Mode->SetDrill(*Controller, EPracticeDrill::Match);
				Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
				return Controller;
			}
		}
		Test.AddError(TEXT("Run this blind test in the game's standalone client."));
		return nullptr;
	}

	void ClearPrAArea(AHurlingPracticeMode& Mode, const AHurlingPlayer* KeepA, const AHurlingPlayer* KeepB = nullptr)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && Other != KeepA && Other != KeepB)
				{
					Other->ResetAt(FTransform(FVector(4200.0 + 150.0 * (Index++ % 16), bHome ? 3500.0 : -3500.0, PrAZ)));
				}
			}
		}
	}

	struct FPrAFrozenHurlers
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

	struct FScopedPrAClockFreeze
	{
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		bool bPrevFrozen = false;

		FScopedPrAClockFreeze(AHurlingPracticeMode& InMode, bool bFreeze)
			: Mode(&InMode), bPrevFrozen(InMode.IsMatchClockFrozenForTest())
		{
			InMode.SetMatchClockFrozenForTest(bFreeze);
		}

		~FScopedPrAClockFreeze()
		{
			if (AHurlingPracticeMode* M = Mode.Get())
			{
				M->SetMatchClockFrozenForTest(bPrevFrozen);
			}
		}
	};

	struct FPrAReleaseSample
	{
		FVector Grip = FVector::ZeroVector;
		FVector BasMinusGrip = FVector::ZeroVector;
		FVector BasPerScale = FVector::ZeroVector;
		double GapCm = 999.0;
		bool bValid = false;
	};

	/** [RF]-form measurement per spec §3.2 (MetaHumanBody space with strike-travel Correction subtracted). */
	FPrAReleaseSample MeasureReleaseRFForm(const AHurlingPlayer& Captain, const UHurlMetaHumanRigComponent& Rig,
		const AHurlingSliotar& Ball)
	{
		FPrAReleaseSample Out;
		const USkeletalMeshComponent* Body = Rig.GetMetaHumanBody();
		if (!Body)
		{
			return Out;
		}
		const FName Skill = Captain.GetActiveSkillId();
		const FTransform BodyTx = Body->GetComponentTransform();
		FVector Row = FVector::ZeroVector;
		Rig.GetStrikeContactLocal(Captain.GetSwingClip(), Skill, Row);
		const FVector Correction = BodyTx.InverseTransformPosition(Ball.GetShotOrigin()) - Row;
		const FVector Grip = BodyTx.InverseTransformPosition(Captain.GetHurleyGripWorld()) - Correction;
		const FVector Bas = BodyTx.InverseTransformPosition(Captain.GetHurleyBasWorld()) - Correction;
		const float Scale = FMath::Max(Rig.GetPlayerProfile().GetHurleyScale(), 0.1f);
		Out.Grip = Grip;
		Out.BasMinusGrip = Bas - Grip;
		Out.BasPerScale = (Bas - Grip) / Scale;
		Out.GapCm = FVector::Dist(Ball.GetShotOrigin(), Captain.GetHurleyBasWorld());
		Out.bValid = true;
		return Out;
	}

	double MaxPairwiseDist(const TArray<FVector>& Points)
	{
		double Best = 0.0;
		for (int32 i = 0; i < Points.Num(); ++i)
		{
			for (int32 j = i + 1; j < Points.Num(); ++j)
			{
				Best = FMath::Max(Best, FVector::Dist(Points[i], Points[j]));
			}
		}
		return Best;
	}

	// ---- Test 1 (A1): MatchClockFreeze ----
	class FCheckMatchClockFreeze final : public IAutomationLatentCommand
	{
	public:
		FCheckMatchClockFreeze(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 120.0)
		{
		}

		~FCheckMatchClockFreeze() override
		{
			Frozen.Thaw();
			if (AHurlingPracticeMode* M = ModeRef.Get())
			{
				M->SetMatchClockFrozenForTest(bOriginalFrozen);
				M->StopSimMatch();
			}
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			if (!Mode || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("MatchClockFreeze timed out."));
				return true;
			}
			const float Dt = PC->GetWorld()->GetDeltaSeconds();
			switch (Phase)
			{
			case 0:
			{
				ModeRef = Mode;
				bOriginalFrozen = Mode->IsMatchClockFrozenForTest();
				// Use a short 4 s half so freezing past MatchTimeLeft + 5 s completes quickly under fixed step.
				if (!Test.TestTrue(TEXT("StartSimMatch(4 s) succeeds"), Mode->StartSimMatch(4.f, FVector2D::ZeroVector)))
				{
					return true;
				}
				Mode->TakePendingMatchRestartForTest(*PC);
				// (iv) Scoped restoration check: nested false -> true -> false restores prior value on exit.
				{
					Mode->SetMatchClockFrozenForTest(false);
					{
						FScopedPrAClockFreeze Outer(*Mode, true);
						Test.TestTrue(TEXT("Scoped freeze sets frozen=true"), Mode->IsMatchClockFrozenForTest());
						{
							FScopedPrAClockFreeze Inner(*Mode, false);
							Test.TestFalse(TEXT("Inner scope sets frozen=false"), Mode->IsMatchClockFrozenForTest());
						}
						Test.TestTrue(TEXT("Inner scope exit restores frozen=true"), Mode->IsMatchClockFrozenForTest());
					}
					Test.TestFalse(TEXT("Outer scope exit restores frozen=false"), Mode->IsMatchClockFrozenForTest());
				}
				Phase = 1;
				break;
			}
			case 1:
			{
				if (Mode->IsPlayStopped())
				{
					Mode->TakePendingMatchRestartForTest(*PC);
					return false;
				}
				// Freeze all hurlers so AI play cannot kick the ball out for a legitimate non-clock puck-out/sideline restart.
				Frozen.Freeze(*Mode, nullptr);
				Mode->SetMatchClockFrozenForTest(true);
				FrozenClock = Mode->GetMatchTimeLeft();
				Test.TestTrue(TEXT("Initial live clock is > 0"), FrozenClock > 0.f);
				FrameCount = 0;
				ElapsedSec = 0.0;
				Phase = 2;
				break;
			}
			case 2:
			{
				// (i) 120 frames frozen: MatchTimeLeft unchanged, no restart queued.
				++FrameCount;
				ElapsedSec += Dt;
				if (FrameCount < 120)
				{
					return false;
				}
				Test.TestEqual(TEXT("(i) 120 frames frozen: MatchTimeLeft unchanged"), Mode->GetMatchTimeLeft(), FrozenClock);
				Test.TestEqual(TEXT("(i) 120 frames frozen: no restart queued"),
					static_cast<int32>(Mode->GetMatchRestart()), static_cast<int32>(HurlingMatch::ERestart::None));
				Test.TestFalse(TEXT("(i) 120 frames frozen: play remains live"), Mode->IsPlayStopped());
				Phase = 3;
				break;
			}
			case 3:
			{
				// (ii) Frozen for more than MatchTimeLeft + 5 s of game time: still no halftime/fulltime restart, clock unchanged.
				ElapsedSec += Dt;
				if (ElapsedSec <= static_cast<double>(FrozenClock) + 5.0)
				{
					return false;
				}
				Test.TestEqual(TEXT("(ii) Frozen > MatchTimeLeft+5s: MatchTimeLeft unchanged"), Mode->GetMatchTimeLeft(), FrozenClock);
				const HurlingMatch::ERestart Restart = Mode->GetMatchRestart();
				Test.TestTrue(TEXT("(ii) Frozen > MatchTimeLeft+5s: no halftime or fulltime restart queued"),
					Restart != HurlingMatch::ERestart::Halftime && Restart != HurlingMatch::ERestart::FullTime);
				Test.TestEqual(TEXT("(ii) Frozen > MatchTimeLeft+5s: still in half 1"), Mode->GetMatchHalf(), 1);
				// Ensure live play before unfreezing for (iii).
				if (Mode->IsPlayStopped())
				{
					Mode->TakePendingMatchRestartForTest(*PC);
				}
				Mode->SetMatchClockFrozenForTest(false);
				UnfrozenStartClock = Mode->GetMatchTimeLeft();
				FrameCount = 0;
				ElapsedSec = 0.0;
				Phase = 4;
				break;
			}
			case 4:
			{
				// (iii) Unfrozen: clock decreases by ~frames * dt during live play.
				if (Mode->IsPlayStopped())
				{
					Mode->TakePendingMatchRestartForTest(*PC);
					return false;
				}
				++FrameCount;
				ElapsedSec += Dt;
				if (FrameCount < 60)
				{
					return false;
				}
				const double ActualDrop = static_cast<double>(UnfrozenStartClock - Mode->GetMatchTimeLeft());
				Test.TestTrue(FString::Printf(TEXT("(iii) Unfrozen 60 frames: clock dropped by %.3f s (expected ~%.3f s)"),
					ActualDrop, ElapsedSec),
					ActualDrop > 0.25 && FMath::Abs(ActualDrop - ElapsedSec) <= 0.15);
				return true;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPracticeMode> ModeRef;
		FPrAFrozenHurlers Frozen;
		const double Deadline;
		bool bOriginalFrozen = false;
		float FrozenClock = 0.f;
		float UnfrozenStartClock = 0.f;
		int32 FrameCount = 0;
		double ElapsedSec = 0.0;
		int32 Phase = 0;
	};

	// ---- Test 2 (A1): OverlayCaseIsolation ----
	class FCheckOverlayCaseIsolation final : public IAutomationLatentCommand
	{
	public:
		FCheckOverlayCaseIsolation(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 90.0)
		{
		}

		~FCheckOverlayCaseIsolation() override
		{
			Frozen.Thaw();
			if (AHurlingPracticeMode* M = ModeRef.Get())
			{
				M->SetMatchClockFrozenForTest(bPrevClockFrozen);
			}
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				if (auto* Captain = Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					Captain->SetStrikeOverlayOverrideForTest(NAME_None);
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
				Test.AddError(TEXT("OverlayCaseIsolation timed out."));
				return true;
			}
			if (!bClockFrozen)
			{
				ModeRef = Mode;
				bPrevClockFrozen = Mode->IsMatchClockFrozenForTest();
				Mode->SetMatchClockFrozenForTest(true);
				bClockFrozen = true;
			}
			UHurlMetaHumanRigComponent* Rig = Captain->GetMetaHumanRig();
			if (!Rig || !Rig->IsActive() || !Rig->GetMetaHumanBody())
			{
				Test.AddWarning(TEXT("MetaHuman rig not active; skipping OverlayCaseIsolation."));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);
			const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, PrAZ);

			switch (Phase)
			{
			case 0:
			{
				if (Mode->IsPlayStopped())
				{
					Mode->TakePendingMatchRestartForTest(*PC);
					return false;
				}
				ClearPrAArea(*Mode, Captain);
				Frozen.Freeze(*Mode, Captain);
				if (RunIdx == 0)
				{
					// Perturb Motion Matching with a 135 deg re-face before the per-case reset sequence.
					const FRotator Perturbed = (Attack.RotateAngleAxis(135.0, FVector::UpVector)).Rotation();
					Captain->ResetAt(FTransform(Perturbed, Mark));
					At = Now;
					Phase = 1;
				}
				else
				{
					// Run 1 starts directly from idle.
					Phase = 2;
				}
				break;
			}
			case 1:
			{
				if (Now - At < PrASettleSec)
				{
					return false;
				}
				Phase = 2;
				break;
			}
			case 2:
			{
				// Spec §2.2 per-case reset sequence: ResetAt -> ResetForNewMatch -> GiveTo -> >=2 frames & >=0.35 s.
				Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
				Captain->ResetForNewMatch();
				ResetFrame = GFrameCounter;
				Ball.GiveTo(*Captain);
				Captain->SetStrikeOverlayOverrideForTest(FName(TEXT("Skill_Strike_OffBalance")));
				At = Now;
				Phase = 3;
				break;
			}
			case 3:
			{
				if (GFrameCounter - ResetFrame < 2 || Now - At < PrAWaitSec)
				{
					return false;
				}
				Test.TestFalse(FString::Printf(TEXT("OverlayCaseIsolation run %d: play is live at strike"), RunIdx),
					Mode->IsPlayStopped());
				ShotsBefore = Ball.GetLastShot().Number;
				Test.TestTrue(FString::Printf(TEXT("OverlayCaseIsolation run %d: strike accepted"), RunIdx),
					Captain->TryAIShot(Captain->GetActorForwardVector(), 1.f, false));
				At = Now;
				Phase = 4;
				break;
			}
			case 4:
			{
				const bool bLaunched = Ball.GetLauncher() == Captain && Ball.GetLastShot().Number > ShotsBefore;
				if (!bLaunched && Now - At < PrAReleaseBudgetSec)
				{
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("OverlayCaseIsolation run %d: strike launches"), RunIdx), bLaunched);
				if (bLaunched)
				{
					Test.TestFalse(FString::Printf(TEXT("OverlayCaseIsolation run %d: play is live at release"), RunIdx),
						Mode->IsPlayStopped());
					Samples[RunIdx] = MeasureReleaseRFForm(*Captain, *Rig, Ball);
				}
				if (++RunIdx < 2)
				{
					Phase = 0;
					return false;
				}
				if (Samples[0].bValid && Samples[1].bValid)
				{
					const double GripDiff = FVector::Dist(Samples[0].Grip, Samples[1].Grip);
					const double BasDiff = FVector::Dist(Samples[0].BasPerScale, Samples[1].BasPerScale);
					Test.TestTrue(FString::Printf(TEXT("OverlayCaseIsolation: [RF] grip diff %.4f cm <= %.2f cm"),
						GripDiff, PrAIsolationTolCm), GripDiff <= PrAIsolationTolCm);
					Test.TestTrue(FString::Printf(TEXT("OverlayCaseIsolation: [RF] basPerScale diff %.4f cm <= %.2f cm"),
						BasDiff, PrAIsolationTolCm), BasDiff <= PrAIsolationTolCm);
				}
				return true;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPracticeMode> ModeRef;
		FPrAFrozenHurlers Frozen;
		FPrAReleaseSample Samples[2];
		const double Deadline;
		bool bClockFrozen = false;
		bool bPrevClockFrozen = false;
		uint64 ResetFrame = 0;
		double At = 0.0;
		int32 ShotsBefore = 0;
		int32 RunIdx = 0;
		int32 Phase = 0;
	};

	// ---- Test 3 (A2): StandingOverlayBaseInvariance ----
	class FCheckStandingOverlayBaseInvariance final : public IAutomationLatentCommand
	{
	public:
		FCheckStandingOverlayBaseInvariance(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 240.0)
		{
			Skills.Add({FName(TEXT("Skill_Strike_OffBalance")), 0.f});
			Skills.Add({FName(TEXT("Skill_Strike_PowerRight")), 45.f});
			Skills.Add({FName(TEXT("Skill_Strike_PowerLeft")), -55.f});
			Skills.Add({FName(TEXT("Skill_Strike_GroundRight")), 45.f});
		}

		~FCheckStandingOverlayBaseInvariance() override
		{
			Frozen.Thaw();
			if (AHurlingPracticeMode* M = ModeRef.Get())
			{
				M->SetMatchClockFrozenForTest(bPrevClockFrozen);
			}
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				if (auto* Captain = Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					Captain->SetStrikeOverlayOverrideForTest(NAME_None);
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
				Test.AddError(FString::Printf(TEXT("StandingOverlayBaseInvariance timed out at skill %d state S%d."), SkillIdx, StateIdx));
				return true;
			}
			if (!bClockFrozen)
			{
				ModeRef = Mode;
				bPrevClockFrozen = Mode->IsMatchClockFrozenForTest();
				Mode->SetMatchClockFrozenForTest(true);
				bClockFrozen = true;
			}
			UHurlMetaHumanRigComponent* Rig = Captain->GetMetaHumanRig();
			if (!Rig || !Rig->IsActive() || !Rig->GetMetaHumanBody())
			{
				Test.AddWarning(TEXT("MetaHuman rig not active; skipping StandingOverlayBaseInvariance."));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);
			const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, PrAZ);
			const FSkillSpec& Spec = Skills[SkillIdx];

			switch (Phase)
			{
			case 0:
			{
				if (Mode->IsPlayStopped())
				{
					Mode->TakePendingMatchRestartForTest(*PC);
					return false;
				}
				ClearPrAArea(*Mode, Captain);
				Frozen.Freeze(*Mode, Captain);
				// S0: ResetAt + ResetForNewMatch (idle base).
				// S1/S2: start at theta (Attack), settle 1 s, then ResetAt to theta+135 / theta-90 WITHOUT anim reset.
				Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
				Captain->ResetForNewMatch();
				ResetFrame = GFrameCounter;
				At = Now;
				if (StateIdx == 0)
				{
					Ball.GiveTo(*Captain);
					Captain->SetStrikeOverlayOverrideForTest(Spec.Skill);
					Phase = 2;
				}
				else
				{
					Phase = 1;
				}
				break;
			}
			case 1:
			{
				if (Now - At < PrASettleSec)
				{
					return false;
				}
				const double DeltaYaw = (StateIdx == 1) ? 135.0 : -90.0;
				const FRotator Turned = (Attack.RotateAngleAxis(DeltaYaw, FVector::UpVector)).Rotation();
				// Deliberately NO ResetForNewMatch: drives Motion Matching into turn-in-place.
				Captain->ResetAt(FTransform(Turned, Mark));
				ResetFrame = GFrameCounter;
				Ball.GiveTo(*Captain);
				Captain->SetStrikeOverlayOverrideForTest(Spec.Skill);
				At = Now;
				Phase = 2;
				break;
			}
			case 2:
			{
				if (GFrameCounter - ResetFrame < 2 || Now - At < PrAWaitSec)
				{
					return false;
				}
				Test.TestFalse(FString::Printf(TEXT("%s S%d: play is live at strike"), *Spec.Skill.ToString(), StateIdx),
					Mode->IsPlayStopped());
				const FVector Aim = Captain->GetActorForwardVector().RotateAngleAxis(Spec.AngleDeg, FVector::UpVector);
				ShotsBefore = Ball.GetLastShot().Number;
				Test.TestTrue(FString::Printf(TEXT("%s S%d: strike accepted"), *Spec.Skill.ToString(), StateIdx),
					Captain->TryAIShot(Aim, 1.f, false));
				At = Now;
				Phase = 3;
				break;
			}
			case 3:
			{
				const bool bLaunched = Ball.GetLauncher() == Captain && Ball.GetLastShot().Number > ShotsBefore;
				if (!bLaunched && Now - At < PrAReleaseBudgetSec)
				{
					return false;
				}
				if (Test.TestTrue(FString::Printf(TEXT("%s S%d: strike launches"), *Spec.Skill.ToString(), StateIdx), bLaunched))
				{
					Test.TestFalse(FString::Printf(TEXT("%s S%d: play is live at release"), *Spec.Skill.ToString(), StateIdx),
						Mode->IsPlayStopped());
					const FPrAReleaseSample Sample = MeasureReleaseRFForm(*Captain, *Rig, Ball);
					if (Sample.bValid)
					{
						Grips.Add(Sample.Grip);
						BasMinusGrips.Add(Sample.BasMinusGrip);
						Test.TestTrue(FString::Printf(TEXT("%s S%d: world gap %.2f cm < %.1f cm"),
							*Spec.Skill.ToString(), StateIdx, Sample.GapCm, PrAStandingGapLimitCm),
							Sample.GapCm < PrAStandingGapLimitCm);
					}
				}
				if (++StateIdx < 3)
				{
					Phase = 0;
					return false;
				}
				// Evaluate S0/S1/S2 spread for this skill.
				if (Grips.Num() == 3)
				{
					const double GripSpread = MaxPairwiseDist(Grips);
					const double BasSpread = MaxPairwiseDist(BasMinusGrips);
					Test.TestTrue(FString::Printf(TEXT("%s: [RF] Grip spread across S0/S1/S2 is %.2f cm <= %.1f cm"),
						*Spec.Skill.ToString(), GripSpread, PrABaseSpreadLimitCm), GripSpread <= PrABaseSpreadLimitCm);
					Test.TestTrue(FString::Printf(TEXT("%s: [RF] Bas-Grip spread across S0/S1/S2 is %.2f cm <= %.1f cm"),
						*Spec.Skill.ToString(), BasSpread, PrABaseSpreadLimitCm), BasSpread <= PrABaseSpreadLimitCm);
				}
				Grips.Reset();
				BasMinusGrips.Reset();
				StateIdx = 0;
				if (++SkillIdx < Skills.Num())
				{
					Phase = 0;
					return false;
				}
				return true;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		struct FSkillSpec { FName Skill; float AngleDeg; };

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPracticeMode> ModeRef;
		FPrAFrozenHurlers Frozen;
		TArray<FSkillSpec> Skills;
		TArray<FVector> Grips;
		TArray<FVector> BasMinusGrips;
		const double Deadline;
		bool bClockFrozen = false;
		bool bPrevClockFrozen = false;
		uint64 ResetFrame = 0;
		double At = 0.0;
		int32 ShotsBefore = 0;
		int32 SkillIdx = 0;
		int32 StateIdx = 0;
		int32 Phase = 0;
	};

	// ---- Test 4 (A2): StandingOverlayRows ----
	class FCheckStandingOverlayRows final : public IAutomationLatentCommand
	{
	public:
		FCheckStandingOverlayRows(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest), Controller(&InController), Deadline(FPlatformTime::Seconds() + 300.0)
		{
			struct FOverlay { const TCHAR* Skill; float AngleDeg; };
			static const FOverlay Overlays[] = {
				{TEXT("Skill_Strike_PowerRight"), 45.f}, {TEXT("Skill_Strike_PowerLeft"), -55.f},
				{TEXT("Skill_Strike_RunRight"), 45.f}, {TEXT("Skill_Strike_RunLeft"), -55.f},
				{TEXT("Skill_Strike_GroundRight"), 45.f}, {TEXT("Skill_Strike_GroundLeft"), -55.f},
				{TEXT("Skill_Strike_SidelineCut"), 45.f}, {TEXT("Skill_Strike_AerialPullRight"), 45.f},
				{TEXT("Skill_Strike_AerialPullLeft"), -55.f}, {TEXT("Skill_Strike_OffBalance"), 0.f},
			};
			for (const FOverlay& Overlay : Overlays)
			{
				for (const bool bPressured : {false, true})
				{
					for (const float Power : {0.35f, 1.0f})
					{
						Cases.Add({FName(Overlay.Skill), Overlay.AngleDeg, Power, bPressured});
					}
				}
			}
		}

		~FCheckStandingOverlayRows() override
		{
			Frozen.Thaw();
			if (AHurlingPracticeMode* M = ModeRef.Get())
			{
				M->SetMatchClockFrozenForTest(bPrevClockFrozen);
			}
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				if (auto* Captain = Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					Captain->SetStrikeOverlayOverrideForTest(NAME_None);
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
				Test.AddError(FString::Printf(TEXT("StandingOverlayRows timed out at case %d of %d."), CaseIdx, Cases.Num()));
				return true;
			}
			if (!bClockFrozen)
			{
				ModeRef = Mode;
				bPrevClockFrozen = Mode->IsMatchClockFrozenForTest();
				Mode->SetMatchClockFrozenForTest(true);
				bClockFrozen = true;
			}
			UHurlMetaHumanRigComponent* Rig = Captain->GetMetaHumanRig();
			if (!Rig || !Rig->IsActive() || !Rig->GetMetaHumanBody())
			{
				Test.AddWarning(TEXT("MetaHuman rig not active; skipping StandingOverlayRows."));
				return true;
			}
			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const FCase& Case = Cases[CaseIdx];
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);

			switch (Phase)
			{
			case 0:
			{
				if (Mode->IsPlayStopped())
				{
					Mode->TakePendingMatchRestartForTest(*PC);
					return false;
				}
				ClearPrAArea(*Mode, Captain);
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
				const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, PrAZ);
				Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
				Captain->ResetForNewMatch();
				ResetFrame = GFrameCounter;
				Ball.GiveTo(*Captain);
				Captain->SetStrikeOverlayOverrideForTest(Case.Skill);
				At = Now;
				Phase = 1;
				break;
			}
			case 1:
			{
				if (GFrameCounter - ResetFrame < 2 || Now - At < PrAWaitSec)
				{
					return false;
				}
				if (Case.bPressured && Opponent.IsValid())
				{
					const FVector Beside = Captain->GetActorLocation() - Captain->GetActorRightVector() * PrAPressureCm;
					Opponent->ResetAt(FTransform((Captain->GetActorLocation() - Beside).Rotation(), Beside));
				}
				else if (Opponent.IsValid())
				{
					Opponent->ResetAt(FTransform(FVector(4000.0, 3000.0, PrAZ)));
				}
				Test.TestFalse(FString::Printf(TEXT("%s: play is live at strike"), *Case.Label()), Mode->IsPlayStopped());
				const FVector Aim = Captain->GetActorForwardVector().RotateAngleAxis(Case.AngleDeg, FVector::UpVector);
				ShotsBefore = Ball.GetLastShot().Number;
				Test.TestTrue(FString::Printf(TEXT("%s: strike accepted"), *Case.Label()),
					Captain->TryAIShot(Aim, Case.Power, false));
				At = Now;
				Phase = 2;
				break;
			}
			case 2:
			{
				const bool bLaunched = Ball.GetLauncher() == Captain && Ball.GetLastShot().Number > ShotsBefore;
				if (!bLaunched && Now - At < PrAReleaseBudgetSec)
				{
					return false;
				}
				if (Test.TestTrue(FString::Printf(TEXT("%s: strike launches"), *Case.Label()), bLaunched))
				{
					Test.TestFalse(FString::Printf(TEXT("%s: play is live at release"), *Case.Label()), Mode->IsPlayStopped());
					Test.TestEqual(FString::Printf(TEXT("%s: overlay active through release"), *Case.Label()),
						Captain->GetActiveSkillId(), Case.Skill);
					const double Gap = FVector::Dist(Ball.GetShotOrigin(), Captain->GetHurleyBasWorld());
					Test.TestTrue(FString::Printf(TEXT("%s: world gap %.2f cm < %.1f cm"),
						*Case.Label(), Gap, PrAStandingGapLimitCm), Gap < PrAStandingGapLimitCm);
				}
				if (++CaseIdx == Cases.Num())
				{
					return true;
				}
				Phase = 0;
				break;
			}
			default:
				return true;
			}
			return false;
		}

	private:
		struct FCase
		{
			FName Skill;
			float AngleDeg;
			float Power;
			bool bPressured;

			FString Label() const
			{
				return FString::Printf(TEXT("%s stand %s power %.2f"),
					*Skill.ToString(), bPressured ? TEXT("pressured") : TEXT("unpressured"), Power);
			}
		};

		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPracticeMode> ModeRef;
		TWeakObjectPtr<AHurlingPlayer> Opponent;
		FPrAFrozenHurlers Frozen;
		TArray<FCase> Cases;
		const double Deadline;
		bool bClockFrozen = false;
		bool bPrevClockFrozen = false;
		uint64 ResetFrame = 0;
		double At = 0.0;
		int32 ShotsBefore = 0;
		int32 CaseIdx = 0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindPrA_MatchClockFreeze, "HurlingGame.RF.NeonBlind.PrA.MatchClockFreeze",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindPrA_MatchClockFreeze::RunTest(const FString&)
{
	if (auto* PC = HurlNeonBlindPrA::PreparePrAMatchWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindPrA::FCheckMatchClockFreeze(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindPrA_OverlayCaseIsolation, "HurlingGame.RF.NeonBlind.PrA.OverlayCaseIsolation",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindPrA_OverlayCaseIsolation::RunTest(const FString&)
{
	if (auto* PC = HurlNeonBlindPrA::PreparePrAMatchWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindPrA::FCheckOverlayCaseIsolation(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindPrA_StandingOverlayBaseInvariance,
	"HurlingGame.RF.NeonBlind.PrA.StandingOverlayBaseInvariance",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindPrA_StandingOverlayBaseInvariance::RunTest(const FString&)
{
	if (auto* PC = HurlNeonBlindPrA::PreparePrAMatchWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindPrA::FCheckStandingOverlayBaseInvariance(*this, *PC));
		return true;
	}
	return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindPrA_StandingOverlayRows,
	"HurlingGame.RF.NeonBlind.PrA.StandingOverlayRows",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindPrA_StandingOverlayRows::RunTest(const FString&)
{
	if (auto* PC = HurlNeonBlindPrA::PreparePrAMatchWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindPrA::FCheckStandingOverlayRows(*this, *PC));
		return true;
	}
	return false;
}

#endif
