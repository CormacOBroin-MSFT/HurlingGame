#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "HurlMetaHumanProtoCharacter.generated.h"

UCLASS()
class UHurlMetaHumanProtoLib : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
#if WITH_EDITOR
	// Builds, compiles, and saves /Game/MetaHumans/ABP_MetaHuman_Retarget_Ref.uasset headlessly.
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|MetaHuman")
	static bool BuildAndSaveMetaHumanRetargetABP();
#endif
};
