#include "HurlCameraMetrics.h"

#include "HurlPlayerCameraManager.h"

namespace
{
	FVector SamplePositionAt(const TArray<FHurlCameraTelemetrySample>& Samples, int32 SegStart, int32 SegEnd, double TimeSec)
	{
		if (TimeSec <= Samples[SegStart].TimeSec)
		{
			return Samples[SegStart].Location;
		}
		if (TimeSec >= Samples[SegEnd - 1].TimeSec)
		{
			return Samples[SegEnd - 1].Location;
		}
		int32 Lo = SegStart;
		int32 Hi = SegEnd - 1;
		while (Lo + 1 < Hi)
		{
			const int32 Mid = (Lo + Hi) / 2;
			if (Samples[Mid].TimeSec <= TimeSec)
			{
				Lo = Mid;
			}
			else
			{
				Hi = Mid;
			}
		}
		const double Span = Samples[Hi].TimeSec - Samples[Lo].TimeSec;
		const double Alpha = Span > UE_SMALL_NUMBER ? FMath::Clamp((TimeSec - Samples[Lo].TimeSec) / Span, 0.0, 1.0) : 0.0;
		return FMath::Lerp(Samples[Lo].Location, Samples[Hi].Location, Alpha);
	}

	FQuat SampleQuatAt(const TArray<FHurlCameraTelemetrySample>& Samples, int32 SegStart, int32 SegEnd, double TimeSec, const FQuat& RefQuat)
	{
		auto AlignedQuat = [&RefQuat](const FRotator& Rot) -> FQuat
		{
			FQuat Q = Rot.Quaternion().GetNormalized();
			if ((Q | RefQuat) < 0.0)
			{
				Q = -Q;
			}
			return Q;
		};

		if (TimeSec <= Samples[SegStart].TimeSec)
		{
			return AlignedQuat(Samples[SegStart].Rotation);
		}
		if (TimeSec >= Samples[SegEnd - 1].TimeSec)
		{
			return AlignedQuat(Samples[SegEnd - 1].Rotation);
		}
		int32 Lo = SegStart;
		int32 Hi = SegEnd - 1;
		while (Lo + 1 < Hi)
		{
			const int32 Mid = (Lo + Hi) / 2;
			if (Samples[Mid].TimeSec <= TimeSec)
			{
				Lo = Mid;
			}
			else
			{
				Hi = Mid;
			}
		}
		const double Span = Samples[Hi].TimeSec - Samples[Lo].TimeSec;
		const double Alpha = Span > UE_SMALL_NUMBER ? FMath::Clamp((TimeSec - Samples[Lo].TimeSec) / Span, 0.0, 1.0) : 0.0;
		const FQuat QA = AlignedQuat(Samples[Lo].Rotation);
		const FQuat QB = AlignedQuat(Samples[Hi].Rotation);
		FQuat Blended = FQuat::Slerp(QA, QB, Alpha).GetNormalized();
		if ((Blended | RefQuat) < 0.0)
		{
			Blended = -Blended;
		}
		return Blended;
	}

