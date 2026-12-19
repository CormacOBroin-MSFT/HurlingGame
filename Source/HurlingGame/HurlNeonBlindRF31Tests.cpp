#if WITH_DEV_AUTOMATION_TESTS

// =============================================================================
// Blind tests for RF3 PR 1: UHurlPlayerPart scaffolding + UHurlAppearanceComponent
// Written strictly from rf3-spec.md (v2) §2.1, §3.2–3.4, §11.0–11.2.
// =============================================================================

#include "Camera/CameraComponent.h"
#include "Components/ActorComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Hash/CityHash.h"
#include "HurlAnimDriverComponent.h"
#include "HurlAppearanceComponent.h"
#include "HurlBallCarryComponent.h"
#include "HurlFieldingComponent.h"
#include "HurlLocomotionComponent.h"
#include "HurlPlayerPart.h"
#include "HurlStrikeComponent.h"
#include "HurlStrikeIntentComponent.h"
#include "HurlTackleComponent.h"
#include "HurlingGameState.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"

namespace HurlNeonBlindRF3_1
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

	// Coordinator records B0 golden counts & 20-checkpoint digests once on B0 before RF3-1 c1.
	// Set to true only when recording B0 goldens; never re-baseline once recorded.
	constexpr bool bRecordB0Goldens = false;

	// Placeholder B0 component counts (non-part, static mesh, skeletal mesh, camera) — populated by coordinator on B0.
	constexpr int32 B0NonPartComponentCount = -1;
	constexpr int32 B0StaticMeshCount = -1;
	constexpr int32 B0SkeletalMeshCount = -1;
	constexpr int32 B0CameraCount = -1;

	constexpr int32 DigestCheckpointCount = 20;
	constexpr int32 DigestStrideFrames = 30;
	constexpr int32 DigestTotalFrames = DigestCheckpointCount * DigestStrideFrames;

	// Placeholder B0 64-bit digests — populated by coordinator on B0 before RF3-1 c1.
	constexpr uint64 B0MatchDigests[DigestCheckpointCount] = {0};
	constexpr uint64 B0BeAProDigests[DigestCheckpointCount] = {0};

	template <typename T>
	void AppendRaw(TArray<uint8>& Buf, const T& Value)
	{
		const int32 Offset = Buf.AddUninitialized(sizeof(T));
		FMemory::Memcpy(Buf.GetData() + Offset, &Value, sizeof(T));
	}

	uint64 ComputeFrameDigest(AHurlingPracticeMode& Mode)
	{
		TArray<uint8> Bytes;
		Bytes.Reserve(4096);

		const uint32 Seed = static_cast<uint32>(Mode.GetMatchAIRng().GetCurrentSeed());
		AppendRaw(Bytes, Seed);

		for (const bool bHome : {true, false})
		{
			for (const AHurlingPlayer* Hurler : Mode.GetMatchTeam(bHome))
			{
				if (!IsValid(Hurler))
				{
					continue;
				}
				const FVector Loc = Hurler->GetActorLocation();
				const FVector Vel = Hurler->GetVelocity();
				const double Yaw = Hurler->GetActorRotation().Yaw;
				const uint8 bHasBall = Hurler->HasSliotar() ? 1 : 0;
				const uint8 SwingClip = static_cast<uint8>(Hurler->GetSwingClip());
				const uint8 bSoloing = Hurler->IsSoloing() ? 1 : 0;
				const uint8 bCharging = Hurler->IsChargingShot() ? 1 : 0;
				const float Stamina = Hurler->GetStamina();
				const FString SkillStr = Hurler->GetActiveSkillId().ToString();
				const uint8 BallState = static_cast<uint8>(Hurler->GetTackleBallState());

				AppendRaw(Bytes, Loc);
				AppendRaw(Bytes, Vel);
				AppendRaw(Bytes, Yaw);
				AppendRaw(Bytes, bHasBall);
				AppendRaw(Bytes, SwingClip);
				AppendRaw(Bytes, bSoloing);
				AppendRaw(Bytes, bCharging);
				AppendRaw(Bytes, Stamina);
				const int32 Len = SkillStr.Len();
				AppendRaw(Bytes, Len);
				if (Len > 0)
				{
					const int32 Offset = Bytes.AddUninitialized(Len * sizeof(TCHAR));
					FMemory::Memcpy(Bytes.GetData() + Offset, *SkillStr, Len * sizeof(TCHAR));
				}
				AppendRaw(Bytes, BallState);
			}
		}

		if (const AHurlingSliotar* Ball = Mode.GetSliotar())
		{
			const FVector BallLoc = Ball->GetActorLocation();
			const int32 ShotNum = Ball->GetLastShot().Number;
			AppendRaw(Bytes, BallLoc);
			AppendRaw(Bytes, ShotNum);
		}

		return CityHash64(reinterpret_cast<const char*>(Bytes.GetData()), Bytes.Num());
	}

	void CollectParts(const AHurlingPlayer& Player, UHurlPlayerPart* OutParts[8])
	{
		OutParts[0] = Player.GetAppearance();
		OutParts[1] = Player.GetLocomotion();
		OutParts[2] = Player.GetAnimDriver();
		OutParts[3] = Player.GetTackle();
		OutParts[4] = Player.GetFielding();
		OutParts[5] = Player.GetBallCarry();
		OutParts[6] = Player.GetStrike();
		OutParts[7] = Player.GetStrikeIntent();
	}

	class FFrameDigestCmd final : public IAutomationLatentCommand
	{
	public:
		FFrameDigestCmd(FAutomationTestBase& InTest, const FWorldHandles& InH, bool bInBeAPro)
			: Test(InTest)
			, Mode(InH.Mode)
			, PC(InH.Controller)
			, GS(InH.GameState)
			, bBeAPro(bInBeAPro)
			, Guard(MakeUnique<FRestoreGuard>(*InH.Mode, *InH.Controller, *InH.GameState))
			, ParallelGuard(MakeUnique<FParallelAnimGuard>())
		{
		}

		bool Update() override
		{
			AHurlingPracticeMode* M = Mode.Get();
			AHurlingPracticeController* Controller = PC.Get();
			AHurlingGameState* GameState = GS.Get();
			if (!M || !Controller || !GameState)
			{
				Test.AddError(TEXT("World handles became invalid during FrameDigest."));
				return true;
			}

			if (!bStarted)
			{
				bStarted = true;
				if (bBeAPro)
				{
					M->SetBeAPro(*Controller, true, 11);
				}
				else
				{
					M->SetBeAPro(*Controller, false, 11);
				}
				M->SeedMatchAIRng(4242);
				if (!Test.TestTrue(TEXT("StartSimMatch(30, {0,0}, 4242)"), M->StartSimMatch(30.f, FVector2D::ZeroVector, 4242)))
				{
					return true;
				}
				return false;
			}

			++Frame;
			if (Frame % DigestStrideFrames == 0)
			{
				const int32 CpIdx = (Frame / DigestStrideFrames) - 1;
				int32 CheckedHurlers = 0;
				for (const bool bHome : {true, false})
				{
					for (AHurlingPlayer* P : M->GetMatchTeam(bHome))
					{
						if (IsValid(P))
						{
							// Guarantees red on RF3-1 c1 where GetAppearance() returns nullptr.
							Test.TestNotNull(TEXT("FrameDigest checkpoint GetAppearance() non-null"), P->GetAppearance());
							++CheckedHurlers;
							break;
						}
					}
				}
				Test.TestTrue(TEXT("FrameDigest checkpoint found match hurlers"), CheckedHurlers > 0);
				const uint64 Digest = ComputeFrameDigest(*M);
				Test.TestNotEqual(TEXT("FrameDigest is non-zero"), Digest, static_cast<uint64>(0));
				Recorded[CpIdx] = Digest;

				const uint64* Golden = bBeAPro ? B0BeAProDigests : B0MatchDigests;
				if (!bRecordB0Goldens && Golden[CpIdx] != 0)
				{
					Test.TestEqual(
						*FString::Printf(TEXT("%s FrameDigest checkpoint %d (frame %d)"),
							bBeAPro ? TEXT("BeAPro") : TEXT("Match"), CpIdx, Frame),
						Digest, Golden[CpIdx]);
				}
				else if (bRecordB0Goldens)
				{
					UE_LOG(LogTemp, Display, TEXT("[RF3-B0-DIGEST] %s[%02d] = 0x%016llXULL"),
						bBeAPro ? TEXT("BeAPro") : TEXT("Match"), CpIdx, Digest);
				}
			}

			if (Frame >= DigestTotalFrames)
			{
				if (!bBeAPro)
				{
					// §11.8 non-vacuous RNG coverage: verify at least one match attempt occurred in the window.
					const int32 TotalAttempts = GameState->GetScore(true).Attempts + GameState->GetScore(false).Attempts;
					if (TotalAttempts <= 0)
					{
						Test.AddInfo(TEXT("FrameDigest.Match recorded 0 score attempts in 600 frames; coordinator may extend B0 window per §11.8."));
					}
				}
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeMode> Mode;
		TWeakObjectPtr<AHurlingPracticeController> PC;
		TWeakObjectPtr<AHurlingGameState> GS;
		bool bBeAPro = false;
		bool bStarted = false;
		int32 Frame = 0;
		uint64 Recorded[DigestCheckpointCount] = {0};
		TUniquePtr<FRestoreGuard> Guard;
		TUniquePtr<FParallelAnimGuard> ParallelGuard;
	};
}

// -----------------------------------------------------------------------------
// RF3-1 Test 1: Ownership, lifetime, no-tick, tick graph, component counts (§11.1)
// -----------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_1_Ownership,
	"HurlingGame.RF.NeonBlind.RF3.PR1.Ownership",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_1_Ownership::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_1;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	FRestoreGuard Guard(*H.Mode, *H.Controller, *H.GameState);

	const FName ExpectedNames[8] = {
		FName(TEXT("HurlAppearance")),
		FName(TEXT("HurlLocomotion")),
		FName(TEXT("HurlAnimDriver")),
		FName(TEXT("HurlTackle")),
		FName(TEXT("HurlFielding")),
		FName(TEXT("HurlBallCarry")),
		FName(TEXT("HurlStrike")),
		FName(TEXT("HurlStrikeIntent"))
	};

	TArray<AHurlingPlayer*> AllHurlers;
	AllHurlers.Add(H.Captain);
	for (const bool bHome : {true, false})
	{
		for (AHurlingPlayer* P : H.Mode->GetMatchTeam(bHome))
		{
			if (IsValid(P))
			{
				AllHurlers.AddUnique(P);
			}
		}
	}

	TSet<const UHurlPlayerPart*> SeenParts;
	for (AHurlingPlayer* Player : AllHurlers)
	{
		UHurlPlayerPart* Parts[8] = {};
		CollectParts(*Player, Parts);

		for (int32 i = 0; i < 8; ++i)
		{
			UHurlPlayerPart* Part = Parts[i];
			if (!TestNotNull(*FString::Printf(TEXT("Hurler part[%d] non-null"), i), Part))
			{
				return false;
			}
			TestTrue(TEXT("Part IsA<UHurlPlayerPart>"), Part->IsA<UHurlPlayerPart>());
			TestEqual(TEXT("Part GetOuter == Player"), Part->GetOuter(), static_cast<UObject*>(Player));
			TestEqual(TEXT("Part GetOwner == Player"), Part->GetOwner(), static_cast<AActor*>(Player));
			TestTrue(TEXT("Part IsRegistered"), Part->IsRegistered());
			TestFalse(TEXT("Part bCanEverTick == false"), Part->PrimaryComponentTick.bCanEverTick);
			TestFalse(TEXT("Part tick function not registered"), Part->PrimaryComponentTick.IsTickFunctionRegistered());
			TestFalse(TEXT("Part component tick disabled"), Part->IsComponentTickEnabled());
			TestEqual(TEXT("Part FName matches spec"), Part->GetFName(), ExpectedNames[i]);
			TestFalse(TEXT("Part pointer is unique across all hurlers"), SeenParts.Contains(Part));
			SeenParts.Add(Part);
		}

		// Tick graph unchanged (§11.1).
		bool bHasModePrereq = false;
		for (const FTickPrerequisite& Prereq : Player->PrimaryActorTick.GetPrerequisites())
		{
			if (Prereq.PrerequisiteObject.Get() == H.Mode)
			{
				bHasModePrereq = true;
			}
			TestFalse(TEXT("Pawn tick has no UHurlPlayerPart prerequisite"),
				Prereq.PrerequisiteObject.IsValid() && Prereq.PrerequisiteObject->IsA<UHurlPlayerPart>());
		}
		TestTrue(TEXT("Pawn tick still depends on PracticeMode"), bHasModePrereq);

		bool bMeshDependsOnPawn = false;
		for (const FTickPrerequisite& Prereq : Player->GetMesh()->PrimaryComponentTick.GetPrerequisites())
		{
			if (Prereq.PrerequisiteObject.Get() == Player)
			{
				bMeshDependsOnPawn = true;
			}
		}
		TestTrue(TEXT("Mesh tick still depends on Pawn"), bMeshDependsOnPawn);

		TArray<UActorComponent*> AllComps;
		Player->GetComponents<UActorComponent>(AllComps);
		for (const UActorComponent* Comp : AllComps)
		{
			for (const FTickPrerequisite& Prereq : Comp->PrimaryComponentTick.GetPrerequisites())
			{
				TestFalse(TEXT("No component depends on a UHurlPlayerPart"),
					Prereq.PrerequisiteObject.IsValid() && Prereq.PrerequisiteObject->IsA<UHurlPlayerPart>());
			}
		}
	}

	// Same instances survive ResetAt, ResetForNewMatch, and full SetDrill cycle (§11.1).
	UHurlPlayerPart* BeforeParts[8] = {};
	CollectParts(*H.Captain, BeforeParts);

	const FTransform SavedTx = H.Captain->GetActorTransform();
	H.Captain->ResetAt(SavedTx);
	H.Captain->ResetForNewMatch();

	UHurlPlayerPart* AfterResetParts[8] = {};
	CollectParts(*H.Captain, AfterResetParts);
	for (int32 i = 0; i < 8; ++i)
	{
		TestEqual(TEXT("Part survives ResetAt + ResetForNewMatch"), AfterResetParts[i], BeforeParts[i]);
	}

	const EPracticeDrill Cycle[] = {
		EPracticeDrill::Setup,
		EPracticeDrill::FirstTouch,
		EPracticeDrill::Contact,
		EPracticeDrill::Solo,
		EPracticeDrill::Match,
		EPracticeDrill::Setup
	};
	for (const EPracticeDrill Drill : Cycle)
	{
		H.Mode->SetDrill(*H.Controller, Drill);
		if (AHurlingPlayer* Cap = Cast<AHurlingPlayer>(H.Controller->GetPawn()); Cap == H.Captain)
		{
			UHurlPlayerPart* CycleParts[8] = {};
			CollectParts(*Cap, CycleParts);
			for (int32 i = 0; i < 8; ++i)
			{
				TestEqual(TEXT("Part survives SetDrill cycle"), CycleParts[i], BeforeParts[i]);
			}
		}
	}

	// Component sets unchanged on Captain (§11.1).
	TArray<UActorComponent*> CapComps;
	H.Captain->GetComponents<UActorComponent>(CapComps);
	int32 PartCount = 0;
	for (const UActorComponent* C : CapComps)
	{
		if (C && C->IsA<UHurlPlayerPart>())
		{
			++PartCount;
		}
	}
	TestEqual(TEXT("Captain has exactly 8 UHurlPlayerPart components"), PartCount, 8);

	const int32 NonPartCount = CapComps.Num() - PartCount;
	TArray<UStaticMeshComponent*> StaticMeshes;
	TArray<USkeletalMeshComponent*> SkelMeshes;
	TArray<UCameraComponent*> Cameras;
	H.Captain->GetComponents<UStaticMeshComponent>(StaticMeshes);
	H.Captain->GetComponents<USkeletalMeshComponent>(SkelMeshes);
	H.Captain->GetComponents<UCameraComponent>(Cameras);

	if (!bRecordB0Goldens && B0NonPartComponentCount >= 0)
	{
		TestEqual(TEXT("Non-part component count equals B0"), NonPartCount, B0NonPartComponentCount);
		TestEqual(TEXT("StaticMeshComponent count equals B0"), StaticMeshes.Num(), B0StaticMeshCount);
		TestEqual(TEXT("SkeletalMeshComponent count equals B0"), SkelMeshes.Num(), B0SkeletalMeshCount);
		TestEqual(TEXT("CameraComponent count equals B0"), Cameras.Num(), B0CameraCount);
	}
	else if (bRecordB0Goldens)
	{
		UE_LOG(LogTemp, Display, TEXT("[RF3-B0-COMPS] NonPart=%d Static=%d Skel=%d Cam=%d"),
			NonPartCount, StaticMeshes.Num(), SkelMeshes.Num(), Cameras.Num());
	}

	return true;
}

