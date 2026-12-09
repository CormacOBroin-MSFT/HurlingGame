#include "HurlingBallWarper.h"

#include "BoneContainer.h"
#include "HurlingMotionMatcher.h"

namespace
{
	FCompactPoseBoneIndex FindWarpBone(const FBoneContainer& Bones, const TCHAR* Name)
	{
		const int32 MeshIndex = Bones.GetPoseBoneIndexForBoneName(FName(Name));
		return MeshIndex == INDEX_NONE
			? FCompactPoseBoneIndex(INDEX_NONE)
			: Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex));
	}

	FVector EvaluateBallPosition(const FVector& BallPos, const FVector& BallVel, double GravityZ, double TimeSec)
	{
		return BallPos + BallVel * TimeSec + FVector(0.0, 0.0, 0.5 * GravityZ * TimeSec * TimeSec);
	}
}

namespace HurlingBallWarper
{
	bool PredictBallIntercept(
		const FVector& BallPos,
		const FVector& BallVel,
		float GravityZ,
		const FVector& PlayerPos,
		float ReachRadius,
		FVector& OutInterceptWorld,
		float& OutTimeToIntercept,
		const FVector& PlayerVel,
		float MinHorizonSec,
		float MaxHorizonSec)
	{
		const double MinT = static_cast<double>(FMath::Max(MinHorizonSec, 0.f));
		const double MaxT = static_cast<double>(FMath::Max(MaxHorizonSec, static_cast<float>(MinT)));
		const double Grav = static_cast<double>(GravityZ);

		auto DistSqAt = [&](double TimeSec) -> double
		{
			const FVector BallAtT = EvaluateBallPosition(BallPos, BallVel, Grav, TimeSec);
			const FVector PlayerAtT = PlayerPos + PlayerVel * TimeSec;
			return (BallAtT - PlayerAtT).SizeSquared();
		};

		constexpr int32 CoarseSteps = 16;
		double BestT = MinT;
		double BestDistSq = DistSqAt(MinT);
		const double Span = MaxT - MinT;

		if (Span > 1e-4)
		{
			const double Step = Span / static_cast<double>(CoarseSteps);
			for (int32 Index = 1; Index <= CoarseSteps; ++Index)
			{
				const double SampleT = MinT + Step * static_cast<double>(Index);
				const double SampleDistSq = DistSqAt(SampleT);
				if (SampleDistSq < BestDistSq)
				{
					BestDistSq = SampleDistSq;
					BestT = SampleT;
				}
			}

			// Golden-section refinement around the best coarse bracket for sub-millisecond intercept accuracy.
			double LeftT = FMath::Max(MinT, BestT - Step);
			double RightT = FMath::Min(MaxT, BestT + Step);
			constexpr double InvPhi = 0.6180339887498948482;
			double C = RightT - (RightT - LeftT) * InvPhi;
			double D = LeftT + (RightT - LeftT) * InvPhi;
			double Fc = DistSqAt(C);
			double Fd = DistSqAt(D);

			for (int32 Iter = 0; Iter < 12; ++Iter)
			{
				if (Fc < Fd)
				{
					RightT = D;
					D = C;
					Fd = Fc;
					C = RightT - (RightT - LeftT) * InvPhi;
					Fc = DistSqAt(C);
				}
				else
				{
					LeftT = C;
					C = D;
					Fc = Fd;
					D = LeftT + (RightT - LeftT) * InvPhi;
					Fd = DistSqAt(D);
				}
			}

			const double RefinedT = 0.5 * (LeftT + RightT);
			const double RefinedDistSq = DistSqAt(RefinedT);
			if (RefinedDistSq < BestDistSq)
			{
				BestDistSq = RefinedDistSq;
				BestT = RefinedT;
			}
		}

		OutTimeToIntercept = static_cast<float>(BestT);
		OutInterceptWorld = EvaluateBallPosition(BallPos, BallVel, Grav, BestT);

		const double Reach = static_cast<double>(FMath::Max(ReachRadius, 0.f));
		return BestDistSq <= Reach * Reach;
	}

	float EvaluateReachBellWeight(float CurrentTime, float ContactTime, float WindowHalfWidth)
	{
		const float HalfWidth = FMath::Max(WindowHalfWidth, 0.02f);
		const float Norm = FMath::Abs(CurrentTime - ContactTime) / HalfWidth;
		if (Norm >= 1.f)
		{
			return 0.f;
		}
		const float Complement = 1.f - Norm;
		return Complement * Complement * (3.f - 2.f * Complement);
	}

	FHurlingReachWarp BuildReachWarp(
		const FVector& InterceptWorld,
		const FTransform& ComponentToWorld,
		EHurlingReachLimb Limb,
		float CurrentTime,
		float ContactTime,
		float WeightScale,
		float WindowHalfWidth,
		float MaxWarpCm,
		const FVector& EndEffectorOffsetCS,
		bool bAutoHurleyBasOffset)
	{
		FHurlingReachWarp Warp;
		Warp.bActive = true;
		Warp.Limb = Limb;
		Warp.TargetCS = ComponentToWorld.InverseTransformPosition(InterceptWorld);
		Warp.EndEffectorOffsetCS = EndEffectorOffsetCS;
		Warp.bAutoHurleyBasOffset = bAutoHurleyBasOffset;
		Warp.CurrentTime = CurrentTime;
		Warp.ContactTime = ContactTime;
		Warp.WindowHalfWidth = FMath::Max(WindowHalfWidth, 0.02f);
		Warp.MaxWarpCm = FMath::Clamp(MaxWarpCm, 0.f, HardMaxWarpCm);
		Warp.WeightScale = FMath::Clamp(WeightScale, 0.f, 1.f);
		return Warp;
	}