	// Exact continuous 0.25 s centred quadratic Savitzky-Golay low-pass over [CenterT - H, CenterT + H]:
	//   w(u) = (9 / (8 H)) * (1 - 5 u^2 / (3 H^2)),   u = t - CenterT in [-H, H].
	// Passes smooth 0-3 Hz intentional camera pans/accelerations (p''(t)) with zero quadratic
	// curvature bias while rejecting >= 4 Hz judder, capsule stepping, velocity noise, and snaps,
	// and stays analytically identical across 30 / 60 / 144 fps via exact piecewise-linear integration.
	void ComputeCentredLowPass(
		const TArray<FHurlCameraTelemetrySample>& Samples,
		int32 SegStart,
		int32 SegEnd,
		double CenterT,
		double HalfWindowSec,
		const FQuat& RefQuat,
		FVector& OutLowPassPos,
		FQuat& OutLowPassQuat)
	{
		const double H = HalfWindowSec;
		if (H <= UE_SMALL_NUMBER)
		{
			OutLowPassPos = SamplePositionAt(Samples, SegStart, SegEnd, CenterT);
			OutLowPassQuat = SampleQuatAt(Samples, SegStart, SegEnd, CenterT, RefQuat);
			return;
		}
		const double T0 = CenterT - H;
		const double T1 = CenterT + H;
		const double InvH2 = 1.0 / (H * H);
		const double Scale = 9.0 / (8.0 * H);

		auto W0Prim = [Scale, InvH2](double U) -> double
		{
			return Scale * (U - (5.0 / 9.0) * InvH2 * U * U * U);
		};
		auto W1Prim = [Scale, InvH2](double U) -> double
		{
			const double U2 = U * U;
			return Scale * (0.5 * U2 - (5.0 / 12.0) * InvH2 * U2 * U2);
		};

		int32 Idx = SegStart;
		while (Idx < SegEnd && Samples[Idx].TimeSec <= T0)
		{
			++Idx;
		}

		double PrevT = T0;
		FVector PrevPos = SamplePositionAt(Samples, SegStart, SegEnd, T0);
		FQuat PrevQ = SampleQuatAt(Samples, SegStart, SegEnd, T0, RefQuat);

		FVector PosLP = FVector::ZeroVector;
		double Qx = 0.0, Qy = 0.0, Qz = 0.0, Qw = 0.0;

		auto AccumSegment = [&](double NextT, const FVector& NextPos, const FQuat& NextQ)
		{
			const double Span = NextT - PrevT;
			if (Span > UE_SMALL_NUMBER)
			{
				const double U0 = PrevT - CenterT;
				const double U1 = NextT - CenterT;
				const double IntW0 = W0Prim(U1) - W0Prim(U0);
				const double IntW1 = W1Prim(U1) - W1Prim(U0);
				// Linear interpolant on [U0, U1]: f(u) = (1 - s) f0 + s f1, s = (u - U0) / Span.
				// => integral w(u) f(u) du = f0 * ((U1 * IntW0 - IntW1) / Span) + f1 * ((IntW1 - U0 * IntW0) / Span).
				const double C0 = (U1 * IntW0 - IntW1) / Span;
				const double C1 = (IntW1 - U0 * IntW0) / Span;

				PosLP += PrevPos * C0 + NextPos * C1;
				Qx += PrevQ.X * C0 + NextQ.X * C1;
				Qy += PrevQ.Y * C0 + NextQ.Y * C1;
				Qz += PrevQ.Z * C0 + NextQ.Z * C1;
				Qw += PrevQ.W * C0 + NextQ.W * C1;
			}
			PrevT = NextT;
			PrevPos = NextPos;
			PrevQ = NextQ;
		};

		while (Idx < SegEnd && Samples[Idx].TimeSec < T1)
		{
			FQuat CurQ = Samples[Idx].Rotation.Quaternion().GetNormalized();
			if ((CurQ | RefQuat) < 0.0)
			{
				CurQ = -CurQ;
			}
			AccumSegment(Samples[Idx].TimeSec, Samples[Idx].Location, CurQ);
			++Idx;
		}

		const FVector EndPos = SamplePositionAt(Samples, SegStart, SegEnd, T1);
		const FQuat EndQ = SampleQuatAt(Samples, SegStart, SegEnd, T1, RefQuat);
		AccumSegment(T1, EndPos, EndQ);

		OutLowPassPos = PosLP;
		FQuat MeanQ(Qx, Qy, Qz, Qw);
		if (MeanQ.SizeSquared() > UE_SMALL_NUMBER)
		{
			MeanQ.Normalize();
			OutLowPassQuat = MeanQ;
		}
		else
		{
			OutLowPassQuat = RefQuat;
		}
	}

	bool IsNearCut(const TArray<FHurlCameraTelemetrySample>& Samples, double TimeSec, double CutGuardSec)
	{
		for (const FHurlCameraTelemetrySample& S : Samples)
		{
			if (S.bCut && FMath::Abs(S.TimeSec - TimeSec) <= CutGuardSec)
			{
				return true;
			}
		}
		return false;
	}

	bool SampleNonCutLocationAt(const TArray<FHurlCameraTelemetrySample>& Samples, double TimeSec, FVector& OutLoc)
	{
		if (Samples.Num() < 2 || TimeSec < Samples[0].TimeSec || TimeSec > Samples.Last().TimeSec)
		{
			return false;
		}
		int32 Lo = 0;
		int32 Hi = Samples.Num() - 1;
		while (Lo + 1 < Hi)
		{
			const int32 Mid = (Lo + Hi) / 2;
			if (Samples[Mid].TimeSec <= TimeSec)
			{
				Lo = Mid;
			}
			else
			{
				Hi = Mid;
			}
		}
		if (Samples[Lo].bCut || Samples[Hi].bCut)
		{
			return false;
		}
		const double Span = Samples[Hi].TimeSec - Samples[Lo].TimeSec;
		const double Alpha = Span > UE_SMALL_NUMBER ? FMath::Clamp((TimeSec - Samples[Lo].TimeSec) / Span, 0.0, 1.0) : 0.0;
		OutLoc = FMath::Lerp(Samples[Lo].Location, Samples[Hi].Location, Alpha);
		return true;
	}
}

