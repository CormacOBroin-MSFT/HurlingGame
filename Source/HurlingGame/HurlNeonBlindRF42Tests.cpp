#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF4 PR 2: UHurlAIAgentComponent (ownership, state, intents)
// Written strictly from rf4-spec.md (v3) §2.1, §3.1–3.2, §6, §10.0, §10.2.
// =============================================================================

#include "Components/ActorComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HurlAIAgentComponent.h"
#include "HurlAITuning.h"
#include "HurlAnimDriverComponent.h"
#include "HurlLocomotionComponent.h"
#include "HurlPlayerPart.h"
#include "HurlStrikeIntentComponent.h"
#include "HurlTackleComponent.h"
#include "HurlTackleTuning.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF4_2
{
	struct FWorldHandles
	{
		UWorld* World = nullptr;
		AHurlingPracticeMode* Mode = nullptr;
		AHurlingPracticeController* Controller = nullptr;
		AHurlingGameState* GameState = nullptr;
		AHurlingSliotar* Sliotar = nullptr;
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
				if (Mode && PC && GS && Mode->GetSliotar())
				{
					Out.World = Candidate;
					Out.Mode = Mode;
					Out.Controller = PC;
					Out.GameState = GS;
					Out.Sliotar = Mode->GetSliotar();
					return true;
				}
			}
		}
		Test.AddError(TEXT("Run this RF4 test in the game's standalone client (TestPitch?QuickMatch)."));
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

	class FParallelAnimGuard final
	{
	public:
		FParallelAnimGuard()
		{
			const TCHAR* Names[] = {
				TEXT("a.ParallelAnimEvaluation"),
				TEXT("a.ParallelAnimUpdate"),
				TEXT("a.ParallelAnimInterpolation")
			};
			for (int32 i = 0; i < 3; ++i)
			{
				CVars[i] = IConsoleManager::Get().FindConsoleVariable(Names[i]);
				if (CVars[i])
				{
					Saved[i] = CVars[i]->GetInt();
					CVars[i]->Set(0);
				}
			}
		}

		~FParallelAnimGuard()
		{
			for (int32 i = 0; i < 3; ++i)
			{
				if (CVars[i])
				{
					CVars[i]->Set(Saved[i]);
				}
			}
		}

	private:
		IConsoleVariable* CVars[3] = {nullptr, nullptr, nullptr};
		int32 Saved[3] = {0, 0, 0};
	};

	void CheckAgentOwnershipOnPlayer(FAutomationTestBase& Test, AHurlingPlayer& Player, const TCHAR* Label)
	{
		UHurlAIAgentComponent* Agent = Player.GetAIAgent();
		if (!Test.TestNotNull(FString::Printf(TEXT("%s GetAIAgent"), Label), Agent))
		{
			return;
		}
		Test.TestTrue(FString::Printf(TEXT("%s IsA<UHurlPlayerPart>"), Label), Agent->IsA<UHurlPlayerPart>());
		Test.TestEqual(FString::Printf(TEXT("%s Outer == Player"), Label), Agent->GetOuter(), static_cast<UObject*>(&Player));
		Test.TestEqual(FString::Printf(TEXT("%s Owner == Player"), Label), Agent->GetOwner(), static_cast<AActor*>(&Player));
		Test.TestTrue(FString::Printf(TEXT("%s IsRegistered"), Label), Agent->IsRegistered());
		Test.TestEqual(FString::Printf(TEXT("%s FName == HurlAIAgent"), Label), Agent->GetFName(), FName(TEXT("HurlAIAgent")));
		Test.TestFalse(FString::Printf(TEXT("%s bCanEverTick"), Label), Agent->PrimaryComponentTick.bCanEverTick);
		Test.TestFalse(FString::Printf(TEXT("%s bStartWithTickEnabled"), Label), Agent->PrimaryComponentTick.bStartWithTickEnabled);
		Test.TestFalse(FString::Printf(TEXT("%s IsComponentTickEnabled"), Label), Agent->IsComponentTickEnabled());
		Test.TestFalse(FString::Printf(TEXT("%s IsTickFunctionRegistered"), Label), Agent->PrimaryComponentTick.IsTickFunctionRegistered());

		for (const FTickPrerequisite& Prereq : Player.PrimaryActorTick.GetPrerequisites())
		{
			Test.TestNotEqual(FString::Printf(TEXT("%s no prereq on agent"), Label),
				Prereq.PrerequisiteObject.Get(), static_cast<UObject*>(Agent));
		}

		TArray<UHurlPlayerPart*> Parts;
		Player.GetComponents<UHurlPlayerPart>(Parts);
		Test.TestEqual(FString::Printf(TEXT("%s exactly 9 UHurlPlayerPart components"), Label), Parts.Num(), 9);
		const FName ExpectedNames[9] = {
			FName(TEXT("HurlAppearance")),
			FName(TEXT("HurlLocomotion")),
			FName(TEXT("HurlAnimDriver")),
			FName(TEXT("HurlTackle")),
			FName(TEXT("HurlFielding")),
			FName(TEXT("HurlBallCarry")),
			FName(TEXT("HurlStrike")),
			FName(TEXT("HurlStrikeIntent")),
			FName(TEXT("HurlAIAgent"))
		};
		for (const FName& Name : ExpectedNames)
		{
			bool bFound = false;
			for (const UHurlPlayerPart* P : Parts)
			{
				if (P && P->GetFName() == Name)
				{
					bFound = true;
					break;
				}
			}
			Test.TestTrue(FString::Printf(TEXT("%s has part %s"), Label, *Name.ToString()), bFound);
		}
	}

	class FAgentStateCmd final : public IAutomationLatentCommand
	{
	public:
		FAgentStateCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Sliotar(InH.Sliotar)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
			, ParallelGuard(MakeUnique<FParallelAnimGuard>())
			, Deadline(FPlatformTime::Seconds() + 45.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			AHurlingGameState* GameState = GS.Get();
			AHurlingSliotar* Ball = Sliotar.Get();
			if (!M || !Controller || !GameState || !Ball || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("RF4-2 AgentState timed out or lost world actors."));
				return true;
			}

			switch (Phase)
			{
			case 0:
			{
				M->StopSimMatch();
				if (M->IsBeAPro())
				{
					M->SetBeAPro(*Controller, false, 11);
				}
				M->SetDrill(*Controller, EPracticeDrill::Match);
				M->TakePendingMatchRestartForTest(*Controller);

				AHurlingPlayer* Player = M->GetMatchTeam(false)[7].Get();
				UHurlAIAgentComponent* Agent = Player ? Player->GetAIAgent() : nullptr;
				if (!Test.TestNotNull(TEXT("AI Player"), Player) || !Test.TestNotNull(TEXT("AI Agent"), Agent))
				{
					return true;
				}

				// 1. Address equality.
				Test.TestEqual(TEXT("Const reception state address equality"),
					&Player->GetAIReceptionState(), &Agent->GetAIReceptionState());
				Test.TestEqual(TEXT("Mutable reception state address equality"),
					&Player->GetMutableAIReceptionState(), &Agent->GetMutableAIReceptionState());

				// 2. Reception state machine.
				UHurlAITuning* Tuning = NewObject<UHurlAITuning>();
				const FHurlAIDifficultyPreset& Preset = Tuning->GetPreset(HurlingMatch::EDifficulty::Club);
				const double Now = 50.0;
				Player->BeginAIReception(EHurlReceptionKind::CleanCatch, Now, true, true, 110.f, Preset, *Tuning);
				const float ExpectedCtrl = Tuning->ComputeControlTimeSec(Preset, EHurlReceptionKind::CleanCatch, true);
				const float ExpectedDec = Tuning->ComputeDecisionTimeSec(Preset, Player->GetAIAwareness());
				Test.TestEqual(TEXT("ControlRemainingSec"), Agent->GetAIReceptionState().ControlRemainingSec, ExpectedCtrl);
				Test.TestEqual(TEXT("DecisionRemainingSec"), Agent->GetAIReceptionState().DecisionRemainingSec, ExpectedDec);
				Test.TestEqual(TEXT("ActionCooldownSec == 0"), Agent->GetAIReceptionState().ActionCooldownSec, 0.f);
				Test.TestTrue(TEXT("bArrivedInAir"), Agent->GetAIReceptionState().bArrivedInAir);
				Test.TestEqual(TEXT("ArrivalHeightCm == 110"), Agent->GetAIReceptionState().ArrivalHeightCm, 110.f);

				float RefCtrl = ExpectedCtrl;
				float RefDec = ExpectedDec;
				float RefTime = 0.f;
				const float Dt = 1.f / 60.f;
				for (int32 Step = 0; Step < 90; ++Step)
				{
					Player->TickAIReception(Dt);
					RefTime += Dt;
					float Rem = Dt;
					if (RefCtrl > 0.f)
					{
						const float Used = FMath::Min(RefCtrl, Rem);
						RefCtrl -= Used;
						Rem -= Used;
					}
					if (Rem > 0.f && RefDec > 0.f)
					{
						RefDec = FMath::Max(0.f, RefDec - Rem);
					}
					const bool bRefReady = (RefCtrl <= 0.f && RefDec <= 0.f);
					Test.TestEqual(TEXT("TickAIReception ControlRemainingSec"), Agent->GetAIReceptionState().ControlRemainingSec, RefCtrl);
					Test.TestEqual(TEXT("TickAIReception DecisionRemainingSec"), Agent->GetAIReceptionState().DecisionRemainingSec, RefDec);
					Test.TestEqual(TEXT("TickAIReception TimeOnBallSec"), Agent->GetAITimeOnBall(), RefTime);
					Test.TestEqual(TEXT("Pawn IsAIReadyToAct == Ref"), Player->IsAIReadyToAct(), bRefReady);
					Test.TestEqual(TEXT("Agent IsAIReadyToAct == Pawn"), Agent->IsAIReadyToAct(), Player->IsAIReadyToAct());
				}

				Player->BeginAIReception(EHurlReceptionKind::SetPiece, Now, false, false, 0.f, Preset, *Tuning);
				Test.TestEqual(TEXT("SetPiece DecisionRemainingSec == 0"), Agent->GetAIReceptionState().DecisionRemainingSec, 0.f);

				// 3. Scan state machine.
				Player->ResetAt(FTransform(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Player->SeedInitialScanCooldown(-1.f);
				Test.TestEqual(TEXT("Negative cooldown clamped to 0"), Agent->GetScanCooldownSec(), 0.f);

				const int32 SideBefore = Agent->GetNextScanSide();
				const int32 Seed = 7771;
				FRandomStream Rng(Seed);
				FRandomStream ReplicaRng(Seed);
				const auto& Squad = M->GetMatchTeam(false);
				Player->TickAIScan(Dt, 100.0, Squad, Preset, *Tuning, Rng);
				const float ExpectedCooldown = ReplicaRng.FRandRange(Preset.ScanIntervalMinSec, Preset.ScanIntervalMaxSec);

				Test.TestEqual(TEXT("NextScanSide negated"), Agent->GetNextScanSide(), -SideBefore);
				Test.TestEqual(TEXT("ScanHeadTurnRemainingSec"), Agent->GetScanHeadTurnRemainingSec(), Tuning->ScanHeadTurnDurationSec);
				Test.TestEqual(TEXT("ScanCooldownSec == single RNG draw"), Agent->GetScanCooldownSec(), ExpectedCooldown);
				Test.TestEqual(TEXT("RNG seed matches replica"), Rng.GetCurrentSeed(), ReplicaRng.GetCurrentSeed());

				const FVector Fwd = Player->GetActorForwardVector().GetSafeNormal2D();
				const FVector LookDir = Fwd.RotateAngleAxis(static_cast<double>(Tuning->ScanHeadTurnAngleDeg * SideBefore), FVector::UpVector);
				const FVector ExpectedLook = Player->GetActorLocation() + LookDir * static_cast<double>(Tuning->ScanLookDistanceCm)
					+ FVector(0.0, 0.0, Tuning->ScanLookHeightCm);
				Test.TestTrue(TEXT("ScanLookWorldTarget matches formula"), Agent->GetScanLookWorldTarget().Equals(ExpectedLook, 1e-4));
				Test.TestFalse(TEXT("Never scans self"), Player->HasRecentlyScanned(Player, 100.0, Tuning->ScanMemorySec));

				const double CosSweep = FMath::Cos(FMath::DegreesToRadians(Tuning->ScanSweepHalfAngleDeg));
				const double MaxRangeSq = FMath::Square(static_cast<double>(Tuning->ScanMaxRangeCm));
				for (const AHurlingPlayer* Mate : Squad)
				{
					if (!IsValid(Mate) || Mate == Player)
					{
						continue;
					}
					const FVector Delta = Mate->GetActorLocation() - Player->GetActorLocation();
					const bool bExpected = Delta.SizeSquared2D() <= MaxRangeSq
						&& FVector::DotProduct(LookDir, Delta.GetSafeNormal2D()) >= CosSweep;
					Test.TestEqual(TEXT("Scanned set matches sweep cone"),
						Player->HasRecentlyScanned(Mate, 100.0, Tuning->ScanMemorySec), bExpected);
				}

				Player->RecordScannedTeammate(Player, 100.0);
				Test.TestFalse(TEXT("RecordScannedTeammate(Self) ignored"), Player->HasRecentlyScanned(Player, 100.0, Tuning->ScanMemorySec));

				// Memory expiry after ScanMemorySec.
				Player->TickAIScan(Dt, 100.0 + static_cast<double>(Tuning->ScanMemorySec) + 0.5, Squad, Preset, *Tuning, Rng);
				Test.TestEqual(TEXT("Scan memory expired"), Agent->GetScannedTeammates().Num(), 0);

				// 4. HearCall.
				AHurlingPlayer* Caller = M->GetMatchTeam(false)[8].Get();
				const float PrevTurn = Agent->GetScanHeadTurnRemainingSec();
				Player->HearCall(*Caller, 110.0, 0.45f, 165.f);
				Test.TestTrue(TEXT("HearCall HasRecentlyScanned on pawn"), Player->HasRecentlyScanned(Caller, 110.0, Tuning->ScanMemorySec));
				Test.TestTrue(TEXT("HearCall HasRecentlyScanned on agent"), Agent->HasRecentlyScanned(Caller, 110.0, Tuning->ScanMemorySec));
				Test.TestTrue(TEXT("HearCall look target"),
					Agent->GetScanLookWorldTarget().Equals(Caller->GetActorLocation() + FVector(0.0, 0.0, 165.0), 1e-4));
				Test.TestEqual(TEXT("HearCall head turn"), Agent->GetScanHeadTurnRemainingSec(), FMath::Max(PrevTurn, 0.45f));

				// 5. ResetAt golden.
				Player->ResetAt(FTransform(FRotator::ZeroRotator, FVector(100.0, 200.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Test.TestEqual(TEXT("ResetAt Kind == None"), Agent->GetAIReceptionState().Kind, EHurlReceptionKind::None);
				Test.TestEqual(TEXT("ResetAt ScannedTeammates empty"), Agent->GetScannedTeammates().Num(), 0);
				Test.TestEqual(TEXT("ResetAt ScanCooldownSec == 0"), Agent->GetScanCooldownSec(), 0.f);
				Test.TestEqual(TEXT("ResetAt ScanHeadTurnRemainingSec == 0"), Agent->GetScanHeadTurnRemainingSec(), 0.f);
				Test.TestTrue(TEXT("ResetAt ScanLookWorldTarget == Zero"), Agent->GetScanLookWorldTarget().IsZero());
				Test.TestEqual(TEXT("ResetAt NextScanSide"), Agent->GetNextScanSide(), (Player->GetShirtNumber() % 2 == 0) ? 1 : -1);
				Test.TestEqual(TEXT("ResetAt AITackleCooldown == 0"), Agent->GetAITackleCooldown(), 0.f);
				Test.TestEqual(TEXT("ResetAt AIPlannedTackle == None"), Agent->GetAIPlannedTackle(), EHurlTackleKind::None);
				Test.TestEqual(TEXT("ResetAt AIPlannedTackleIn == 0"), Agent->GetAIPlannedTackleIn(), 0.f);
				Test.TestEqual(TEXT("ResetAt AIEngagedSec == 0"), Agent->GetAIEngagedSec(), 0.f);

				// 6. Anim hub: trigger head turn on Player and verify look blend > 0 next frame.
				Player->HearCall(*Caller, 120.0, 0.6f, 150.f);
				Test.TestTrue(TEXT("IsScanningHeadTurnActive pawn == agent"),
					Player->IsScanningHeadTurnActive() && Agent->IsScanningHeadTurnActive());
				AnimCheckPlayer = Player;
				Phase = 1;
				return false;
			}
			case 1:
			{
				if (AHurlingPlayer* P = AnimCheckPlayer.Get())
				{
					Test.TestTrue(TEXT("AnimDriver LookBlend > 0 during active scan head turn"),
						P->GetAnimDriver() && P->GetAnimDriver()->GetLookBlend() > 0.f);
				}

				// 7. AI tackle + cooldown (S5: Contact drill, put carrier on a solo so OnHurley can trigger a flick,
				// then direct calls without world ticks, then move >= 30m and step 5 frames).
				M->SetDrill(*Controller, EPracticeDrill::Contact);
				AHurlingPlayer* Captain = Cast<AHurlingPlayer>(Controller->GetPawn());
				const auto& Defs = M->GetDefenders();
				if (!Test.TestNotNull(TEXT("Contact Captain"), Captain) || !Test.TestTrue(TEXT("Contact Defenders non-empty"), Defs.Num() > 0))
				{
					return true;
				}
				AHurlingPlayer* Def = Defs[0].Get();
				const FTransform CapSpot(FRotator::ZeroRotator, FVector(0.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0));
				Captain->ResetAt(CapSpot);
				Ball->GiveTo(*Captain);
				Def->ResetAt(FTransform(FRotator(0.0, 180.0, 0.0), FVector(3500.0, 0.0, HurlingPractice::CapsuleHalfHeight + 2.0)));
				Captain->TrySolo();
				TackleCaptain = Captain;
				TackleDef = Def;
				SoloWaitFrames = 60;
				Phase = 2;
				return false;
			}
			case 2:
			{
				AHurlingPlayer* Captain = TackleCaptain.Get();
				AHurlingPlayer* Def = TackleDef.Get();
				if (!Captain || !Def)
				{
					Test.AddError(TEXT("Contact Captain or Defender lost while waiting for OnHurley."));
					return true;
				}
				if (Captain->GetTackleBallState() != EHurlTackleBallState::OnHurley)
				{
					if (--SoloWaitFrames <= 0)
					{
						Test.AddError(TEXT("Captain did not reach OnHurley solo state within 60 frames."));
						return true;
					}
					return false;
				}

				const FVector CapLoc = Captain->GetActorLocation();
				const FTransform DefSpot(FRotator(0.0, 180.0, 0.0), CapLoc + FVector(110.0, 0.0, 0.0));
				Def->ResetAt(DefSpot);

				const FHurlAIDifficultyPreset& Preset = UHurlAITuning::GetDefault().GetPreset(HurlingMatch::EDifficulty::Club);
				const float Dt = 1.f / 60.f;
				const int32 TackleSeed = 9901;

				// Pass A: through pawn forwarder.
				FRandomStream RngA(TackleSeed);
				TArray<bool> SeqA;
				bool bFiredA = false;
				for (int32 i = 0; i < 300; ++i)
				{
					const bool bHit = Def->TickAITackle(*Captain, Dt, Preset, RngA);
					SeqA.Add(bHit);
					if (bHit)
					{
						bFiredA = true;
						break;
					}
				}
				Test.TestTrue(TEXT("Pawn TickAITackle fires within 300 calls"), bFiredA);
				Test.TestEqual(TEXT("Agent AITackleCooldown == Preset.TackleCooldownSec"),
					Def->GetAIAgent()->GetAITackleCooldown(), Preset.TackleCooldownSec);
				Test.TestEqual(TEXT("Agent AIEngagedSec == 0 after tackle"), Def->GetAIAgent()->GetAIEngagedSec(), 0.f);

				// Pass B: differential through agent directly from identical reset + seed.
				Def->ResetAt(DefSpot);
				FRandomStream RngB(TackleSeed);
				TArray<bool> SeqB;
				for (int32 i = 0; i < 300; ++i)
				{
					const bool bHit = Def->GetAIAgent()->TickAITackle(*Captain, Dt, Preset, RngB);
					SeqB.Add(bHit);
					if (bHit)
					{
						break;
					}
				}
				Test.TestEqual(TEXT("Differential return sequence length"), SeqB.Num(), SeqA.Num());
				for (int32 i = 0; i < FMath::Min(SeqA.Num(), SeqB.Num()); ++i)
				{
					Test.TestEqual(TEXT("Differential return element"), SeqB[i], SeqA[i]);
				}
				Test.TestEqual(TEXT("Differential final RNG seed"), RngB.GetCurrentSeed(), RngA.GetCurrentSeed());

				// ResetAITackle zeroes JockeyHeldSec on AI, not on human.
				Def->GetTackle()->SetJockeyInput(true);
				Def->ResetAITackle();
				Test.TestEqual(TEXT("ResetAITackle zeroes JockeyHeldSec on AI"), Def->GetTackle()->GetJockeyHeldSec(), 0.f);

				// Move Def >= 30 m away without calling ResetAt (which would zero AITackleCooldown) and step 5 frames.
				DecayTarget = Def;
				DecayExpected = Def->GetAIAgent()->GetAITackleCooldown();
				Def->SetActorLocation(CapLoc + FVector(3500.0, 0.0, 0.0));
				DecayFramesLeft = 5;
				Phase = 3;
				return false;
			}
			case 3:
			{
				const float Dt = 1.f / 60.f;
				DecayExpected = FMath::Max(0.f, DecayExpected - Dt);
				if (--DecayFramesLeft <= 0)
				{
					if (AHurlingPlayer* Def = DecayTarget.Get())
					{
						Test.TestTrue(TEXT("Pawn Tick step-6 decays agent AITackleCooldown"),
							FMath::IsNearlyEqual(Def->GetAIAgent()->GetAITackleCooldown(), DecayExpected, 1e-4f));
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
		TWeakObjectPtr<AHurlingSliotar> Sliotar;
		TUniquePtr<FRestoreGuard> Guard;
		TUniquePtr<FParallelAnimGuard> ParallelGuard;
		TWeakObjectPtr<AHurlingPlayer> AnimCheckPlayer;
		TWeakObjectPtr<AHurlingPlayer> TackleCaptain;
		TWeakObjectPtr<AHurlingPlayer> TackleDef;
		TWeakObjectPtr<AHurlingPlayer> DecayTarget;
		double Deadline = 0.0;
		int32 Phase = 0;
		int32 SoloWaitFrames = 0;
		int32 DecayFramesLeft = 0;
		float DecayExpected = 0.f;
	};

	class FAgentIntentsCmd final : public IAutomationLatentCommand
	{
	public:
		FAgentIntentsCmd(FAutomationTestBase& InTest, const FWorldHandles& InH)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, Sliotar(InH.Sliotar)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
			, ParallelGuard(MakeUnique<FParallelAnimGuard>())
			, Deadline(FPlatformTime::Seconds() + 45.0)
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			AHurlingGameState* GameState = GS.Get();
			AHurlingSliotar* Ball = Sliotar.Get();
			if (!M || !Controller || !GameState || !Ball || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("RF4-2 AgentIntents timed out or lost world actors."));
				return true;
			}

			switch (Phase)
			{
			case 0:
			{
				M->StopSimMatch();
				if (M->IsBeAPro())
				{
					M->SetBeAPro(*Controller, false, 11);
				}
				M->SetDrill(*Controller, EPracticeDrill::Match);
				M->TakePendingMatchRestartForTest(*Controller);

				AHurlingPlayer* B = M->GetMatchTeam(false)[5].Get();
				AHurlingPlayer* Mate = M->GetMatchTeam(false)[6].Get();
				if (!Test.TestNotNull(TEXT("B"), B) || !Test.TestNotNull(TEXT("Mate"), Mate)
					|| !Test.TestNotNull(TEXT("B Agent"), B->GetAIAgent()))
				{
					return true;
				}

				const FVector PosB(0.0, 500.0, HurlingPractice::CapsuleHalfHeight + 2.0);
				const FVector DestB = PosB + FVector(1200.0, 0.0, 0.0);
				Mate->ResetAt(FTransform(FRotator::ZeroRotator, PosB + FVector(800.0, 0.0, 0.0)));

				// Compare pawn GuideTo vs agent GuideTo on the same hurler (same archetype/TopSpeedScale) from identical reset state.
				const float Dt = 1.f / 60.f;
				constexpr int32 Steps = 5;
				B->ResetAt(FTransform(FRotator::ZeroRotator, PosB));
				for (int32 i = 0; i < Steps; ++i)
				{
					B->GuideTo(DestB, 0.9f, false, Dt, true);
				}
				const float PawnSprintRamp = B->GetLocomotion()->GetSprintRamp();
				const float PawnStamina = B->GetStamina();
				const FVector PawnDesiredVel = B->GetLocomotion()->GetDesiredMoveVelocity();

				B->ResetAt(FTransform(FRotator::ZeroRotator, PosB));
				const uint32 CountBefore = B->GetAIAgent()->GetMovementIntentCount();
				for (int32 i = 0; i < Steps; ++i)
				{
					B->GetAIAgent()->GuideTo(DestB, 0.9f, false, Dt, true);
				}

				Test.TestEqual(TEXT("Twin SprintRamp identical"),
					B->GetLocomotion()->GetSprintRamp(), PawnSprintRamp);
				Test.TestEqual(TEXT("Twin Stamina identical"), B->GetStamina(), PawnStamina);
				Test.TestTrue(TEXT("Twin DesiredMoveVelocity identical"),
					B->GetLocomotion()->GetDesiredMoveVelocity().Equals(PawnDesiredVel, 1e-4));
				Test.TestEqual(TEXT("MovementIntentCount +5"), B->GetAIAgent()->GetMovementIntentCount(), CountBefore + Steps);
				const FHurlAIIntentRecord& MovRec = B->GetAIAgent()->GetLastMovementIntent();
				Test.TestEqual(TEXT("LastMovementIntent Kind == GuideTo"), MovRec.Kind, EHurlAIIntent::GuideTo);
				Test.TestTrue(TEXT("LastMovementIntent Target"), MovRec.Target.Equals(DestB, 1e-4));
				Test.TestEqual(TEXT("LastMovementIntent Pace"), MovRec.Pace, 0.9f);
				Test.TestTrue(TEXT("LastMovementIntent bSprint"), MovRec.bSprint);
				Test.TestEqual(TEXT("LastMovementIntent Frame"), MovRec.Frame, GFrameCounter);

				// TryAIPassTo(Mate) vs TryAIPassTo(*Self).
				Ball->GiveTo(*B);
				const uint32 ActBefore = B->GetAIAgent()->GetActionIntentCount();
				const bool bPassOk = B->GetAIAgent()->TryAIPassTo(*Mate);
				Test.TestTrue(TEXT("TryAIPassTo(Mate) accepted"), bPassOk);
				Test.TestEqual(TEXT("QueuedSwing == Pass"), B->GetStrikeIntent()->GetQueuedSwing(), EHurlSwing::Pass);
				Test.TestEqual(TEXT("QueuedPassTarget == Mate"), B->GetStrikeIntent()->GetQueuedPassTarget().Get(), Mate);
				Test.TestEqual(TEXT("ActionIntentCount +1"), B->GetAIAgent()->GetActionIntentCount(), ActBefore + 1);
				Test.TestEqual(TEXT("LastActionIntent Receiver == Mate"), B->GetAIAgent()->GetLastActionIntent().Receiver.Get(), static_cast<const AHurlingPlayer*>(Mate));
				Test.TestTrue(TEXT("LastActionIntent bAccepted"), B->GetAIAgent()->GetLastActionIntent().bAccepted);

				const bool bSelfOk = B->GetAIAgent()->TryAIPassTo(*B);
				Test.TestFalse(TEXT("TryAIPassTo(*Self) rejected"), bSelfOk);
				Test.TestFalse(TEXT("LastActionIntent bAccepted == false"), B->GetAIAgent()->GetLastActionIntent().bAccepted);

				// Human pawn counters never change across 60 live frames.
				HumanPawn = Cast<AHurlingPlayer>(Controller->GetPawn());
				if (!Test.TestNotNull(TEXT("HumanPawn"), HumanPawn.Get()) || !Test.TestNotNull(TEXT("Human Agent"), HumanPawn->GetAIAgent()))
				{
					return true;
				}
				HumanMovStart = HumanPawn->GetAIAgent()->GetMovementIntentCount();
				HumanActStart = HumanPawn->GetAIAgent()->GetActionIntentCount();
				LiveFramesLeft = 60;
				Phase = 1;
				return false;
			}
			case 1:
			{
				if (M->GetMatchRestart() == HurlingMatch::ERestart::None && M->GetReadySetPiece() == HurlingMatch::ERestart::None)
				{
					--LiveFramesLeft;
				}
				if (LiveFramesLeft <= 0)
				{
					if (AHurlingPlayer* H = HumanPawn.Get())
					{
						Test.TestEqual(TEXT("Human movement intent count unchanged"), H->GetAIAgent()->GetMovementIntentCount(), HumanMovStart);
						Test.TestEqual(TEXT("Human action intent count unchanged"), H->GetAIAgent()->GetActionIntentCount(), HumanActStart);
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
		TWeakObjectPtr<AHurlingSliotar> Sliotar;
		TUniquePtr<FRestoreGuard> Guard;
		TUniquePtr<FParallelAnimGuard> ParallelGuard;
		TWeakObjectPtr<AHurlingPlayer> HumanPawn;
		double Deadline = 0.0;
		int32 Phase = 0;
		int32 LiveFramesLeft = 0;
		uint32 HumanMovStart = 0;
		uint32 HumanActStart = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR2AgentOwnershipTest,
	"HurlingGame.RF.NeonBlind.RF4.PR2.AgentOwnership",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR2AgentOwnershipTest::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF4_2::FWorldHandles H;
	if (!HurlNeonBlindRF4_2::AcquireWorld(*this, H))
	{
		return false;
	}
	HurlNeonBlindRF4_2::FRestoreGuard Guard(*H.Mode, *H.Controller, *H.GameState);
	H.Mode->StopSimMatch();
	if (H.Mode->IsBeAPro())
	{
		H.Mode->SetBeAPro(*H.Controller, false, 11);
	}
	H.Mode->SetDrill(*H.Controller, EPracticeDrill::Match);

	AHurlingPlayer* Captain = Cast<AHurlingPlayer>(H.Controller->GetPawn());
	if (!TestNotNull(TEXT("Captain"), Captain))
	{
		return false;
	}
	HurlNeonBlindRF4_2::CheckAgentOwnershipOnPlayer(*this, *Captain, TEXT("Captain"));
	UHurlAIAgentComponent* OrigCaptainAgent = Captain->GetAIAgent();

	for (const bool bHome : {true, false})
	{
		const auto& Team = H.Mode->GetMatchTeam(bHome);
		for (int32 i = 0; i < Team.Num(); ++i)
		{
			if (AHurlingPlayer* P = Team[i].Get())
			{
				HurlNeonBlindRF4_2::CheckAgentOwnershipOnPlayer(*this, *P,
					*FString::Printf(TEXT("Match_%s_%d"), bHome ? TEXT("H") : TEXT("A"), i));
			}
		}
	}

	// Same instance across ResetAt, ResetForNewMatch, LB switch, and full SetDrill cycle.
	Captain->ResetAt(Captain->GetActorTransform());
	TestEqual(TEXT("Same agent after ResetAt"), Captain->GetAIAgent(), OrigCaptainAgent);
	Captain->ResetForNewMatch();
	TestEqual(TEXT("Same agent after ResetForNewMatch"), Captain->GetAIAgent(), OrigCaptainAgent);

	AHurlingPlayer* Other = H.Mode->GetMatchTeam(true)[5].Get();
	if (Other && Other != Captain)
	{
		UHurlAIAgentComponent* OrigOtherAgent = Other->GetAIAgent();
		H.Controller->SelectHurler(*Other, false);
		TestEqual(TEXT("Same captain agent after LB switch"), Captain->GetAIAgent(), OrigCaptainAgent);
		TestEqual(TEXT("Same other agent after LB switch"), Other->GetAIAgent(), OrigOtherAgent);
		H.Controller->SelectHurler(*Captain, false);
	}

	const EPracticeDrill Cycle[] = {
		EPracticeDrill::Setup,
		EPracticeDrill::FirstTouch,
		EPracticeDrill::Contact,
		EPracticeDrill::Solo,
		EPracticeDrill::Match
	};
	for (const EPracticeDrill Drill : Cycle)
	{
		H.Mode->SetDrill(*H.Controller, Drill);
		if (AHurlingPlayer* CurrentCap = Cast<AHurlingPlayer>(H.Controller->GetPawn()))
		{
			TestNotNull(TEXT("Agent survives SetDrill"), CurrentCap->GetAIAgent());
		}
	}
	TestEqual(TEXT("Captain keeps same agent instance across SetDrill cycle"), Captain->GetAIAgent(), OrigCaptainAgent);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR2AgentStateTest,
	"HurlingGame.RF.NeonBlind.RF4.PR2.AgentState",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR2AgentStateTest::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF4_2::FWorldHandles H;
	if (!HurlNeonBlindRF4_2::AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF4_2::FAgentStateCmd(*this, H));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FNeonBlindRF4PR2AgentIntentsTest,
	"HurlingGame.RF.NeonBlind.RF4.PR2.AgentIntents",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FNeonBlindRF4PR2AgentIntentsTest::RunTest(const FString& Parameters)
{
	HurlNeonBlindRF4_2::FWorldHandles H;
	if (!HurlNeonBlindRF4_2::AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindRF4_2::FAgentIntentsCmd(*this, H));
	return true;
}

#endif
