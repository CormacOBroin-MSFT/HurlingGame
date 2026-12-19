#if WITH_DEV_AUTOMATION_TESTS

#include "AnimationRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlMetaHumanRigComponent.h"
#include "HurlStrikeTuning.h"
#include "HurlingMatch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "HurlingSliotar.h"
#include "InputKeyEventArgs.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "ReferenceSkeleton.h"
#include "SkeletalMeshComponentBudgeted.h"
#include "UObject/UnrealType.h"

// Blind regression tests for the PR B UE 5.9 running-strike pelvis translation fix (HurlingGame.RF.NeonBlind.UE59Gait.*):
//  1. TuningDefaults: UHurlStrikeTuning exposes StrikeOverlayRunPelvisTranslationWeight (= 1.0) and
//     StrikeOverlayRunPelvisLocation (= (0, -28, 78)) with the decided defaults.
//  2. RunningStrikeFootContact: across all 4 gait phases (+0..+3 frames at 60 Hz) of Skill_Strike_GroundRight and
//     Skill_Strike_RunRight, MetaHumanBody's calibrated lower-foot sole height MinSoleZ(t) = Min(SoleLZ, SoleRZ)
//     over every pending-swing frame satisfies -8.5 <= Min_t <= 5.0 cm and Max_t <= 10.0 cm.
//     (Dispute D-B1: pre-Fix-B GroundRight already dipped to -7.30 cm on +0f and -6.56 cm on +2f during its low
//     stoop; lower bound set to -8.5 cm while keeping Min_t <= 5.0 cm and Max_t <= 10.0 cm unchanged.)

namespace HurlNeonBlindUE59Gait
{
	using namespace HurlingPractice;

	constexpr double FixedDt = 1.0 / 60.0;
	constexpr double ProZ = CapsuleHalfHeight + 2.0;
	constexpr double RunUpSpeedCmS = 400.0;
	constexpr double ReleaseBudgetSec = 2.0;
	constexpr double SoleMinLowerCm = -8.5;
	constexpr double SoleMinUpperCm = 5.0;
	constexpr double SoleMaxUpperCm = 10.0;

	UWorld* FindGameWorld()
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

	AHurlingPracticeController* PrepareMatchWorld(FAutomationTestBase& Test)
	{
		if (UWorld* World = FindGameWorld())
		{
			auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
			auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
			if (Mode && Controller && Mode->GetSliotar())
			{
				Mode->SetDrill(*Controller, EPracticeDrill::Match);
				Mode->SetMatchDifficulty(HurlingMatch::EDifficulty::Club);
				Controller->SetCameraView(EHurlingCameraView::Broadcast);
				return Controller;
			}
		}
		Test.AddError(TEXT("Run this blind test in the game's standalone client."));
		return nullptr;
	}