FString FHurlCameraMetricsReport::ToSummaryString() const
{
	return FString::Printf(
		TEXT("samples=%d/%d posJitter=%.3fcm RMS (max %.3fcm) rotJitter=%.4fdeg RMS (max %.4fdeg) rev=%.2f/min (%d) ballSafe=%.2f%% playerSafe=%.2f%% fov=[%.1f..%.1f] playerH=%.1f%%(min %.1f%%) replayC60=%.2f%% minClear=%.1fcm"),
		InPlayNonCutSamples, TotalSamples,
		PositionJitterRmsCm, PositionJitterMaxCm,
		RotationJitterRmsDeg, RotationJitterMaxDeg,
		DirectionReversalsPerMin, DirectionReversalFrames,
		BallSafeFramePct, PlayerSafeFramePct,
		MinFovDeg, MaxFovDeg,
		MeanPlayerScreenHeightFrac * 100.f, MinPlayerScreenHeightFrac * 100.f,
		ReplaySubjectCentral60Pct, ReplayMinOccluderClearanceCm);
}

bool HurlCameraMetrics::IsInsideSafeFrame(const FVector2D& UV, bool bInFront, double InnerFrac)
{
	if (!bInFront)
	{
		return false;
	}
	const double Margin = 0.5 * (1.0 - FMath::Clamp(InnerFrac, 0.0, 1.0));
	return UV.X >= Margin && UV.X <= (1.0 - Margin) && UV.Y >= Margin && UV.Y <= (1.0 - Margin);
}

