#if WITH_DEV_AUTOMATION_TESTS

// fix-visual-qa-1: the cases the blind tests leave open: the referee's cloth sheen, the Pro Angled lens by the goal frame
// (and its minimum height), the keeper's post-release hold and catch blend, the Pro Angled hold across a possession change
// at 30/60/144 fps, and the HUD layout with long, localised and unbreakable text on small and short viewports.

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlCameraMetrics.h"
#include "HurlCameraTuning.h"
#include "HurlPlayerCameraManager.h"
#include "HurlStrikeTuning.h"
#include "HurlingHUD.h"
#include "HurlerAnim.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSidelineCast.h"
#include "HurlingSliotar.h"
#include "MatchCameraDirector.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "SliotarStateComponent.h"

namespace HurlVisualQA1
{
	using namespace HurlingPractice;

	UWorld* FindGameWorld()
	{
		for (const FWorldContext& Context : GEngine ? GEngine->GetWorldContexts() : TIndirectArray<FWorldContext>())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld() && World->HasBegunPlay())
			{
				return World;
			}
		}
		return nullptr;
	}

	/** Closest distance between segments P1-Q1 and P2-Q2. */
	double SegmentDistance(const FVector& P1, const FVector& Q1, const FVector& P2, const FVector& Q2)
	{
		FVector A, B;
		FMath::SegmentDistToSegmentSafe(P1, Q1, P2, Q2, A, B);
		return FVector::Dist(A, B);
	}

	/** Why a lens at Lens looking at Target is inside, or sees through, either goal frame (empty = clear). */
	FString GoalFrameViolation(const FVector& Lens, const FVector& Target)
	{
		constexpr double SightClearCm = PostHalfThickness + 5.0;
		constexpr double NetDepthCm = 200.0;
		for (const double End : {-1.0, 1.0})
		{
			const double X = End * GoalLine;
			const double BarZ = CrossbarHeight + CrossbarThickness * 0.5;
			const struct { const TCHAR* Name; FVector A, B; } Parts[] = {
				{TEXT("left upright"), FVector(X, -PostOffset, 0.0), FVector(X, -PostOffset, PostHeight)},
				{TEXT("right upright"), FVector(X, PostOffset, 0.0), FVector(X, PostOffset, PostHeight)},
				{TEXT("crossbar"), FVector(X, -PostOffset, BarZ), FVector(X, PostOffset, BarZ)},
			};
			for (const auto& Part : Parts)
			{
				const double Dist = SegmentDistance(Lens, Target, Part.A, Part.B);
				if (Dist <= SightClearCm)
				{
					return FString::Printf(TEXT("sightline %.1f cm from the %s at X %.0f"), Dist, Part.Name, X);
				}
			}
			const double Along = Lens.X * End;
			if (Along >= GoalLine - PostHalfThickness && Along <= GoalLine + 2.0 * PostHalfThickness + NetDepthCm
				&& FMath::Abs(Lens.Y) <= PostOffset + PostHalfThickness && Lens.Z <= CrossbarHeight + CrossbarThickness)
			{
				return TEXT("lens inside the goal net");
			}
		}
		return FString();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlVQA1RefereeKitSheenTest, "HurlingGame.RF.VQA1.RefereeKitSheen",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlVQA1RefereeKitSheenTest::RunTest(const FString&)
{
	// The cloth masters' fuzz colour is ~0.26 linear grey whatever the base colour, so a black kit left at the masters'
	// default ClothFuzz (0.75) reads grey: the referee's kit keeps its sheen at or below the hurlers' jersey value (0.14).
	UWorld* World = HurlVisualQA1::FindGameWorld();
	AHurlingSidelineCast* CastActor = nullptr;
	for (TActorIterator<AHurlingSidelineCast> It(World); World && It; ++It)
	{
		CastActor = *It;
		break;
	}
	USkeletalMeshComponent* Body = CastActor ? Cast<USkeletalMeshComponent>(CastActor->GetRefereeBody()) : nullptr;
	if (!TestNotNull(TEXT("The referee has a skeletal body"), Body))
	{
		return false;
	}
	int32 Checked = 0;
	const TArray<FName> Slots = Body->GetMaterialSlotNames();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FString Slot = Slots[Index].ToString();
		if (Slot != TEXT("Jersey") && Slot != TEXT("Shorts") && Slot != TEXT("Socks") && !Slot.StartsWith(TEXT("JerseyTrim")))
		{
			continue;
		}
		const UMaterialInterface* Material = Body->GetMaterial(Index);
		float Fuzz = -1.f;
		if (!TestTrue(FString::Printf(TEXT("Referee %s exposes ClothFuzz"), *Slot),
			Material && Material->GetScalarParameterValue(FHashedMaterialParameterInfo(FName(TEXT("ClothFuzz"))), Fuzz)))
		{
			continue;
		}
		AddInfo(FString::Printf(TEXT("[VQA1] Referee %s ClothFuzz %.2f"), *Slot, Fuzz));
		TestTrue(FString::Printf(TEXT("Referee %s cloth sheen %.2f <= 0.14 (a black kit stays black)"), *Slot, Fuzz), Fuzz <= 0.14f);
		++Checked;
	}
	return TestTrue(TEXT("The referee's jersey, shorts, socks and trim were checked"), Checked >= 4);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlVQA1ProAngledGoalFrameClearanceTest, "HurlingGame.RF.VQA1.ProAngledGoalFrameClearance",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlVQA1ProAngledGoalFrameClearanceTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	// The hurler on the ball on and just in front of either end line, across the goal and beyond the posts, at every
	// closeness: the world occlusion sweep used to pull the Pro Angled lens onto the goal net's ball collision, leaving it at
	// the crossbar with an upright or the bar between it and him (the visual-QA render cam_proangled_p0).
	UWorld* World = HurlVisualQA1::FindGameWorld();
	auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
	auto* Mode = World ? World->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
	auto* Director = World ? World->GetSubsystem<UMatchCameraDirector>() : nullptr;
	if (Mode && PC && Mode->GetMatchTeam(true).Num() < 11)
	{
		Mode->SetDrill(*PC, EPracticeDrill::Match);
	}
	AHurlingSliotar* Ball = Mode ? Mode->GetSliotar() : nullptr;
	USliotarStateComponent* State = Ball ? Ball->GetStateComponent() : nullptr;
	AHurlingPlayer* Player = Mode && Mode->GetMatchTeam(true).Num() > 10 ? Mode->GetMatchTeam(true)[10].Get() : nullptr;
	if (!TestTrue(TEXT("World, controller, camera manager, director, sliotar and a home hurler"), CamMgr && Director && State && Player))
	{
		return false;
	}
	const EHurlingCameraView SavedView = PC->GetCameraView();
	const int32 SavedPreset = PC->GetCameraCloseness(EHurlingCameraView::ProAngled);
	PC->SetCameraView(EHurlingCameraView::ProAngled);
	constexpr float Dt = 1.f / 60.f;
	int32 Cases = 0;
	int32 Violations = 0;
	for (int32 Preset = 0; Preset < PC->GetCameraClosenessCount(); ++Preset)
	{
		PC->SetCameraCloseness(EHurlingCameraView::ProAngled, Preset);
		for (const double End : {-1.0, 1.0})
		{
			for (const double In : {40.0, 150.0, 300.0, 600.0, 1000.0, 1500.0})
			{
				for (double Y = -2400.0; Y <= 2400.0; Y += 200.0)
				{
					const FVector At(End * (GoalLine - In), Y, CapsuleHalfHeight + 2.0);
					const FVector BallAt = At + FVector(38.0, 16.0, 12.0);
					Player->SetActorLocation(At, false, nullptr, ETeleportType::TeleportPhysics);
					Player->GetCharacterMovement()->Velocity = FVector::ZeroVector;
					Ball->SetActorLocation(BallAt, false, nullptr, ETeleportType::TeleportPhysics);
					PC->SelectHurler(*Player, false);
					Director->BindToSliotar(Ball);
					State->ResetState();
					State->NotifyPossessionGained(Player, true);
					State->UpdatePostPhysicsState(BallAt, FVector::ZeroVector, Dt);
					Director->ResetDirector(true);
					CamMgr->ResetCameraRig();
					for (int32 Frame = 0; Frame < 90; ++Frame)
					{
						Player->SetActorLocation(At, false, nullptr, ETeleportType::TeleportPhysics);
						State->UpdatePostPhysicsState(BallAt, FVector::ZeroVector, Dt);
						PC->UpdateCameraManager(Dt);
					}
					const FVector Lens = CamMgr->GetCameraCacheView().Location;
					const FString Violation = HurlVisualQA1::GoalFrameViolation(Lens, At);
					if (Lens.Z < static_cast<double>(UHurlCameraTuning::GetDefault().MinCameraHeightCm) - 1.0)
					{
						AddError(FString::Printf(TEXT("Preset %d, hurler at (%.0f, %.0f): lens %.0f cm below the minimum camera height"), Preset, At.X, At.Y, Lens.Z));
					}
					if (!Violation.IsEmpty())
					{
						++Violations;
						AddError(FString::Printf(TEXT("Preset %d, hurler at (%.0f, %.0f): lens (%.0f, %.0f, %.0f) %s"),
							Preset, At.X, At.Y, Lens.X, Lens.Y, Lens.Z, *Violation));
					}
					++Cases;
				}
			}
		}
	}
	AddInfo(FString::Printf(TEXT("[VQA1] Pro Angled goal-frame clearance: %d of %d set-ups blocked"), Violations, Cases));
	State->ResetState();
	PC->SetCameraCloseness(EHurlingCameraView::ProAngled, SavedPreset);
	PC->SetCameraView(SavedView);
	CamMgr->ResetCameraRig();
	return Cases > 0;
}

