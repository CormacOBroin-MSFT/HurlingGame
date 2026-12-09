#include "HurlingTurfShellActor.h"

#include "Components/DecalComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "HurlingGame.h"
#include "HurlingLookSettings.h"
#include "HurlingVenue.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	constexpr int32 MaxTurfSkidMarks = 48;
	constexpr double TurfDecalClampX = 7950.0;
	constexpr double TurfDecalClampY = 4950.0;
	constexpr double TurfDecalPlaneZ = 2.0;
	constexpr double TurfDecalDepthCm = 24.0;
	constexpr double TurfDecalHalfLengthCm = 56.0;
	constexpr double TurfDecalHalfWidthCm = 26.0;
	constexpr float TurfDecalFadeScreenSize = 0.0015f;
}

AHurlingTurfShellActor::AHurlingTurfShellActor()
{
	PrimaryActorTick.bCanEverTick = false;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("TurfShellRoot"));
	Root->SetMobility(EComponentMobility::Static);
	SetRootComponent(Root);

	TurfShellMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("TurfShellMesh"));
	TurfShellMesh->SetupAttachment(Root);
	TurfShellMesh->SetMobility(EComponentMobility::Static);
	TurfShellMesh->SetRelativeLocation(FVector::ZeroVector);
	TurfShellMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	TurfShellMesh->SetCollisionProfileName(TEXT("NoCollision"));
	TurfShellMesh->SetCanEverAffectNavigation(false);
	TurfShellMesh->SetCastShadow(false);
	TurfShellMesh->bAffectDistanceFieldLighting = false;
	TurfShellMesh->bAffectDynamicIndirectLighting = false;
	TurfShellMesh->bVisibleInRayTracing = false;
	TurfShellMesh->SetReceivesDecals(true);
}

void AHurlingTurfShellActor::BeginPlay()
{
	Super::BeginPlay();
	InitializeShells();
	InitializeDecalPool();
}

void AHurlingTurfShellActor::InitializeShells()
{
	if (bShellsInitialized)
	{
		return;
	}
	bShellsInitialized = true;

	if (!TurfShellMesh)
	{
		return;
	}

	UStaticMesh* ShellMesh = HurlingVenue::TryLoad<UStaticMesh>(TEXT("Pitch/Grass3D"), TEXT("SM_TurfShells"));
	if (!ShellMesh)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("AHurlingTurfShellActor: SM_TurfShells not found under /Game/Ashfield/Pitch/Grass3D."));
		TurfShellMesh->SetVisibility(false);
		return;
	}

	TurfShellMesh->SetStaticMesh(ShellMesh);
	TurfShellMesh->SetWorldLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
	TurfShellMesh->SetCastShadow(false);
	TurfShellMesh->SetReceivesDecals(true);

	UMaterialInterface* BaseMat = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Pitch/Grass3D"), TEXT("M_TurfShells"));
	if (!BaseMat)
	{
		BaseMat = ShellMesh->GetMaterial(0);
	}
	if (BaseMat)
	{
		TurfShellMaterial = UMaterialInstanceDynamic::Create(BaseMat, this);
		TurfShellMesh->SetMaterial(0, TurfShellMaterial);
		ApplyLookSettings();
	}

	TurfShellMesh->SetVisibility(bShellsVisible);
	UE_LOG(LogHurlingGame, Display, TEXT("AHurlingTurfShellActor: 6-layer volumetric turf shells ready at (0,0,0)."));
}

void AHurlingTurfShellActor::InitializeDecalPool()
{
	if (bDecalPoolInitialized)
	{
		return;
	}
	bDecalPoolInitialized = true;

	SkidDecalMaterial = HurlingVenue::TryLoad<UMaterialInterface>(TEXT("Pitch/Grass3D"), TEXT("M_TurfSkidDecal"));
	if (!SkidDecalMaterial)
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("AHurlingTurfShellActor: M_TurfSkidDecal not found under /Game/Ashfield/Pitch/Grass3D."));
		return;
	}

	DecalPool.Reset(MaxTurfSkidMarks);
	MarkActiveFlags.Init(0, MaxTurfSkidMarks);
	NextMarkIndex = 0;
	ActiveMarkCount = 0;
	NextSortOrder = 1;

	const FVector InitialSize(TurfDecalDepthCm, TurfDecalHalfLengthCm, TurfDecalHalfWidthCm);
	for (int32 Index = 0; Index < MaxTurfSkidMarks; ++Index)
	{
		const FName CompName(*FString::Printf(TEXT("TurfSkidDecal_%02d"), Index));
		UDecalComponent* Decal = NewObject<UDecalComponent>(this, CompName);
		AddInstanceComponent(Decal);
		Decal->SetupAttachment(RootComponent);
		Decal->SetMobility(EComponentMobility::Movable);
		Decal->SetDecalMaterial(SkidDecalMaterial);
		Decal->DecalSize = InitialSize;
		Decal->FadeScreenSize = TurfDecalFadeScreenSize;
		Decal->SetWorldLocationAndRotation(FVector(0.0, 0.0, -500.0), FRotator(-90.0, 0.0, 0.0));
		Decal->SetVisibility(false);
		Decal->RegisterComponent();
		DecalPool.Add(Decal);
	}
}

