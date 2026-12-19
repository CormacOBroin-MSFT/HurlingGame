#pragma once

#include "CoreMinimal.h"
#include "HurlerAnim.h"
#include "HurlerMotionTable.h"

/** The hurler's swing in progress or queued (was AHurlingPlayer::ESwing). */
enum class EHurlSwing : uint8 { None, Pass, Shot, Clearance };

/** Constants and helpers shared by AHurlingPlayer and its parts (UHurlPlayerPart re-exports them at class scope). */
namespace HurlPlayerShared
{
	inline constexpr float StrikeClipRate = 1.65f;
	inline constexpr float RunSpeed = 560.f;
	inline constexpr float SprintSpeed = 770.f;
	inline constexpr double StickDeadZone = 0.18;
	inline constexpr double HandPassRange = 1250.0;
	inline constexpr float StrikeRate = StrikeClipRate;
	inline constexpr float HandPassContact = .17f;
	inline constexpr float HandPassFollow = .33f;
	inline constexpr float HandPassEnd = .58f;
	inline constexpr float SavePoseDuration = .66f;
	inline constexpr float RunStrikeSpeed = 260.f;
	inline const FName CarrySocket(TEXT("ball_carry_l"));
	inline const FName GripSocket(TEXT("hurley_grip_r"));
	inline const FName BasSocket(TEXT("hurley_bas_r"));

	struct FSoloTiming
	{
		float Release = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("release"), .08f);
		float Balance = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("balance"), .23f);
		float Catch = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("catch"), .48f);
		float End = HurlerMotion::EventTime(EHurlerClip::SoloRun, TEXT("end"), .60f);
	};

	inline const FSoloTiming& SoloTiming()
	{
		static const FSoloTiming Timing;
		return Timing;
	}

	inline FVector2D ShapeStick(const FVector2D& RawStick)
	{
		const double Length = RawStick.Size();
		if (Length <= StickDeadZone)
		{
			return FVector2D::ZeroVector;
		}
		const double Travel = (FMath::Min(Length, 1.0) - StickDeadZone) / (1.0 - StickDeadZone);
		return RawStick * (Travel * FMath::Sqrt(Travel) / Length);
	}

	inline FVector Planar(const FVector& Vector)
	{
		return FVector(Vector.X, Vector.Y, 0);
	}

	/** Steering strength toward an AI destination: full from 1.5 m out, easing to a stop on it. */
	inline float ArrivalStrength(double DistCm)
	{
		return static_cast<float>(FMath::Clamp((DistCm - 24.0) / 130.0, 0.0, 1.0));
	}

	inline double Ease(double Time, double Duration)
	{
		const double Alpha = FMath::Clamp(Time / Duration, 0.0, 1.0);
		return Alpha * Alpha * (3.0 - 2.0 * Alpha);
	}

	inline float StrikeReadyPose(EHurlerClip Clip, float Power)
	{
		// Tease the wind-up without scrubbing past the load step or the start of the toss.
		return .35f * HurlerMotion::EventTime(Clip, TEXT("windup_peak"), .18f) * Ease(Power, 1.f);
	}

	inline EHurlerClip PickStrike(bool bPass, bool bClear, bool bGoal, bool bRun)
	{
		if (bPass)
		{
			return bRun ? EHurlerClip::StrikePassRun : EHurlerClip::StrikePassStand;
		}
		if (bClear)
		{
			return bRun ? EHurlerClip::StrikeClearRun : EHurlerClip::StrikeClearStand;
		}
		return bGoal ? (bRun ? EHurlerClip::StrikeGoalRun : EHurlerClip::StrikeGoalStand)
			: (bRun ? EHurlerClip::StrikePointRun : EHurlerClip::StrikePointStand);
	}
}
