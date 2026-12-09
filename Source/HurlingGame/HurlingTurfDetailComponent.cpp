#include "HurlingTurfDetailComponent.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingVenue.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	// 90 cm cell grid snapped in 180 cm (2-cell) increments -> every interior world cell keeps identical slot variant,
	// deterministic position/yaw/scale, and zero swimming when the camera pans.
	constexpr double TurfCellSizeCm = 56.0;
	constexpr int32 TurfSnapCells = 2; // 112 cm snap increment
	constexpr int32 TurfRingRadiusCells = 20; // 1120 cm (~11.2 m) dense close-up carpet -> ~1,257 total tufts
	constexpr double TurfPitchClampX = 7230.0;
	constexpr double TurfPitchClampY = 4230.0;
	constexpr int32 TurfStartCullCm = 1350;
	constexpr int32 TurfEndCullCm = 2400;

	uint32 HashCell2D(int32 InX, int32 InY)
	{
		uint32 H = static_cast<uint32>(InX) * 374761393u + static_cast<uint32>(InY) * 668265263u + 1442695041u;
		H = (H ^ (H >> 13)) * 1274126177u;
		return H ^ (H >> 16);
	}

	double HashUnitFloat(uint32 InHash, uint32 InShift)
	{
		const uint32 Bits = (InHash >> InShift) & 0x3FFu;
		return static_cast<double>(Bits) / 1023.0;
	}
}

UHurlingTurfDetailComponent::UHurlingTurfDetailComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickInterval = 0.08f;
	SetMobility(EComponentMobility::Movable);
}

void UHurlingTurfDetailComponent::BeginPlay()
{
	Super::BeginPlay();
	// 4K Quixel Megascans turf + 6-layer volumetric turf shells now cover the entire pitch seamlessly;
	// keep the legacy 11 m camera-ring grass clumps off by default to eliminate visible mid-pitch draw-distance pop-in.
	SetComponentTickEnabled(false);
	return;
}

void UHurlingTurfDetailComponent::InitializeBatches()
{
	if (bInitialized)
	{
		return;
	}

	AActor* OwnerActor = GetOwner();
	if (!OwnerActor)
	{
		return;
	}

	UStaticMesh* MeshA = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Pitch/Grass3D"), TEXT("SM_TurfClump_A"));
	UStaticMesh* MeshB = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Pitch/Grass3D"), TEXT("SM_TurfClump_B"));
	if (!MeshA && !MeshB)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("UHurlingTurfDetailComponent: SM_TurfClump_A/B not found under /Game/Ashfield/Pitch/Grass3D."));
		SetComponentTickEnabled(false);
		return;
	}
	if (!MeshA)
	{
		MeshA = MeshB;
	}
	if (!MeshB)
	{
		MeshB = MeshA;
	}

	UMaterialInterface* TurfBaseMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Pitch/Grass3D"), TEXT("M_TurfClump3D"));
	if (!TurfBaseMat)
	{
		TurfBaseMat = MeshA->GetMaterial(0);
	}
	if (TurfBaseMat)
	{
		TurfMaterialInstance = UMaterialInstanceDynamic::Create(TurfBaseMat, this);
		ApplyLookSettings();
	}

	// Precompute circular ring offsets; because SnapCells is 2 (even), parity of (CellX, CellY) matches parity of (dx, dy),
	// guaranteeing every world cell always belongs to the same variant batch A or B across snap transitions.
	OffsetsA.Reset();
	OffsetsB.Reset();
	const int32 RadiusSq = TurfRingRadiusCells * TurfRingRadiusCells;
	for (int32 Dy = -TurfRingRadiusCells; Dy <= TurfRingRadiusCells; ++Dy)
	{
		for (int32 Dx = -TurfRingRadiusCells; Dx <= TurfRingRadiusCells; ++Dx)
		{
			if (Dx * Dx + Dy * Dy > RadiusSq)
			{
				continue;
			}
			const bool bIsVariantB = ((Dx & 1) != 0) && ((Dy & 1) != 0);
			if (bIsVariantB)
			{
				OffsetsB.Add(FIntPoint(Dx, Dy));
			}
			else
			{
				OffsetsA.Add(FIntPoint(Dx, Dy));
			}
		}
	}

	const auto ConfigureBatch = [this, OwnerActor](const TCHAR* InCompName, UStaticMesh* InMesh, int32 InCount,
		TArray<FTransform>& OutScratch) -> UInstancedStaticMeshComponent*
	{
		auto* Batch = NewObject<UInstancedStaticMeshComponent>(OwnerActor, InCompName);
		OwnerActor->AddInstanceComponent(Batch);
		Batch->SetupAttachment(this);
		Batch->SetMobility(EComponentMobility::Movable);
		Batch->SetStaticMesh(InMesh);
		if (TurfMaterialInstance)
		{
			Batch->SetMaterial(0, TurfMaterialInstance);
		}
		Batch->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Batch->SetCollisionProfileName(TEXT("NoCollision"));
		Batch->SetCanEverAffectNavigation(false);
		Batch->SetCastShadow(false);
		Batch->bAffectDistanceFieldLighting = false;
		Batch->bAffectDynamicIndirectLighting = false;
		Batch->SetCullDistances(TurfStartCullCm, TurfEndCullCm);
		Batch->RegisterComponent();

		OutScratch.SetNum(InCount);
		const FTransform HiddenTransform(FQuat::Identity, FVector(0.0, 0.0, -30.0), FVector::ZeroVector);
		for (int32 Index = 0; Index < InCount; ++Index)
		{
			OutScratch[Index] = HiddenTransform;
		}
		Batch->AddInstances(OutScratch, false, true);
		return Batch;
	};

	ClumpBatchA = ConfigureBatch(TEXT("TurfClumpBatchA"), MeshA, OffsetsA.Num(), ScratchTransformsA);
	ClumpBatchB = ConfigureBatch(TEXT("TurfClumpBatchB"), MeshB, OffsetsB.Num(), ScratchTransformsB);
	bInitialized = true;

	UE_LOG(LogHurlingGame, Display, TEXT("UHurlingTurfDetailComponent ready (%d A + %d B = %d 3D turf slots, cull %d-%d cm)."),
		OffsetsA.Num(), OffsetsB.Num(), OffsetsA.Num() + OffsetsB.Num(), TurfStartCullCm, TurfEndCullCm);
}