	void SendAxis(APlayerController& Controller, const FKey& Key, float Value)
	{
		Controller.InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			Key, IE_Axis, Value, false, FPlatformTime::Cycles64()));
	}

	void ClearArea(AHurlingPracticeMode& Mode, const AHurlingPlayer* Keep)
	{
		int32 Index = 0;
		for (const bool bHome : {true, false})
		{
			for (AHurlingPlayer* Other : Mode.GetMatchTeam(bHome))
			{
				if (IsValid(Other) && Other != Keep)
				{
					Other->ResetAt(FTransform(FVector(4200.0 + 150.0 * (Index++ % 16), bHome ? 3500.0 : -3500.0, ProZ)));
				}
			}
		}
	}

	struct FFrozenHurlers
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

	double MeasureRefAnkleOffsetCm(const FReferenceSkeleton& RefSkel, const FName& FootBone, const FName& BallBone, double ScaleZ)
	{
		const int32 FootIdx = RefSkel.FindBoneIndex(FootBone);
		const int32 BallIdx = RefSkel.FindBoneIndex(BallBone);
		if (FootIdx == INDEX_NONE || BallIdx == INDEX_NONE)
		{
			return 0.0;
		}
		const double RefFootZ = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, FootIdx).GetLocation().Z;
		const double RefBallZ = FAnimationRuntime::GetComponentSpaceTransformRefPose(RefSkel, BallIdx).GetLocation().Z;
		const double SafeScaleZ = FMath::Max(FMath::Abs(ScaleZ), 0.01);
		return FMath::Clamp((RefFootZ - RefBallZ) * SafeScaleZ, 0.0, 12.0);
	}

	bool SampleBoneWorldZ(const USkeletalMeshComponent& Mesh, const FName& BoneName, double& OutZ)
	{
		if (Mesh.GetBoneIndex(BoneName) == INDEX_NONE && !Mesh.DoesSocketExist(BoneName))
		{
			return false;
		}
		OutZ = Mesh.GetSocketLocation(BoneName).Z;
		return true;
	}

	bool ComputeCalibratedMinSoleZ(const AHurlingPlayer& Captain, const USkeletalMeshComponent& Body,
		double AnkleOffsetLCm, double AnkleOffsetRCm, double& OutMinSoleZ)
	{
		const UCharacterMovementComponent* CMC = Captain.GetCharacterMovement();
		const double GroundZ = (CMC && CMC->CurrentFloor.bBlockingHit)
			? static_cast<double>(CMC->CurrentFloor.HitResult.ImpactPoint.Z)
			: (Captain.GetActorLocation().Z - CapsuleHalfHeight);

		double FootLZ = 0.0;
		double FootRZ = 0.0;
		if (!SampleBoneWorldZ(Body, TEXT("foot_l"), FootLZ) || !SampleBoneWorldZ(Body, TEXT("foot_r"), FootRZ))
		{
			return false;
		}

		double SoleLZ = FootLZ - GroundZ - AnkleOffsetLCm;
		double BallLZ = 0.0;
		if (SampleBoneWorldZ(Body, TEXT("ball_l"), BallLZ))
		{
			SoleLZ = FMath::Min(BallLZ - GroundZ, SoleLZ);
		}

		double SoleRZ = FootRZ - GroundZ - AnkleOffsetRCm;
		double BallRZ = 0.0;
		if (SampleBoneWorldZ(Body, TEXT("ball_r"), BallRZ))
		{
			SoleRZ = FMath::Min(BallRZ - GroundZ, SoleRZ);
		}

		OutMinSoleZ = FMath::Min(SoleLZ, SoleRZ);
		return true;
	}

	class FCheckRunningStrikeFootContact final : public IAutomationLatentCommand
	{
	public:
		FCheckRunningStrikeFootContact(FAutomationTestBase& InTest, AHurlingPracticeController& InController)
			: Test(InTest)
			, Controller(&InController)
			, Deadline(FPlatformTime::Seconds() + 180.0)
			, bSavedUseFixedTimeStep(FApp::UseFixedTimeStep())
			, SavedFixedDeltaTime(FApp::GetFixedDeltaTime())
		{
			FApp::SetUseFixedTimeStep(true);
			FApp::SetFixedDeltaTime(FixedDt);
			Overlays.Add(FName(TEXT("Skill_Strike_GroundRight")));
			Overlays.Add(FName(TEXT("Skill_Strike_RunRight")));
		}

		~FCheckRunningStrikeFootContact() override
		{
			Frozen.Thaw();
			if (AHurlingPracticeMode* FrozenClockMode = FrozenMode.Get())
			{
				FrozenClockMode->SetMatchClockFrozenForTest(bPrevClockFrozen);
			}
			if (AHurlingPracticeController* PC = Controller.Get())
			{
				SendAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
				if (auto* Captain = Cast<AHurlingPlayer>(PC->GetPawn()))
				{
					Captain->SetStrikeOverlayOverrideForTest(NAME_None);
				}
			}
			FApp::SetUseFixedTimeStep(bSavedUseFixedTimeStep);
			FApp::SetFixedDeltaTime(SavedFixedDeltaTime);
		}

		bool Update() override
		{
			AHurlingPracticeController* PC = Controller.Get();
			auto* Mode = PC && PC->GetWorld() ? PC->GetWorld()->GetAuthGameMode<AHurlingPracticeMode>() : nullptr;
			auto* Captain = PC ? Cast<AHurlingPlayer>(PC->GetPawn()) : nullptr;
			if (!Mode || !Captain || !Mode->GetSliotar() || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("RunningStrikeFootContact timed out at overlay %d, extra-frame phase %d."),
					OverlayIndex, ExtraFrames));
				return true;
			}
			if (!bClockFrozen)
			{
				FrozenMode = Mode;
				bPrevClockFrozen = Mode->IsMatchClockFrozenForTest();
				Mode->SetMatchClockFrozenForTest(true);
				bClockFrozen = true;
			}
			UHurlMetaHumanRigComponent* Rig = Captain->GetMetaHumanRig();
			USkeletalMeshComponentBudgeted* Body = (Rig && Rig->IsActive()) ? Rig->GetMetaHumanBody() : nullptr;
			const USkeletalMesh* BodyAsset = Body ? Body->GetSkeletalMeshAsset() : nullptr;
			if (!Body || !BodyAsset)
			{
				Test.AddWarning(TEXT("MetaHuman rig is not active; running-strike foot-contact check skipped."));
				return true;
			}

			AHurlingSliotar& Ball = *Mode->GetSliotar();
			const FName Skill = Overlays[OverlayIndex];
			const double Now = PC->GetWorld()->GetTimeSeconds();
			const FVector Attack(Captain->AttackEnd(), 0.0, 0.0);

			switch (Stage)
			{
			case 0:
			{
				if (Mode->IsPlayStopped())
				{
					return false;
				}
				PC->SetCameraView(EHurlingCameraView::Broadcast);
				ClearArea(*Mode, Captain);
				Frozen.Freeze(*Mode, Captain);
				const FVector Mark = -Attack * 2000.0 + FVector(0.0, 0.0, ProZ);
				Captain->ResetAt(FTransform(Attack.Rotation(), Mark));
				Ball.GiveTo(*Captain);
				Captain->SetStrikeOverlayOverrideForTest(Skill);
				WaitTicks = 0;
				Stage = 1;
				break;
			}
			case 1:
				if (++WaitTicks < 21)
				{
					return false;
				}
				SendAxis(*PC, EKeys::Gamepad_LeftX, 1.f);
				StageAt = Now;
				ExtraTicksHeld = 0;
				Stage = 2;
				break;
			case 2:
			{
				const double Speed = Captain->GetVelocity().Size2D();
				if (Speed < RunUpSpeedCmS && Now - StageAt < 2.5)
				{
					return false;
				}
				if (ExtraTicksHeld < ExtraFrames)
				{
					++ExtraTicksHeld;
					return false;
				}
				Test.TestTrue(FString::Printf(TEXT("%s (+%d frames): run-up reaches %.0f cm/s (%.0f)"),
					*Skill.ToString(), ExtraFrames, RunUpSpeedCmS, Speed), Speed >= RunUpSpeedCmS);
				const FVector Aim = Captain->GetActorForwardVector().RotateAngleAxis(45.f, FVector::UpVector);
				ShotsBefore = Ball.GetLastShot().Number;
				const bool bAccepted = Captain->TryAIShot(Aim, 0.35f, false);
				Test.TestTrue(FString::Printf(TEXT("%s (+%d frames): strike accepted"), *Skill.ToString(), ExtraFrames), bAccepted);

				const FReferenceSkeleton& RefSkel = BodyAsset->GetRefSkeleton();
				const double ScaleZ = Body->GetComponentScale().Z;
				AnkleOffsetLCm = MeasureRefAnkleOffsetCm(RefSkel, TEXT("foot_l"), TEXT("ball_l"), ScaleZ);
				AnkleOffsetRCm = MeasureRefAnkleOffsetCm(RefSkel, TEXT("foot_r"), TEXT("ball_r"), ScaleZ);
				SwingMinSoleZ = TNumericLimits<double>::Max();
				SwingMaxSoleZ = -TNumericLimits<double>::Max();
				SwingSamples = 0;
				StageAt = Now;
				Stage = 3;
				break;
			}
			case 3:
			{
				double MinSoleZ = 0.0;
				if (ComputeCalibratedMinSoleZ(*Captain, *Body, AnkleOffsetLCm, AnkleOffsetRCm, MinSoleZ))
				{
					SwingMinSoleZ = FMath::Min(SwingMinSoleZ, MinSoleZ);
					SwingMaxSoleZ = FMath::Max(SwingMaxSoleZ, MinSoleZ);
					++SwingSamples;
				}
				const bool bLaunched = Ball.GetLauncher() == Captain && Ball.GetLastShot().Number > ShotsBefore;
				if (!bLaunched && Now - StageAt < ReleaseBudgetSec)
				{
					return false;
				}
				if (Test.TestTrue(FString::Printf(TEXT("%s (+%d frames): strike launches"), *Skill.ToString(), ExtraFrames), bLaunched))
				{
					Test.AddInfo(FString::Printf(TEXT("[NeonBlind.UE59Gait] %s (+%df): %d ticks, MinSoleZ in [%.2f, %.2f] cm (ankle L=%.2f R=%.2f)"),
						*Skill.ToString(), ExtraFrames, SwingSamples, SwingMinSoleZ, SwingMaxSoleZ, AnkleOffsetLCm, AnkleOffsetRCm));
					Test.TestTrue(FString::Printf(TEXT("%s (+%df): sampled pending-swing sole heights (%d)"),
						*Skill.ToString(), ExtraFrames, SwingSamples), SwingSamples > 0);
					Test.TestTrue(FString::Printf(TEXT("%s (+%df): stance contact Min_t(MinSoleZ) in [%.1f, %.1f] cm (%.2f cm)"),
						*Skill.ToString(), ExtraFrames, SoleMinLowerCm, SoleMinUpperCm, SwingMinSoleZ),
						SwingMinSoleZ >= SoleMinLowerCm && SwingMinSoleZ <= SoleMinUpperCm);
					Test.TestTrue(FString::Printf(TEXT("%s (+%df): no foot levitation Max_t(MinSoleZ) <= %.1f cm (%.2f cm)"),
						*Skill.ToString(), ExtraFrames, SoleMaxUpperCm, SwingMaxSoleZ),
						SwingMaxSoleZ <= SoleMaxUpperCm);
				}
				SendAxis(*PC, EKeys::Gamepad_LeftX, 0.f);
				if (++ExtraFrames == 4)
				{
					ExtraFrames = 0;
					if (++OverlayIndex == Overlays.Num())
					{
						return true;
					}
				}
				Stage = 0;
				break;
			}
			default:
				break;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TWeakObjectPtr<AHurlingPracticeController> Controller;
		TWeakObjectPtr<AHurlingPracticeMode> FrozenMode;
		FFrozenHurlers Frozen;
		TArray<FName> Overlays;
		const double Deadline;
		const bool bSavedUseFixedTimeStep;
		const double SavedFixedDeltaTime;
		bool bClockFrozen = false;
		bool bPrevClockFrozen = false;
		int32 OverlayIndex = 0;
		int32 ExtraFrames = 0;
		int32 WaitTicks = 0;
		int32 ExtraTicksHeld = 0;
		int32 Stage = 0;
		int32 ShotsBefore = 0;
		double StageAt = 0.0;
		double AnkleOffsetLCm = 0.0;
		double AnkleOffsetRCm = 0.0;
		double SwingMinSoleZ = TNumericLimits<double>::Max();
		double SwingMaxSoleZ = -TNumericLimits<double>::Max();
		int32 SwingSamples = 0;
	};
}

