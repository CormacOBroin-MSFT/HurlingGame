#include "HurlerMotionTable.h"

namespace
{
	struct FHurlerEventRow { EHurlerClip Clip; const TCHAR* Name; float Time; };
	struct FHurlerPointRow { EHurlerClip Clip; float X, Y, Z; };
	struct FHurlerSpeedRow { EHurlerClip Clip; float Speed; };

#include "HurlerMotionTable.inl"
}

float HurlerMotion::EventTime(EHurlerClip Clip, const TCHAR* Event, float Default)
{
	for (const FHurlerEventRow& Row : GHurlerEvents)
	{
		if (Row.Clip == Clip && FCString::Strcmp(Row.Name, Event) == 0)
		{
			return Row.Time;
		}
	}
	return Default;
}

FVector HurlerMotion::ContactPoint(EHurlerClip Clip, const FVector& Default)
{
	for (const FHurlerPointRow& Row : GHurlerPoints)
	{
		if (Row.Clip == Clip)
		{
			return FVector(Row.X, Row.Y, Row.Z);
		}
	}
	return Default;
}

float HurlerMotion::LoopSpeed(EHurlerClip Clip)
{
	for (const FHurlerSpeedRow& Row : GHurlerSpeeds)
	{
		if (Row.Clip == Clip)
		{
			return Row.Speed;
		}
	}
	return 0.f;
}
