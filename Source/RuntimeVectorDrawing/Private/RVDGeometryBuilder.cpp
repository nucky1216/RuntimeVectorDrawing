// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDGeometryBuilder.h"

#include "ConstrainedDelaunay2.h"
#include "Curve/GeneralPolygon2.h"
#include "Curve/PolygonIntersectionUtils.h"
#include "Curve/PolygonOffsetUtils.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace RVDGeometryInternal
{
	using namespace UE::Geometry;

	static EPolygonOffsetJoinType ConvertJoinType(const ERVDRibbonJoinType InJoin)
	{
		switch (InJoin)
		{
		case ERVDRibbonJoinType::Miter:
			return EPolygonOffsetJoinType::Miter;
		case ERVDRibbonJoinType::Square:
			return EPolygonOffsetJoinType::Square;
		case ERVDRibbonJoinType::Round:
		default:
			return EPolygonOffsetJoinType::Round;
		}
	}

	static EPolygonOffsetEndType ConvertEndType(const ERVDRibbonEndType InEnd)
	{
		switch (InEnd)
		{
		case ERVDRibbonEndType::Round:
			return EPolygonOffsetEndType::Round;
		case ERVDRibbonEndType::Square:
			return EPolygonOffsetEndType::Square;
		case ERVDRibbonEndType::ClosedLoop:
			return EPolygonOffsetEndType::Joined;
		case ERVDRibbonEndType::Butt:
		default:
			return EPolygonOffsetEndType::Butt;
		}
	}

	static double Cross2D(const FVector2d& A, const FVector2d& B, const FVector2d& C)
	{
		return (B.X - A.X) * (C.Y - A.Y) - (B.Y - A.Y) * (C.X - A.X);
	}

	static double PointToSegmentDistSq3D(const FVector& P, const FVector& A, const FVector& B)
	{
		const FVector AB = B - A;
		const double LenSq = AB.SizeSquared();
		if (LenSq <= UE_DOUBLE_KINDA_SMALL_NUMBER)
		{
			return FVector::DistSquared(P, A);
		}
		const double T = FMath::Clamp(FVector::DotProduct(P - A, AB) / LenSq, 0.0, 1.0);
		const FVector Closest = A + AB * T;
		return FVector::DistSquared(P, Closest);
	}

	static void RDPRecurse(
		TConstArrayView<FVector> Points,
		const int32 StartIdx,
		const int32 EndIdx,
		const double ToleranceSq,
		TBitArray<>& KeepFlags)
	{
		if (EndIdx <= StartIdx + 1)
		{
			return;
		}

		double MaxDistSq = -1.0;
		int32 FarthestIdx = INDEX_NONE;
		const FVector& A = Points[StartIdx];
		const FVector& B = Points[EndIdx];

		for (int32 i = StartIdx + 1; i < EndIdx; ++i)
		{
			const double DistSq = PointToSegmentDistSq3D(Points[i], A, B);
			if (DistSq > MaxDistSq)
			{
				MaxDistSq = DistSq;
				FarthestIdx = i;
			}
		}

		if (FarthestIdx != INDEX_NONE && MaxDistSq > ToleranceSq)
		{
			KeepFlags[FarthestIdx] = true;
			RDPRecurse(Points, StartIdx, FarthestIdx, ToleranceSq, KeepFlags);
			RDPRecurse(Points, FarthestIdx, EndIdx, ToleranceSq, KeepFlags);
		}
	}

	static bool TrimPolylineTail2D(
		TConstArrayView<FVector2d> SourcePath,
		const double TrimLengthCm,
		TArray<FVector2d>& OutTrimmedPath)
	{
		OutTrimmedPath.Reset();
		if (SourcePath.Num() < 2)
		{
			return false;
		}
		if (TrimLengthCm <= UE_DOUBLE_KINDA_SMALL_NUMBER)
		{
			OutTrimmedPath.Append(SourcePath.GetData(), SourcePath.Num());
			return true;
		}

		double RemainingTrim = TrimLengthCm;
		int32 LastKeptIdx = SourcePath.Num() - 1;
		FVector2d NewTailPoint = SourcePath.Last();

		while (LastKeptIdx > 0 && RemainingTrim > 0.0)
		{
			const FVector2d& Prev = SourcePath[LastKeptIdx - 1];
			const FVector2d& Cur = SourcePath[LastKeptIdx];
			const double SegLen = FVector2d::Distance(Prev, Cur);

			if (SegLen > RemainingTrim + 1e-4)
			{
				const double Alpha = (SegLen - RemainingTrim) / SegLen;
				NewTailPoint = FMath::Lerp(Prev, Cur, Alpha);
				RemainingTrim = 0.0;
				break;
			}

			RemainingTrim -= SegLen;
			--LastKeptIdx;
		}

		if (LastKeptIdx <= 0 && RemainingTrim > 0.0)
		{
			return false;
		}

		OutTrimmedPath.Reserve(LastKeptIdx + 1);
		for (int32 i = 0; i < LastKeptIdx; ++i)
		{
			OutTrimmedPath.Add(SourcePath[i]);
		}
		if (OutTrimmedPath.IsEmpty() || FVector2d::DistSquared(OutTrimmedPath.Last(), NewTailPoint) > 1e-4)
		{
			OutTrimmedPath.Add(NewTailPoint);
		}
		return OutTrimmedPath.Num() >= 2;
	}

	static void SubdividePolygonRingIfNeeded(FPolygon2d& InOutRing, const double MaxEdgeLenCm)
	{
		if (MaxEdgeLenCm <= 1.0)
		{
			return;
		}
		const TArray<FVector2d>& SrcVerts = InOutRing.GetVertices();
		const int32 NumVerts = SrcVerts.Num();
		if (NumVerts < 3)
		{
			return;
		}

		bool bNeedsSubdivide = false;
		const double MaxEdgeLenSq = MaxEdgeLenCm * MaxEdgeLenCm;
		for (int32 i = 0; i < NumVerts; ++i)
		{
			if (FVector2d::DistSquared(SrcVerts[i], SrcVerts[(i + 1) % NumVerts]) > MaxEdgeLenSq)
			{
				bNeedsSubdivide = true;
				break;
			}
		}
		if (!bNeedsSubdivide)
		{
			return;
		}

		TArray<FVector2d> Subdivided;
		Subdivided.Reserve(NumVerts * 2);
		for (int32 i = 0; i < NumVerts; ++i)
		{
			const FVector2d& A = SrcVerts[i];
			const FVector2d& B = SrcVerts[(i + 1) % NumVerts];
			Subdivided.Add(A);

			const double EdgeLen = FVector2d::Distance(A, B);
			if (EdgeLen > MaxEdgeLenCm)
			{
				const int32 Divisions = FMath::Clamp(FMath::CeilToInt(EdgeLen / MaxEdgeLenCm), 2, 64);
				for (int32 d = 1; d < Divisions; ++d)
				{
					const double Alpha = static_cast<double>(d) / static_cast<double>(Divisions);
					Subdivided.Add(FMath::Lerp(A, B, Alpha));
				}
			}
		}
		InOutRing.SetVertices(MoveTemp(Subdivided));
	}

	static void SubdivideGeneralPolygonIfNeeded(FGeneralPolygon2d& InOutPoly, const double MaxEdgeLenCm)
	{
		if (MaxEdgeLenCm <= 1.0)
		{
			return;
		}
		FPolygon2d Outer = InOutPoly.GetOuter();
		SubdividePolygonRingIfNeeded(Outer, MaxEdgeLenCm);
		InOutPoly.SetOuter(Outer);

		const TArray<FPolygon2d>& ExistingHoles = InOutPoly.GetHoles();
		if (!ExistingHoles.IsEmpty())
		{
			TArray<FPolygon2d> SubdividedHoles;
			SubdividedHoles.Reserve(ExistingHoles.Num());
			for (FPolygon2d HoleCopy : ExistingHoles)
			{
				SubdividePolygonRingIfNeeded(HoleCopy, MaxEdgeLenCm);
				SubdividedHoles.Add(MoveTemp(HoleCopy));
			}
			InOutPoly.ClearHoles();
			for (const FPolygon2d& SubHole : SubdividedHoles)
			{
				InOutPoly.AddHole(SubHole, false, false);
			}
		}
	}

	static double ComputeGeneralPolygonNetArea(const FGeneralPolygon2d& GeneralPoly)
	{
		double Area = FMath::Abs(GeneralPoly.GetOuter().SignedArea());
		for (const FPolygon2d& Hole : GeneralPoly.GetHoles())
		{
			Area -= FMath::Abs(Hole.SignedArea());
		}
		return FMath::Max(0.0, Area);
	}

	static double ComputePolygonPerimeter(const FPolygon2d& Ring)
	{
		const TArray<FVector2d>& Verts = Ring.GetVertices();
		const int32 N = Verts.Num();
		if (N < 2)
		{
			return 0.0;
		}
		double Perim = 0.0;
		for (int32 i = 0; i < N; ++i)
		{
			Perim += FVector2d::Distance(Verts[i], Verts[(i + 1) % N]);
		}
		return Perim;
	}

	struct FCenterlineProjectionCache
	{
		TArray<FVector> Points3D;
		TArray<FVector2d> Points2D;
		TArray<double> AccumArcLengths2D;
		double TotalArcLength2D = 0.0;
		double TotalArcLength3D = 0.0;
		double ZSpan = 0.0;
		double AvgZ = 0.0;
		bool bClosed = false;

		void Build(TConstArrayView<FVector> InPoints3D, const double HeightOffsetCm, const bool bInClosed = false)
		{
			Points3D.Reset(InPoints3D.Num());
			Points2D.Reset(InPoints3D.Num());
			AccumArcLengths2D.Reset(InPoints3D.Num());
			bClosed = bInClosed;

			double MinZ = TNumericLimits<double>::Max();
			double MaxZ = TNumericLimits<double>::Lowest();
			double SumZ = 0.0;
			double AccumLen2D = 0.0;
			double AccumLen3D = 0.0;

			for (int32 i = 0; i < InPoints3D.Num(); ++i)
			{
				const FVector P(InPoints3D[i].X, InPoints3D[i].Y, InPoints3D[i].Z + HeightOffsetCm);
				Points3D.Add(P);
				Points2D.Add(FVector2d(P.X, P.Y));

				if (i > 0)
				{
					AccumLen2D += FVector2d::Distance(Points2D[i - 1], Points2D[i]);
					AccumLen3D += FVector::Distance(Points3D[i - 1], Points3D[i]);
				}
				AccumArcLengths2D.Add(AccumLen2D);

				MinZ = FMath::Min(MinZ, P.Z);
				MaxZ = FMath::Max(MaxZ, P.Z);
				SumZ += P.Z;
			}

			if (bClosed && Points3D.Num() >= 2)
			{
				AccumLen2D += FVector2d::Distance(Points2D.Last(), Points2D[0]);
				AccumLen3D += FVector::Distance(Points3D.Last(), Points3D[0]);
			}

			TotalArcLength2D = AccumLen2D;
			TotalArcLength3D = AccumLen3D;
			ZSpan = (InPoints3D.Num() > 0) ? (MaxZ - MinZ) : 0.0;
			AvgZ = (InPoints3D.Num() > 0) ? (SumZ / static_cast<double>(InPoints3D.Num())) : HeightOffsetCm;
		}

		struct FProjectionResult
		{
			double HeightZ = 0.0;
			double ArcLengthCm = 0.0;
			double NormalizedProgress = 0.0;
			double SignedLateralDistCm = 0.0;
			FVector Tangent3D = FVector::ForwardVector;
		};

		FProjectionResult Project2DPoint(const FVector2d& QueryXY) const
		{
			FProjectionResult Result;
			Result.HeightZ = AvgZ;

			const int32 NumPts = Points2D.Num();
			if (NumPts < 2)
			{
				return Result;
			}

			const int32 NumSegs = bClosed ? NumPts : (NumPts - 1);
			double BestDistSq = TNumericLimits<double>::Max();
			int32 BestSegIdx = 0;
			double BestT = 0.0;

			for (int32 i = 0; i < NumSegs; ++i)
			{
				const int32 NextIdx = (i + 1) % NumPts;
				const FVector2d& A = Points2D[i];
				const FVector2d& B = Points2D[NextIdx];
				const FVector2d AB = B - A;
				const double LenSq = AB.SquaredLength();
				double T = 0.0;
				if (LenSq > 1e-8)
				{
					T = FMath::Clamp(FVector2d::DotProduct(QueryXY - A, AB) / LenSq, 0.0, 1.0);
				}
				const FVector2d Closest = A + AB * T;
				const double DistSq = FVector2d::DistSquared(QueryXY, Closest);
				if (DistSq < BestDistSq)
				{
					BestDistSq = DistSq;
					BestSegIdx = i;
					BestT = T;
				}
			}

			const int32 NextIdx = (BestSegIdx + 1) % NumPts;
			const FVector& P0 = Points3D[BestSegIdx];
			const FVector& P1 = Points3D[NextIdx];
			Result.HeightZ = FMath::Lerp(P0.Z, P1.Z, BestT);

			const double SegEndArc = (bClosed && NextIdx == 0)
				? TotalArcLength2D
				: AccumArcLengths2D[NextIdx];
			Result.ArcLengthCm = FMath::Lerp(AccumArcLengths2D[BestSegIdx], SegEndArc, BestT);
			Result.NormalizedProgress = (TotalArcLength2D > 1e-4)
				? FMath::Clamp(Result.ArcLengthCm / TotalArcLength2D, 0.0, 1.0)
				: 0.0;
			Result.Tangent3D = (P1 - P0).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);

			const FVector2d Dir2D = (Points2D[NextIdx] - Points2D[BestSegIdx]).GetSafeNormal();
			const FVector2d Closest2D = FMath::Lerp(Points2D[BestSegIdx], Points2D[NextIdx], BestT);
			const FVector2d Delta = QueryXY - Closest2D;
			const FVector2d Right2D(-Dir2D.Y, Dir2D.X);
			Result.SignedLateralDistCm = FVector2d::DotProduct(Delta, Right2D);
			return Result;
		}
	};

	static void AppendBottomFaceMirror(
		FRVDMeshData& InOutMeshData,
		const int32 TopBaseVertIdx,
		const int32 NumPolyVerts,
		TConstArrayView<FVector2d> TriVerts2D,
		TConstArrayView<FIndex3i> Tris)
	{
		const int32 BottomBaseVertIdx = InOutMeshData.Vertices.Num();
		for (int32 v = 0; v < NumPolyVerts; ++v)
		{
			// 严禁直接把同一 TArray 内部元素引用传给 Add()
			const FVector CopyVert = InOutMeshData.Vertices[TopBaseVertIdx + v];
			const FVector2D CopyUV = InOutMeshData.UVs[TopBaseVertIdx + v];
			const FLinearColor CopyColor = InOutMeshData.VertexColors[TopBaseVertIdx + v];
			const FProcMeshTangent CopyTangent = InOutMeshData.Tangents[TopBaseVertIdx + v];

			InOutMeshData.Vertices.Add(CopyVert);
			InOutMeshData.Normals.Add(-FVector::UpVector);
			InOutMeshData.UVs.Add(CopyUV);
			InOutMeshData.VertexColors.Add(CopyColor);
			InOutMeshData.Tangents.Add(CopyTangent);
		}

		for (const FIndex3i& Tri : Tris)
		{
			if (!TriVerts2D.IsValidIndex(Tri.A) || !TriVerts2D.IsValidIndex(Tri.B) || !TriVerts2D.IsValidIndex(Tri.C))
			{
				continue;
			}
			const double SignedArea2 = Cross2D(TriVerts2D[Tri.A], TriVerts2D[Tri.B], TriVerts2D[Tri.C]);
			if (FMath::Abs(SignedArea2) <= 1e-4)
			{
				continue;
			}

			// 顶面朝 +Z 时为 (A,C,B)，底面朝 -Z 取反向 (A,B,C)
			if (SignedArea2 > 0.0)
			{
				InOutMeshData.Triangles.Add(BottomBaseVertIdx + Tri.A);
				InOutMeshData.Triangles.Add(BottomBaseVertIdx + Tri.B);
				InOutMeshData.Triangles.Add(BottomBaseVertIdx + Tri.C);
			}
			else
			{
				InOutMeshData.Triangles.Add(BottomBaseVertIdx + Tri.A);
				InOutMeshData.Triangles.Add(BottomBaseVertIdx + Tri.C);
				InOutMeshData.Triangles.Add(BottomBaseVertIdx + Tri.B);
			}
		}
	}
}