	bool ApplyBallReachWarp(FCompactPose& Pose, const FBoneContainer& Bones, const FHurlingReachWarp& Warp)
	{
		if (!Warp.bActive || Pose.GetNumBones() == 0)
		{
			return false;
		}

		const float BellWeight = EvaluateReachBellWeight(Warp.CurrentTime, Warp.ContactTime, Warp.WindowHalfWidth);
		const float EffectiveWeight = FMath::Clamp(BellWeight * Warp.WeightScale, 0.f, 1.f);
		if (EffectiveWeight <= UE_KINDA_SMALL_NUMBER)
		{
			return false;
		}

		const bool bLeft = Warp.Limb == EHurlingReachLimb::LeftHand;
		const FCompactPoseBoneIndex Clavicle = FindWarpBone(Bones, bLeft ? TEXT("clavicle_l") : TEXT("clavicle_r"));
		const FCompactPoseBoneIndex UpperArm = FindWarpBone(Bones, bLeft ? TEXT("upperarm_l") : TEXT("upperarm_r"));
		const FCompactPoseBoneIndex LowerArm = FindWarpBone(Bones, bLeft ? TEXT("lowerarm_l") : TEXT("lowerarm_r"));
		const FCompactPoseBoneIndex Hand = FindWarpBone(Bones, bLeft ? TEXT("hand_l") : TEXT("hand_r"));

		if (UpperArm.GetInt() == INDEX_NONE || LowerArm.GetInt() == INDEX_NONE || Hand.GetInt() == INDEX_NONE)
		{
			return false;
		}

		FCSPose<FCompactPose> CSPose;
		CSPose.InitPose(Pose);

		const FVector AnimHandPos = CSPose.GetComponentSpaceTransform(Hand).GetLocation();
		FVector EndOffset = Warp.EndEffectorOffsetCS;
		if (!bLeft && Warp.bAutoHurleyBasOffset && EndOffset.IsNearlyZero())
		{
			const FCompactPoseBoneIndex HurleyBas = FindWarpBone(Bones, TEXT("hurley_bas_r"));
			if (HurleyBas.GetInt() != INDEX_NONE)
			{
				EndOffset = CSPose.GetComponentSpaceTransform(HurleyBas).GetLocation() - AnimHandPos;
			}
		}

		const FVector DesiredHandPos = Warp.TargetCS - EndOffset;
		const double MaxWarp = static_cast<double>(FMath::Clamp(Warp.MaxWarpCm, 0.f, HardMaxWarpCm));
		const FVector ClampedDelta = (DesiredHandPos - AnimHandPos).GetClampedToMaxSize(MaxWarp);
		if (ClampedDelta.SizeSquared() < 1e-4)
		{
			return false;
		}

		// Subtle clavicle anticipation so extended reaches keep natural shoulder posture.
		if (Clavicle.GetInt() != INDEX_NONE)
		{
			FTransform ClavTM = CSPose.GetComponentSpaceTransform(Clavicle);
			const FVector ClavPos = ClavTM.GetLocation();
			const FVector OldArmVec = (AnimHandPos - ClavPos).GetSafeNormal();
			const FVector NewArmVec = (AnimHandPos + ClampedDelta - ClavPos).GetSafeNormal();
			if (!OldArmVec.IsNearlyZero() && !NewArmVec.IsNearlyZero())
			{
				const FQuat FullSwing = FQuat::FindBetweenNormals(OldArmVec, NewArmVec);
				const double MaxClavRad = FMath::DegreesToRadians(8.0);
				FVector SwingAxis;
				double SwingAngle = 0.0;
				FullSwing.ToAxisAndAngle(SwingAxis, SwingAngle);
				const double ClavAngle = FMath::Clamp(SwingAngle * 0.18 * static_cast<double>(EffectiveWeight), -MaxClavRad, MaxClavRad);
				if (FMath::Abs(ClavAngle) > 1e-4)
				{
					ClavTM.SetRotation((FQuat(SwingAxis, ClavAngle) * ClavTM.GetRotation()).GetNormalized());
					CSPose.SetComponentSpaceTransform(Clavicle, ClavTM);
				}
			}
		}

		const FVector BoundedTarget = AnimHandPos + ClampedDelta;
		// Mesh space: +X is left, -X is right, -Y is back; elbows bend outward-back-down.
		const FVector ElbowPole = FVector(bLeft ? 0.6 : -0.6, -0.65, -0.45).GetSafeNormal();
		if (!HurlingMotionWarp::SolveTwoBoneIKComponentSpace(CSPose, UpperArm, LowerArm, Hand, BoundedTarget,
			ElbowPole, EffectiveWeight, true))
		{
			return false;
		}

		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(CSPose, Pose);
		Pose.NormalizeRotations();
		return true;
	}
}
