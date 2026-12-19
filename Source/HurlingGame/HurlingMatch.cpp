#include "HurlingMatch.h"

#include "HurlBeAProTuning.h"

void HurlingMatch::FOptions::Adjust(ESetupRow Row, int32 Direction)
{
	const auto Wrap = [Direction](int32 Value, int32 Count) { return (Value + Direction + Count) % Count; };
	switch (Row)
	{
	case ESetupRow::Home:
	case ESetupRow::Away:
	{
		const bool bHome = Row == ESetupRow::Home;
		int32& Selected = bHome ? Home : Away;
		do
		{
			Selected = Wrap(Selected, UE_ARRAY_COUNT(Clubs));
		} while (Selected == ClubIndex(!bHome));
		break;
	}
	case ESetupRow::Length: HalfLength = Wrap(HalfLength, UE_ARRAY_COUNT(HalfLengths)); break;
	case ESetupRow::Difficulty:
		Difficulty = static_cast<EDifficulty>(Wrap(static_cast<int32>(Difficulty), static_cast<int32>(EDifficulty::Count)));
		break;
	case ESetupRow::Mode:
	{
		// Team play, then Be a Pro as each outfield shirt in turn.
		const UHurlBeAProTuning& Pro = UHurlBeAProTuning::GetDefault();
		const int32 Choices = Pro.MaxShirtNumber - Pro.MinShirtNumber + 2;
		const int32 Current = bBeAPro ? FMath::Clamp(ProShirt, Pro.MinShirtNumber, Pro.MaxShirtNumber) - Pro.MinShirtNumber + 1 : 0;
		const int32 Next = Wrap(Current, Choices);
		bBeAPro = Next > 0;
		if (bBeAPro)
		{
			ProShirt = Pro.MinShirtNumber + Next - 1;
		}
		break;
	}
	default: break;
	}
}

FString HurlingMatch::PlayerName(int32 Club, int32 ShirtNumber)
{
	static const TCHAR* const First[] = {TEXT("Aidan"), TEXT("Cian"), TEXT("Dara"), TEXT("Eoin"), TEXT("Finn"),
		TEXT("Jack"), TEXT("Liam"), TEXT("Niall"), TEXT("Oisin"), TEXT("Ronan"), TEXT("Sean"), TEXT("Tom")};
	static const TCHAR* const Last[] = {TEXT("Bell"), TEXT("Byrne"), TEXT("Cahill"), TEXT("Carroll"), TEXT("Casey"),
		TEXT("Clancy"), TEXT("Crowley"), TEXT("Daly"), TEXT("Doyle"), TEXT("Dunne"), TEXT("Flynn"), TEXT("Hogan"),
		TEXT("Kane"), TEXT("Kelly"), TEXT("Keogh"), TEXT("Moran"), TEXT("Nash"), TEXT("Quinn"), TEXT("Ryan"),
		TEXT("Shaw"), TEXT("Smyth"), TEXT("Walsh"), TEXT("Ward"), TEXT("White")};
	const int32 Index = FMath::Clamp(ShirtNumber, 1, TeamSize) - 1;
	const int32 Team = FMath::Max(Club, 0);
	return FString::Printf(TEXT("%s %s"), First[(Index + Team * 3) % UE_ARRAY_COUNT(First)],
		Last[(Index + Team * 7) % UE_ARRAY_COUNT(Last)]);
}