void FRVDGeometryBuilder::SampleSplinePoints(
	const USplineComponent* SplineComp,
	const float SampleStepCm,
	TArray<FVector>& OutPoints,
	const ESplineCoordinateSpace::Type CoordinateSpace)
{
	OutPoints.Reset();
	if (!IsValid(SplineComp))
	{
		return;
	}

	const float SplineLength = SplineComp->GetSplineLength();
	const int32 NumSplinePts = SplineComp->GetNumberOfSplinePoints();
	if (NumSplinePts < 2 || SplineLength <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	const float SafeStep = FMath::Max(10.0f, SampleStepCm);
	const int32 EstimatedSamples = FMath::Clamp(FMath::CeilToInt(SplineLength / SafeStep) + NumSplinePts, 2, 2048);
	OutPoints.Reserve(EstimatedSamples);

	TArray<float> SampleDistances;
	SampleDistances.Reserve(EstimatedSamples);

	for (int32 i = 0; i < NumSplinePts; ++i)
	{
		SampleDistances.Add(SplineComp->GetDistanceAlongSplineAtSplinePoint(i));
	}
	if (SplineComp->IsClosedLoop())
	{
		SampleDistances.Add(SplineLength);
	}

	const int32 NumSteps = FMath::Clamp(FMath::CeilToInt(SplineLength / SafeStep), 1, 1500);
	for (int32 s = 0; s <= NumSteps; ++s)
	{
		SampleDistances.Add((static_cast<float>(s) / static_cast<float>(NumSteps)) * SplineLength);
	}

	SampleDistances.Sort();

	float LastAcceptedDist = -1000.0f;
	for (const float Dist : SampleDistances)
	{
		if (Dist - LastAcceptedDist < 1.0f && OutPoints.Num() > 0)
		{
			continue;
		}
		OutPoints.Add(SplineComp->GetLocationAtDistanceAlongSpline(Dist, CoordinateSpace));
		LastAcceptedDist = Dist;
	}

	const FVector EndLocation = SplineComp->GetLocationAtDistanceAlongSpline(SplineLength, CoordinateSpace);
	if (OutPoints.IsEmpty() || FVector::DistSquared(OutPoints.Last(), EndLocation) > 1.0)
	{
		OutPoints.Add(EndLocation);
	}
}

void FRVDGeometryBuilder::SimplifyPolylineRDP(
	TConstArrayView<FVector> InputPoints,
	const float ToleranceCm,
	TArray<FVector>& OutSimplified,
	const bool bKeepClosedLoop)
{
	OutSimplified.Reset();
	if (InputPoints.Num() < 2)
	{
		return;
	}

	TArray<FVector> Deduplicated;
	Deduplicated.Reserve(InputPoints.Num());
	Deduplicated.Add(InputPoints[0]);
	for (int32 i = 1; i < InputPoints.Num(); ++i)
	{
		if (FVector::DistSquared(InputPoints[i], Deduplicated.Last()) > 1.0)
		{
			Deduplicated.Add(InputPoints[i]);
		}
	}

	if (bKeepClosedLoop && Deduplicated.Num() >= 3 && FVector::DistSquared(Deduplicated[0], Deduplicated.Last()) <= 1.0)
	{
		Deduplicated.Pop();
	}

	if (Deduplicated.Num() < 2)
	{
		return;
	}

	if (ToleranceCm <= KINDA_SMALL_NUMBER || Deduplicated.Num() <= 2)
	{
		OutSimplified = MoveTemp(Deduplicated);
		return;
	}

	TBitArray<> KeepFlags(false, Deduplicated.Num());
	KeepFlags[0] = true;
	KeepFlags[Deduplicated.Num() - 1] = true;

	const double TolSq = static_cast<double>(ToleranceCm) * static_cast<double>(ToleranceCm);
	RVDGeometryInternal::RDPRecurse(Deduplicated, 0, Deduplicated.Num() - 1, TolSq, KeepFlags);

	OutSimplified.Reserve(Deduplicated.Num());
	for (int32 i = 0; i < Deduplicated.Num(); ++i)
	{
		if (KeepFlags[i])
		{
			OutSimplified.Add(Deduplicated[i]);
		}
	}
}

void FRVDGeometryBuilder::BuildArcControlPoints(
	const FVector& StartPos,
	const FVector& EndPos,
	const float PeakHeightCm,
	const int32 Segments,
	TArray<FVector>& OutPoints)
{
	OutPoints.Reset();
	const int32 SafeSegments = FMath::Clamp(Segments, 4, 64);
	OutPoints.Reserve(SafeSegments + 1);

	const FVector MidControl = (StartPos + EndPos) * 0.5 + FVector(0.0, 0.0, static_cast<double>(PeakHeightCm));
	for (int32 s = 0; s <= SafeSegments; ++s)
	{
		const double T = static_cast<double>(s) / static_cast<double>(SafeSegments);
		const double InvT = 1.0 - T;
		OutPoints.Add((InvT * InvT) * StartPos + (2.0 * InvT * T) * MidControl + (T * T) * EndPos);
	}
}

void FRVDGeometryBuilder::BuildFilletedPolyline3D(
	TConstArrayView<FVector> InputPoints,
	const float DesiredFilletRadiusCm,
	const int32 CornerArcSegments,
	const bool bClosedLoop,
	TArray<FVector>& OutFilletedPoints)
{
	OutFilletedPoints.Reset();
	const int32 NumPts = InputPoints.Num();
	if (NumPts < 2)
	{
		return;
	}
	if (NumPts < 3 || DesiredFilletRadiusCm <= 1.0f)
	{
		OutFilletedPoints.Append(InputPoints.GetData(), NumPts);
		return;
	}

	const int32 SafeArcSegs = FMath::Clamp(CornerArcSegments, 2, 16);
	OutFilletedPoints.Reserve(NumPts * (SafeArcSegs + 1));

	if (!bClosedLoop)
	{
		OutFilletedPoints.Add(InputPoints[0]);
	}

	const int32 StartCorner = bClosedLoop ? 0 : 1;
	const int32 EndCorner = bClosedLoop ? NumPts : (NumPts - 1);

	for (int32 i = StartCorner; i < EndCorner; ++i)
	{
		const FVector& PrevPt = InputPoints[(i - 1 + NumPts) % NumPts];
		const FVector& CurPt = InputPoints[i];
		const FVector& NextPt = InputPoints[(i + 1) % NumPts];

		const FVector ToPrev = PrevPt - CurPt;
		const FVector ToNext = NextPt - CurPt;
		const double LenPrev = ToPrev.Size();
		const double LenNext = ToNext.Size();

		if (LenPrev <= 2.0 || LenNext <= 2.0)
		{
			if (OutFilletedPoints.IsEmpty() || FVector::DistSquared(OutFilletedPoints.Last(), CurPt) > 1.0)
			{
				OutFilletedPoints.Add(CurPt);
			}
			continue;
		}

		const FVector DirPrev = ToPrev / LenPrev;
		const FVector DirNext = ToNext / LenNext;
		const double CosTheta = FMath::Clamp(FVector::DotProduct(DirPrev, DirNext), -0.9999, 0.9999);
		const double InteriorAngle = FMath::Acos(CosTheta);

		// 近乎直线（夹角 > 176°）或近乎 180° 折返（夹角 < 4°）不做倒角
		if (InteriorAngle > FMath::DegreesToRadians(176.0) || InteriorAngle < FMath::DegreesToRadians(4.0))
		{
			if (OutFilletedPoints.IsEmpty() || FVector::DistSquared(OutFilletedPoints.Last(), CurPt) > 1.0)
			{
				OutFilletedPoints.Add(CurPt);
			}
			continue;
		}

		const double HalfAngle = InteriorAngle * 0.5;
		const double TanHalf = FMath::Tan(HalfAngle);
		if (TanHalf <= 1e-4)
		{
			OutFilletedPoints.Add(CurPt);
			continue;
		}

		// 切点退让距离 d = R / tan(InteriorAngle / 2)，钳位至相邻边长的 45% 防止相邻拐角倒角重叠
		const double MaxTrimDist = 0.45 * FMath::Min(LenPrev, LenNext);
		const double DesiredTrimDist = static_cast<double>(DesiredFilletRadiusCm) / TanHalf;
		const double TrimDist = FMath::Min(DesiredTrimDist, MaxTrimDist);
		const double EffectiveRadius = TrimDist * TanHalf;

		if (TrimDist <= 1.0 || EffectiveRadius <= 1.0)
		{
			OutFilletedPoints.Add(CurPt);
			continue;
		}

		const FVector TangentPtA = CurPt + DirPrev * TrimDist;
		const FVector TangentPtB = CurPt + DirNext * TrimDist;

		// 在切平面内沿真实圆弧插值：圆心 C = CurPt + Bisector * (EffectiveRadius / sin(HalfAngle))
		const FVector Bisector = (DirPrev + DirNext).GetSafeNormal();
		const double SinHalf = FMath::Sin(HalfAngle);
		if (Bisector.IsNearlyZero() || SinHalf <= 1e-4)
		{
			OutFilletedPoints.Add(CurPt);
			continue;
		}

		const FVector ArcCenter = CurPt + Bisector * (EffectiveRadius / SinHalf);
		const FVector RadialA = (TangentPtA - ArcCenter).GetSafeNormal();
		const FVector RadialB = (TangentPtB - ArcCenter).GetSafeNormal();
		const FQuat FullRot = FQuat::FindBetweenNormals(RadialA, RadialB);

		for (int32 s = 0; s <= SafeArcSegs; ++s)
		{
			const double Alpha = static_cast<double>(s) / static_cast<double>(SafeArcSegs);
			const FQuat StepRot = FQuat::Slerp(FQuat::Identity, FullRot, Alpha);
			const FVector ArcPt = ArcCenter + StepRot.RotateVector(RadialA) * EffectiveRadius;
			if (OutFilletedPoints.IsEmpty() || FVector::DistSquared(OutFilletedPoints.Last(), ArcPt) > 1.0)
			{
				OutFilletedPoints.Add(ArcPt);
			}
		}
	}

	if (!bClosedLoop)
	{
		if (OutFilletedPoints.IsEmpty() || FVector::DistSquared(OutFilletedPoints.Last(), InputPoints.Last()) > 1.0)
		{
			OutFilletedPoints.Add(InputPoints.Last());
		}
	}
}

bool FRVDGeometryBuilder::BuildRibbonMesh(
	TConstArrayView<FVector> ControlPoints,
	const FRVDRibbonStyle& Style,
	FRVDMeshData& OutMeshData)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_BuildRibbonMesh);

	using namespace UE::Geometry;
	using namespace RVDGeometryInternal;

	OutMeshData.Reset();
	OutMeshData.InputPointCount = ControlPoints.Num();

	if (ControlPoints.Num() < 2)
	{
		OutMeshData.FailureReason = TEXT("控制点数量不足（至少需要 2 个点）");
		return false;
	}

	const double HalfWidth = FMath::Max(2.0, static_cast<double>(Style.WidthCm) * 0.5);
	const bool bIsClosedLoop = (Style.EndType == ERVDRibbonEndType::ClosedLoop);

	TArray<FVector> CleanedPoints3D;
	SimplifyPolylineRDP(ControlPoints, Style.SimplifyToleranceCm, CleanedPoints3D, bIsClosedLoop);

	// 若启用中心折线倒圆角（CornerFilletRadiusCm > 0），先对中心线拐点做圆弧倒角，实现内外同心平滑圆角条带
	if (Style.CornerFilletRadiusCm > 1.0f && CleanedPoints3D.Num() >= 3)
	{
		TArray<FVector> FilletedCenter;
		BuildFilletedPolyline3D(CleanedPoints3D, Style.CornerFilletRadiusCm, Style.CornerArcSegments, bIsClosedLoop, FilletedCenter);
		if (FilletedCenter.Num() >= 2)
		{
			CleanedPoints3D = MoveTemp(FilletedCenter);
		}
	}

	OutMeshData.ProcessedPointCount = CleanedPoints3D.Num();

	if (CleanedPoints3D.Num() < 2 || (bIsClosedLoop && CleanedPoints3D.Num() < 3))
	{
		OutMeshData.FailureReason = TEXT("清洗/抽稀后有效控制点数量不足");
		return false;
	}

	FCenterlineProjectionCache ProjectionCache;
	ProjectionCache.Build(CleanedPoints3D, static_cast<double>(Style.HeightOffsetCm), bIsClosedLoop);
	OutMeshData.PerimeterOrLengthCm = ProjectionCache.TotalArcLength3D;

	if (ProjectionCache.TotalArcLength2D <= 1.0)
	{
		OutMeshData.FailureReason = TEXT("折线在 XY 平面投影长度过短（<= 1cm）");
		return false;
	}

	TArray<FVector2d> OffsetInputPath2D = ProjectionCache.Points2D;
	bool bBuildEndArrow = Style.bEnableEndArrowHead && !bIsClosedLoop;
	FGeneralPolygon2d ArrowHeadPolygon;

	if (bBuildEndArrow)
	{
		const double ArrowLen = FMath::Max(HalfWidth * 1.2, static_cast<double>(Style.WidthCm) * static_cast<double>(Style.ArrowLengthRatio));
		const double ArrowHalfW = FMath::Max(HalfWidth * 1.15, static_cast<double>(Style.WidthCm) * static_cast<double>(Style.ArrowWidthRatio) * 0.5);

		if (ProjectionCache.TotalArcLength2D > ArrowLen * 0.85)
		{
			const FVector2d Tip2D = ProjectionCache.Points2D.Last();
			FVector2d TailDir2D = FVector2d::ZeroVector;
			for (int32 i = ProjectionCache.Points2D.Num() - 2; i >= 0; --i)
			{
				const FVector2d Delta = Tip2D - ProjectionCache.Points2D[i];
				if (Delta.SquaredLength() > 1e-4)
				{
					TailDir2D = Delta.GetSafeNormal();
					break;
				}
			}

			TArray<FVector2d> TrimmedPath2D;
			if (!TailDir2D.IsNearlyZero() && TrimPolylineTail2D(ProjectionCache.Points2D, ArrowLen * 0.72, TrimmedPath2D))
			{
				OffsetInputPath2D = MoveTemp(TrimmedPath2D);

				const FVector2d BaseCenter = Tip2D - TailDir2D * ArrowLen;
				const FVector2d Left2D(-TailDir2D.Y, TailDir2D.X);
				TArray<FVector2d> ArrowVerts;
				ArrowVerts.Reserve(3);
				ArrowVerts.Add(Tip2D);
				ArrowVerts.Add(BaseCenter + Left2D * ArrowHalfW);
				ArrowVerts.Add(BaseCenter - Left2D * ArrowHalfW);

				FPolygon2d ArrowOuter(ArrowVerts);
				if (ArrowOuter.SignedArea() < 0.0)
				{
					ArrowOuter.Reverse();
				}
				ArrowHeadPolygon = FGeneralPolygon2d(ArrowOuter);
			}
			else
			{
				bBuildEndArrow = false;
			}
		}
		else
		{
			bBuildEndArrow = false;
		}
	}

	// Clipper2 扫描线偏移：自动计算宽度折叠相交点并清除所有自交折叠环
	TArray<TArrayView<FVector2d>> InputPathViews;
	InputPathViews.Add(MakeArrayView(OffsetInputPath2D));

	FOffsetPolygon2d Offsetter(InputPathViews);
	Offsetter.Offset = HalfWidth;
	Offsetter.JoinType = ConvertJoinType(Style.JoinType);
	Offsetter.EndType = ConvertEndType(Style.EndType);
	Offsetter.MiterLimit = FMath::Max(2.0, static_cast<double>(Style.MiterLimit));
	Offsetter.MaxStepsPerRadian = FMath::Max(2.0, static_cast<double>(Style.MaxStepsPerRadian));

	if (!Offsetter.ComputeResult() || Offsetter.Result.IsEmpty())
	{
		OutMeshData.FailureReason = TEXT("Clipper2 宽度偏移计算失败");
		return false;
	}

	TArray<FGeneralPolygon2d> CleanPolygons;
	{
		TArray<FGeneralPolygon2d> UnionInputs;
		UnionInputs.Reserve(Offsetter.Result.Num() + (bBuildEndArrow ? 1 : 0));
		for (const FGeneralPolygon2d& Poly : Offsetter.Result)
		{
			UnionInputs.Add(Poly);
		}
		if (bBuildEndArrow)
		{
			UnionInputs.Add(ArrowHeadPolygon);
		}

		if (!PolygonsUnion(UnionInputs, CleanPolygons, true) || CleanPolygons.IsEmpty())
		{
			CleanPolygons = MoveTemp(Offsetter.Result);
		}
	}

	const bool bNeed3DSubdiv = (ProjectionCache.ZSpan > 5.0) && (Style.Max3DSubdivisionEdgeLengthCm > 10.0f);
	if (bNeed3DSubdiv)
	{
		for (FGeneralPolygon2d& Poly : CleanPolygons)
		{
			SubdivideGeneralPolygonIfNeeded(Poly, static_cast<double>(Style.Max3DSubdivisionEdgeLengthCm));
		}
	}

	OutMeshData.OutputPolygonCount = CleanPolygons.Num();
	const double SafeUVTileLen = FMath::Max(10.0, static_cast<double>(Style.UVTileLengthCm));
	const double FullWidthCm = HalfWidth * 2.0;

	for (const FGeneralPolygon2d& GeneralPoly : CleanPolygons)
	{
		OutMeshData.OutputHoleCount += GeneralPoly.GetHoles().Num();
		OutMeshData.ExpectedNetAreaCm2 += ComputeGeneralPolygonNetArea(GeneralPoly);

		TArray<FVector2d> TriVerts2D;
		const TArray<FIndex3i> Tris = ConstrainedDelaunayTriangulateWithVertices<double>(GeneralPoly, TriVerts2D);
		if (TriVerts2D.Num() < 3 || Tris.IsEmpty())
		{
			continue;
		}

		const int32 TopBaseVertIdx = OutMeshData.Vertices.Num();
		const int32 NumPolyVerts = TriVerts2D.Num();
		const int32 Mult = Style.bGenerateBottomFace ? 2 : 1;

		OutMeshData.Vertices.Reserve(OutMeshData.Vertices.Num() + NumPolyVerts * Mult);
		OutMeshData.Normals.Reserve(OutMeshData.Normals.Num() + NumPolyVerts * Mult);
		OutMeshData.UVs.Reserve(OutMeshData.UVs.Num() + NumPolyVerts * Mult);
		OutMeshData.VertexColors.Reserve(OutMeshData.VertexColors.Num() + NumPolyVerts * Mult);
		OutMeshData.Tangents.Reserve(OutMeshData.Tangents.Num() + NumPolyVerts * Mult);
		OutMeshData.Triangles.Reserve(OutMeshData.Triangles.Num() + Tris.Num() * 3 * Mult);

		for (const FVector2d& V2 : TriVerts2D)
		{
			const FCenterlineProjectionCache::FProjectionResult Proj = ProjectionCache.Project2DPoint(V2);

			OutMeshData.Vertices.Add(FVector(V2.X, V2.Y, Proj.HeightZ));
			OutMeshData.Normals.Add(FVector::UpVector);
			OutMeshData.Tangents.Add(FProcMeshTangent(Proj.Tangent3D, false));

			FVector2D UV = FVector2D::ZeroVector;
			switch (Style.UVMode)
			{
			case ERVDUVMode::NormalizedAlongPath:
				UV.X = static_cast<float>(Proj.NormalizedProgress);
				UV.Y = static_cast<float>(FMath::Clamp(0.5 + Proj.SignedLateralDistCm / FullWidthCm, 0.0, 1.0));
				break;
			case ERVDUVMode::PlanarXY:
				UV.X = static_cast<float>(V2.X / SafeUVTileLen);
				UV.Y = static_cast<float>(V2.Y / SafeUVTileLen);
				break;
			case ERVDUVMode::AlongPathTiled:
			default:
				UV.X = static_cast<float>(Proj.ArcLengthCm / SafeUVTileLen);
				UV.Y = static_cast<float>(FMath::Clamp(0.5 + Proj.SignedLateralDistCm / FullWidthCm, 0.0, 1.0));
				break;
			}
			OutMeshData.UVs.Add(UV);
			OutMeshData.VertexColors.Add(FMath::Lerp(Style.StartColor, Style.EndColor, static_cast<float>(Proj.NormalizedProgress)));
		}

		for (const FIndex3i& Tri : Tris)
		{
			if (!TriVerts2D.IsValidIndex(Tri.A) || !TriVerts2D.IsValidIndex(Tri.B) || !TriVerts2D.IsValidIndex(Tri.C))
			{
				continue;
			}
			const double SignedArea2 = Cross2D(TriVerts2D[Tri.A], TriVerts2D[Tri.B], TriVerts2D[Tri.C]);
			if (FMath::Abs(SignedArea2) <= 1e-4)
			{
				continue;
			}

			OutMeshData.TriangulatedAreaCm2 += FMath::Abs(SignedArea2) * 0.5;
			if (SignedArea2 > 0.0)
			{
				OutMeshData.Triangles.Add(TopBaseVertIdx + Tri.A);
				OutMeshData.Triangles.Add(TopBaseVertIdx + Tri.C);
				OutMeshData.Triangles.Add(TopBaseVertIdx + Tri.B);
			}
			else
			{
				OutMeshData.Triangles.Add(TopBaseVertIdx + Tri.A);
				OutMeshData.Triangles.Add(TopBaseVertIdx + Tri.B);
				OutMeshData.Triangles.Add(TopBaseVertIdx + Tri.C);
			}
		}

		if (Style.bGenerateBottomFace)
		{
			AppendBottomFaceMirror(OutMeshData, TopBaseVertIdx, NumPolyVerts, TriVerts2D, Tris);
		}
	}

	if (OutMeshData.Vertices.Num() < 3 || OutMeshData.Triangles.Num() < 3)
	{
		OutMeshData.FailureReason = TEXT("约束 Delaunay 三角化未产出有效三角面");
		return false;
	}

	OutMeshData.bSucceeded = true;
	return true;
}

