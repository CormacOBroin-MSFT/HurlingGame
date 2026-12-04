#include "HurlingVenue.h"

#include "HurlingGame.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

TSharedPtr<FJsonObject> HurlingVenue::ReadData(const FString& File)
{
	const FString Path = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Ashfield/Data"), File);
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		return nullptr;
	}
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		UE_LOG(LogHurlingGame, Warning, TEXT("Venue data %s is not valid JSON."), *Path);
		return nullptr;
	}
	return Root;
}

bool HurlingVenue::ReadVector(const FJsonObject& Object, const TCHAR* Field, FVector& Out)
{
	const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
	if (!Object.TryGetArrayField(Field, Values) || Values->Num() != 3)
	{
		return false;
	}
	Out = FVector((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber(), (*Values)[2]->AsNumber());
	return true;
}
