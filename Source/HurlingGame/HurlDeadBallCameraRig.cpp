#include "HurlDeadBallCameraRig.h"

#include "CineCameraActor.h"
#include "CineCameraComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HurlCameraTuning.h"
#include "HurlingCameraOptics.h"
#include "HurlingLookSettings.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"

AHurlDeadBallCameraRig::AHurlDeadBallCameraRig()
{
	PrimaryActorTick.bCanEverTick = false;
}

ACineCameraActor* AHurlDeadBallCameraRig::SpawnCineCamera(const TCHAR* Name)
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.Name = MakeUniqueObjectName(W, ACineCameraActor::StaticClass(), FName(Name));
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACineCameraActor* Cam = W->SpawnActor<ACineCameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (Cam && Cam->GetCineCameraComponent())
	{
		UCineCameraComponent* Cine = Cam->GetCineCameraComponent();
		Cine->bConstrainAspectRatio = false;
		Cine->Filmback.SensorWidth = 36.f;
		Cine->Filmback.SensorHeight = 20.25f;
		Cine->FocusSettings.FocusMethod = ECameraFocusMethod::Disable;
		const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
		HurlingCameraOptics::ApplyBroadcastPostProcess(Cine->PostProcessSettings, Look, false, 0.f);
	}
	return Cam;
}

void AHurlDeadBallCameraRig::EnsureCamerasSpawned()
{
	if (!IsValid(FreeCam))      { FreeCam      = SpawnCineCamera(TEXT("CineCam_Free")); }
	if (!IsValid(SixtyFiveCam)) { SixtyFiveCam = SpawnCineCamera(TEXT("CineCam_SixtyFive")); }
	if (!IsValid(SidelineCam))  { SidelineCam  = SpawnCineCamera(TEXT("CineCam_Sideline")); }
	if (!IsValid(PenaltyCam))   { PenaltyCam   = SpawnCineCamera(TEXT("CineCam_Penalty")); }
}

ACineCameraActor* AHurlDeadBallCameraRig::GetCameraForRestart(HurlingMatch::ERestart RestartType) const
{
	switch (RestartType)
	{
	case HurlingMatch::ERestart::Free:      return FreeCam.Get();
	case HurlingMatch::ERestart::SixtyFive: return SixtyFiveCam.Get();
	case HurlingMatch::ERestart::Sideline:  return SidelineCam.Get();
	case HurlingMatch::ERestart::Penalty:   return PenaltyCam.Get();
	default:                                return nullptr;
	}
}

bool AHurlDeadBallCameraRig::IsActiveDeadBallCamera(const AActor* ViewTarget) const
{
	if (!ViewTarget)
	{
		return false;
	}
	return ViewTarget == FreeCam.Get()
		|| ViewTarget == SixtyFiveCam.Get()
		|| ViewTarget == SidelineCam.Get()
		|| ViewTarget == PenaltyCam.Get();
}