namespace HurlVisualQA1
{
	/** V6 on real frames: the keeper defends in his stance; a caught ball eases him out of it; after a clearance he stays out
	 *  of it for at least 0.55 s (KeeperStanceResumeSec past the end of the swing), then settles back into it. */
	class FKeeperStanceCommand final : public IAutomationLatentCommand
	{
	public:
		FKeeperStanceCommand(FAutomationTestBase& InTest, UWorld& InWorld, AHurlingPlayer& InKeeper, AHurlingPlayer& InRival, AHurlingSliotar& InBall)
			: Test(InTest), World(&InWorld), Keeper(&InKeeper), Rival(&InRival), Ball(&InBall), Deadline(FPlatformTime::Seconds() + 20.0)
		{
		}

		virtual bool Update() override
		{
			UWorld* W = World.Get();
			AHurlingPlayer* K = Keeper.Get();
			AHurlingPlayer* R = Rival.Get();
			AHurlingSliotar* B = Ball.Get();
			const UHurlerAnimInstance* Anim = K ? Cast<UHurlerAnimInstance>(K->GetMesh()->GetAnimInstance()) : nullptr;
			if (!W || !K || !R || !B || !Anim || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("V6 keeper stance: the world went away or the run timed out"));
				return true;
			}
			const double Now = W->GetTimeSeconds();
			const double Own = K->AttackEnd() >= 0.0 ? -1.0 : 1.0;
			const FVector Spot(Own * (HurlingPractice::GoalLine - 300.0), 0.0, HurlingPractice::CapsuleHalfHeight + 2.0);
			const FHurlerPoseInput& In = Anim->GetInput();
			switch (Stage)
			{
			case 0:
				K->SetActorLocation(Spot, false, nullptr, ETeleportType::TeleportPhysics);
				R->SetActorLocation(FVector(0.0, 1500.0, HurlingPractice::CapsuleHalfHeight + 2.0), false, nullptr, ETeleportType::TeleportPhysics);
				B->GiveTo(*R);
				StageAt = Now;
				Stage = 1;
				return false;
			case 1:
				K->SetActorLocation(Spot, false, nullptr, ETeleportType::TeleportPhysics);
				if (Now - StageAt < 1.0)
				{
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("V6: defending off the ball he is in his goal stance (stance %d, blend %.2f)"),
					In.bKeeperGoalStance ? 1 : 0, In.KeeperStanceAlpha), In.bKeeperGoalStance && In.KeeperStanceAlpha > 0.99f);
				B->GiveTo(*K);
				StageAt = Now;
				Stage = 2;
				return false;
			case 2:
			{
				// The catch: the stance's layers ease out over KeeperStanceBlendSec rather than snapping.
				K->SetActorLocation(Spot, false, nullptr, ETeleportType::TeleportPhysics);
				if (Now <= StageAt)
				{
					return false;
				}
				const float BlendSec = UHurlStrikeTuning::GetDefault().KeeperStanceBlendSec;
				if (!bCheckedCatchFrame)
				{
					bCheckedCatchFrame = true;
					Test.TestTrue(FString::Printf(TEXT("V6: the first frame after the catch leaves the stance but eases its layers (stance %d, blend %.2f in (0, 1))"),
						In.bKeeperGoalStance ? 1 : 0, In.KeeperStanceAlpha), !In.bKeeperGoalStance && In.KeeperStanceAlpha > 0.f && In.KeeperStanceAlpha < 1.f);
				}
				if (Now - StageAt < BlendSec + 0.2)
				{
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("V6: holding the ball he is out of the stance and carries it (blend %.2f, carry %.2f)"),
					In.KeeperStanceAlpha, In.CarryAlpha), In.KeeperStanceAlpha < 0.01f && In.CarryAlpha > 0.5f && In.bKeeper);
				K->ClearToward(FVector(-Own * 2000.0, 0.0, 0.0));
				StageAt = Now;
				Stage = 3;
				return false;
			}
			case 3:
				if (K->HasSliotar())
				{
					if (Now - StageAt > 3.0)
					{
						Test.AddError(TEXT("V6: the keeper never released his clearance"));
						return true;
					}
					return false;
				}
				ReleaseAt = Now;
				Stage = 4;
				return false;
			case 4:
			{
				const double Since = Now - ReleaseAt;
				if (Since <= 0.55)
				{
					MaxStanceBefore055 = FMath::Max(MaxStanceBefore055, In.bKeeperGoalStance ? 1.f : In.KeeperStanceAlpha);
					return false;
				}
				if (!bReported055)
				{
					bReported055 = true;
					Test.TestTrue(FString::Printf(TEXT("V6: for 0.55 s after the release he stays out of his stance (max stance %.2f)"), MaxStanceBefore055),
						MaxStanceBefore055 < 0.01f);
				}
				if (!In.bKeeperGoalStance && Since < 3.0)
				{
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("V6: off the ball again he settles back into his goal stance (after %.2f s)"), Since), In.bKeeperGoalStance);
				Test.AddInfo(FString::Printf(TEXT("[VQA1] Keeper back in his stance %.2f s after the release"), Since));
				return true;
			}
			default:
				return true;
			}
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<UWorld> World;
		TWeakObjectPtr<AHurlingPlayer> Keeper;
		TWeakObjectPtr<AHurlingPlayer> Rival;
		TWeakObjectPtr<AHurlingSliotar> Ball;
		double Deadline = 0.0;
		int32 Stage = 0;
		double StageAt = 0.0;
		double ReleaseAt = 0.0;
		bool bCheckedCatchFrame = false;
		bool bReported055 = false;
		float MaxStanceBefore055 = 0.f;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlVQA1KeeperPuckOutStanceTest, "HurlingGame.RF.VQA1.KeeperPuckOutStance",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlVQA1KeeperPuckOutStanceTest::RunTest(const FString&)
{
	UWorld* World = HurlVisualQA1::FindGameWorld();
	auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
	auto* Mode = World ? World->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	if (Mode && PC && Mode->GetMatchTeam(true).Num() < 11)
	{
		Mode->SetDrill(*PC, EPracticeDrill::Match);
	}
	AHurlingSliotar* Ball = Mode ? Mode->GetSliotar() : nullptr;
	AHurlingPlayer* Keeper = Mode && Mode->GetMatchTeam(false).Num() > 10 ? Mode->GetMatchTeam(false)[0].Get() : nullptr;
	AHurlingPlayer* Rival = Mode && Mode->GetMatchTeam(true).Num() > 10 ? Mode->GetMatchTeam(true)[10].Get() : nullptr;
	if (!TestTrue(TEXT("A match with an AI keeper, a rival and the sliotar"), World && Ball && Keeper && Rival && Keeper->IsKeeper()))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(HurlVisualQA1::FKeeperStanceCommand(*this, *World, *Keeper, *Rival, *Ball));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlVQA1ProAngledHoldFpsTest, "HurlingGame.RF.VQA1.ProAngledHoldFrameRates",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlVQA1ProAngledHoldFpsTest::RunTest(const FString&)
{
	using namespace HurlingPractice;
	// V2: the hold latches on the frame boundary and eases linearly in time, so the Very Close Pro Angled lens takes the same
	// path at 30, 60 and 144 fps through the hurler going off the ball (a loose sliotar 40 m away) and back onto it (he
	// takes possession), with no step.
	UWorld* World = HurlVisualQA1::FindGameWorld();
	auto* PC = World ? World->GetFirstPlayerController<AHurlingPracticeController>() : nullptr;
	auto* Mode = World ? World->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
	auto* CamMgr = PC ? Cast<AHurlPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
	auto* Director = World ? World->GetSubsystem<UMatchCameraDirector>() : nullptr;
	if (Mode && PC && Mode->GetMatchTeam(true).Num() < 11)
	{
		Mode->SetDrill(*PC, EPracticeDrill::Match);
	}
	AHurlingSliotar* Ball = Mode ? Mode->GetSliotar() : nullptr;
	USliotarStateComponent* State = Ball ? Ball->GetStateComponent() : nullptr;
	AHurlingPlayer* Player = Mode && Mode->GetMatchTeam(true).Num() > 10 ? Mode->GetMatchTeam(true)[7].Get() : nullptr;
	if (!TestTrue(TEXT("World, controller, camera manager, director, sliotar and a home hurler"), CamMgr && Director && State && Player))
	{
		return false;
	}
	const EHurlingCameraView SavedView = PC->GetCameraView();
	const int32 SavedPreset = PC->GetCameraCloseness(EHurlingCameraView::ProAngled);
	PC->SetCameraView(EHurlingCameraView::ProAngled);
	PC->SetCameraCloseness(EHurlingCameraView::ProAngled, 0);
	const FVector At(-2000.0, 0.0, CapsuleHalfHeight + 2.0);
	const FVector LooseAt(2000.0, 400.0, BallRadius);
	// The loose sliotar rolls to him from 1.0 s and he takes it at 2.0 s (no teleport, so no camera cut).
	constexpr double RollFrom = 1.0;
	constexpr double OnBallAt = 2.0;
	constexpr double EndAt = 3.5;
	TMap<int32, TArray<FHurlCameraTelemetrySample>> Paths;
	for (const int32 Fps : {30, 60, 144})
	{
		const float Dt = 1.f / static_cast<float>(Fps);
		Player->SetActorLocation(At, false, nullptr, ETeleportType::TeleportPhysics);
		Player->GetCharacterMovement()->Velocity = FVector::ZeroVector;
		Ball->SetActorLocation(LooseAt, false, nullptr, ETeleportType::TeleportPhysics);
		PC->SelectHurler(*Player, false);
		Director->BindToSliotar(Ball);
		State->ResetState();
		// A team-mate played it last (the state component keeps its last toucher across resets).
		State->NotifyLoose(LooseAt, Mode->GetMatchTeam(true)[3].Get());
		State->UpdatePostPhysicsState(LooseAt, FVector::ZeroVector, Dt);
		Director->ResetDirector(true);
		CamMgr->ResetCameraRig();
		TArray<FHurlCameraTelemetrySample>& Path = Paths.Add(Fps);
		bool bTaken = false;
		const int32 Frames = FMath::RoundToInt(EndAt * Fps);
		for (int32 Frame = 0; Frame < Frames; ++Frame)
		{
			const double T = (Frame + 1) * static_cast<double>(Dt);
			if (!bTaken && T >= OnBallAt - 1e-6)
			{
				bTaken = true;
				State->NotifyPossessionGained(Player, false);
			}
			const FVector HeldAt = At + FVector(38.0, 16.0, 12.0);
			const double Roll = FMath::Clamp((T - RollFrom) / (OnBallAt - RollFrom), 0.0, 1.0);
			const FVector BallAt = bTaken ? HeldAt : FMath::Lerp(LooseAt, HeldAt, Roll);
			Player->SetActorLocation(At, false, nullptr, ETeleportType::TeleportPhysics);
			Ball->SetActorLocation(BallAt, false, nullptr, ETeleportType::TeleportPhysics);
			State->UpdatePostPhysicsState(BallAt, FVector::ZeroVector, Dt);
			PC->UpdateCameraManager(Dt);
			FHurlCameraTelemetrySample Sample;
			Sample.TimeSec = T;
			Sample.DeltaSec = Dt;
			Sample.Location = CamMgr->GetCameraCacheView().Location;
			Sample.Rotation = CamMgr->GetCameraCacheView().Rotation;
			Sample.FovDeg = CamMgr->GetCameraCacheView().FOV;
			Sample.bCut = Frame == 0 || CamMgr->DidRigCut();
			Path.Add(Sample);
		}
	}
	for (const TPair<int32, int32>& Pair : {TPair<int32, int32>(30, 60), TPair<int32, int32>(60, 144), TPair<int32, int32>(30, 144)})
	{
		const FHurlPathComparisonResult Diff = HurlCameraMetrics::ComparePaths(Paths[Pair.Key], Paths[Pair.Value]);
		AddInfo(FString::Printf(TEXT("[VQA1] Pro Angled hold %d vs %d fps: max %.2f cm at %.2f s (%d samples)"), Pair.Key, Pair.Value,
			Diff.MaxDiffCm, Diff.MaxDiffAtTimeSec, Diff.ComparedSamples));
		TestTrue(FString::Printf(TEXT("Pro Angled hold path %d vs %d fps max diff %.2f cm < 5 cm"), Pair.Key, Pair.Value, Diff.MaxDiffCm),
			Diff.ComparedSamples > 0 && Diff.MaxDiffCm < 5.0);
	}
	// No step: at 60 fps the lens never jumps more than a fast pan's worth in one frame through either transition.
	double MaxStep = 0.0;
	const TArray<FHurlCameraTelemetrySample>& Path60 = Paths[60];
	// And the hold is on while he is off the ball: just before the sliotar rolls in, Very Close still shows him close
	// (Neon's closeness test measures ~13% held; letting the lens open for the sliotar 40 m away shows him far smaller).
	const int32 HeldIdx = FMath::RoundToInt(RollFrom * 60.0) - 2;
	if (Path60.IsValidIndex(HeldIdx))
	{
		const FHurlCameraTelemetrySample& Held = Path60[HeldIdx];
		const float Aspect = 16.f / 9.f;
		const double HeldFrac = HurlCameraMetrics::ComputePlayerScreenHeightFrac(At - FVector(0.0, 0.0, CapsuleHalfHeight),
			CapsuleHalfHeight * 2.0, Held.Location, Held.Rotation, Held.FovDeg, Aspect);
		AddInfo(FString::Printf(TEXT("[VQA1] Pro Angled Very Close off the ball at %.2f s: hurler %.1f%% of the screen, FOV %.1f"),
			Held.TimeSec, HeldFrac * 100.0, Held.FovDeg));
		TestTrue(FString::Printf(TEXT("Pro Angled Very Close holds its closeness off the ball (hurler %.1f%% >= 10%%)"), HeldFrac * 100.0),
			HeldFrac >= 0.10);
	}
	for (int32 I = 1; I < Path60.Num(); ++I)
	{
		if (!Path60[I].bCut)
		{
			MaxStep = FMath::Max(MaxStep, FVector::Dist(Path60[I].Location, Path60[I - 1].Location));
		}
	}
	TestTrue(FString::Printf(TEXT("Pro Angled hold at 60 fps: largest frame-to-frame lens move %.1f cm < 60 cm"), MaxStep), MaxStep < 60.0);
	State->ResetState();
	PC->SetCameraCloseness(EHurlingCameraView::ProAngled, SavedPreset);
	PC->SetCameraView(SavedView);
	CamMgr->ResetCameraRig();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlVQA1HudStressTest, "HurlingGame.RF.VQA1.HUDLayoutStress",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FHurlVQA1HudStressTest::RunTest(const FString&)
{
	// V1: long, localised and unbreakable text on small, short and wide viewports. Every backdrop and text rect stays in
	// the safe zone and its backdrop, lines never overlap, and the wrap breaks at separators, then words, never mid-word.
	const auto Inside = [](const FBox2D& Outer, const FBox2D& Inner)
	{
		return Outer.bIsValid && Inner.bIsValid && Inner.Min.X >= Outer.Min.X - 0.5 && Inner.Min.Y >= Outer.Min.Y - 0.5
			&& Inner.Max.X <= Outer.Max.X + 0.5 && Inner.Max.Y <= Outer.Max.Y + 0.5;
	};
	const auto Overlap = [](const FBox2D& A, const FBox2D& B)
	{
		return A.Min.X < B.Max.X - 0.5 && A.Max.X > B.Min.X + 0.5 && A.Min.Y < B.Max.Y - 0.5 && A.Max.Y > B.Min.Y + 0.5;
	};
	const FString Unbreakable = FString::ChrN(160, TEXT('W'));
	const TArray<FString> Guide = {
		TEXT("LS Bewegen   •   RT Sprinten   •   RB gedrückt halten: Solo auf dem Bas   •   Steuerkreuz L/R Kamera   •   O/U Nähe"),
		TEXT("A Zuspiel   •   LB + A Heber   •   Y gedrückt halten: Steilpass   •   B Punkt   •   LB + B Tor   •   Ballführung ändern"),
		TEXT("Ohne Ball:  X Tackling / Aufnehmen / Sprungfang   •   B Schulter   •   LT gedrückt halten: Jockey   •   LB gedrückt halten: Abschirmen"),
		Unbreakable,
	};
	const TArray<FString> Rating = {
		TEXT("DEINE BEWERTUNG   10,0     #15 Linker Außenstürmer der vorderen Reihe"),
		TEXT("Ballkontakte 99   •   Zuspiele 99 / 99   •   Treffer 12-99 (99 Schüsse)"),
		TEXT("Gewonnene Zweikämpfe 99 / 99   •   Verursachte Freischläge 99   •   In Position 100 %   •   Angenommene Rufe 99 / 99"),
		Unbreakable,
	};
	for (const FVector2D VP : {FVector2D(640.0, 360.0), FVector2D(800.0, 450.0), FVector2D(1024.0, 768.0), FVector2D(1280.0, 720.0), FVector2D(1600.0, 500.0), FVector2D(3440.0, 1440.0)})
	{
		const FString Tag = FString::Printf(TEXT("%.0fx%.0f"), VP.X, VP.Y);
		const float S = AHurlingHUD::ComputeUIScale(VP);
		const auto Extent = [S](const FString& Text, int32 Pt) { return FVector2D(Text.Len() * Pt * S * 0.62, Pt * S * 1.35); };
		const FBox2D Safe = AHurlingHUD::ComputeSafeZone(VP);
		const FHurlTopRightOverlayLayout Top = AHurlingHUD::ComputeTopRightOverlayLayout(VP, Extent(TEXT("PRO ANGLED  •  VERY CLOSE  •  D-PAD"), 9), true,
			Extent(TEXT("BE A PRO  •  #15 LINKER AUßENSTÜRMER DER VORDEREN REIHE  •  BEWERTUNG 10,0"), 9), true,
			Extent(FString(TEXT("WIEDERHOLUNG  •  TOR  •  SICHT DES SCHÜTZEN  •  VERLÄNGERUNG  •  ")) + Unbreakable, 13), Extent(TEXT("A   WIEDERHOLUNG ÜBERSPRINGEN"), 10));
		const TPair<FBox2D, FBox2D> Pairs[] = {
			{Top.CameraBadgeRect, Top.CameraBadgeTextRect}, {Top.BeAProPillRect, Top.BeAProPillTextRect},
			{Top.ReplayBannerRect, Top.ReplayBannerTextRect}, {Top.SkipPillRect, Top.SkipPillTextRect}};
		for (const TPair<FBox2D, FBox2D>& Pair : Pairs)
		{
			TestTrue(FString::Printf(TEXT("[%s] top bar backdrop inside the safe zone"), *Tag), Inside(Safe, Pair.Key));
			TestTrue(FString::Printf(TEXT("[%s] top bar text inside its backdrop"), *Tag), Inside(Pair.Key, Pair.Value));
		}
		TestFalse(FString::Printf(TEXT("[%s] the replay banner clears the skip pill"), *Tag), Overlap(Top.ReplayBannerRect, Top.SkipPillRect));
		TestTrue(FString::Printf(TEXT("[%s] the banner text scale %.2f is in (0, 1]"), *Tag, Top.ReplayBannerTextScale),
			Top.ReplayBannerTextScale > 0.f && Top.ReplayBannerTextScale <= 1.f);

		// The pause card: wrap as DrawHUD does (first sizing pass), then lay out what is drawn.
		const auto Width = [S](const FString& Text) { return static_cast<float>(Text.Len() * 11 * S * 0.62); };
		TArray<FVector2D> Sizes;
		for (const FString& Line : Guide)
		{
			Sizes.Add(Extent(Line, 11));
		}
		const FHurlPauseModalLayout Sized = AHurlingHUD::ComputePauseModalLayout(VP, false, Sizes);
		const float InnerW = (static_cast<float>(Sized.ModalRect.GetSize().X) - 52.f * S * Sized.ContentScale) / Sized.ContentScale;
		TArray<FString> Wrapped;
		for (const FString& Line : Guide)
		{
			Wrapped.Append(AHurlingHUD::WrapHudText(Line, InnerW, Width));
		}
		TestTrue(FString::Printf(TEXT("[%s] the unbreakable word stays whole"), *Tag), Wrapped.Contains(Unbreakable));
		for (const FString& Line : Wrapped)
		{
			TestTrue(FString::Printf(TEXT("[%s] a wrapped line fits unless it is one unbreakable word"), *Tag), Width(Line) <= InnerW + 0.5f || !Line.Contains(TEXT(" ")));
		}
		Sizes.Reset();
		for (const FString& Line : Wrapped)
		{
			Sizes.Add(Extent(Line, 11));
		}
		const FHurlPauseModalLayout Pause = AHurlingHUD::ComputePauseModalLayout(VP, false, Sizes);
		TestTrue(FString::Printf(TEXT("[%s] pause card inside the safe zone"), *Tag), Inside(Safe, Pause.ModalRect));
		TestEqual(FString::Printf(TEXT("[%s] one rect per drawn guide line"), *Tag), Pause.GuideLineRects.Num(), Wrapped.Num());
		for (int32 I = 0; I < Pause.GuideLineRects.Num(); ++I)
		{
			TestTrue(FString::Printf(TEXT("[%s] guide line %d inside the card"), *Tag, I), Inside(Pause.ModalRect, Pause.GuideLineRects[I]));
			TestTrue(FString::Printf(TEXT("[%s] guide line %d drawn at a positive scale"), *Tag, I), Pause.GuideLineScale[I] > 0.f);
			TestFalse(FString::Printf(TEXT("[%s] guide line %d clears the last"), *Tag, I), I > 0 && Overlap(Pause.GuideLineRects[I - 1], Pause.GuideLineRects[I]));
		}

		TArray<FVector2D> RatingSizes;
		for (int32 I = 0; I < Rating.Num(); ++I)
		{
			RatingSizes.Add(Extent(Rating[I], I == 0 ? 18 : 11));
		}
		const FHurlFullTimeRatingLayout Full = AHurlingHUD::ComputeFullTimeRatingLayout(VP, RatingSizes);
		TestTrue(FString::Printf(TEXT("[%s] full-time modal inside the safe zone"), *Tag), Inside(Safe, Full.ModalRect));
		TestTrue(FString::Printf(TEXT("[%s] rating card inside the modal"), *Tag), Inside(Full.ModalRect, Full.RatingCardRect));
		TestTrue(FString::Printf(TEXT("[%s] footer inside the modal"), *Tag),
			Full.ModalRect.Min.Y + Full.FooterOffset + 16.0 * S * Full.ContentScale <= Full.ModalRect.Max.Y + 0.5);
		for (int32 I = 0; I < Full.RatingLineRects.Num(); ++I)
		{
			TestTrue(FString::Printf(TEXT("[%s] rating line %d inside the card"), *Tag, I), Inside(Full.RatingCardRect, Full.RatingLineRects[I]));
			TestFalse(FString::Printf(TEXT("[%s] rating line %d clears the last"), *Tag, I), I > 0 && Overlap(Full.RatingLineRects[I - 1], Full.RatingLineRects[I]));
		}
		AddInfo(FString::Printf(TEXT("[VQA1] HUD %s: UI scale %.2f, pause card %.0fx%.0f at %.2f, full-time %.0fx%.0f at %.2f, banner text scale %.2f"),
			*Tag, S, Pause.ModalRect.GetSize().X, Pause.ModalRect.GetSize().Y, Pause.ContentScale, Full.ModalRect.GetSize().X, Full.ModalRect.GetSize().Y,
			Full.ContentScale, Top.ReplayBannerTextScale));
	}
	return true;
}

#endif