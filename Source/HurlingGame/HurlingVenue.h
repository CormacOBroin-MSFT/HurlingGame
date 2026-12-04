#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Misc/PackageName.h"
#include "UObject/UObjectGlobals.h"

// Helpers for the authored venue kit (stadium, pitch, goals, crowd) that the Ashfield asset tools import under
// /Game/Ashfield/<Folder>/. Every piece is optional: the game keeps its procedural stand-ins until the real asset exists.
namespace HurlingVenue
{
	// Loads an optional authored asset at runtime, quietly returning null when it has not been imported.
	template <typename AssetType>
	AssetType* TryLoad(const FString& Folder, const FString& Name)
	{
		const FString Package = FString::Printf(TEXT("/Game/Ashfield/%s/%s"), *Folder, *Name);
		if (!FPackageName::DoesPackageExist(Package))
		{
			return nullptr;
		}
		return LoadObject<AssetType>(nullptr, *FString::Printf(TEXT("%s.%s"), *Package, *Name), nullptr,
			LOAD_Quiet | LOAD_NoWarn);
	}

	// Reads Content/Ashfield/Data/<File>, the JSON that the asset tools write next to the imported meshes.
	TSharedPtr<FJsonObject> ReadData(const FString& File);

	// A JSON array of three numbers, such as a location or a direction.
	bool ReadVector(const FJsonObject& Object, const TCHAR* Field, FVector& Out);
}
