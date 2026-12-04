#pragma once

#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

namespace HurlingVisuals
{
	template <typename AssetType>
	AssetType* Find(const TCHAR* Folder, const TCHAR* Name)
	{
		const FString Path = FString::Printf(TEXT("/Game/Ashfield/%s/%s.%s"), Folder, Name, Name);
		return ConstructorHelpers::FObjectFinder<AssetType>(*Path).Object;
	}

	inline UMaterialInterface* FindTintMaterial()
	{
		static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(
			TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		return Material.Object;
	}

	inline UMaterialInstanceDynamic* Tint(UMaterialInterface* Material, UObject* Owner, FColor Colour)
	{
		UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(Material, Owner);
		Instance->SetVectorParameterValue(TEXT("Color"), FLinearColor::FromSRGBColor(Colour));
		return Instance;
	}
}