bool FRVDGeometryBuilder::BuildPipeMesh(
	TConstArrayView<FVector> ControlPoints,
	const FRVDPipeStyle& Style,
	FRVDMeshData& OutMeshData)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_BuildPipeMesh);

	OutMeshData.Reset();
	OutMeshData.InputPointCount = ControlPoints.Num();

	if (ControlPoints.Num() < 2)
	{
		OutMeshData.FailureReason = TEXT("管道控制点不足（至少需要 2 个点）");
		return false;
	}

	const bool bClosed = Style.bClosedLoop && (ControlPoints.Num() >= 3);
	const double Radius = FMath::Max(2.0, static_cast<double>(Style.RadiusCm));
	const int32 Sides = FMath::Clamp(Style.RadialSegments, 4, 48);

	// 1. 清洗重合点 + RDP 抽稀
	TArray<FVector> SimplifiedPts;
	SimplifyPolylineRDP(ControlPoints, Style.SimplifyToleranceCm, SimplifiedPts, bClosed);
	if (SimplifiedPts.Num() < 2 || (bClosed && SimplifiedPts.Num() < 3))
	{
		OutMeshData.FailureReason = TEXT("清洗后管道有效控制点不足");
		return false;
	}

	// 2. 拐角自适应 3D 倒圆角（Fillet）：确保转角曲率半径适配管径，彻底消除管壁内侧自交折叠
	const float EffectiveFilletRadius = (Style.CornerFilletRadiusCm > 0.0f)
		? Style.CornerFilletRadiusCm
		: static_cast<float>(Radius * 1.35);

	TArray<FVector> SpinePts;
	BuildFilletedPolyline3D(SimplifiedPts, EffectiveFilletRadius, Style.CornerArcSegments, bClosed, SpinePts);
	if (SpinePts.Num() < 2)
	{
		OutMeshData.FailureReason = TEXT("拐角倒角后路径点不足");
		return false;
	}

	// 施加整体高度偏移
	const FVector ZBias(0.0, 0.0, static_cast<double>(Style.HeightOffsetCm));
	for (FVector& P : SpinePts)
	{
		P += ZBias;
	}

	// 若闭合，将起点复制到末尾作为闭合收口环
	if (bClosed)
	{
		const FVector FirstCopy = SpinePts[0];
		SpinePts.Add(FirstCopy);
	}

	const int32 NumRings = SpinePts.Num();
	OutMeshData.ProcessedPointCount = NumRings;

	// 计算沿线累计弧长与每环单位切线
	TArray<double> ArcLengths;
	TArray<FVector> Tangents;
	ArcLengths.SetNum(NumRings);
	Tangents.SetNum(NumRings);
	ArcLengths[0] = 0.0;

	for (int32 i = 1; i < NumRings; ++i)
	{
		ArcLengths[i] = ArcLengths[i - 1] + FVector::Distance(SpinePts[i - 1], SpinePts[i]);
	}
	const double TotalLength = ArcLengths.Last();
	OutMeshData.PerimeterOrLengthCm = TotalLength;

	if (TotalLength <= 1.0)
	{
		OutMeshData.FailureReason = TEXT("管道路径总长过短（<= 1cm）");
		return false;
	}

	for (int32 i = 0; i < NumRings; ++i)
	{
		FVector TDir = FVector::ZeroVector;
		if (i == 0)
		{
			TDir = (SpinePts[1] - SpinePts[0]).GetSafeNormal();
		}
		else if (i == NumRings - 1)
		{
			TDir = (SpinePts[NumRings - 1] - SpinePts[NumRings - 2]).GetSafeNormal();
		}
		else
		{
			const FVector PrevDir = (SpinePts[i] - SpinePts[i - 1]).GetSafeNormal();
			const FVector NextDir = (SpinePts[i + 1] - SpinePts[i]).GetSafeNormal();
			TDir = (PrevDir + NextDir).GetSafeNormal();
			if (TDir.IsNearlyZero())
			{
				TDir = NextDir;
			}
		}
		Tangents[i] = TDir.IsNearlyZero() ? FVector::ForwardVector : TDir;
	}

	if (bClosed)
	{
		const FVector AvgClosedTangent = (Tangents[0] + Tangents.Last()).GetSafeNormal(UE_SMALL_NUMBER, Tangents[0]);
		Tangents[0] = AvgClosedTangent;
		Tangents.Last() = AvgClosedTangent;
	}

	// 3. Bishop Parallel Transport（平行传输标架）：零万向锁翻转，3D 垂直爬升与急弯绝不拧麻花
	TArray<FVector> RingNormals;
	TArray<FVector> RingBinormals;
	RingNormals.SetNum(NumRings);
	RingBinormals.SetNum(NumRings);

	{
		const FVector& T0 = Tangents[0];
		const FVector RefAxis = (FMath::Abs(FVector::DotProduct(T0, FVector::UpVector)) < 0.95)
			? FVector::UpVector
			: FVector::RightVector;
		RingNormals[0] = FVector::CrossProduct(RefAxis, T0).GetSafeNormal();
		RingBinormals[0] = FVector::CrossProduct(T0, RingNormals[0]).GetSafeNormal();
	}

	for (int32 i = 1; i < NumRings; ++i)
	{
		const FQuat StepRot = FQuat::FindBetweenNormals(Tangents[i - 1], Tangents[i]);
		FVector NextN = StepRot.RotateVector(RingNormals[i - 1]);
		NextN = (NextN - FVector::DotProduct(NextN, Tangents[i]) * Tangents[i]).GetSafeNormal();
		if (NextN.IsNearlyZero())
		{
			NextN = RingNormals[i - 1];
		}
		RingNormals[i] = NextN;
		RingBinormals[i] = FVector::CrossProduct(Tangents[i], NextN).GetSafeNormal();
	}

	// 4. 生成管壁网格（每环 Sides+1 顶点保证环向 UV 0->1 无缝闭合）
	const int32 VertsPerRing = Sides + 1;
	const int32 CapVertsExtra = (!bClosed && Style.bCapEnds) ? ((Sides + 1) * 2) : 0;
	const int32 CapTrisExtra = (!bClosed && Style.bCapEnds) ? (Sides * 6) : 0;
	const double SafeUVTileLen = FMath::Max(10.0, static_cast<double>(Style.UVTileLengthCm));

	OutMeshData.Vertices.Reserve(NumRings * VertsPerRing + CapVertsExtra);
	OutMeshData.Normals.Reserve(NumRings * VertsPerRing + CapVertsExtra);
	OutMeshData.UVs.Reserve(NumRings * VertsPerRing + CapVertsExtra);
	OutMeshData.VertexColors.Reserve(NumRings * VertsPerRing + CapVertsExtra);
	OutMeshData.Tangents.Reserve(NumRings * VertsPerRing + CapVertsExtra);
	OutMeshData.Triangles.Reserve((NumRings - 1) * Sides * 6 + CapTrisExtra);

	for (int32 r = 0; r < NumRings; ++r)
	{
		const double Progress = FMath::Clamp(ArcLengths[r] / TotalLength, 0.0, 1.0);
		const float UCoord = (Style.UVMode == ERVDUVMode::NormalizedAlongPath)
			? static_cast<float>(Progress)
			: static_cast<float>(ArcLengths[r] / SafeUVTileLen);
		const FLinearColor RingColor = FMath::Lerp(Style.StartColor, Style.EndColor, static_cast<float>(Progress));
		const FProcMeshTangent RingTangent(Tangents[r], false);

		for (int32 s = 0; s <= Sides; ++s)
		{
			const double VFrac = static_cast<double>(s) / static_cast<double>(Sides);
			const double Angle = VFrac * UE_TWO_PI;
			const FVector RadialOut = (FMath::Cos(Angle) * RingNormals[r] + FMath::Sin(Angle) * RingBinormals[r]).GetSafeNormal();

			OutMeshData.Vertices.Add(SpinePts[r] + RadialOut * Radius);
			OutMeshData.Normals.Add(RadialOut);
			OutMeshData.UVs.Add(FVector2D(UCoord, static_cast<float>(VFrac)));
			OutMeshData.VertexColors.Add(RingColor);
			OutMeshData.Tangents.Add(RingTangent);
		}
	}

	// 在 UE ProceduralMesh 左手系中，正面外法线 = Cross(V2 - V0, V1 - V0)
	// 验证：当 T=+X, N=+Y, B=+Z 时，(Cur0, Next0, Cur1) 的 Cross(Cur1-Cur0, Next0-Cur0) = (+Z)x(+X) = +Y（严格朝外）
	for (int32 r = 0; r < NumRings - 1; ++r)
	{
		const int32 RowCur = r * VertsPerRing;
		const int32 RowNext = (r + 1) * VertsPerRing;
		for (int32 s = 0; s < Sides; ++s)
		{
			const int32 C0 = RowCur + s;
			const int32 C1 = RowCur + s + 1;
			const int32 N0 = RowNext + s;
			const int32 N1 = RowNext + s + 1;

			OutMeshData.Triangles.Add(C0);
			OutMeshData.Triangles.Add(N0);
			OutMeshData.Triangles.Add(C1);

			OutMeshData.Triangles.Add(N0);
			OutMeshData.Triangles.Add(N1);
			OutMeshData.Triangles.Add(C1);
		}
	}

	// 5. 可选封闭两端管口圆帽（独立顶点组 + 严格朝外法线 -T0 与 +T_last）
	if (!bClosed && Style.bCapEnds)
	{
		auto EmitCap = [&](const int32 RingIdx, const bool bIsStartCap)
		{
			const FVector CapNormal = bIsStartCap ? -Tangents[RingIdx] : Tangents[RingIdx];
			const FLinearColor CapColor = bIsStartCap ? Style.StartColor : Style.EndColor;
			const FProcMeshTangent CapTan(RingNormals[RingIdx], false);

			const int32 CenterIdx = OutMeshData.Vertices.Num();
			OutMeshData.Vertices.Add(SpinePts[RingIdx]);
			OutMeshData.Normals.Add(CapNormal);
			OutMeshData.UVs.Add(FVector2D(0.5f, 0.5f));
			OutMeshData.VertexColors.Add(CapColor);
			OutMeshData.Tangents.Add(CapTan);

			const int32 RimBaseIdx = OutMeshData.Vertices.Num();
			for (int32 s = 0; s < Sides; ++s)
			{
				const double Angle = (static_cast<double>(s) / static_cast<double>(Sides)) * UE_TWO_PI;
				const double CosA = FMath::Cos(Angle);
				const double SinA = FMath::Sin(Angle);
				const FVector RadialOut = (CosA * RingNormals[RingIdx] + SinA * RingBinormals[RingIdx]).GetSafeNormal();

				OutMeshData.Vertices.Add(SpinePts[RingIdx] + RadialOut * Radius);
				OutMeshData.Normals.Add(CapNormal);
				OutMeshData.UVs.Add(FVector2D(static_cast<float>(0.5 + 0.5 * CosA), static_cast<float>(0.5 + 0.5 * SinA)));
				OutMeshData.VertexColors.Add(CapColor);
				OutMeshData.Tangents.Add(CapTan);
			}

			// 验证：B=N(Angle=0), C=B(Angle=90°): Cross(C-Center, B-Center) = (+Z)x(+Y) = -X = -T
			// 故起点端帽（朝 -T）为 (Center, Rim0, Rim1)，终点端帽（朝 +T）为 (Center, Rim1, Rim0)
			for (int32 s = 0; s < Sides; ++s)
			{
				const int32 R0 = RimBaseIdx + s;
				const int32 R1 = RimBaseIdx + ((s + 1) % Sides);
				if (bIsStartCap)
				{
					OutMeshData.Triangles.Add(CenterIdx);
					OutMeshData.Triangles.Add(R0);
					OutMeshData.Triangles.Add(R1);
				}
				else
				{
					OutMeshData.Triangles.Add(CenterIdx);
					OutMeshData.Triangles.Add(R1);
					OutMeshData.Triangles.Add(R0);
				}
			}
		};

		EmitCap(0, true);
		EmitCap(NumRings - 1, false);
	}

	OutMeshData.OutputPolygonCount = 1;
	OutMeshData.bSucceeded = (OutMeshData.Vertices.Num() >= 3 && OutMeshData.Triangles.Num() >= 3);
	return OutMeshData.bSucceeded;
}