void UHurlingTurfDetailComponent::ApplyLookSettings()
{
	if (!TurfMaterialInstance)
	{
		return;
	}
	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	TurfMaterialInstance->SetScalarParameterValue(TEXT("StripeWidth"), 725.0f);
	TurfMaterialInstance->SetScalarParameterValue(TEXT("StripeContrast"), Look.StripeContrast);
	TurfMaterialInstance->SetScalarParameterValue(TEXT("WearAmount"), Look.WearAmount);
	TurfMaterialInstance->SetScalarParameterValue(TEXT("Patchiness"), Look.Patchiness);
	TurfMaterialInstance->SetScalarParameterValue(TEXT("Dryness"), Look.Dryness);
	TurfMaterialInstance->SetVectorParameterValue(TEXT("GrassTint"), Look.GrassTint);
}

void UHurlingTurfDetailComponent::SetTurfVisible(bool bInVisible)
{
	if (ClumpBatchA)
	{
		ClumpBatchA->SetVisibility(bInVisible);
	}
	if (ClumpBatchB)
	{
		ClumpBatchB->SetVisibility(bInVisible);
	}
}

void UHurlingTurfDetailComponent::SetAutoTrackCamera(bool bInAutoTrack)
{
	bAutoTrackCamera = bInAutoTrack;
	SetComponentTickEnabled(bInitialized && bAutoTrackCamera);
}

void UHurlingTurfDetailComponent::UpdateFocus(const FVector& InWorldFocus)
{
	if (!bInitialized)
	{
		InitializeBatches();
		if (!bInitialized)
		{
			return;
		}
	}

	AutoTrackSuppressTimer = 0.5f;

	const double ClampedX = FMath::Clamp(InWorldFocus.X, -TurfPitchClampX, TurfPitchClampX);
	const double ClampedY = FMath::Clamp(InWorldFocus.Y, -TurfPitchClampY, TurfPitchClampY);
	const double SnapWorldStep = TurfCellSizeCm * static_cast<double>(TurfSnapCells);

	const int32 SnapCellX = FMath::RoundToInt(ClampedX / SnapWorldStep) * TurfSnapCells;
	const int32 SnapCellY = FMath::RoundToInt(ClampedY / SnapWorldStep) * TurfSnapCells;
	if (SnapCellX == CurrentSnapCellX && SnapCellY == CurrentSnapCellY)
	{
		return;
	}

	RebuildRingAtCell(SnapCellX, SnapCellY);
}

