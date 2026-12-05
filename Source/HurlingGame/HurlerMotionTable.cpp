#include "HurlerMotionTable.h"

namespace
{
	struct FHurlerEventRow { EHurlerClip Clip; const TCHAR* Name; float Time; };
	struct FHurlerPointRow { EHurlerClip Clip; float X, Y, Z; };
	struct FHurlerSpeedRow { EHurlerClip Clip; float Speed; };
	struct FHurlerTravelRow { EHurlerClip Clip; TConstArrayView<HurlerMotion::FTravelKey> Keys; };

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

TOptional<FVector> HurlerMotion::TossPoint(EHurlerClip Clip)
{
	for (const FHurlerPointRow& Row : GHurlerTosses)
	{
		if (Row.Clip == Clip && Clip != EHurlerClip::None)
		{
			return FVector(Row.X, Row.Y, Row.Z);
		}
	}
	return {};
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

TConstArrayView<HurlerMotion::FTravelKey> HurlerMotion::StrikeTravel(EHurlerClip Clip)
{
	for (const FHurlerTravelRow& Row : GHurlerTravel)
	{
		if (Row.Clip == Clip)
		{
			return Row.Keys;
		}
	}
	return {};
}

float HurlerMotion::TravelDistance(TConstArrayView<FTravelKey> Keys, float Time, float* Speed)
{
	if (Speed)
	{
		*Speed = 0.f;
	}
	for (int32 I = 1; I < Keys.Num(); ++I)
	{
		const auto& A = Keys[I - 1];
		const auto& B = Keys[I];
		if (Time <= B.Time)
		{
			const float Span = B.Time - A.Time;
			const float Alpha = FMath::Clamp((Time - A.Time) / Span, 0.f, 1.f);
			if (Speed)
			{
				*Speed = FMath::CubicInterpDerivative(A.Distance, A.Speed * Span, B.Distance, B.Speed * Span, Alpha) / Span;
			}
			return FMath::CubicInterp(A.Distance, A.Speed * Span, B.Distance, B.Speed * Span, Alpha);
		}
	}
	return Keys.IsEmpty() ? 0.f : Keys.Last().Distance;
}