ACineCameraActor* AHurlDeadBallCameraRig::ActivateForRestart(
	APlayerController* PC,
	HurlingMatch::ERestart RestartType,
	const AHurlingPlayer* Taker,
	const FVector& Spot,
	double AttackEnd)
{
	EnsureCamerasSpawned();
	ACineCameraActor* Cam = GetCameraForRestart(RestartType);
	if (!IsValid(Cam) || !PC)
	{
		ActiveRestart = HurlingMatch::ERestart::None;
		return nullptr;
	}

	using namespace HurlingPractice;
	const UHurlCameraTuning& Tuning = UHurlCameraTuning::GetDefault();
	const double End = FMath::IsNearlyZero(AttackEnd) ? 1.0 : FMath::Sign(AttackEnd);
	const FVector TakerLoc = Taker ? Taker->GetVisualFocusLocation() : Spot;
	const FVector GoalTarget(End * GoalLine, 0.0, CrossbarHeight + 65.0);

	FVector CamLoc = TakerLoc;
	FVector LookTarget = GoalTarget;
	float FocalLengthMm = Tuning.DeadBallFreeFocalLengthMm;

	switch (RestartType)
	{
	case HurlingMatch::ERestart::Free:
	case HurlingMatch::ERestart::SixtyFive:
	{
		// Behind the taker framing both the striker and the posts downfield.
		FVector AimDir = (GoalTarget - TakerLoc).GetSafeNormal2D();
		if (AimDir.IsNearlyZero())
		{
			AimDir = FVector(End, 0.0, 0.0);
		}
		const FVector RightDir(-AimDir.Y, AimDir.X, 0.0);
		CamLoc = TakerLoc - AimDir * static_cast<double>(Tuning.DeadBallFreeBackCm)
			+ RightDir * static_cast<double>(Tuning.DeadBallFreeRightCm)
			+ FVector(0.0, 0.0, static_cast<double>(Tuning.DeadBallFreeUpCm));
		LookTarget = FMath::Lerp(TakerLoc + AimDir * static_cast<double>(Tuning.DeadBallFreeLookLeadCm) + FVector(0.0, 0.0, 140.0), GoalTarget, 0.55);
		FocalLengthMm = RestartType == HurlingMatch::ERestart::SixtyFive
			? Tuning.DeadBallSixtyFiveFocalLengthMm
			: Tuning.DeadBallFreeFocalLengthMm;
		break;
	}
	case HurlingMatch::ERestart::Sideline:
	{
		// Behind the taker near the touchline, framing infield receivers across the pitch.
		const double InfieldY = -FMath::Sign(FMath::IsNearlyZero(Spot.Y) ? 1.0 : Spot.Y);
		const FVector InfieldDir = FVector(End * 0.65, InfieldY * 0.76, 0.0).GetSafeNormal();
		CamLoc = TakerLoc - InfieldDir * static_cast<double>(Tuning.DeadBallSidelineBackCm)
			+ FVector(0.0, 0.0, static_cast<double>(Tuning.DeadBallSidelineUpCm));
		LookTarget = TakerLoc + InfieldDir * static_cast<double>(Tuning.DeadBallSidelineLookLeadCm) + FVector(0.0, 0.0, 130.0);
		FocalLengthMm = Tuning.DeadBallSidelineFocalLengthMm;
		break;
	}
	case HurlingMatch::ERestart::Penalty:
	{
		// Fixed dramatic setup framing striker, goalkeeper, and entire goal mouth; holds goal mouth on strike.
		const FVector AimDir(End, 0.0, 0.0);
		CamLoc = TakerLoc - AimDir * static_cast<double>(Tuning.DeadBallPenaltyBackCm)
			+ FVector(0.0, static_cast<double>(Tuning.DeadBallPenaltySideCm), static_cast<double>(Tuning.DeadBallPenaltyUpCm));
		LookTarget = FVector(End * GoalLine, 0.0, static_cast<double>(Tuning.DeadBallPenaltyLookZCm));
		FocalLengthMm = Tuning.DeadBallPenaltyFocalLengthMm;
		break;
	}
	default:
		return nullptr;
	}

	const FRotator CamRot = (LookTarget - CamLoc).Rotation();
	Cam->SetActorLocationAndRotation(CamLoc, FRotator(CamRot.Pitch, CamRot.Yaw, 0.f));
	if (UCineCameraComponent* Cine = Cam->GetCineCameraComponent())
	{
		Cine->CurrentFocalLength = FocalLengthMm;
	}

	ActiveRestart = RestartType;
	// Spec: Hard cut allowed at stoppages only (BlendTime = 0).
	PC->SetViewTargetWithBlend(Cam, 0.f, EViewTargetBlendFunction::VTBlend_Linear);
	return Cam;
}

void AHurlDeadBallCameraRig::BlendBackToBroadcast(APlayerController* PC, AActor* BroadcastTarget, float BlendSeconds)
{
	(void)BlendSeconds;
	if (!PC || !BroadcastTarget)
	{
		ActiveRestart = HurlingMatch::ERestart::None;
		return;
	}
	if (IsActiveDeadBallCamera(PC->GetViewTarget()))
	{
		// Clean broadcast cut back from the dead-ball cine camera on release (avoids a 50 m
		// unbounded cubic fly-across inside in-play frames; AHurlPlayerCameraManager re-seeds
		// cleanly on the cut frame).
		PC->SetViewTarget(BroadcastTarget);
	}
	ActiveRestart = HurlingMatch::ERestart::None;
}

void AHurlDeadBallCameraRig::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	for (ACineCameraActor* Cam : {FreeCam.Get(), SixtyFiveCam.Get(), SidelineCam.Get(), PenaltyCam.Get()})
	{
		if (IsValid(Cam))
		{
			Cam->Destroy();
		}
	}
	FreeCam = SixtyFiveCam = SidelineCam = PenaltyCam = nullptr;
	Super::EndPlay(EndPlayReason);
}