void UHurlingTurfDetailComponent::RebuildRingAtCell(int32 InSnapCellX, int32 InSnapCellY)
{
	CurrentSnapCellX = InSnapCellX;
	CurrentSnapCellY = InSnapCellY;

	const double CenterX = FMath::Clamp(static_cast<double>(InSnapCellX) * TurfCellSizeCm, -TurfPitchClampX, TurfPitchClampX);
	const double CenterY = FMath::Clamp(static_cast<double>(InSnapCellY) * TurfCellSizeCm, -TurfPitchClampY, TurfPitchClampY);
	const FTransform ParkedTransform(FQuat::Identity, FVector(CenterX, CenterY, -30.0), FVector::ZeroVector);

	int32 VisibleCount = 0;
	const auto PopulateBatch = [&](const TArray<FIntPoint>& InOffsets, TArray<FTransform>& OutTransforms,
		UInstancedStaticMeshComponent* InBatch)
	{
		if (!InBatch)
		{
			return;
		}
		const int32 Count = InOffsets.Num();
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const int32 CellX = InSnapCellX + InOffsets[Index].X;
			const int32 CellY = InSnapCellY + InOffsets[Index].Y;
			const uint32 Hash = HashCell2D(CellX, CellY);

			const double JitterX = (HashUnitFloat(Hash, 0) - 0.5) * (TurfCellSizeCm * 0.78);
			const double JitterY = (HashUnitFloat(Hash, 10) - 0.5) * (TurfCellSizeCm * 0.78);
			const double WorldX = static_cast<double>(CellX) * TurfCellSizeCm + JitterX;
			const double WorldY = static_cast<double>(CellY) * TurfCellSizeCm + JitterY;

			if (FMath::Abs(WorldX) >= TurfPitchClampX || FMath::Abs(WorldY) >= TurfPitchClampY)
			{
				OutTransforms[Index] = ParkedTransform;
				continue;
			}

			const double YawDeg = HashUnitFloat(Hash, 20) * 360.0;
			const uint32 Hash2 = HashCell2D(CellX ^ 0x5A5A, CellY + 911);
			const double ScaleXY = 1.15 + HashUnitFloat(Hash2, 0) * 0.45;
			const double ScaleZ = 0.46 + HashUnitFloat(Hash2, 10) * 0.28;

			OutTransforms[Index] = FTransform(
				FRotator(0.0, YawDeg, 0.0),
				FVector(WorldX, WorldY, 0.0),
				FVector(ScaleXY, ScaleXY, ScaleZ));
			++VisibleCount;
		}
		InBatch->BatchUpdateInstancesTransforms(0, OutTransforms, true, true, true);
		InBatch->UpdateBounds();
	};

	PopulateBatch(OffsetsA, ScratchTransformsA, ClumpBatchA);
	PopulateBatch(OffsetsB, ScratchTransformsB, ClumpBatchB);
	ActiveTuftCount = VisibleCount;
}

void UHurlingTurfDetailComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!bInitialized || !bAutoTrackCamera)
	{
		return;
	}
	if (AutoTrackSuppressTimer > 0.f)
	{
		AutoTrackSuppressTimer = FMath::Max(0.f, AutoTrackSuppressTimer - DeltaTime);
		return;
	}

	const UWorld* ActiveWorld = GetWorld();
	const APlayerController* PC = ActiveWorld ? ActiveWorld->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager)
	{
		return;
	}

	const FVector CamLoc = PC->PlayerCameraManager->GetCameraLocation();
	const FVector CamDir = PC->PlayerCameraManager->GetCameraRotation().Vector();
	FVector FocusPoint = CamLoc;
	// Intersect view ray with the pitch plane (Z = 0) when looking downward; fall back to pawn location.
	if (CamDir.Z < -0.05 && CamLoc.Z > 10.0)
	{
		const double HitDist = FMath::Clamp(-CamLoc.Z / CamDir.Z, 0.0, 5000.0);
		FocusPoint = CamLoc + CamDir * HitDist;
	}
	else if (const APawn* ViewPawn = PC->GetPawn())
	{
		FocusPoint = ViewPawn->GetActorLocation();
	}

	const double ClampedX = FMath::Clamp(FocusPoint.X, -TurfPitchClampX, TurfPitchClampX);
	const double ClampedY = FMath::Clamp(FocusPoint.Y, -TurfPitchClampY, TurfPitchClampY);
	const double SnapWorldStep = TurfCellSizeCm * static_cast<double>(TurfSnapCells);
	const int32 SnapCellX = FMath::RoundToInt(ClampedX / SnapWorldStep) * TurfSnapCells;
	const int32 SnapCellY = FMath::RoundToInt(ClampedY / SnapWorldStep) * TurfSnapCells;
	if (SnapCellX != CurrentSnapCellX || SnapCellY != CurrentSnapCellY)
	{
		RebuildRingAtCell(SnapCellX, SnapCellY);
	}
}