FHurlCameraMetricsReport HurlCameraMetrics::Evaluate(const TArray<FHurlCameraTelemetrySample>& Samples, bool bReplayMode)
{
	FHurlCameraMetricsReport Report;
	Report.TotalSamples = Samples.Num();
	if (Samples.IsEmpty())
	{
		return Report;
	}

	Report.MinFovDeg = TNumericLimits<float>::Max();
	Report.MaxFovDeg = 0.f;
	Report.MinPlayerScreenHeightFrac = TNumericLimits<float>::Max();
	double PlayerHeightSum = 0.0;
	int32 PlayerHeightSamples = 0;

	double PosErrSqSum = 0.0;
	double RotErrSqSum = 0.0;

	const auto IsEligible = [bReplayMode](const FHurlCameraTelemetrySample& S) -> bool
	{
		return bReplayMode ? S.bReplay : (S.bInPlay && !S.bReplay);
	};

	// Framing & FOV metrics over all eligible non-cut frames.
	for (const FHurlCameraTelemetrySample& S : Samples)
	{
		if (!IsEligible(S) || S.bCut)
		{
			continue;
		}
		++Report.InPlayNonCutSamples;
		Report.MinFovDeg = FMath::Min(Report.MinFovDeg, S.FovDeg);
		Report.MaxFovDeg = FMath::Max(Report.MaxFovDeg, S.FovDeg);
		if (IsInsideSafeFrame(S.BallUV, S.bBallInFront, SafeFrameInnerFrac))
		{
			++Report.BallSafeFrameHits;
		}
		if (IsInsideSafeFrame(S.PlayerUV, S.bPlayerInFront, SafeFrameInnerFrac))
		{
			++Report.PlayerSafeFrameHits;
		}
		if (S.PlayerScreenHeightFrac > 0.f)
		{
			Report.MinPlayerScreenHeightFrac = FMath::Min(Report.MinPlayerScreenHeightFrac, S.PlayerScreenHeightFrac);
			PlayerHeightSum += static_cast<double>(S.PlayerScreenHeightFrac);
			++PlayerHeightSamples;
		}
		if (bReplayMode)
		{
			if (S.bReplaySubjectInCentral60)
			{
				++Report.ReplaySubjectCentral60Hits;
			}
			Report.ReplayMinOccluderClearanceCm = FMath::Min(Report.ReplayMinOccluderClearanceCm, S.ReplayMinOccluderDistCm);
		}
	}

	if (Report.InPlayNonCutSamples > 0)
	{
		Report.BallSafeFramePct = 100.0 * static_cast<double>(Report.BallSafeFrameHits) / static_cast<double>(Report.InPlayNonCutSamples);
		Report.PlayerSafeFramePct = 100.0 * static_cast<double>(Report.PlayerSafeFrameHits) / static_cast<double>(Report.InPlayNonCutSamples);
		Report.ReplaySubjectCentral60Pct = 100.0 * static_cast<double>(Report.ReplaySubjectCentral60Hits) / static_cast<double>(Report.InPlayNonCutSamples);
	}
	else
	{
		Report.MinFovDeg = 0.f;
	}
	if (PlayerHeightSamples > 0)
	{
		Report.MeanPlayerScreenHeightFrac = static_cast<float>(PlayerHeightSum / static_cast<double>(PlayerHeightSamples));
	}
	else
	{
		Report.MinPlayerScreenHeightFrac = 0.f;
	}

	// Partition into contiguous non-cut eligible segments for smoothness & reversal evaluation.
	int32 Cursor = 0;
	while (Cursor < Samples.Num())
	{
		if (!IsEligible(Samples[Cursor]))
		{
			++Cursor;
			continue;
		}
		// Start of a new contiguous segment: a cut frame begins a new segment (it represents the first frame after a cut).
		const int32 SegStart = Cursor;
		int32 SegEnd = Cursor + 1;
		while (SegEnd < Samples.Num() && IsEligible(Samples[SegEnd]) && !Samples[SegEnd].bCut)
		{
			if (Samples[SegEnd].TimeSec <= Samples[SegEnd - 1].TimeSec)
			{
				break;
			}
			++SegEnd;
		}
		Cursor = SegEnd;

		const int32 SegLen = SegEnd - SegStart;
		if (SegLen < 3)
		{
			continue;
		}

		const double SegStartTime = Samples[SegStart].TimeSec;
		const double SegEndTime = Samples[SegEnd - 1].TimeSec;
		Report.TotalNonCutSeconds += FMath::Max(0.0, SegEndTime - SegStartTime);

		// 1. Centred 0.25 s low-pass residual (position & rotation) over interior samples.
		for (int32 I = SegStart; I < SegEnd; ++I)
		{
			const double T = Samples[I].TimeSec;
			if (T - SegStartTime < CentredLowPassHalfWindowSec - 1e-6
				|| SegEndTime - T < CentredLowPassHalfWindowSec - 1e-6)
			{
				continue;
			}
			const FQuat RefQ = Samples[I].Rotation.Quaternion().GetNormalized();
			FVector AvgPos = FVector::ZeroVector;
			FQuat AvgQ = RefQ;
			ComputeCentredLowPass(
				Samples, SegStart, SegEnd,
				T,
				CentredLowPassHalfWindowSec,
				RefQ, AvgPos, AvgQ);

			const double PosErrCm = FVector::Dist(Samples[I].Location, AvgPos);
			const double RotErrDeg = FMath::RadiansToDegrees(static_cast<double>(RefQ.AngularDistance(AvgQ)));

			PosErrSqSum += PosErrCm * PosErrCm;
			RotErrSqSum += RotErrDeg * RotErrDeg;
			Report.PositionJitterMaxCm = FMath::Max(Report.PositionJitterMaxCm, PosErrCm);
			Report.RotationJitterMaxDeg = FMath::Max(Report.RotationJitterMaxDeg, RotErrDeg);
			++Report.SmoothnessEvaluatedSamples;
		}

		// 2. Direction reversals: velocity sign flip on any axis while moving > 5 cm/s.
		for (int32 I = SegStart + 1; I < SegEnd - 1; ++I)
		{
			const double DtPrev = Samples[I].TimeSec - Samples[I - 1].TimeSec;
			const double DtCurr = Samples[I + 1].TimeSec - Samples[I].TimeSec;
			if (DtPrev <= UE_SMALL_NUMBER || DtCurr <= UE_SMALL_NUMBER)
			{
				continue;
			}
			const FVector VPrev = (Samples[I].Location - Samples[I - 1].Location) / DtPrev;
			const FVector VCurr = (Samples[I + 1].Location - Samples[I].Location) / DtCurr;
			const bool bFlipX = (VPrev.X * VCurr.X < 0.0)
				&& FMath::Abs(VPrev.X) > ReversalMinSpeedCmS && FMath::Abs(VCurr.X) > ReversalMinSpeedCmS;
			const bool bFlipY = (VPrev.Y * VCurr.Y < 0.0)
				&& FMath::Abs(VPrev.Y) > ReversalMinSpeedCmS && FMath::Abs(VCurr.Y) > ReversalMinSpeedCmS;
			const bool bFlipZ = (VPrev.Z * VCurr.Z < 0.0)
				&& FMath::Abs(VPrev.Z) > ReversalMinSpeedCmS && FMath::Abs(VCurr.Z) > ReversalMinSpeedCmS;
			if (bFlipX || bFlipY || bFlipZ)
			{
				++Report.DirectionReversalFrames;
			}
		}
	}

	if (Report.SmoothnessEvaluatedSamples > 0)
	{
		Report.PositionJitterRmsCm = FMath::Sqrt(PosErrSqSum / static_cast<double>(Report.SmoothnessEvaluatedSamples));
		Report.RotationJitterRmsDeg = FMath::Sqrt(RotErrSqSum / static_cast<double>(Report.SmoothnessEvaluatedSamples));
	}
	if (Report.TotalNonCutSeconds > UE_SMALL_NUMBER)
	{
		Report.DirectionReversalsPerMin = (static_cast<double>(Report.DirectionReversalFrames) / Report.TotalNonCutSeconds) * 60.0;
	}

	return Report;
}

