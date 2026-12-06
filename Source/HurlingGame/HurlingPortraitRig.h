#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPortraitRig.generated.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;
class UPointLightComponent;
class USceneCaptureComponent2D;
class USceneComponent;
class USkeletalMesh;
class USkeletalMeshComponent;
class UStaticMeshComponent;
class UTextureRenderTarget2D;

// Off-screen broadcast portrait mini-booth rendering live 3D hurler headshots (Home + Away) into 128x128 RGBA8
// render targets. Captures strictly on demand when an active player's appearance signature changes (zero per-frame GPU cost).
UCLASS()
class AHurlingPortraitRig final : public AActor
{
	GENERATED_BODY()

public:
	static constexpr double StudioZ = -4000.0;
	static constexpr int32 PortraitSize = 128;

	static FVector DefaultStudioLocation() { return FVector(0.0, 0.0, StudioZ); }

	AHurlingPortraitRig();

	void CapturePortrait(bool bHomeSlot, const FColor& Jersey, const FColor& Trim, const FColor& Helmet,
		const FColor& Skin, const FColor& Hair, int32 ShirtNumber, USkeletalMesh* ArchetypeMesh = nullptr);

	UTextureRenderTarget2D* GetPortraitTexture(bool bHomeSlot) const;

protected:
	virtual void BeginPlay() override;

private:
	struct FPortraitSignature
	{
		FColor Jersey = FColor::Black;
		FColor Trim = FColor::Black;
		FColor Helmet = FColor::Black;
		FColor Skin = FColor::Black;
		FColor Hair = FColor::Black;
		int32 ShirtNumber = INDEX_NONE;
		TWeakObjectPtr<USkeletalMesh> Mesh;
		bool bValid = false;

		bool Matches(const FColor& InJersey, const FColor& InTrim, const FColor& InHelmet,
			const FColor& InSkin, const FColor& InHair, int32 InShirtNumber, const USkeletalMesh* InMesh) const
		{
			return bValid && Jersey == InJersey && Trim == InTrim && Helmet == InHelmet
				&& Skin == InSkin && Hair == InHair && ShirtNumber == InShirtNumber && Mesh.Get() == InMesh;
		}
	};

	void EnsureResourcesInitialized();
	void InitializeSlotMaterials();
	void ApplyKitMaterials(bool bHomeSlot, const FColor& Jersey, const FColor& Trim, const FColor& Helmet,
		const FColor& Skin, const FColor& Hair, int32 ShirtNumber);

	UPROPERTY()
	TObjectPtr<USceneComponent> StudioRoot;

	UPROPERTY()
	TObjectPtr<USkeletalMeshComponent> StudioMesh;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> StudioBackdrop;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> KeyLight;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> FillLight;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> RimLight;

	UPROPERTY()
	TObjectPtr<USceneCaptureComponent2D> PortraitCapture;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseTintMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> BackdropMaterial;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> MeshSlotMaterials;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> HomePortraitTarget;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> AwayPortraitTarget;

	FPortraitSignature CachedSignatures[2];
	bool bResourcesInitialized = false;
};
