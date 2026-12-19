#include "HurlPlayerPart.h"

#include "HurlingPlayer.h"

UHurlPlayerPart::UHurlPlayerPart()
{
	PrimaryComponentTick.bCanEverTick = false;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

AHurlingPlayer& UHurlPlayerPart::GetHurler() const
{
	return *GetOuterAHurlingPlayer();
}
