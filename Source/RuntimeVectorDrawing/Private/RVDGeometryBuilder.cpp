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

			// 修复外圆弧拐角投影：当点落在相邻两段共享拐点的外侧圆弧扇区时，
			// 不能用与单段法向的点积（会导致外圆弧边缘 V 从 0/1 错误掉到 0.5），必须使用完整径向欧氏距离带外侧符号！
			int32 SharedCornerIdx = INDEX_NONE;
			if (BestT >= 1.0 - 1e-6 && (bClosed || NextIdx < NumPts - 1))
			{
				SharedCornerIdx = NextIdx;
			}
			else if (BestT <= 1e-6 && (bClosed || BestSegIdx > 0))
			{
				SharedCornerIdx = BestSegIdx;
			}

			if (SharedCornerIdx != INDEX_NONE && NumPts >= 3)
			{
				const int32 PrevCornerPtIdx = (SharedCornerIdx - 1 + NumPts) % NumPts;
				const int32 NextCornerPtIdx = (SharedCornerIdx + 1) % NumPts;
				const FVector2d CornerDirIn = (Points2D[SharedCornerIdx] - Points2D[PrevCornerPtIdx]).GetSafeNormal();
				const FVector2d CornerDirOut = (Points2D[NextCornerPtIdx] - Points2D[SharedCornerIdx]).GetSafeNormal();
				const double CrossTurn = CornerDirIn.X * CornerDirOut.Y - CornerDirIn.Y * CornerDirOut.X;
				if (FMath::Abs(CrossTurn) > 1e-4)
				{
					const FVector2d CornerDelta = QueryXY - Points2D[SharedCornerIdx];
					// 点位于拐点外圆弧扇区：沿 DirIn 向前超出拐点 且 沿 -DirOut 向后超出拐点
					if (FVector2d::DotProduct(CornerDelta, CornerDirIn) >= -1e-4
						&& FVector2d::DotProduct(CornerDelta, -CornerDirOut) >= -1e-4)
					{
						const double OuterSign = (CrossTurn > 0.0) ? -1.0 : 1.0;
						Result.SignedLateralDistCm = OuterSign * CornerDelta.Length();
					}
				}
			}

			return Result;
		}
	};

	static void AppendBottomFaceMirrorFromEmittedRange(
		FRVDMeshData& InOutMeshData,
		const int32 TopBaseVertIdx,
		const int32 NumTopVerts,
		const int32 TopBaseTriIdx,
		const int32 NumTopTriIndices)
	{
		if (NumTopVerts <= 0 || NumTopTriIndices < 3)
		{
			return;
		}
		const int32 BottomBaseVertIdx = InOutMeshData.Vertices.Num();
		InOutMeshData.Vertices.Reserve(BottomBaseVertIdx + NumTopVerts);
		InOutMeshData.Normals.Reserve(BottomBaseVertIdx + NumTopVerts);
		InOutMeshData.UVs.Reserve(BottomBaseVertIdx + NumTopVerts);
		InOutMeshData.VertexColors.Reserve(BottomBaseVertIdx + NumTopVerts);
		InOutMeshData.Tangents.Reserve(BottomBaseVertIdx + NumTopVerts);

		for (int32 v = 0; v < NumTopVerts; ++v)
		{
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

		const int32 VertOffset = BottomBaseVertIdx - TopBaseVertIdx;
		InOutMeshData.Triangles.Reserve(InOutMeshData.Triangles.Num() + NumTopTriIndices);
		for (int32 i = 0; i + 2 < NumTopTriIndices; i += 3)
		{
			const int32 I0 = InOutMeshData.Triangles[TopBaseTriIdx + i + 0] + VertOffset;
			const int32 I1 = InOutMeshData.Triangles[TopBaseTriIdx + i + 1] + VertOffset;
			const int32 I2 = InOutMeshData.Triangles[TopBaseTriIdx + i + 2] + VertOffset;
			// 翻转绕序使底面法线朝 -Z
			InOutMeshData.Triangles.Add(I0);
			InOutMeshData.Triangles.Add(I2);
			InOutMeshData.Triangles.Add(I1);
		}
	}

	/**
	 * 拐角极坐标流场扇区：
	 * 以内侧拐角点 InnerApex 为展开中心，将入口垂直横断面 (ArcInCm) 与出口垂直横断面 (ArcOutCm) 之间的整个弯道区域
	 * 映射为严格无畸变的极坐标流场：
	 * - U 随绕 InnerApex 的转角 alpha ∈ [0,1] 从 ArcInCm 匀速推进到 ArcOutCm，与两侧直道 C0 无缝衔接；
	 * - V 沿每条射线从内角点 (V_inner) 线性映射到外轮廓解析交点 (V_outer)，确保外圆弧严格锁定 V=0/1、中轴线精准对齐 V=0.5！
	 */
	struct FRibbonCornerSector
	{
		int32 CornerVertexIdx = INDEX_NONE;
		FVector2d CornerPt = FVector2d::ZeroVector;
		FVector2d InnerApex = FVector2d::ZeroVector;
		FVector2d DirIn = FVector2d::UnitX();
		FVector2d DirOut = FVector2d::UnitY();
		FVector2d OuterNormIn = FVector2d::ZeroVector;
		FVector2d OuterNormOut = FVector2d::ZeroVector;
		FVector2d OuterBisector = FVector2d::ZeroVector;
		FVector2d OuterInPt = FVector2d::ZeroVector;
		FVector2d OuterOutPt = FVector2d::ZeroVector;
		double TurnSign = 1.0;
		double InnerSign = 1.0;
		double OuterSign = -1.0;
		double TurnAngleRad = 0.0;
		double TrimDistCm = 0.0;
		double ArcInCm = 0.0;
		double ArcOutCm = 0.0;
		double HalfWidthCm = 1.0;
		ERVDRibbonJoinType JoinType = ERVDRibbonJoinType::Round;
		double MiterLimit = 2.5;
		bool bValid = false;

		double ComputeOuterBoundaryDistance(const FVector2d& RayDirUnit) const
		{
			double BestT = TNumericLimits<double>::Max();

			const double DenIn = FVector2d::DotProduct(RayDirUnit, OuterNormIn);
			if (DenIn > 1e-5)
			{
				const double TIn = (2.0 * HalfWidthCm) / DenIn;
				if (TIn > 0.0)
				{
					BestT = FMath::Min(BestT, TIn);
				}
			}

			const double DenOut = FVector2d::DotProduct(RayDirUnit, OuterNormOut);
			if (DenOut > 1e-5)
			{
				const double TOut = (2.0 * HalfWidthCm) / DenOut;
				if (TOut > 0.0)
				{
					BestT = FMath::Min(BestT, TOut);
				}
			}

			if (JoinType == ERVDRibbonJoinType::Round)
			{
				// 解析求射线 InnerApex + t * RayDirUnit 与外圆弧圆 |P - CornerPt| = HalfWidthCm 的出射交点
				const FVector2d M = InnerApex - CornerPt;
				const double B = FVector2d::DotProduct(M, RayDirUnit);
				const double C = M.SquaredLength() - HalfWidthCm * HalfWidthCm;
				const double Disc = B * B - C;
				if (Disc >= 0.0)
				{
					const double TArc = -B + FMath::Sqrt(Disc);
					if (TArc > 0.0)
					{
						const FVector2d HitFromCorner = (InnerApex + RayDirUnit * TArc) - CornerPt;
						if (FVector2d::DotProduct(HitFromCorner, DirIn) >= -1e-3
							&& FVector2d::DotProduct(HitFromCorner, -DirOut) >= -1e-3)
						{
							BestT = FMath::Min(BestT, TArc);
						}
					}
				}
			}
			else if (JoinType == ERVDRibbonJoinType::Square)
			{
				const double DenBis = FVector2d::DotProduct(RayDirUnit, OuterBisector);
				if (DenBis > 1e-5)
				{
					const FVector2d PlanePt = CornerPt + OuterBisector * HalfWidthCm;
					const double TBevel = FVector2d::DotProduct(PlanePt - InnerApex, OuterBisector) / DenBis;
					if (TBevel > 0.0)
					{
						BestT = FMath::Min(BestT, TBevel);
					}
				}
			}
			else if (JoinType == ERVDRibbonJoinType::Miter)
			{
				const double DenBis = FVector2d::DotProduct(RayDirUnit, OuterBisector);
				if (DenBis > 1e-5)
				{
					const FVector2d PlanePt = CornerPt + OuterBisector * (HalfWidthCm * FMath::Max(2.0, MiterLimit));
					const double TClamp = FVector2d::DotProduct(PlanePt - InnerApex, OuterBisector) / DenBis;
					if (TClamp > 0.0)
					{
						BestT = FMath::Min(BestT, TClamp);
					}
				}
			}

			return (BestT < TNumericLimits<double>::Max() * 0.5) ? BestT : (2.0 * HalfWidthCm);
		}

		bool EvaluatePoint(
			const FVector2d& QueryXY,
			double& OutAlpha,
			double& OutRadiusRatio,
			const double DistTolCm = 2.5,
			const double AngleTolRad = 0.025) const
		{
			if (!bValid)
			{
				return false;
			}

			const FVector2d W = QueryXY - InnerApex;
			const double Dist = W.Length();
			if (Dist <= 1e-3)
			{
				OutAlpha = 0.5;
				OutRadiusRatio = 0.0;
				return true;
			}

			const FVector2d WHat = W / Dist;
			const double CrossVal = (OuterNormIn.X * WHat.Y - OuterNormIn.Y * WHat.X) * TurnSign;
			const double DotVal = FVector2d::DotProduct(OuterNormIn, WHat);
			const double SignedAngle = FMath::Atan2(CrossVal, DotVal);
			if (SignedAngle < -AngleTolRad || SignedAngle > TurnAngleRad + AngleTolRad)
			{
				return false;
			}

			const double OuterDist = ComputeOuterBoundaryDistance(WHat);
			if (Dist > OuterDist + DistTolCm)
			{
				return false;
			}

			OutAlpha = FMath::Clamp(SignedAngle / FMath::Max(1e-5, TurnAngleRad), 0.0, 1.0);
			OutRadiusRatio = FMath::Clamp(Dist / FMath::Max(1.0, OuterDist), 0.0, 1.0);
			return true;
		}
	};

	static void BuildValidCornerSectors(
		const FCenterlineProjectionCache& Cache,
		const double HalfWidthCm,
		const ERVDRibbonJoinType JoinType,
		const double MiterLimit,
		const double EndArrowTrimLenCm,
		TArray<FRibbonCornerSector>& OutSectors,
		TArray<double>& OutSegTrimStartCm,
		TArray<double>& OutSegTrimEndCm)
	{
		OutSectors.Reset();
		const int32 NumPts = Cache.Points2D.Num();
		const int32 NumSegs = Cache.bClosed ? NumPts : (NumPts - 1);
		OutSegTrimStartCm.Init(0.0, FMath::Max(0, NumSegs));
		OutSegTrimEndCm.Init(0.0, FMath::Max(0, NumSegs));

		if (NumPts < 3 || HalfWidthCm <= 1.0)
		{
			return;
		}

		TArray<double> SegLengths;
		SegLengths.SetNum(NumSegs);
		for (int32 i = 0; i < NumSegs; ++i)
		{
			SegLengths[i] = FVector2d::Distance(Cache.Points2D[i], Cache.Points2D[(i + 1) % NumPts]);
		}

		// 闭合环跳过索引 0 以避免起点/终点周期接缝跨越，开放折线仅处理内部拐点 [1 .. NumPts-2]
		const int32 FirstCorner = 1;
		const int32 LastCorner = NumPts - 2;
		TArray<FRibbonCornerSector> Candidates;
		Candidates.Reserve(FMath::Max(0, LastCorner - FirstCorner + 1));

		for (int32 k = FirstCorner; k <= LastCorner; ++k)
		{
			const int32 PrevSegIdx = k - 1;
			const int32 NextSegIdx = k;
			const double PrevLen = SegLengths[PrevSegIdx];
			const double NextLen = SegLengths[NextSegIdx];
			if (PrevLen <= 4.0 || NextLen <= 4.0)
			{
				continue;
			}

			const FVector2d DirIn = (Cache.Points2D[k] - Cache.Points2D[k - 1]) / PrevLen;
			const FVector2d DirOut = (Cache.Points2D[k + 1] - Cache.Points2D[k]) / NextLen;
			const double CrossVal = DirIn.X * DirOut.Y - DirIn.Y * DirOut.X;
			const double DotVal = FMath::Clamp(FVector2d::DotProduct(DirIn, DirOut), -1.0, 1.0);
			const double TurnAngle = FMath::Atan2(FMath::Abs(CrossVal), DotVal);

			// 仅对转角在 [3°, 160°] 的清晰拐角构建极坐标扇区（近似直线无需扇区，极端发卡弯由径向投影兜底）
			constexpr double MinTurnRad = 0.052; // ~3 deg
			constexpr double MaxTurnRad = 2.792; // ~160 deg
			if (TurnAngle < MinTurnRad || TurnAngle > MaxTurnRad)
			{
				continue;
			}

			const double TrimDist = HalfWidthCm * FMath::Tan(TurnAngle * 0.5);
			const double NextUsableLen = (NextSegIdx == NumSegs - 1 && EndArrowTrimLenCm > 0.0)
				? FMath::Max(0.0, NextLen - EndArrowTrimLenCm * 1.02)
				: NextLen;
			if (TrimDist >= PrevLen * 0.94 || TrimDist >= NextUsableLen * 0.94)
			{
				continue;
			}

			const double TurnSign = (CrossVal >= 0.0) ? 1.0 : -1.0;
			const double InnerSign = TurnSign;
			const double OuterSign = -TurnSign;
			const FVector2d RightIn(-DirIn.Y, DirIn.X);
			const FVector2d RightOut(-DirOut.Y, DirOut.X);

			FRibbonCornerSector Sector;
			Sector.CornerVertexIdx = k;
			Sector.CornerPt = Cache.Points2D[k];
			Sector.DirIn = DirIn;
			Sector.DirOut = DirOut;
			Sector.TurnSign = TurnSign;
			Sector.InnerSign = InnerSign;
			Sector.OuterSign = OuterSign;
			Sector.TurnAngleRad = TurnAngle;
			Sector.TrimDistCm = TrimDist;
			Sector.HalfWidthCm = HalfWidthCm;
			Sector.JoinType = JoinType;
			Sector.MiterLimit = MiterLimit;
			Sector.OuterNormIn = RightIn * OuterSign;
			Sector.OuterNormOut = RightOut * OuterSign;
			Sector.OuterBisector = (Sector.OuterNormIn + Sector.OuterNormOut).GetSafeNormal();
			Sector.InnerApex = Sector.CornerPt - DirIn * TrimDist + (RightIn * InnerSign) * HalfWidthCm;
			Sector.OuterInPt = Sector.CornerPt - DirIn * TrimDist + Sector.OuterNormIn * HalfWidthCm;
			Sector.OuterOutPt = Sector.CornerPt + DirOut * TrimDist + Sector.OuterNormOut * HalfWidthCm;
			Sector.ArcInCm = Cache.AccumArcLengths2D[k] - TrimDist;
			Sector.ArcOutCm = Cache.AccumArcLengths2D[k] + TrimDist;
			Sector.bValid = true;
			Candidates.Add(Sector);
		}

		// 检查相邻拐角在同一线段上的切面退回距离之和不得冲突重叠
		for (int32 i = 0; i + 1 < Candidates.Num(); ++i)
		{
			FRibbonCornerSector& A = Candidates[i];
			FRibbonCornerSector& B = Candidates[i + 1];
			if (A.bValid && B.bValid && (B.CornerVertexIdx == A.CornerVertexIdx + 1))
			{
				const double SharedSegLen = SegLengths[A.CornerVertexIdx];
				if (A.TrimDistCm + B.TrimDistCm > SharedSegLen * 0.94)
				{
					// 两个相邻急弯距离过近导致切面互撞时，均退回安全径向投影以绝不产生重叠扇区
					A.bValid = false;
					B.bValid = false;
				}
			}
		}

		for (const FRibbonCornerSector& Sector : Candidates)
		{
			if (!Sector.bValid)
			{
				continue;
			}
			OutSectors.Add(Sector);
			OutSegTrimEndCm[Sector.CornerVertexIdx - 1] = Sector.TrimDistCm;
			OutSegTrimStartCm[Sector.CornerVertexIdx] = Sector.TrimDistCm;
		}
	}

	static double PointToSegmentDistSq2D(const FVector2d& P, const FVector2d& A, const FVector2d& B, double* OutT = nullptr)
	{
		const FVector2d AB = B - A;
		const double LenSq = AB.SquaredLength();
		double T = 0.0;
		if (LenSq > 1e-8)
		{
			T = FMath::Clamp(FVector2d::DotProduct(P - A, AB) / LenSq, 0.0, 1.0);
		}
		if (OutT)
		{
			*OutT = T;
		}
		return FVector2d::DistSquared(P, A + AB * T);
	}

	static bool DoSegmentsIntersect2D(
		const FVector2d& A,
		const FVector2d& B,
		const FVector2d& C,
		const FVector2d& D,
		const double EndpointTolSq = 1.0)
	{
		// 共享端点不算非法相交
		if (FVector2d::DistSquared(A, C) <= EndpointTolSq || FVector2d::DistSquared(A, D) <= EndpointTolSq
			|| FVector2d::DistSquared(B, C) <= EndpointTolSq || FVector2d::DistSquared(B, D) <= EndpointTolSq)
		{
			return false;
		}

		const double C1 = Cross2D(A, B, C);
		const double C2 = Cross2D(A, B, D);
		const double C3 = Cross2D(C, D, A);
		const double C4 = Cross2D(C, D, B);

		if (((C1 > 1e-4 && C2 < -1e-4) || (C1 < -1e-4 && C2 > 1e-4))
			&& ((C3 > 1e-4 && C4 < -1e-4) || (C3 < -1e-4 && C4 > 1e-4)))
		{
			return true;
		}

		// 共线或近切重叠兜底
		if (PointToSegmentDistSq2D(C, A, B) <= EndpointTolSq || PointToSegmentDistSq2D(D, A, B) <= EndpointTolSq
			|| PointToSegmentDistSq2D(A, C, D) <= EndpointTolSq || PointToSegmentDistSq2D(B, C, D) <= EndpointTolSq)
		{
			return true;
		}
		return false;
	}

	/** 在多边形外环的边上共线插入精确点（不改变 0.0001cm 外轮廓形状，使切面约束边精准落于边界顶点上） */
	static void InsertCollinearPointsIntoRing(FPolygon2d& InOutRing, TConstArrayView<FVector2d> CandidatePts, const double MaxSnapDistCm = 1.2)
	{
		if (CandidatePts.IsEmpty() || InOutRing.VertexCount() < 3)
		{
			return;
		}

		TArray<FVector2d> Verts = InOutRing.GetVertices();
		const double MaxSnapDistSq = MaxSnapDistCm * MaxSnapDistCm;
		constexpr double MinEndpointClearanceSq = 4.0; // 距现有端点 < 2cm 直接复用现有顶点，不产生碎边

		for (const FVector2d& Cand : CandidatePts)
		{
			int32 BestEdgeIdx = INDEX_NONE;
			double BestDistSq = MaxSnapDistSq;
			FVector2d BestProj = Cand;

			const int32 N = Verts.Num();
			bool bAlreadyNearVertex = false;
			for (int32 i = 0; i < N; ++i)
			{
				if (FVector2d::DistSquared(Verts[i], Cand) <= MinEndpointClearanceSq)
				{
					bAlreadyNearVertex = true;
					break;
				}
			}
			if (bAlreadyNearVertex)
			{
				continue;
			}

			for (int32 i = 0; i < N; ++i)
			{
				const FVector2d& A = Verts[i];
				const FVector2d& B = Verts[(i + 1) % N];
				double T = 0.0;
				const double DistSq = PointToSegmentDistSq2D(Cand, A, B, &T);
				if (DistSq < BestDistSq && T > 1e-3 && T < 1.0 - 1e-3)
				{
					const FVector2d Proj = A + (B - A) * T;
					if (FVector2d::DistSquared(Proj, A) > MinEndpointClearanceSq
						&& FVector2d::DistSquared(Proj, B) > MinEndpointClearanceSq)
					{
						BestDistSq = DistSq;
						BestEdgeIdx = i;
						BestProj = Proj;
					}
				}
			}

			if (BestEdgeIdx != INDEX_NONE)
			{
				Verts.Insert(BestProj, BestEdgeIdx + 1);
			}
		}

		InOutRing.SetVertices(MoveTemp(Verts));
	}

	/**
	 * 安全增强 CDT 剖分：
	 * - 先注入合法拐角切面约束边（入口/出口垂直横断面），再注入拐角扇区径向同心环点与直道中心线脊柱 Steiner 点；
	 * - 所有注入均做严格多边形内部性与非相交检验，剖分完成后校验面积守恒，若极端退化自动无缝回退标准 CDT。
	 */
	struct FVertexUVDedupeKey
	{
		int32 OrigVertIdx = 0;
		int32 QuantU = 0;
		int32 QuantV = 0;

		bool operator==(const FVertexUVDedupeKey& Other) const
		{
			return OrigVertIdx == Other.OrigVertIdx && QuantU == Other.QuantU && QuantV == Other.QuantV;
		}
	};

	static uint32 GetTypeHash(const FVertexUVDedupeKey& Key)
	{
		return HashCombine(HashCombine(::GetTypeHash(Key.OrigVertIdx), ::GetTypeHash(Key.QuantU)), ::GetTypeHash(Key.QuantV));
	}

	static bool TriangulateRibbonPolygonEnhanced(
		const FGeneralPolygon2d& GeneralPoly,
		const FCenterlineProjectionCache& Cache,
		TConstArrayView<FRibbonCornerSector> CornerSectors,
		TConstArrayView<double> SegTrimStartCm,
		TConstArrayView<double> SegTrimEndCm,
		const double HalfWidthCm,
		const double MaxSubdivStepCm,
		TArray<FVector2d>& OutVertices,
		TArray<FIndex3i>& OutTriangles)
	{
		OutVertices.Reset();
		OutTriangles.Reset();

		const double ExpectedArea = ComputeGeneralPolygonNetArea(GeneralPoly);
		if (ExpectedArea <= 1.0)
		{
			return false;
		}

		TConstrainedDelaunay2<double> CDT;
		CDT.Add(GeneralPoly);
		const int32 NumBoundaryVerts = CDT.Vertices.Num();

		// 收集全部外框与孔洞边界边用于安全非交检验
		TArray<FIndex2i> AllExistingEdges;
		AllExistingEdges.Reserve(CDT.Edges.Num() + CDT.HoleEdges.Num() + CornerSectors.Num() * 8);
		AllExistingEdges.Append(CDT.Edges);
		AllExistingEdges.Append(CDT.HoleEdges);

		const double MinSteinerClearance = FMath::Clamp(HalfWidthCm * 0.10, 4.0, 14.0);
		const double MinSteinerClearanceSq = MinSteinerClearance * MinSteinerClearance;

		auto IsPointSafeInterior = [&GeneralPoly, &CDT, &AllExistingEdges, MinSteinerClearanceSq](const FVector2d& Pt) -> bool
		{
			if (!GeneralPoly.Contains(Pt))
			{
				return false;
			}
			for (const FVector2d& ExistingV : CDT.Vertices)
			{
				if (FVector2d::DistSquared(ExistingV, Pt) < MinSteinerClearanceSq)
				{
					return false;
				}
			}
			for (const FIndex2i& E : AllExistingEdges)
			{
				if (PointToSegmentDistSq2D(Pt, CDT.Vertices[E.A], CDT.Vertices[E.B]) < MinSteinerClearanceSq)
				{
					return false;
				}
			}
			return true;
		};

		auto FindNearestBoundaryVertex = [&CDT, NumBoundaryVerts](const FVector2d& TargetPt, const double MaxSnapCm) -> int32
		{
			int32 BestIdx = INDEX_NONE;
			double BestDistSq = MaxSnapCm * MaxSnapCm;
			for (int32 i = 0; i < NumBoundaryVerts; ++i)
			{
				const double DistSq = FVector2d::DistSquared(CDT.Vertices[i], TargetPt);
				if (DistSq < BestDistSq)
				{
					BestDistSq = DistSq;
					BestIdx = i;
				}
			}
			return BestIdx;
		};

		auto TryAddSafeCutEdge = [&GeneralPoly, &CDT, &AllExistingEdges](const int32 IdxA, const int32 IdxB)
		{
			if (IdxA == INDEX_NONE || IdxB == INDEX_NONE || IdxA == IdxB)
			{
				return;
			}
			const FVector2d A = CDT.Vertices[IdxA];
			const FVector2d B = CDT.Vertices[IdxB];
			if (FVector2d::DistSquared(A, B) < 16.0)
			{
				return;
			}
			// 检验切面 1/4、1/2、3/4 采样点全部严格落在多边形内部
			if (!GeneralPoly.Contains(FMath::Lerp(A, B, 0.25))
				|| !GeneralPoly.Contains(FMath::Lerp(A, B, 0.50))
				|| !GeneralPoly.Contains(FMath::Lerp(A, B, 0.75)))
			{
				return;
			}
			for (const FIndex2i& E : AllExistingEdges)
			{
				if ((E.A == IdxA && E.B == IdxB) || (E.A == IdxB && E.B == IdxA))
				{
					return;
				}
				if (DoSegmentsIntersect2D(A, B, CDT.Vertices[E.A], CDT.Vertices[E.B], 2.0))
				{
					return;
				}
			}

			// 将切面等分为 2 段（经过中轴线中点 M），确保中轴线 V=0.5 在入口/出口切面上有精确顶点
			const int32 MidIdx = CDT.Vertices.Num();
			CDT.Vertices.Add(FMath::Lerp(A, B, 0.5));
			const FIndex2i E0(IdxA, MidIdx);
			const FIndex2i E1(MidIdx, IdxB);
			CDT.Edges.Add(E0);
			CDT.Edges.Add(E1);
			AllExistingEdges.Add(E0);
			AllExistingEdges.Add(E1);
		};

		// 1) 为每个合法拐角添加入口与出口切面约束边，并注入扇区径向同心环内部点
		for (const FRibbonCornerSector& Sector : CornerSectors)
		{
			if (!Sector.bValid)
			{
				continue;
			}

			const int32 IdxInner = FindNearestBoundaryVertex(Sector.InnerApex, 4.0);
			const int32 IdxOuterIn = FindNearestBoundaryVertex(Sector.OuterInPt, 4.0);
			const int32 IdxOuterOut = FindNearestBoundaryVertex(Sector.OuterOutPt, 4.0);

			TryAddSafeCutEdge(IdxInner, IdxOuterIn);
			TryAddSafeCutEdge(IdxInner, IdxOuterOut);

			const int32 AngleSteps = FMath::Clamp(FMath::CeilToInt(Sector.TurnAngleRad / 0.26), 3, 10); // ~15 deg / step
			for (int32 a = 1; a < AngleSteps; ++a)
			{
				const double Alpha = static_cast<double>(a) / static_cast<double>(AngleSteps);
				const double Angle = Alpha * Sector.TurnAngleRad * Sector.TurnSign;
				const double CosA = FMath::Cos(Angle);
				const double SinA = FMath::Sin(Angle);
				const FVector2d RayDir(
					Sector.OuterNormIn.X * CosA - Sector.OuterNormIn.Y * SinA,
					Sector.OuterNormIn.X * SinA + Sector.OuterNormIn.Y * CosA);
				const double OuterDist = Sector.ComputeOuterBoundaryDistance(RayDir);

				// 在径向 0.28 / 0.50 (中轴箭头尖顶) / 0.75 三层注入内部点，使弯道内部呈现高质量扇形梯形网
				const double RadialFracs[3] = { 0.28, 0.50, 0.75 };
				for (const double Frac : RadialFracs)
				{
					const FVector2d Pt = Sector.InnerApex + RayDir * (OuterDist * Frac);
					if (IsPointSafeInterior(Pt))
					{
						CDT.Vertices.Add(Pt);
					}
				}
			}
		}

		// 2) 沿每段直道有效区间注入中心线脊柱点（确保箭头尖顶 V=0.5 严格钉在中心线上不偏移）
		const int32 NumPts = Cache.Points2D.Num();
		const int32 NumSegs = Cache.bClosed ? NumPts : (NumPts - 1);
		const double SafeStep = FMath::Max(25.0, MaxSubdivStepCm);
		for (int32 s = 0; s < NumSegs; ++s)
		{
			const FVector2d& A = Cache.Points2D[s];
			const FVector2d& B = Cache.Points2D[(s + 1) % NumPts];
			const double SegLen = FVector2d::Distance(A, B);
			const double TrimS = SegTrimStartCm.IsValidIndex(s) ? SegTrimStartCm[s] : 0.0;
			const double TrimE = SegTrimEndCm.IsValidIndex(s) ? SegTrimEndCm[s] : 0.0;
			const double UsableStart = TrimS + SafeStep * 0.35;
			const double UsableEnd = SegLen - TrimE - SafeStep * 0.35;
			if (UsableEnd <= UsableStart)
			{
				continue;
			}

			const FVector2d Dir = (B - A) / FMath::Max(1e-4, SegLen);
			const int32 Steps = FMath::Clamp(FMath::CeilToInt((UsableEnd - UsableStart) / SafeStep), 1, 96);
			for (int32 i = 0; i <= Steps; ++i)
			{
				const double Dist = FMath::Lerp(UsableStart, UsableEnd, static_cast<double>(i) / static_cast<double>(Steps));
				const FVector2d SpinePt = A + Dir * Dist;
				if (IsPointSafeInterior(SpinePt))
				{
					CDT.Vertices.Add(SpinePt);
				}
			}
		}

		// 3) 执行带多边形内部性过滤的约束 Delaunay 三角化并校验面积守恒
		const bool bTriOk = CDT.Triangulate([&GeneralPoly](const TArray<FVector2d>& Verts, const FIndex3i& Tri) -> bool
		{
			const FVector2d Centroid = (Verts[Tri.A] + Verts[Tri.B] + Verts[Tri.C]) / 3.0;
			return GeneralPoly.Contains(Centroid);
		});

		if (bTriOk && !CDT.Triangles.IsEmpty())
		{
			double TriAreaSum = 0.0;
			for (const FIndex3i& Tri : CDT.Triangles)
			{
				if (CDT.Vertices.IsValidIndex(Tri.A) && CDT.Vertices.IsValidIndex(Tri.B) && CDT.Vertices.IsValidIndex(Tri.C))
				{
					TriAreaSum += FMath::Abs(Cross2D(CDT.Vertices[Tri.A], CDT.Vertices[Tri.B], CDT.Vertices[Tri.C])) * 0.5;
				}
			}
			const double AreaErr = FMath::Abs(TriAreaSum - ExpectedArea) / ExpectedArea;
			if (AreaErr < 0.005)
			{
				OutVertices = MoveTemp(CDT.Vertices);
				OutTriangles = MoveTemp(CDT.Triangles);
				return true;
			}
		}

		// 极端复杂退化几何兜底：回退标准 UE ConstrainedDelaunayTriangulateWithVertices，100% 保证零丢面
		OutTriangles = ConstrainedDelaunayTriangulateWithVertices<double>(GeneralPoly, OutVertices);
		return (OutVertices.Num() >= 3 && !OutTriangles.IsEmpty());
	}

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
	// 注意 UE 5.3 ClipperOffset::DoGroupOffset 源码 (clipper.offset.cpp:415)：
	// 当 EndType != EndType::Polygon 时内部会自动执行 delta = abs(delta) / 2 作为单侧偏移半宽，
	// 因此此处必须传入完整总宽 HalfWidth * 2.0，才能产出精确宽度等于 Style.WidthCm 的条带轮廓！
	TArray<TArrayView<FVector2d>> InputPathViews;
	InputPathViews.Add(MakeArrayView(OffsetInputPath2D));

	FOffsetPolygon2d Offsetter(InputPathViews);
	Offsetter.Offset = HalfWidth * 2.0;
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

	const bool bUseFlowAlignedUV = (Style.UVMode != ERVDUVMode::PlanarXY);
	const double EndArrowTrimLenCm = bBuildEndArrow
		? FMath::Max(HalfWidth * 1.2, static_cast<double>(Style.WidthCm) * static_cast<double>(Style.ArrowLengthRatio)) * 0.72
		: 0.0;

	TArray<FRibbonCornerSector> CornerSectors;
	TArray<double> SegTrimStartCm;
	TArray<double> SegTrimEndCm;
	if (bUseFlowAlignedUV)
	{
		BuildValidCornerSectors(
			ProjectionCache,
			HalfWidth,
			Style.JoinType,
			static_cast<double>(Style.MiterLimit),
			EndArrowTrimLenCm,
			CornerSectors,
			SegTrimStartCm,
			SegTrimEndCm);
	}

	// 1) 在多边形外环共线插入合法拐角切面端点（InnerApex / OuterInPt / OuterOutPt），零轮廓变形
	if (!CornerSectors.IsEmpty())
	{
		TArray<FVector2d> CornerCutPts;
		CornerCutPts.Reserve(CornerSectors.Num() * 3);
		for (const FRibbonCornerSector& Sector : CornerSectors)
		{
			CornerCutPts.Add(Sector.InnerApex);
			CornerCutPts.Add(Sector.OuterInPt);
			CornerCutPts.Add(Sector.OuterOutPt);
		}
		for (FGeneralPolygon2d& Poly : CleanPolygons)
		{
			FPolygon2d OuterRing = Poly.GetOuter();
			InsertCollinearPointsIntoRing(OuterRing, CornerCutPts, 1.5);
			Poly.SetOuter(OuterRing);
		}
	}

	// 2) 统一对边界长边做细分（平地与 3D 坡道同样生效，杜绝跨越整条直道与拐角的巨型斜三角形拉扯 UV）
	const bool bNeed3DSubdiv = (ProjectionCache.ZSpan > 5.0) && (Style.Max3DSubdivisionEdgeLengthCm > 10.0f);
	double EffectiveSubdivLenCm = bUseFlowAlignedUV
		? FMath::Clamp(HalfWidth * 0.75, 32.0, 115.0)
		: 0.0;
	if (bNeed3DSubdiv)
	{
		const double Subdiv3D = static_cast<double>(Style.Max3DSubdivisionEdgeLengthCm);
		EffectiveSubdivLenCm = (EffectiveSubdivLenCm > 1.0) ? FMath::Min(EffectiveSubdivLenCm, Subdiv3D) : Subdiv3D;
	}
	if (EffectiveSubdivLenCm > 1.0)
	{
		for (FGeneralPolygon2d& Poly : CleanPolygons)
		{
			SubdivideGeneralPolygonIfNeeded(Poly, EffectiveSubdivLenCm);
		}
	}

	OutMeshData.OutputPolygonCount = CleanPolygons.Num();
	const double SafeUVTileLen = FMath::Max(10.0, static_cast<double>(Style.UVTileLengthCm));
	const double FullWidthCm = HalfWidth * 2.0;
	const int32 NumCenterPts = ProjectionCache.Points2D.Num();
	const int32 NumCenterSegs = ProjectionCache.bClosed ? NumCenterPts : (NumCenterPts - 1);

	auto MakeUVFromArcAndV = [&Style, &ProjectionCache, SafeUVTileLen](const double ArcLenCm, const double NormV) -> FVector2D
	{
		const double ClampedV = FMath::Clamp(NormV, 0.0, 1.0);
		if (Style.UVMode == ERVDUVMode::NormalizedAlongPath)
		{
			const double Prog = (ProjectionCache.TotalArcLength2D > 1e-4)
				? FMath::Clamp(ArcLenCm / ProjectionCache.TotalArcLength2D, 0.0, 1.0)
				: 0.0;
			return FVector2D(static_cast<float>(Prog), static_cast<float>(ClampedV));
		}
		return FVector2D(static_cast<float>(ArcLenCm / SafeUVTileLen), static_cast<float>(ClampedV));
	};

	auto FindBestStraightSegmentForCentroid = [&ProjectionCache, NumCenterPts, NumCenterSegs, HalfWidth, &SegTrimStartCm, &SegTrimEndCm](const FVector2d& Centroid) -> int32
	{
		int32 BestSeg = INDEX_NONE;
		double BestScoreDistSq = TNumericLimits<double>::Max();
		const double MaxValidLatSq = (HalfWidth * 1.18) * (HalfWidth * 1.18);

		for (int32 s = 0; s < NumCenterSegs; ++s)
		{
			const FVector2d& A = ProjectionCache.Points2D[s];
			const FVector2d& B = ProjectionCache.Points2D[(s + 1) % NumCenterPts];
			const FVector2d AB = B - A;
			const double SegLen = AB.Length();
			if (SegLen <= 1e-4)
			{
				continue;
			}
			const FVector2d Dir = AB / SegLen;
			const double Along = FVector2d::DotProduct(Centroid - A, Dir);
			const double TrimS = SegTrimStartCm.IsValidIndex(s) ? SegTrimStartCm[s] : 0.0;
			const double TrimE = SegTrimEndCm.IsValidIndex(s) ? SegTrimEndCm[s] : 0.0;

			// 仅接受重心落在直道有效投影区间内的段（微留 1.5cm 容差防切面边界浮点误差）
			if (Along < TrimS - 1.5 || Along > SegLen - TrimE + 1.5)
			{
				continue;
			}
			const FVector2d ProjPt = A + Dir * FMath::Clamp(Along, 0.0, SegLen);
			const double DistSq = FVector2d::DistSquared(Centroid, ProjPt);
			if (DistSq <= MaxValidLatSq && DistSq < BestScoreDistSq)
			{
				BestScoreDistSq = DistSq;
				BestSeg = s;
			}
		}
		return BestSeg;
	};

	for (const FGeneralPolygon2d& GeneralPoly : CleanPolygons)
	{
		OutMeshData.OutputHoleCount += GeneralPoly.GetHoles().Num();
		OutMeshData.ExpectedNetAreaCm2 += ComputeGeneralPolygonNetArea(GeneralPoly);

		TArray<FVector2d> TriVerts2D;
		TArray<FIndex3i> Tris;
		if (bUseFlowAlignedUV)
		{
			if (!TriangulateRibbonPolygonEnhanced(
				GeneralPoly,
				ProjectionCache,
				CornerSectors,
				SegTrimStartCm,
				SegTrimEndCm,
				HalfWidth,
				FMath::Max(32.0, EffectiveSubdivLenCm),
				TriVerts2D,
				Tris))
			{
				continue;
			}
		}
		else
		{
			Tris = ConstrainedDelaunayTriangulateWithVertices<double>(GeneralPoly, TriVerts2D);
			if (TriVerts2D.Num() < 3 || Tris.IsEmpty())
			{
				continue;
			}
		}

		// 预计算每个唯一 2D 顶点的几何基准投影（确保同位置顶点 XYZ 高度完全一致，零 3D 裂缝）
		const int32 NumPolyVerts = TriVerts2D.Num();
		TArray<FCenterlineProjectionCache::FProjectionResult> BaseProj;
		BaseProj.SetNum(NumPolyVerts);
		for (int32 v = 0; v < NumPolyVerts; ++v)
		{
			BaseProj[v] = ProjectionCache.Project2DPoint(TriVerts2D[v]);
		}

		const int32 TopBaseVertIdx = OutMeshData.Vertices.Num();
		const int32 TopBaseTriIdx = OutMeshData.Triangles.Num();
		const int32 Mult = Style.bGenerateBottomFace ? 2 : 1;

		OutMeshData.Vertices.Reserve(OutMeshData.Vertices.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.Normals.Reserve(OutMeshData.Normals.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.UVs.Reserve(OutMeshData.UVs.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.VertexColors.Reserve(OutMeshData.VertexColors.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.Tangents.Reserve(OutMeshData.Tangents.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.Triangles.Reserve(OutMeshData.Triangles.Num() + Tris.Num() * 3 * Mult);

		TMap<FVertexUVDedupeKey, int32> DedupeVertMap;
		DedupeVertMap.Reserve(NumPolyVerts + CornerSectors.Num() * 10);

		auto EmitVertexWithUV = [&](const int32 OrigIdx, const FVector2D& UV, const float ProgressAlpha) -> int32
		{
			const FVertexUVDedupeKey Key{
				OrigIdx,
				FMath::RoundToInt(UV.X * 10000.0f),
				FMath::RoundToInt(UV.Y * 10000.0f)
			};
			if (const int32* Existing = DedupeVertMap.Find(Key))
			{
				return *Existing;
			}

			const int32 NewIdx = OutMeshData.Vertices.Num();
			const FVector2d& V2 = TriVerts2D[OrigIdx];
			const FCenterlineProjectionCache::FProjectionResult& BP = BaseProj[OrigIdx];

			OutMeshData.Vertices.Add(FVector(V2.X, V2.Y, BP.HeightZ));
			OutMeshData.Normals.Add(FVector::UpVector);
			OutMeshData.Tangents.Add(FProcMeshTangent(BP.Tangent3D, false));
			OutMeshData.UVs.Add(UV);
			OutMeshData.VertexColors.Add(FMath::Lerp(Style.StartColor, Style.EndColor, FMath::Clamp(ProgressAlpha, 0.0f, 1.0f)));
			DedupeVertMap.Add(Key, NewIdx);
			return NewIdx;
		};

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

			const int32 OrigIndices[3] = { Tri.A, Tri.B, Tri.C };
			FVector2D TriUVs[3];
			float TriProgs[3] = { 0.0f, 0.0f, 0.0f };

			if (!bUseFlowAlignedUV)
			{
				for (int32 c = 0; c < 3; ++c)
				{
					const FVector2d& V2 = TriVerts2D[OrigIndices[c]];
					TriUVs[c] = FVector2D(static_cast<float>(V2.X / SafeUVTileLen), static_cast<float>(V2.Y / SafeUVTileLen));
					TriProgs[c] = static_cast<float>(BaseProj[OrigIndices[c]].NormalizedProgress);
				}
			}
			else
			{
				const FVector2d Centroid = (TriVerts2D[Tri.A] + TriVerts2D[Tri.B] + TriVerts2D[Tri.C]) / 3.0;

				// 优先判定三角形是否归属于某个合法拐角极坐标扇区
				const FRibbonCornerSector* MatchedSector = nullptr;
				double DummyAlpha = 0.0;
				double DummyRad = 0.0;
				for (const FRibbonCornerSector& Sector : CornerSectors)
				{
					if (Sector.EvaluatePoint(Centroid, DummyAlpha, DummyRad, 1.5, 0.015))
					{
						MatchedSector = &Sector;
						break;
					}
				}

				if (MatchedSector)
				{
					const double VInner = (MatchedSector->InnerSign > 0.0) ? 1.0 : 0.0;
					const double VOuter = (MatchedSector->OuterSign > 0.0) ? 1.0 : 0.0;

					double Alphas[3] = { 0.5, 0.5, 0.5 };
					double RadRatios[3] = { 0.0, 0.0, 0.0 };
					bool bIsApex[3] = { false, false, false };
					double NonApexAlphaSum = 0.0;
					int32 NonApexCount = 0;

					for (int32 c = 0; c < 3; ++c)
					{
						const FVector2d& V2 = TriVerts2D[OrigIndices[c]];
						if (FVector2d::DistSquared(V2, MatchedSector->InnerApex) <= 2.25)
						{
							bIsApex[c] = true;
							RadRatios[c] = 0.0;
						}
						else
						{
							double Alpha = 0.5;
							double RadRatio = 0.5;
							if (!MatchedSector->EvaluatePoint(V2, Alpha, RadRatio, 10.0, 0.12))
							{
								const FVector2d W = V2 - MatchedSector->InnerApex;
								const double Dist = W.Length();
								const FVector2d WHat = (Dist > 1e-4) ? (W / Dist) : MatchedSector->OuterBisector;
								const double CrossV = (MatchedSector->OuterNormIn.X * WHat.Y - MatchedSector->OuterNormIn.Y * WHat.X) * MatchedSector->TurnSign;
								const double DotV = FVector2d::DotProduct(MatchedSector->OuterNormIn, WHat);
								Alpha = FMath::Clamp(FMath::Atan2(CrossV, DotV) / FMath::Max(1e-5, MatchedSector->TurnAngleRad), 0.0, 1.0);
								RadRatio = FMath::Clamp(Dist / FMath::Max(1.0, MatchedSector->ComputeOuterBoundaryDistance(WHat)), 0.0, 1.0);
							}
							Alphas[c] = Alpha;
							RadRatios[c] = RadRatio;
							NonApexAlphaSum += Alpha;
							++NonApexCount;
						}
					}

					const double ApexAvgAlpha = (NonApexCount > 0) ? (NonApexAlphaSum / static_cast<double>(NonApexCount)) : 0.5;
					for (int32 c = 0; c < 3; ++c)
					{
						const double UseAlpha = bIsApex[c] ? ApexAvgAlpha : Alphas[c];
						const double ArcCm = FMath::Lerp(MatchedSector->ArcInCm, MatchedSector->ArcOutCm, UseAlpha);
						const double NormV = FMath::Lerp(VInner, VOuter, RadRatios[c]);
						TriUVs[c] = MakeUVFromArcAndV(ArcCm, NormV);
						TriProgs[c] = (ProjectionCache.TotalArcLength2D > 1e-4)
							? static_cast<float>(FMath::Clamp(ArcCm / ProjectionCache.TotalArcLength2D, 0.0, 1.0))
							: 0.0f;
					}
				}
				else
				{
					// 直道段：使用重心归属的直道局部正交坐标系计算 3 个角点 UV，确保紧贴内角点处零斜向拉扯！
					const int32 StraightSeg = FindBestStraightSegmentForCentroid(Centroid);
					if (StraightSeg != INDEX_NONE)
					{
						const int32 NextPtIdx = (StraightSeg + 1) % NumCenterPts;
						const FVector2d& SegA = ProjectionCache.Points2D[StraightSeg];
						const FVector2d& SegB = ProjectionCache.Points2D[NextPtIdx];
						const FVector2d AB = SegB - SegA;
						const double SegLen = FMath::Max(1e-4, AB.Length());
						const FVector2d Dir = AB / SegLen;
						const FVector2d Right2D(-Dir.Y, Dir.X);
						const double SegStartArc = ProjectionCache.AccumArcLengths2D[StraightSeg];
						const double SegEndArc = (ProjectionCache.bClosed && NextPtIdx == 0)
							? ProjectionCache.TotalArcLength2D
							: ProjectionCache.AccumArcLengths2D[NextPtIdx];

						for (int32 c = 0; c < 3; ++c)
						{
							const FVector2d& V2 = TriVerts2D[OrigIndices[c]];
							const FVector2d Rel = V2 - SegA;
							const double Along = FMath::Clamp(FVector2d::DotProduct(Rel, Dir), 0.0, SegLen);
							const double Lat = FVector2d::DotProduct(Rel, Right2D);
							const double ArcCm = FMath::Lerp(SegStartArc, SegEndArc, Along / SegLen);
							const double NormV = 0.5 + Lat / FullWidthCm;
							TriUVs[c] = MakeUVFromArcAndV(ArcCm, NormV);
							TriProgs[c] = (ProjectionCache.TotalArcLength2D > 1e-4)
								? static_cast<float>(FMath::Clamp(ArcCm / ProjectionCache.TotalArcLength2D, 0.0, 1.0))
								: 0.0f;
						}
					}
					else
					{
						// 末端箭头或极限折叠发卡弯退化区：使用已修复外圆弧径向距离的投影基准
						for (int32 c = 0; c < 3; ++c)
						{
							const FCenterlineProjectionCache::FProjectionResult& BP = BaseProj[OrigIndices[c]];
							const double NormV = 0.5 + BP.SignedLateralDistCm / FullWidthCm;
							TriUVs[c] = MakeUVFromArcAndV(BP.ArcLengthCm, NormV);
							TriProgs[c] = static_cast<float>(BP.NormalizedProgress);
						}
					}
				}
			}

			const int32 EmittedA = EmitVertexWithUV(OrigIndices[0], TriUVs[0], TriProgs[0]);
			const int32 EmittedB = EmitVertexWithUV(OrigIndices[1], TriUVs[1], TriProgs[1]);
			const int32 EmittedC = EmitVertexWithUV(OrigIndices[2], TriUVs[2], TriProgs[2]);

			if (SignedArea2 > 0.0)
			{
				OutMeshData.Triangles.Add(EmittedA);
				OutMeshData.Triangles.Add(EmittedC);
				OutMeshData.Triangles.Add(EmittedB);
			}
			else
			{
				OutMeshData.Triangles.Add(EmittedA);
				OutMeshData.Triangles.Add(EmittedB);
				OutMeshData.Triangles.Add(EmittedC);
			}
		}

		if (Style.bGenerateBottomFace)
		{
			AppendBottomFaceMirrorFromEmittedRange(
				OutMeshData,
				TopBaseVertIdx,
				OutMeshData.Vertices.Num() - TopBaseVertIdx,
				TopBaseTriIdx,
				OutMeshData.Triangles.Num() - TopBaseTriIdx);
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

bool FRVDGeometryBuilder::BuildCircleEllipseMesh(
	const FVector& CenterPoint,
	const FRVDCircleStyle& Style,
	FRVDMeshData& OutFillMeshData,
	FRVDMeshData* OutOptionalOutlineMeshData,
	FRVDMeshData* OutOptionalWallMeshData,
	FRVDMeshData* OutOptionalTopCapMeshData)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_BuildCircleEllipseMesh);

	OutFillMeshData.Reset();
	if (OutOptionalOutlineMeshData) { OutOptionalOutlineMeshData->Reset(); }
	if (OutOptionalWallMeshData) { OutOptionalWallMeshData->Reset(); }
	if (OutOptionalTopCapMeshData) { OutOptionalTopCapMeshData->Reset(); }

	const double Rx = FMath::Max(10.0, static_cast<double>(Style.RadiusXCm));
	const double Ry = Style.bUniformCircle ? Rx : FMath::Max(10.0, static_cast<double>(Style.RadiusYCm));
	const double YawRad = Style.bUniformCircle ? 0.0 : FMath::DegreesToRadians(static_cast<double>(Style.EllipseYawDeg));
	const double CosYaw = FMath::Cos(YawRad);
	const double SinYaw = FMath::Sin(YawRad);
	const int32 Segs = FMath::Clamp(Style.CircleSegments, 12, 128);
	const double InnerRatio = FMath::Clamp(static_cast<double>(Style.InnerHoleRadiusRatio), 0.0, 0.92);
	const bool bHasHole = (InnerRatio > 0.005);
	const double BaseZ = CenterPoint.Z + static_cast<double>(Style.HeightOffsetCm);
	const double SafeUVTile = FMath::Max(10.0, static_cast<double>(Style.UVTileSizeCm));
	const bool bUseRadialCenterUV = (Style.FillStyle == ERVDZoneFillStyle::RadarSweep);

	auto EvalEllipseLocal = [CosYaw, SinYaw](const double CosT, const double SinT, const double A, const double B) -> FVector2d
	{
		const double UX = CosT * A;
		const double UY = SinT * B;
		return FVector2d(UX * CosYaw - UY * SinYaw, UX * SinYaw + UY * CosYaw);
	};

	TArray<FVector2d> OuterRing2D;
	TArray<FVector2d> InnerRing2D;
	TArray<FVector2d> OuterUnitUV;
	TArray<FVector2d> InnerUnitUV;
	OuterRing2D.Reserve(Segs);
	OuterUnitUV.Reserve(Segs);
	if (bHasHole)
	{
		InnerRing2D.Reserve(Segs);
		InnerUnitUV.Reserve(Segs);
	}

	const double InnerRx = Rx * InnerRatio;
	const double InnerRy = Ry * InnerRatio;

	for (int32 i = 0; i < Segs; ++i)
	{
		const double Theta = (UE_DOUBLE_TWO_PI * static_cast<double>(i)) / static_cast<double>(Segs);
		const double CosT = FMath::Cos(Theta);
		const double SinT = FMath::Sin(Theta);

		const FVector2d OuterLocal = EvalEllipseLocal(CosT, SinT, Rx, Ry);
		OuterRing2D.Add(FVector2d(CenterPoint.X + OuterLocal.X, CenterPoint.Y + OuterLocal.Y));
		OuterUnitUV.Add(bUseRadialCenterUV
			? FVector2d(0.5 + 0.5 * CosT, 0.5 + 0.5 * SinT)
			: FVector2d(OuterLocal.X / SafeUVTile, OuterLocal.Y / SafeUVTile));

		if (bHasHole)
		{
			const FVector2d InnerLocal = EvalEllipseLocal(CosT, SinT, InnerRx, InnerRy);
			InnerRing2D.Add(FVector2d(CenterPoint.X + InnerLocal.X, CenterPoint.Y + InnerLocal.Y));
			InnerUnitUV.Add(bUseRadialCenterUV
				? FVector2d(0.5 + 0.5 * InnerRatio * CosT, 0.5 + 0.5 * InnerRatio * SinT)
				: FVector2d(InnerLocal.X / SafeUVTile, InnerLocal.Y / SafeUVTile));
		}
	}

	// 计算外环周长与精确净面积（椭圆多边形近似精确面积）
	double OuterPerim = 0.0;
	for (int32 i = 0; i < Segs; ++i)
	{
		OuterPerim += FVector2d::Distance(OuterRing2D[i], OuterRing2D[(i + 1) % Segs]);
	}
	const double SinStep = FMath::Sin(UE_DOUBLE_TWO_PI / static_cast<double>(Segs));
	const double OuterArea = 0.5 * static_cast<double>(Segs) * Rx * Ry * SinStep;
	const double InnerArea = bHasHole ? (OuterArea * InnerRatio * InnerRatio) : 0.0;
	const double NetArea = FMath::Max(0.0, OuterArea - InnerArea);

	OutFillMeshData.InputPointCount = Segs;
	OutFillMeshData.ProcessedPointCount = Segs;
	OutFillMeshData.OutputPolygonCount = 1;
	OutFillMeshData.OutputHoleCount = bHasHole ? 1 : 0;
	OutFillMeshData.PerimeterOrLengthCm = OuterPerim;
	OutFillMeshData.ExpectedNetAreaCm2 = NetArea;

	const FProcMeshTangent FlatTan(FVector::ForwardVector, false);

	// 构建水平盘面/环面网格（供底面填充与可选顶盖复用，严格正面朝 +Z）
	auto PopulateHorizontalDisk = [&](FRVDMeshData& TargetMesh, const double ZHeight, const FLinearColor& VertCol)
	{
		TargetMesh.InputPointCount = Segs;
		TargetMesh.ProcessedPointCount = Segs;
		TargetMesh.OutputPolygonCount = 1;
		TargetMesh.OutputHoleCount = bHasHole ? 1 : 0;
		TargetMesh.PerimeterOrLengthCm = OuterPerim;
		TargetMesh.ExpectedNetAreaCm2 = NetArea;

		if (!bHasHole)
		{
			TargetMesh.Vertices.Reserve(Segs + 1);
			TargetMesh.Normals.Reserve(Segs + 1);
			TargetMesh.UVs.Reserve(Segs + 1);
			TargetMesh.VertexColors.Reserve(Segs + 1);
			TargetMesh.Tangents.Reserve(Segs + 1);
			TargetMesh.Triangles.Reserve(Segs * 3);

			TargetMesh.Vertices.Add(FVector(CenterPoint.X, CenterPoint.Y, ZHeight));
			TargetMesh.Normals.Add(FVector::UpVector);
			TargetMesh.UVs.Add(bUseRadialCenterUV ? FVector2D(0.5f, 0.5f) : FVector2D::ZeroVector);
			TargetMesh.VertexColors.Add(VertCol);
			TargetMesh.Tangents.Add(FlatTan);

			for (int32 i = 0; i < Segs; ++i)
			{
				TargetMesh.Vertices.Add(FVector(OuterRing2D[i].X, OuterRing2D[i].Y, ZHeight));
				TargetMesh.Normals.Add(FVector::UpVector);
				TargetMesh.UVs.Add(FVector2D(static_cast<float>(OuterUnitUV[i].X), static_cast<float>(OuterUnitUV[i].Y)));
				TargetMesh.VertexColors.Add(VertCol);
				TargetMesh.Tangents.Add(FlatTan);
			}

			// UE 左手系正面朝 +Z：外环按 +Theta 逆时针（从 X 向 Y），Cross(V2 - V0, V1 - V0) 需朝 +Z
			for (int32 i = 0; i < Segs; ++i)
			{
				const int32 Cur = 1 + i;
				const int32 Next = 1 + ((i + 1) % Segs);
				const FVector& P0 = TargetMesh.Vertices[0];
				const FVector& P1 = TargetMesh.Vertices[Cur];
				const FVector& P2 = TargetMesh.Vertices[Next];
				const FVector FrontN = FVector::CrossProduct(P2 - P0, P1 - P0);
				if (FrontN.Z >= 0.0)
				{
					TargetMesh.Triangles.Add(0);
					TargetMesh.Triangles.Add(Cur);
					TargetMesh.Triangles.Add(Next);
				}
				else
				{
					TargetMesh.Triangles.Add(0);
					TargetMesh.Triangles.Add(Next);
					TargetMesh.Triangles.Add(Cur);
				}
			}
			TargetMesh.TriangulatedAreaCm2 = NetArea;
		}
		else
		{
			TargetMesh.Vertices.Reserve(Segs * 2);
			TargetMesh.Normals.Reserve(Segs * 2);
			TargetMesh.UVs.Reserve(Segs * 2);
			TargetMesh.VertexColors.Reserve(Segs * 2);
			TargetMesh.Tangents.Reserve(Segs * 2);
			TargetMesh.Triangles.Reserve(Segs * 6);

			for (int32 i = 0; i < Segs; ++i)
			{
				TargetMesh.Vertices.Add(FVector(OuterRing2D[i].X, OuterRing2D[i].Y, ZHeight));
				TargetMesh.Normals.Add(FVector::UpVector);
				TargetMesh.UVs.Add(FVector2D(static_cast<float>(OuterUnitUV[i].X), static_cast<float>(OuterUnitUV[i].Y)));
				TargetMesh.VertexColors.Add(VertCol);
				TargetMesh.Tangents.Add(FlatTan);
			}
			for (int32 i = 0; i < Segs; ++i)
			{
				TargetMesh.Vertices.Add(FVector(InnerRing2D[i].X, InnerRing2D[i].Y, ZHeight));
				TargetMesh.Normals.Add(FVector::UpVector);
				TargetMesh.UVs.Add(FVector2D(static_cast<float>(InnerUnitUV[i].X), static_cast<float>(InnerUnitUV[i].Y)));
				TargetMesh.VertexColors.Add(VertCol);
				TargetMesh.Tangents.Add(FlatTan);
			}

			auto EmitTopTri = [&](const int32 IA, const int32 IB, const int32 IC)
			{
				const FVector FrontN = FVector::CrossProduct(TargetMesh.Vertices[IC] - TargetMesh.Vertices[IA], TargetMesh.Vertices[IB] - TargetMesh.Vertices[IA]);
				if (FrontN.Z >= 0.0)
				{
					TargetMesh.Triangles.Add(IA);
					TargetMesh.Triangles.Add(IB);
					TargetMesh.Triangles.Add(IC);
				}
				else
				{
					TargetMesh.Triangles.Add(IA);
					TargetMesh.Triangles.Add(IC);
					TargetMesh.Triangles.Add(IB);
				}
			};

			for (int32 i = 0; i < Segs; ++i)
			{
				const int32 Next = (i + 1) % Segs;
				const int32 O0 = i;
				const int32 O1 = Next;
				const int32 I0 = Segs + i;
				const int32 I1 = Segs + Next;
				EmitTopTri(I0, O1, O0);
				EmitTopTri(I0, I1, O1);
			}
			TargetMesh.TriangulatedAreaCm2 = NetArea;
		}
		TargetMesh.bSucceeded = (TargetMesh.Vertices.Num() >= 3 && TargetMesh.Triangles.Num() >= 3);
	};

	// 1. 地面填充面
	if (Style.bGenerateGroundFill)
	{
		PopulateHorizontalDisk(OutFillMeshData, BaseZ, Style.FillColor);
	}

	// 2. 顶部封闭盖板
	const double WallH = FMath::Max(0.0, static_cast<double>(Style.WallHeightCm));
	const bool bHasWall = (WallH > 1.0);
	if (bHasWall && Style.bGenerateTopCap && OutOptionalTopCapMeshData)
	{
		PopulateHorizontalDisk(*OutOptionalTopCapMeshData, BaseZ + WallH, Style.FillColor);
	}

	// 3. 3D 垂直全息围墙（外环朝外；若空心环则同步生成内环朝内围墙）
	if (bHasWall && OutOptionalWallMeshData)
	{
		auto ExtrudeCircleWallRing = [&](TConstArrayView<FVector2d> Ring2D, const bool bOutwardFromCenter)
		{
			const int32 N = Ring2D.Num();
			double AccumPerim = 0.0;
			for (int32 i = 0; i < N; ++i)
			{
				const FVector2d& A2 = Ring2D[i];
				const FVector2d& B2 = Ring2D[(i + 1) % N];
				const double SegLen = FVector2d::Distance(A2, B2);
				if (SegLen <= 1e-3)
				{
					continue;
				}

				const FVector2d EdgeDir = (B2 - A2) / SegLen;
				const FVector2d MidPt = (A2 + B2) * 0.5;
				FVector2d CandNorm(EdgeDir.Y, -EdgeDir.X);
				const FVector2d FromCenter = MidPt - FVector2d(CenterPoint.X, CenterPoint.Y);
				const bool bPointingAway = (FVector2d::DotProduct(CandNorm, FromCenter) >= 0.0);
				if (bPointingAway != bOutwardFromCenter)
				{
					CandNorm = -CandNorm;
				}
				const FVector OutNormal(CandNorm.X, CandNorm.Y, 0.0);
				const FProcMeshTangent WallTan(FVector(EdgeDir.X, EdgeDir.Y, 0.0), false);

				const float U0 = static_cast<float>(AccumPerim / SafeUVTile);
				AccumPerim += SegLen;
				const float U1 = static_cast<float>(AccumPerim / SafeUVTile);

				const int32 Base = OutOptionalWallMeshData->Vertices.Num();
				OutOptionalWallMeshData->Vertices.Add(FVector(A2.X, A2.Y, BaseZ));
				OutOptionalWallMeshData->Vertices.Add(FVector(B2.X, B2.Y, BaseZ));
				OutOptionalWallMeshData->Vertices.Add(FVector(B2.X, B2.Y, BaseZ + WallH));
				OutOptionalWallMeshData->Vertices.Add(FVector(A2.X, A2.Y, BaseZ + WallH));

				for (int32 k = 0; k < 4; ++k)
				{
					OutOptionalWallMeshData->Normals.Add(OutNormal);
					OutOptionalWallMeshData->VertexColors.Add(Style.WallColor);
					OutOptionalWallMeshData->Tangents.Add(WallTan);
				}

				OutOptionalWallMeshData->UVs.Add(FVector2D(U0, 0.0f));
				OutOptionalWallMeshData->UVs.Add(FVector2D(U1, 0.0f));
				OutOptionalWallMeshData->UVs.Add(FVector2D(U1, 1.0f));
				OutOptionalWallMeshData->UVs.Add(FVector2D(U0, 1.0f));

				auto EmitWallTri = [&](const int32 IA, const int32 IB, const int32 IC)
				{
					const FVector FrontN = FVector::CrossProduct(
						OutOptionalWallMeshData->Vertices[IC] - OutOptionalWallMeshData->Vertices[IA],
						OutOptionalWallMeshData->Vertices[IB] - OutOptionalWallMeshData->Vertices[IA]);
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

				EmitWallTri(Base + 0, Base + 2, Base + 1);
				EmitWallTri(Base + 0, Base + 3, Base + 2);
				OutOptionalWallMeshData->TriangulatedAreaCm2 += SegLen * WallH;
			}
			OutOptionalWallMeshData->PerimeterOrLengthCm += AccumPerim;
		};

		ExtrudeCircleWallRing(OuterRing2D, true);
		if (bHasHole)
		{
			ExtrudeCircleWallRing(InnerRing2D, false);
		}
		OutOptionalWallMeshData->OutputPolygonCount = 1;
		OutOptionalWallMeshData->bSucceeded = (OutOptionalWallMeshData->Vertices.Num() >= 3 && OutOptionalWallMeshData->Triangles.Num() >= 3);
	}

	// 4. 可选闭合高光边框
	if (OutOptionalOutlineMeshData && Style.bDrawOutline && Style.OutlineWidthCm >= 2.0f)
	{
		TArray<FVector> Outer3D;
		Outer3D.Reserve(Segs);
		for (const FVector2d& P2 : OuterRing2D)
		{
			Outer3D.Add(FVector(P2.X, P2.Y, CenterPoint.Z));
		}

		FRVDRibbonStyle OutlineStyle;
		OutlineStyle.WidthCm = Style.OutlineWidthCm;
		OutlineStyle.JoinType = ERVDRibbonJoinType::Round;
		OutlineStyle.EndType = ERVDRibbonEndType::ClosedLoop;
		OutlineStyle.PatternMode = ERVDRibbonPatternMode::Solid;
		OutlineStyle.bEnableEndArrowHead = false;
		OutlineStyle.bGenerateBottomFace = false;
		OutlineStyle.HeightOffsetCm = static_cast<float>(Style.HeightOffsetCm + ((bHasWall && Style.bGenerateTopCap) ? (WallH + 1.5) : 1.5));
		OutlineStyle.SimplifyToleranceCm = 0.0f;
		OutlineStyle.StartColor = Style.OutlineColor;
		OutlineStyle.EndColor = Style.OutlineColor;
		OutlineStyle.UVTileLengthCm = Style.UVTileSizeCm;

		BuildRibbonMesh(Outer3D, OutlineStyle, *OutOptionalOutlineMeshData);
	}

	const bool bAnyValid =
		OutFillMeshData.IsValidMesh()
		|| (OutOptionalWallMeshData && OutOptionalWallMeshData->IsValidMesh())
		|| (OutOptionalTopCapMeshData && OutOptionalTopCapMeshData->IsValidMesh())
		|| (OutOptionalOutlineMeshData && OutOptionalOutlineMeshData->IsValidMesh());
	OutFillMeshData.bSucceeded = bAnyValid;
	return bAnyValid;
}

bool FRVDGeometryBuilder::BuildVertexBeamsMesh(
	TConstArrayView<FVector> AnchorPoints,
	const FRVDVertexBeamStyle& Style,
	FRVDMeshData& OutPillarsMeshData,
	FRVDMeshData* OutOptionalBaseRingsMeshData)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_BuildVertexBeamsMesh);

	OutPillarsMeshData.Reset();
	if (OutOptionalBaseRingsMeshData)
	{
		OutOptionalBaseRingsMeshData->Reset();
	}

	if (!Style.bEnableVertexBeams || AnchorPoints.IsEmpty())
	{
		return false;
	}

	const double H = FMath::Max(20.0, static_cast<double>(Style.BeamHeightCm));
	const double R0 = FMath::Max(3.0, static_cast<double>(Style.BeamRadiusCm));
	const double R1 = FMath::Max(1.0, R0 * FMath::Clamp(static_cast<double>(Style.BeamTopRadiusRatio), 0.15, 2.5));
	const int32 Segs = FMath::Clamp(Style.BeamRadialSegments, 6, 24);
	const double RingHalfSize = R0 * FMath::Clamp(static_cast<double>(Style.BaseRingRadiusMultiplier), 1.2, 6.0);

	// 过滤过于重合的锚点（间距 < 5cm 去重）
	TArray<FVector> UniqueAnchors;
	UniqueAnchors.Reserve(AnchorPoints.Num());
	for (const FVector& P : AnchorPoints)
	{
		bool bDup = false;
		for (const FVector& Existing : UniqueAnchors)
		{
			if (FVector::DistSquared(Existing, P) < 25.0)
			{
				bDup = true;
				break;
			}
		}
		if (!bDup)
		{
			UniqueAnchors.Add(P);
		}
	}

	if (UniqueAnchors.IsEmpty())
	{
		return false;
	}

	const int32 VertsPerPillar = (Segs + 1) * 2;
	OutPillarsMeshData.Vertices.Reserve(UniqueAnchors.Num() * VertsPerPillar);
	OutPillarsMeshData.Normals.Reserve(UniqueAnchors.Num() * VertsPerPillar);
	OutPillarsMeshData.UVs.Reserve(UniqueAnchors.Num() * VertsPerPillar);
	OutPillarsMeshData.VertexColors.Reserve(UniqueAnchors.Num() * VertsPerPillar);
	OutPillarsMeshData.Tangents.Reserve(UniqueAnchors.Num() * VertsPerPillar);
	OutPillarsMeshData.Triangles.Reserve(UniqueAnchors.Num() * Segs * 6);

	if (Style.bShowBaseRing && OutOptionalBaseRingsMeshData)
	{
		OutOptionalBaseRingsMeshData->Vertices.Reserve(UniqueAnchors.Num() * 4);
		OutOptionalBaseRingsMeshData->Normals.Reserve(UniqueAnchors.Num() * 4);
		OutOptionalBaseRingsMeshData->UVs.Reserve(UniqueAnchors.Num() * 4);
		OutOptionalBaseRingsMeshData->VertexColors.Reserve(UniqueAnchors.Num() * 4);
		OutOptionalBaseRingsMeshData->Tangents.Reserve(UniqueAnchors.Num() * 4);
		OutOptionalBaseRingsMeshData->Triangles.Reserve(UniqueAnchors.Num() * 6);
	}

	// 斜面法线倾斜分量（底半径 R0 -> 顶半径 R1）
	const double SlopeLen = FMath::Sqrt(H * H + (R0 - R1) * (R0 - R1));
	const double RadialNormScale = H / FMath::Max(1e-4, SlopeLen);
	const double UpNormScale = (R0 - R1) / FMath::Max(1e-4, SlopeLen);

	for (const FVector& Anchor : UniqueAnchors)
	{
		const int32 BaseIdx = OutPillarsMeshData.Vertices.Num();
		for (int32 s = 0; s <= Segs; ++s)
		{
			const double U = static_cast<double>(s) / static_cast<double>(Segs);
			const double Angle = U * UE_DOUBLE_TWO_PI;
			const double CosA = FMath::Cos(Angle);
			const double SinA = FMath::Sin(Angle);

			const FVector RadialDir(CosA, SinA, 0.0);
			const FVector OutN = (RadialDir * RadialNormScale + FVector::UpVector * UpNormScale).GetSafeNormal();
			const FProcMeshTangent Tan(FVector(-SinA, CosA, 0.0), false);

			// 底圈顶点 (UV.y = 0)
			OutPillarsMeshData.Vertices.Add(Anchor + RadialDir * R0 + FVector(0.0, 0.0, 2.0));
			OutPillarsMeshData.Normals.Add(OutN);
			OutPillarsMeshData.UVs.Add(FVector2D(static_cast<float>(U), 0.0f));
			OutPillarsMeshData.VertexColors.Add(Style.BeamColor);
			OutPillarsMeshData.Tangents.Add(Tan);

			// 顶圈顶点 (UV.y = 1)
			OutPillarsMeshData.Vertices.Add(Anchor + RadialDir * R1 + FVector(0.0, 0.0, 2.0 + H));
			OutPillarsMeshData.Normals.Add(OutN);
			OutPillarsMeshData.UVs.Add(FVector2D(static_cast<float>(U), 1.0f));
			OutPillarsMeshData.VertexColors.Add(Style.BeamColor);
			OutPillarsMeshData.Tangents.Add(Tan);
		}

		for (int32 s = 0; s < Segs; ++s)
		{
			const int32 B0 = BaseIdx + s * 2;
			const int32 T0 = B0 + 1;
			const int32 B1 = BaseIdx + (s + 1) * 2;
			const int32 T1 = B1 + 1;

			const FVector AvgN = (OutPillarsMeshData.Normals[B0] + OutPillarsMeshData.Normals[B1]).GetSafeNormal();
			auto EmitBeamTri = [&](const int32 IA, const int32 IB, const int32 IC)
			{
				const FVector FrontN = FVector::CrossProduct(
					OutPillarsMeshData.Vertices[IC] - OutPillarsMeshData.Vertices[IA],
					OutPillarsMeshData.Vertices[IB] - OutPillarsMeshData.Vertices[IA]);
				if (FVector::DotProduct(FrontN, AvgN) >= 0.0)
				{
					OutPillarsMeshData.Triangles.Add(IA);
					OutPillarsMeshData.Triangles.Add(IB);
					OutPillarsMeshData.Triangles.Add(IC);
				}
				else
				{
					OutPillarsMeshData.Triangles.Add(IA);
					OutPillarsMeshData.Triangles.Add(IC);
					OutPillarsMeshData.Triangles.Add(IB);
				}
			};

			EmitBeamTri(B0, T1, B1);
			EmitBeamTri(B0, T0, T1);
		}

		// 可选底部接地脉冲光环圆盘（单个 Quad 贴 M_RVD_POIPulseRing，抬升 +4.5cm 防与条带共面）
		if (Style.bShowBaseRing && OutOptionalBaseRingsMeshData)
		{
			const int32 RBase = OutOptionalBaseRingsMeshData->Vertices.Num();
			const double RingZ = Anchor.Z + 4.5;
			const FProcMeshTangent RingTan(FVector::ForwardVector, false);

			OutOptionalBaseRingsMeshData->Vertices.Add(FVector(Anchor.X - RingHalfSize, Anchor.Y - RingHalfSize, RingZ));
			OutOptionalBaseRingsMeshData->Vertices.Add(FVector(Anchor.X + RingHalfSize, Anchor.Y - RingHalfSize, RingZ));
			OutOptionalBaseRingsMeshData->Vertices.Add(FVector(Anchor.X + RingHalfSize, Anchor.Y + RingHalfSize, RingZ));
			OutOptionalBaseRingsMeshData->Vertices.Add(FVector(Anchor.X - RingHalfSize, Anchor.Y + RingHalfSize, RingZ));

			OutOptionalBaseRingsMeshData->UVs.Add(FVector2D(0.0f, 0.0f));
			OutOptionalBaseRingsMeshData->UVs.Add(FVector2D(1.0f, 0.0f));
			OutOptionalBaseRingsMeshData->UVs.Add(FVector2D(1.0f, 1.0f));
			OutOptionalBaseRingsMeshData->UVs.Add(FVector2D(0.0f, 1.0f));

			for (int32 k = 0; k < 4; ++k)
			{
				OutOptionalBaseRingsMeshData->Normals.Add(FVector::UpVector);
				OutOptionalBaseRingsMeshData->VertexColors.Add(Style.BeamColor);
				OutOptionalBaseRingsMeshData->Tangents.Add(RingTan);
			}

			// 确保正面法线严格朝 +Z
			const FVector TestFront = FVector::CrossProduct(
				OutOptionalBaseRingsMeshData->Vertices[RBase + 2] - OutOptionalBaseRingsMeshData->Vertices[RBase + 0],
				OutOptionalBaseRingsMeshData->Vertices[RBase + 1] - OutOptionalBaseRingsMeshData->Vertices[RBase + 0]);
			if (TestFront.Z >= 0.0)
			{
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 0);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 1);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 2);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 0);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 2);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 3);
			}
			else
			{
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 0);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 2);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 1);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 0);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 3);
				OutOptionalBaseRingsMeshData->Triangles.Add(RBase + 2);
			}
		}
	}

	OutPillarsMeshData.InputPointCount = UniqueAnchors.Num();
	OutPillarsMeshData.ProcessedPointCount = UniqueAnchors.Num();
	OutPillarsMeshData.bSucceeded = (OutPillarsMeshData.Vertices.Num() >= 3 && OutPillarsMeshData.Triangles.Num() >= 3);

	if (OutOptionalBaseRingsMeshData)
	{
		OutOptionalBaseRingsMeshData->InputPointCount = UniqueAnchors.Num();
		OutOptionalBaseRingsMeshData->ProcessedPointCount = UniqueAnchors.Num();
		OutOptionalBaseRingsMeshData->bSucceeded = (OutOptionalBaseRingsMeshData->Vertices.Num() >= 3 && OutOptionalBaseRingsMeshData->Triangles.Num() >= 3);
	}

	return OutPillarsMeshData.bSucceeded;
}