FHurlPathComparisonResult HurlCameraMetrics::ComparePaths(
	const TArray<FHurlCameraTelemetrySample>& SamplesA,
	const TArray<FHurlCameraTelemetrySample>& SamplesB,
	double CutGuardSec)
{
	FHurlPathComparisonResult Out;
	if (SamplesA.Num() < 2 || SamplesB.Num() < 2)
	{
		return Out;
	}

	const TArray<FHurlCameraTelemetrySample>& Coarse = (SamplesA.Num() <= SamplesB.Num()) ? SamplesA : SamplesB;
	const TArray<FHurlCameraTelemetrySample>& Fine = (SamplesA.Num() <= SamplesB.Num()) ? SamplesB : SamplesA;

	const double OverlapStart = FMath::Max(Coarse[0].TimeSec, Fine[0].TimeSec);
	const double OverlapEnd = FMath::Min(Coarse.Last().TimeSec, Fine.Last().TimeSec);
	double DiffSqSum = 0.0;

	for (const FHurlCameraTelemetrySample& S : Coarse)
	{
		if (S.TimeSec < OverlapStart || S.TimeSec > OverlapEnd || S.bCut)
		{
			continue;
		}
		if (IsNearCut(Coarse, S.TimeSec, CutGuardSec) || IsNearCut(Fine, S.TimeSec, CutGuardSec))
		{
			continue;
		}
		FVector FineLoc = FVector::ZeroVector;
		if (!SampleNonCutLocationAt(Fine, S.TimeSec, FineLoc))
		{
			continue;
		}
		const double DistCm = FVector::Dist(S.Location, FineLoc);
		DiffSqSum += DistCm * DistCm;
		if (DistCm > Out.MaxDiffCm)
		{
			Out.MaxDiffCm = DistCm;
			Out.MaxDiffAtTimeSec = S.TimeSec;
		}
		++Out.ComparedSamples;
	}

	if (Out.ComparedSamples > 0)
	{
		Out.RmsDiffCm = FMath::Sqrt(DiffSqSum / static_cast<double>(Out.ComparedSamples));
	}
	return Out;
}

float HurlCameraMetrics::ComputePlayerScreenHeightFrac(
	const FVector& FeetWorldPos,
	double PlayerHeightCm,
	const FVector& CamLoc,
	const FRotator& CamRot,
	float HorizontalFovDeg,
	float AspectRatio)
{
	FVector2D FeetUV = FVector2D::ZeroVector;
	FVector2D HeadUV = FVector2D::ZeroVector;
	const bool bFeetOk = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
		FeetWorldPos, CamLoc, CamRot, HorizontalFovDeg, AspectRatio, FeetUV);
	const bool bHeadOk = AHurlPlayerCameraManager::ProjectWorldToNormalizedScreen(
		FeetWorldPos + FVector(0.0, 0.0, PlayerHeightCm), CamLoc, CamRot, HorizontalFovDeg, AspectRatio, HeadUV);
	if (!bFeetOk || !bHeadOk)
	{
		return 0.f;
	}
	return static_cast<float>(FMath::Abs(FeetUV.Y - HeadUV.Y));
}
