#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "HurlPlayerShared.h"
#include "HurlPlayerPart.generated.h"

class AHurlingPlayer;

/**
 * Base of AHurlingPlayer's behaviour parts. A part is a default subobject of its hurler with no tick and no lifecycle hooks:
 * AHurlingPlayer::Tick calls into it. Part bodies reach the hurler through Hurler(), never another part.
 */
UCLASS(Abstract, Within=HurlingPlayer)
class UHurlPlayerPart : public UActorComponent
{
	GENERATED_BODY()

public:
	UHurlPlayerPart();

	AHurlingPlayer& GetHurler() const;

protected:
	AHurlingPlayer& Hurler() { return GetHurler(); }
	const AHurlingPlayer& Hurler() const { return GetHurler(); }

	using ESwing = EHurlSwing;

	static constexpr float StrikeClipRate = HurlPlayerShared::StrikeClipRate;
	static constexpr float RunSpeed = HurlPlayerShared::RunSpeed;
	static constexpr float SprintSpeed = HurlPlayerShared::SprintSpeed;
	static constexpr double StickDeadZone = HurlPlayerShared::StickDeadZone;
	static constexpr double HandPassRange = HurlPlayerShared::HandPassRange;
	static constexpr float StrikeRate = HurlPlayerShared::StrikeRate;
	static constexpr float HandPassContact = HurlPlayerShared::HandPassContact;
	static constexpr float HandPassFollow = HurlPlayerShared::HandPassFollow;
	static constexpr float HandPassEnd = HurlPlayerShared::HandPassEnd;
	static constexpr float SavePoseDuration = HurlPlayerShared::SavePoseDuration;
	static constexpr float RunStrikeSpeed = HurlPlayerShared::RunStrikeSpeed;
	static inline const FName& CarrySocket = HurlPlayerShared::CarrySocket;
	static inline const FName& GripSocket = HurlPlayerShared::GripSocket;
	static inline const FName& BasSocket = HurlPlayerShared::BasSocket;

	static FVector Planar(const FVector& V) { return HurlPlayerShared::Planar(V); }
	static FVector2D ShapeStick(const FVector2D& S) { return HurlPlayerShared::ShapeStick(S); }
	static float ArrivalStrength(double D) { return HurlPlayerShared::ArrivalStrength(D); }
	static double Ease(double T, double D) { return HurlPlayerShared::Ease(T, D); }
	static float StrikeReadyPose(EHurlerClip C, float P) { return HurlPlayerShared::StrikeReadyPose(C, P); }
	static EHurlerClip PickStrike(bool bPass, bool bClear, bool bGoal, bool bRun) { return HurlPlayerShared::PickStrike(bPass, bClear, bGoal, bRun); }
	static const HurlPlayerShared::FSoloTiming& SoloTiming() { return HurlPlayerShared::SoloTiming(); }
};