bool FRVDGeometryBuilder::BuildPolygonMesh(
	TConstArrayView<FVector> BoundaryPoints,
	const FRVDPolygonStyle& Style,
	FRVDMeshData& OutFillMeshData,
	FRVDMeshData* OutOptionalOutlineMeshData,
	FRVDMeshData* OutOptionalWallMeshData,
	FRVDMeshData* OutOptionalTopCapMeshData)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_BuildPolygonMesh);

	using namespace UE::Geometry;
	using namespace RVDGeometryInternal;

	OutFillMeshData.Reset();
	if (OutOptionalOutlineMeshData)
	{
		OutOptionalOutlineMeshData->Reset();
	}
	if (OutOptionalWallMeshData)
	{
		OutOptionalWallMeshData->Reset();
	}
	if (OutOptionalTopCapMeshData)
	{
		OutOptionalTopCapMeshData->Reset();
	}
	OutFillMeshData.InputPointCount = BoundaryPoints.Num();

	if (BoundaryPoints.Num() < 3)
	{
		OutFillMeshData.FailureReason = TEXT("多边形边界点不足（至少需要 3 个点）");
		return false;
	}

	// 1. 清洗相邻重合点与首尾重复点
	TArray<FVector> CleanedPts3D;
	SimplifyPolylineRDP(BoundaryPoints, 0.0f, CleanedPts3D, true);
	OutFillMeshData.ProcessedPointCount = CleanedPts3D.Num();

	if (CleanedPts3D.Num() < 3)
	{
		OutFillMeshData.FailureReason = TEXT("去重后有效多边形顶点不足 3 个");
		return false;
	}

	FCenterlineProjectionCache BoundaryCache;
	BoundaryCache.Build(CleanedPts3D, static_cast<double>(Style.HeightOffsetCm), true);

	// 2. 构造 2D 初始多边形并送入 Clipper2 PolygonsUnion：自动消除任意鼠标绘制产生的自交边、蝴蝶结与重复点
	FPolygon2d RawPoly2D(BoundaryCache.Points2D);
	if (RawPoly2D.SignedArea() < 0.0)
	{
		RawPoly2D.Reverse();
	}

	TArray<FGeneralPolygon2d> UnionInputs;
	UnionInputs.Add(FGeneralPolygon2d(RawPoly2D));

	TArray<FGeneralPolygon2d> CleanPolygons;
	if (!PolygonsUnion(UnionInputs, CleanPolygons, true) || CleanPolygons.IsEmpty())
	{
		OutFillMeshData.FailureReason = TEXT("多边形 Clipper2 自交净化失败（可能所有顶点共线）");
		return false;
	}

	// 3. 若边界存在明显 3D 高度起伏，对长边做共线细分后再三角化
	const bool bNeedSubdiv = (BoundaryCache.ZSpan > 5.0) && (Style.Max3DSubdivisionEdgeLengthCm > 10.0f);
	if (bNeedSubdiv)
	{
		for (FGeneralPolygon2d& Poly : CleanPolygons)
		{
			SubdivideGeneralPolygonIfNeeded(Poly, static_cast<double>(Style.Max3DSubdivisionEdgeLengthCm));
		}
	}

	OutFillMeshData.OutputPolygonCount = CleanPolygons.Num();
	const double SafeTileCm = FMath::Max(10.0, static_cast<double>(Style.UVTileSizeCm));
	const bool bHasWall = (Style.WallHeightCm > 1.0f);
	const bool bNeedTopCap = bHasWall && Style.bGenerateTopCap && (OutOptionalTopCapMeshData != nullptr);
	const double WallH = bHasWall ? static_cast<double>(Style.WallHeightCm) : 0.0;

	// 4. 约束 Delaunay 三角化（CDT）构建地面填充面与可选顶盖面（共用同一干净三角网，100% 严丝合缝）
	for (const FGeneralPolygon2d& GeneralPoly : CleanPolygons)
	{
		OutFillMeshData.OutputHoleCount += GeneralPoly.GetHoles().Num();
		const double PolyNetArea = ComputeGeneralPolygonNetArea(GeneralPoly);
		const double PolyPerim = ComputePolygonPerimeter(GeneralPoly.GetOuter());
		OutFillMeshData.ExpectedNetAreaCm2 += PolyNetArea;
		OutFillMeshData.PerimeterOrLengthCm += PolyPerim;

		if (bNeedTopCap)
		{
			OutOptionalTopCapMeshData->OutputPolygonCount += 1;
			OutOptionalTopCapMeshData->OutputHoleCount += GeneralPoly.GetHoles().Num();
			OutOptionalTopCapMeshData->ExpectedNetAreaCm2 += PolyNetArea;
			OutOptionalTopCapMeshData->PerimeterOrLengthCm += PolyPerim;
		}

		if (!Style.bGenerateGroundFill && !bNeedTopCap)
		{
			continue;
		}

		TArray<FVector2d> TriVerts2D;
		const TArray<FIndex3i> Tris = ConstrainedDelaunayTriangulateWithVertices<double>(GeneralPoly, TriVerts2D);
		if (TriVerts2D.Num() < 3 || Tris.IsEmpty())
		{
			continue;
		}

		auto AppendTriangulatedCap = [&](FRVDMeshData& TargetMesh, const double ExtraZOffset, const bool bMirrorBottom)
		{
			const int32 BaseVertIdx = TargetMesh.Vertices.Num();
			const int32 NumPolyVerts = TriVerts2D.Num();
			const int32 Mult = bMirrorBottom ? 2 : 1;

			TargetMesh.Vertices.Reserve(TargetMesh.Vertices.Num() + NumPolyVerts * Mult);
			TargetMesh.Normals.Reserve(TargetMesh.Normals.Num() + NumPolyVerts * Mult);
			TargetMesh.UVs.Reserve(TargetMesh.UVs.Num() + NumPolyVerts * Mult);
			TargetMesh.VertexColors.Reserve(TargetMesh.VertexColors.Num() + NumPolyVerts * Mult);
			TargetMesh.Tangents.Reserve(TargetMesh.Tangents.Num() + NumPolyVerts * Mult);
			TargetMesh.Triangles.Reserve(TargetMesh.Triangles.Num() + Tris.Num() * 3 * Mult);

			for (const FVector2d& V2 : TriVerts2D)
			{
				const double VertexZ = ((BoundaryCache.ZSpan > 1.0) ? BoundaryCache.Project2DPoint(V2).HeightZ : BoundaryCache.AvgZ) + ExtraZOffset;
				TargetMesh.Vertices.Add(FVector(V2.X, V2.Y, VertexZ));
				TargetMesh.Normals.Add(FVector::UpVector);
				TargetMesh.UVs.Add(FVector2D(static_cast<float>(V2.X / SafeTileCm), static_cast<float>(V2.Y / SafeTileCm)));
				TargetMesh.VertexColors.Add(Style.FillColor);
				TargetMesh.Tangents.Add(FProcMeshTangent(FVector::ForwardVector, false));
			}

			for (const FIndex3i& Tri : Tris)
			{
				if (!TriVerts2D.IsValidIndex(Tri.A) || !TriVerts2D.IsValidIndex(Tri.B) || !TriVerts2D.IsValidIndex(Tri.C))
				{
					continue;
				}
				const double SignedArea2 = Cross2D(TriVerts2D[Tri.A], TriVerts2D[Tri.B], TriVerts2D[Tri.C]);
				if (FMath::Abs(SignedArea2) <= 1e-4)
				{
					continue;
				}

				TargetMesh.TriangulatedAreaCm2 += FMath::Abs(SignedArea2) * 0.5;
				if (SignedArea2 > 0.0)
				{
					TargetMesh.Triangles.Add(BaseVertIdx + Tri.A);
					TargetMesh.Triangles.Add(BaseVertIdx + Tri.C);
					TargetMesh.Triangles.Add(BaseVertIdx + Tri.B);
				}
				else
				{
					TargetMesh.Triangles.Add(BaseVertIdx + Tri.A);
					TargetMesh.Triangles.Add(BaseVertIdx + Tri.B);
					TargetMesh.Triangles.Add(BaseVertIdx + Tri.C);
				}
			}

			if (bMirrorBottom)
			{
				AppendBottomFaceMirror(TargetMesh, BaseVertIdx, NumPolyVerts, TriVerts2D, Tris);
			}
		};

		if (Style.bGenerateGroundFill)
		{
			AppendTriangulatedCap(OutFillMeshData, 0.0, Style.bGenerateBottomFace);
		}
		if (bNeedTopCap)
		{
			AppendTriangulatedCap(*OutOptionalTopCapMeshData, WallH, false);
		}
	}

	if (bNeedTopCap && OutOptionalTopCapMeshData->Vertices.Num() >= 3 && OutOptionalTopCapMeshData->Triangles.Num() >= 3)
	{
		OutOptionalTopCapMeshData->bSucceeded = true;
	}

	// 5. 若启用 3D 围墙拉伸（WallHeightCm > 0），沿所有净化后的外环与孔洞环垂直拉伸四周围墙（外法线严格朝外）
	if (bHasWall && OutOptionalWallMeshData != nullptr)
	{
		auto ExtrudeRingWalls = [&](const FPolygon2d& RawRing, const bool bIsOuterCCW)
		{
			FPolygon2d OrientedRing = RawRing;
			const double Area = OrientedRing.SignedArea();
			// 外环统一数学 CCW（Area > 0），孔洞环统一数学 CW（Area < 0）：
			// 如此对于任一边 A -> B，右侧法线 (dy, -dx, 0) 对外环指向多边形外部、对孔洞指向孔洞内腔（均严格朝向可见空气侧）
			if ((bIsOuterCCW && Area < 0.0) || (!bIsOuterCCW && Area > 0.0))
			{
				OrientedRing.Reverse();
			}

			const TArray<FVector2d>& RingVerts = OrientedRing.GetVertices();
			const int32 N = RingVerts.Num();
			if (N < 3)
			{
				return;
			}

			double AccumPerim = 0.0;
			OutOptionalWallMeshData->Vertices.Reserve(OutOptionalWallMeshData->Vertices.Num() + N * 4);
			OutOptionalWallMeshData->Normals.Reserve(OutOptionalWallMeshData->Normals.Num() + N * 4);
			OutOptionalWallMeshData->UVs.Reserve(OutOptionalWallMeshData->UVs.Num() + N * 4);
			OutOptionalWallMeshData->VertexColors.Reserve(OutOptionalWallMeshData->VertexColors.Num() + N * 4);
			OutOptionalWallMeshData->Tangents.Reserve(OutOptionalWallMeshData->Tangents.Num() + N * 4);
			OutOptionalWallMeshData->Triangles.Reserve(OutOptionalWallMeshData->Triangles.Num() + N * 6);

			for (int32 i = 0; i < N; ++i)
			{
				const FVector2d& A2 = RingVerts[i];
				const FVector2d& B2 = RingVerts[(i + 1) % N];
				const FVector2d Edge2D = B2 - A2;
				const double SegLen = Edge2D.Length();
				if (SegLen <= 1e-3)
				{
					continue;
				}

				const double ZA = (BoundaryCache.ZSpan > 1.0) ? BoundaryCache.Project2DPoint(A2).HeightZ : BoundaryCache.AvgZ;
				const double ZB = (BoundaryCache.ZSpan > 1.0) ? BoundaryCache.Project2DPoint(B2).HeightZ : BoundaryCache.AvgZ;

				const FVector BotA(A2.X, A2.Y, ZA);
				const FVector BotB(B2.X, B2.Y, ZB);
				const FVector TopA(A2.X, A2.Y, ZA + WallH);
				const FVector TopB(B2.X, B2.Y, ZB + WallH);

				const FVector EdgeDir3D = (BotB - BotA).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
				const FVector OutNormal = FVector(Edge2D.Y, -Edge2D.X, 0.0).GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
				const FProcMeshTangent WallTan(EdgeDir3D, false);

				const float U0 = static_cast<float>(AccumPerim / SafeTileCm);
				const float U1 = static_cast<float>((AccumPerim + SegLen) / SafeTileCm);
				AccumPerim += SegLen;

				const int32 Base = OutOptionalWallMeshData->Vertices.Num();
				OutOptionalWallMeshData->Vertices.Add(BotA); // Base + 0
				OutOptionalWallMeshData->Vertices.Add(BotB); // Base + 1
				OutOptionalWallMeshData->Vertices.Add(TopB); // Base + 2
				OutOptionalWallMeshData->Vertices.Add(TopA); // Base + 3

				OutOptionalWallMeshData->Normals.Add(OutNormal);
				OutOptionalWallMeshData->Normals.Add(OutNormal);
				OutOptionalWallMeshData->Normals.Add(OutNormal);
				OutOptionalWallMeshData->Normals.Add(OutNormal);

				OutOptionalWallMeshData->UVs.Add(FVector2D(U0, 0.0f));
				OutOptionalWallMeshData->UVs.Add(FVector2D(U1, 0.0f));
				OutOptionalWallMeshData->UVs.Add(FVector2D(U1, 1.0f));
				OutOptionalWallMeshData->UVs.Add(FVector2D(U0, 1.0f));

				OutOptionalWallMeshData->VertexColors.Add(Style.WallColor);
				OutOptionalWallMeshData->VertexColors.Add(Style.WallColor);
				OutOptionalWallMeshData->VertexColors.Add(Style.WallColor);
				OutOptionalWallMeshData->VertexColors.Add(Style.WallColor);

				OutOptionalWallMeshData->Tangents.Add(WallTan);
				OutOptionalWallMeshData->Tangents.Add(WallTan);
				OutOptionalWallMeshData->Tangents.Add(WallTan);
				OutOptionalWallMeshData->Tangents.Add(WallTan);

				// UE ProceduralMesh 左手系正面法线 = Cross(V2 - V0, V1 - V0)
				// 验证：若 Edge = (+1,0,0)，OutNormal = (0,-1,0)，V0=BotA, V1=BotB(+X), V2=TopB(+X,+Z):
				// Cross(V2-V0, V1-V0) = (+1,0,+1) x (+1,0,0) = (0,+1,0) 反了 -> 所以 (BotA, TopB, BotB) 的 Cross = (0,-1,0) = OutNormal！
				auto EmitOutwardTri = [&](const int32 IA, const int32 IB, const int32 IC)
				{
					const FVector& P0 = OutOptionalWallMeshData->Vertices[IA];
					const FVector& P1 = OutOptionalWallMeshData->Vertices[IB];
					const FVector& P2 = OutOptionalWallMeshData->Vertices[IC];
					const FVector FrontN = FVector::CrossProduct(P2 - P0, P1 - P0);
					if (FVector::DotProduct(FrontN, OutNormal) >= 0.0)
					{
						OutOptionalWallMeshData->Triangles.Add(IA);
						OutOptionalWallMeshData->Triangles.Add(IB);
						OutOptionalWallMeshData->Triangles.Add(IC);
					}
					else
					{
						OutOptionalWallMeshData->Triangles.Add(IA);
						OutOptionalWallMeshData->Triangles.Add(IC);
						OutOptionalWallMeshData->Triangles.Add(IB);
					}
				};

				EmitOutwardTri(Base + 0, Base + 2, Base + 1);
				EmitOutwardTri(Base + 0, Base + 3, Base + 2);
				OutOptionalWallMeshData->TriangulatedAreaCm2 += SegLen * WallH;
			}
			OutOptionalWallMeshData->PerimeterOrLengthCm += AccumPerim;
		};

		for (const FGeneralPolygon2d& GeneralPoly : CleanPolygons)
		{
			ExtrudeRingWalls(GeneralPoly.GetOuter(), true);
			for (const FPolygon2d& Hole : GeneralPoly.GetHoles())
			{
				ExtrudeRingWalls(Hole, false);
			}
		}

		OutOptionalWallMeshData->OutputPolygonCount = CleanPolygons.Num();
		OutOptionalWallMeshData->bSucceeded = (OutOptionalWallMeshData->Vertices.Num() >= 3 && OutOptionalWallMeshData->Triangles.Num() >= 3);
	}

	const bool bAnyValidSurface =
		(OutFillMeshData.Vertices.Num() >= 3 && OutFillMeshData.Triangles.Num() >= 3)
		|| (OutOptionalWallMeshData && OutOptionalWallMeshData->bSucceeded)
		|| (OutOptionalTopCapMeshData && OutOptionalTopCapMeshData->bSucceeded);

	if (!bAnyValidSurface)
	{
		OutFillMeshData.FailureReason = TEXT("多边形未产出有效三角面（可能面积为零）");
		return false;
	}

	OutFillMeshData.bSucceeded = true;

	// 6. 可选生成无折叠闭合高光边框线（带顶盖时贴在顶盖边缘，否则贴在地面底边）
	if (OutOptionalOutlineMeshData && Style.bDrawOutline && Style.OutlineWidthCm >= 2.0f)
	{
		FRVDRibbonStyle OutlineRibbonStyle;
		OutlineRibbonStyle.WidthCm = Style.OutlineWidthCm;
		OutlineRibbonStyle.JoinType = ERVDRibbonJoinType::Round;
		OutlineRibbonStyle.EndType = ERVDRibbonEndType::ClosedLoop;
		OutlineRibbonStyle.PatternMode = ERVDRibbonPatternMode::Solid;
		OutlineRibbonStyle.bEnableEndArrowHead = false;
		OutlineRibbonStyle.bGenerateBottomFace = false;
		OutlineRibbonStyle.HeightOffsetCm = (bHasWall && Style.bGenerateTopCap) ? static_cast<float>(WallH + 1.5) : 1.5f;
		OutlineRibbonStyle.SimplifyToleranceCm = 0.0f;
		OutlineRibbonStyle.Max3DSubdivisionEdgeLengthCm = Style.Max3DSubdivisionEdgeLengthCm;
		OutlineRibbonStyle.StartColor = Style.OutlineColor;
		OutlineRibbonStyle.EndColor = Style.OutlineColor;
		OutlineRibbonStyle.UVTileLengthCm = Style.UVTileSizeCm;

		for (const FGeneralPolygon2d& GeneralPoly : CleanPolygons)
		{
			const TArray<FVector2d>& Outer2D = GeneralPoly.GetOuter().GetVertices();
			if (Outer2D.Num() < 3)
			{
				continue;
			}
			TArray<FVector> Ring3D;
			Ring3D.Reserve(Outer2D.Num());
			for (const FVector2d& V2 : Outer2D)
			{
				const double Z = (BoundaryCache.ZSpan > 1.0) ? BoundaryCache.Project2DPoint(V2).HeightZ : BoundaryCache.AvgZ;
				Ring3D.Add(FVector(V2.X, V2.Y, Z));
			}

			FRVDMeshData RingOutline;
			if (BuildRibbonMesh(Ring3D, OutlineRibbonStyle, RingOutline) && RingOutline.IsValidMesh())
			{
				const int32 BaseV = OutOptionalOutlineMeshData->Vertices.Num();
				OutOptionalOutlineMeshData->Vertices.Append(RingOutline.Vertices);
				OutOptionalOutlineMeshData->Normals.Append(RingOutline.Normals);
				OutOptionalOutlineMeshData->UVs.Append(RingOutline.UVs);
				OutOptionalOutlineMeshData->VertexColors.Append(RingOutline.VertexColors);
				OutOptionalOutlineMeshData->Tangents.Append(RingOutline.Tangents);
				OutOptionalOutlineMeshData->Triangles.Reserve(OutOptionalOutlineMeshData->Triangles.Num() + RingOutline.Triangles.Num());
				for (const int32 Idx : RingOutline.Triangles)
				{
					OutOptionalOutlineMeshData->Triangles.Add(BaseV + Idx);
				}
				OutOptionalOutlineMeshData->TriangulatedAreaCm2 += RingOutline.TriangulatedAreaCm2;
				OutOptionalOutlineMeshData->ExpectedNetAreaCm2 += RingOutline.ExpectedNetAreaCm2;
				OutOptionalOutlineMeshData->OutputPolygonCount += RingOutline.OutputPolygonCount;
				OutOptionalOutlineMeshData->bSucceeded = true;
			}
		}
	}

	return true;
}
