#include "HurlingPracticeMode.h"

#include "Engine/World.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerStart.h"
#include "HurlingGame.h"
#include "HurlingHUD.h"
#include "HurlingPitch.h"
#include "HurlingPlayer.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.h"

AHurlingPracticeMode::AHurlingPracticeMode()
{
	DefaultPawnClass = AHurlingPlayer::StaticClass();
	HUDClass = AHurlingHUD::StaticClass();
}

void AHurlingPracticeMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);

	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	const AHurlingPitch* Pitch = GetWorld()->SpawnActor<AHurlingPitch>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
	const FVector Mark = HurlingPractice::StartTransform().GetLocation();
	const APlayerStart* PlayerStart = GetWorld()->SpawnActor<APlayerStart>(Mark, FRotator::ZeroRotator, Spawn);
	Sliotar = GetWorld()->SpawnActor<AHurlingSliotar>(Mark, FRotator::ZeroRotator, Spawn);
	if (!Pitch || !PlayerStart || !Sliotar)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("Failed to spawn the practice stadium, starting mark, or sliotar."));
	}
}

void AHurlingPracticeMode::RestartPlayer(AController* NewPlayer)
{
	RestartPlayerAtTransform(NewPlayer, HurlingPractice::StartTransform());
	if (NewPlayer && NewPlayer->GetPawn())
	{
		NewPlayer->SetControlRotation(FRotator(HurlingPractice::ViewPitch, 0, 0));
	}
}