// ============================================================================================================
// 1. TuningDefaults: UHurlStrikeTuning exposes the running-strike pelvis translation fields with decided defaults.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlind_UE59Gait_TuningDefaults,
	"HurlingGame.RF.NeonBlind.UE59Gait.TuningDefaults",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlind_UE59Gait_TuningDefaults::RunTest(const FString&)
{
	const UClass* TuningClass = UHurlStrikeTuning::StaticClass();
	const UHurlStrikeTuning& DefaultTuning = UHurlStrikeTuning::GetDefault();

	const FFloatProperty* WeightProp = FindFProperty<FFloatProperty>(TuningClass, TEXT("StrikeOverlayRunPelvisTranslationWeight"));
	if (TestNotNull(TEXT("UHurlStrikeTuning exposes float UPROPERTY StrikeOverlayRunPelvisTranslationWeight"), WeightProp))
	{
		const float DefaultWeight = WeightProp->GetPropertyValue_InContainer(&DefaultTuning);
		TestTrue(FString::Printf(TEXT("StrikeOverlayRunPelvisTranslationWeight defaults to 1.0 (got %.4f)"), DefaultWeight),
			FMath::IsNearlyEqual(DefaultWeight, 1.f, 1e-4f));
	}

	const FStructProperty* LocProp = FindFProperty<FStructProperty>(TuningClass, TEXT("StrikeOverlayRunPelvisLocation"));
	const bool bIsVectorProp = LocProp != nullptr && LocProp->Struct == TBaseStructure<FVector>::Get();
	if (TestTrue(TEXT("UHurlStrikeTuning exposes FVector UPROPERTY StrikeOverlayRunPelvisLocation"), bIsVectorProp))
	{
		const FVector* DefaultLoc = LocProp->ContainerPtrToValuePtr<FVector>(&DefaultTuning);
		const FVector ExpectedLoc(0.0, -28.0, 78.0);
		TestTrue(FString::Printf(TEXT("StrikeOverlayRunPelvisLocation defaults to (0, -28, 78) (got (%.2f, %.2f, %.2f))"),
			DefaultLoc->X, DefaultLoc->Y, DefaultLoc->Z),
			DefaultLoc->Equals(ExpectedLoc, 1e-3));
	}
	return true;
}

// ============================================================================================================
// 2. RunningStrikeFootContact: headless calibrated sole-height bounds during pending running strikes across 4 phases.
// ============================================================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlNeonBlind_UE59Gait_RunningStrikeFootContact,
	"HurlingGame.RF.NeonBlind.UE59Gait.RunningStrikeFootContact",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlind_UE59Gait_RunningStrikeFootContact::RunTest(const FString&)
{
	if (auto* PC = HurlNeonBlindUE59Gait::PrepareMatchWorld(*this))
	{
		ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindUE59Gait::FCheckRunningStrikeFootContact(*this, *PC));
		return true;
	}
	return false;
}

#endif // WITH_DEV_AUTOMATION_TESTS