// -----------------------------------------------------------------------------
// RF3-1 Test 2: UHurlAppearanceComponent colours, archetype, wear, SetMatchClub (§11.2)
// -----------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_1_Appearance,
	"HurlingGame.RF.NeonBlind.RF3.PR1.Appearance",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_1_Appearance::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_1;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	FRestoreGuard Guard(*H.Mode, *H.Controller, *H.GameState);

	UHurlAppearanceComponent* CapApp = H.Captain->GetAppearance();
	if (!TestNotNull(TEXT("Captain GetAppearance() non-null"), CapApp))
	{
		return false;
	}

	const FColor SkinTones[] = {
		FColor(196, 138, 114), FColor(214, 158, 132), FColor(168, 116, 88),
		FColor(202, 144, 116), FColor(146, 98, 74),   FColor(222, 170, 148)
	};
	const FColor HairTones[] = {
		FColor(26, 20, 17),   FColor(52, 36, 26),  FColor(84, 58, 36),
		FColor(124, 92, 54),  FColor(148, 72, 34), FColor(42, 32, 27)
	};

	auto ExpectedHelmet = [](int32 Shirt, bool bHome, bool bKeeper, int32 Club) -> FColor
	{
		if (bKeeper)
		{
			return bHome ? FColor(235, 236, 232) : FColor(232, 178, 28);
		}
		const FColor Accent = (Club != INDEX_NONE)
			? HurlingMatch::Clubs[Club].Trim
			: (bHome ? FColor(242, 170, 39) : FColor(236, 220, 184));
		const FColor Palette[] = {
			FColor(235, 236, 232), FColor(232, 178, 28), FColor(172, 28, 32), FColor(24, 66, 150),
			FColor(24, 102, 52),   FColor(26, 30, 36),   FColor(235, 236, 232), Accent
		};
		const int32 S = Shirt * 7 + (bHome ? 3 : 11) + FMath::Max(Club, 0) * 5;
		return Palette[(S * 5 + Shirt) % UE_ARRAY_COUNT(Palette)];
	};

	// Colours & archetype across all match hurlers (§11.2).
	for (const bool bHome : {true, false})
	{
		for (AHurlingPlayer* P : H.Mode->GetMatchTeam(bHome))
		{
			if (!IsValid(P))
			{
				continue;
			}
			UHurlAppearanceComponent* App = P->GetAppearance();
			if (!TestNotNull(TEXT("Match hurler GetAppearance() non-null"), App))
			{
				return false;
			}

			const int32 Shirt = P->GetShirtNumber();
			const int32 Club = P->GetMatchClub();
			const bool bKeeper = P->IsKeeper();
			const int32 ExpectedArch = (bKeeper || Shirt == 8 || Shirt == 9)
				? 5
				: (Shirt * 7 + (bHome ? 1 : 4) + FMath::Max(Club, 0) * 3) % 5;

			TestEqual(TEXT("Appearance GetRawArchetypeIndex golden"), App->GetRawArchetypeIndex(), ExpectedArch);
			TestEqual(TEXT("Appearance GetArchetypeIndex == GetRawArchetypeIndex"), App->GetArchetypeIndex(), ExpectedArch);
			TestEqual(TEXT("Pawn GetArchetypeIndex == Appearance"), P->GetArchetypeIndex(), App->GetArchetypeIndex());
			TestEqual(TEXT("GetArchetypeMesh differential"), P->GetArchetypeMesh(), App->GetArchetypeMesh());

			if (P->IsUsingMetaHumanRig())
			{
				const int32 S = Shirt * 7 + (bHome ? 3 : 11) + FMath::Max(Club, 0) * 5;
				const FColor ExpSkin = SkinTones[S % 6];
				const FColor ExpHair = HairTones[(S * 3 + 1) % 6];
				const FColor ExpHelmet = ExpectedHelmet(Shirt, bHome, bKeeper, Club);

				TestEqual(TEXT("SkinColor golden"), App->GetSkinColor(), ExpSkin);
				TestEqual(TEXT("HairColor golden"), App->GetHairColor(), ExpHair);
				TestEqual(TEXT("HelmetColor golden"), App->GetHelmetColor(), ExpHelmet);
				TestEqual(TEXT("SkinColor differential"), P->GetSkinColor(), App->GetSkinColor());
				TestEqual(TEXT("HairColor differential"), P->GetHairColor(), App->GetHairColor());
				TestEqual(TEXT("HelmetColor differential"), P->GetHelmetColor(), App->GetHelmetColor());
			}
			else
			{
				AddInfo(TEXT("Skipping MetaHuman colour formula check because IsUsingMetaHumanRig() is false."));
			}
		}
	}

	// Kit wear golden (§11.2).
	H.Captain->ResetKitWear();
	TestEqual(TEXT("ResetKitWear Mud == 0"), CapApp->GetMudAmount(), 0.f);
	TestEqual(TEXT("ResetKitWear Grass == 0"), CapApp->GetGrassStainAmount(), 0.f);
	TestEqual(TEXT("ResetKitWear Sweat == 0"), CapApp->GetSweatAmount(), 0.f);
	TestEqual(TEXT("ResetKitWear AppliedSweat == 0"), CapApp->GetAppliedSweatAmount(), 0.f);

	H.Captain->AddKitWear(0.35f, 0.25f, 0.30f);
	const float ExpMud = FMath::Clamp(0.f + 0.35f * 0.20f, 0.f, 0.30f);
	const float ExpGrass = FMath::Clamp(0.f + 0.25f * 0.20f, 0.f, 0.30f);
	const float ExpSweat = FMath::Clamp(0.f + 0.30f * 0.50f, 0.f, 0.65f);
	TestEqual(TEXT("AddKitWear Mud golden"), CapApp->GetMudAmount(), ExpMud);
	TestEqual(TEXT("AddKitWear Grass golden"), CapApp->GetGrassStainAmount(), ExpGrass);
	TestEqual(TEXT("AddKitWear Sweat golden"), CapApp->GetSweatAmount(), ExpSweat);
	TestEqual(TEXT("AddKitWear AppliedSweat == Sweat"), CapApp->GetAppliedSweatAmount(), ExpSweat);

	H.Captain->ResetKitWear();
	TestEqual(TEXT("Second ResetKitWear Mud == 0"), CapApp->GetMudAmount(), 0.f);
	TestEqual(TEXT("Second ResetKitWear Grass == 0"), CapApp->GetGrassStainAmount(), 0.f);
	TestEqual(TEXT("Second ResetKitWear Sweat == 0"), CapApp->GetSweatAmount(), 0.f);
	TestEqual(TEXT("Second ResetKitWear AppliedSweat == 0"), CapApp->GetAppliedSweatAmount(), 0.f);

	// SetMatchClub updates helmet colour per formula (§11.2).
	const int32 OrigClub = H.Captain->GetMatchClub();
	const int32 AltClub = (OrigClub == 0) ? 1 : 0;
	H.Captain->SetMatchClub(AltClub);
	if (H.Captain->IsUsingMetaHumanRig())
	{
		const FColor ExpAltHelmet = ExpectedHelmet(H.Captain->GetShirtNumber(), H.Captain->IsHome(), H.Captain->IsKeeper(), AltClub);
		TestEqual(TEXT("SetMatchClub updates Appearance HelmetColor"), CapApp->GetHelmetColor(), ExpAltHelmet);
		TestEqual(TEXT("SetMatchClub updates Pawn HelmetColor"), H.Captain->GetHelmetColor(), ExpAltHelmet);
	}
	H.Captain->SetMatchClub(OrigClub);

	return true;
}

// -----------------------------------------------------------------------------
// RF3-1 Test 3: FrameDigest.Match (§11.1)
// -----------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_1_FrameDigestMatch,
	"HurlingGame.RF.NeonBlind.RF3.PR1.FrameDigest.Match",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_1_FrameDigestMatch::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_1;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FFrameDigestCmd(*this, H, /*bBeAPro=*/false));
	return true;
}

// -----------------------------------------------------------------------------
// RF3-1 Test 4: FrameDigest.BeAPro (§11.1)
// -----------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlindRF3_1_FrameDigestBeAPro,
	"HurlingGame.RF.NeonBlind.RF3.PR1.FrameDigest.BeAPro",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindRF3_1_FrameDigestBeAPro::RunTest(const FString& Parameters)
{
	using namespace HurlNeonBlindRF3_1;
	FWorldHandles H;
	if (!AcquireWorld(*this, H))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FFrameDigestCmd(*this, H, /*bBeAPro=*/true));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