void AHurlingTurfShellActor::ApplyLookSettings()
{
	if (!bShellsInitialized)
	{
		InitializeShells();
	}
	if (!TurfShellMaterial)
	{
		return;
	}

	const UHurlingLookSettings& Look = *GetDefault<UHurlingLookSettings>();
	TurfShellMaterial->SetScalarParameterValue(TEXT("StripeWidth"), 725.0f);
	TurfShellMaterial->SetScalarParameterValue(TEXT("StripeContrast"), Look.StripeContrast);
	TurfShellMaterial->SetScalarParameterValue(TEXT("WearAmount"), Look.WearAmount);
	TurfShellMaterial->SetScalarParameterValue(TEXT("Patchiness"), Look.Patchiness);
	TurfShellMaterial->SetScalarParameterValue(TEXT("Dryness"), Look.Dryness);
	TurfShellMaterial->SetScalarParameterValue(TEXT("PaintWear"), Look.PaintWear);
	TurfShellMaterial->SetScalarParameterValue(TEXT("Sheen"), Look.TurfSheen);
	TurfShellMaterial->SetScalarParameterValue(TEXT("Translucency"), 0.14f);
	TurfShellMaterial->SetVectorParameterValue(TEXT("GrassTint"), Look.GrassTint);
}

void AHurlingTurfShellActor::SetShellsVisible(bool bInVisible)
{
	bShellsVisible = bInVisible;
	if (!bShellsInitialized)
	{
		InitializeShells();
	}
	if (TurfShellMesh)
	{
		TurfShellMesh->SetVisibility(bInVisible);
	}
}

void AHurlingTurfShellActor::StampTurfMark(const FVector& Location, double YawDeg, float Scale)
{
	if (!bDecalPoolInitialized)
	{
		InitializeDecalPool();
	}
	if (DecalPool.IsEmpty())
	{
		return;
	}

	const int32 SlotIndex = NextMarkIndex;
	NextMarkIndex = (NextMarkIndex + 1) % DecalPool.Num();

	UDecalComponent* Decal = DecalPool[SlotIndex];
	if (!Decal)
	{
		return;
	}

	const double ClampedX = FMath::Clamp(Location.X, -TurfDecalClampX, TurfDecalClampX);
	const double ClampedY = FMath::Clamp(Location.Y, -TurfDecalClampY, TurfDecalClampY);
	const double ClampedScale = static_cast<double>(FMath::Clamp(Scale, 0.35f, 3.0f));

	// Pitch = -90 points decal local +X straight down (-Z) onto the pitch; Yaw - 90 aligns decal +U (+Y) along YawDeg.
	Decal->DecalSize = FVector(TurfDecalDepthCm, TurfDecalHalfLengthCm * ClampedScale, TurfDecalHalfWidthCm * ClampedScale);
	Decal->SetWorldLocationAndRotation(
		FVector(ClampedX, ClampedY, TurfDecalPlaneZ),
		FRotator(-90.0, YawDeg - 90.0, 0.0));
	Decal->SortOrder = NextSortOrder;
	NextSortOrder = (NextSortOrder % 4096) + 1;
	Decal->SetVisibility(true);
	Decal->MarkRenderStateDirty();

	if (MarkActiveFlags.IsValidIndex(SlotIndex) && MarkActiveFlags[SlotIndex] == 0)
	{
		MarkActiveFlags[SlotIndex] = 1;
		++ActiveMarkCount;
	}
}

void AHurlingTurfShellActor::ClearTurfMarks()
{
	for (int32 Index = 0; Index < DecalPool.Num(); ++Index)
	{
		if (UDecalComponent* Decal = DecalPool[Index])
		{
			Decal->SetVisibility(false);
			Decal->SetWorldLocation(FVector(0.0, 0.0, -500.0));
			Decal->MarkRenderStateDirty();
		}
		if (MarkActiveFlags.IsValidIndex(Index))
		{
			MarkActiveFlags[Index] = 0;
		}
	}
	ActiveMarkCount = 0;
	NextMarkIndex = 0;
	NextSortOrder = 1;
}
