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

	// UE 5.3 UProceduralMeshComponent 默认 bUseFullPrecisionUVs = false（FP16 最大 65504.0，超界编码为 +Inf）。
	// 所有写入 UV1 的物理距离统一钳位至 25000cm，确保任意千米级场景零 +Inf/NaN 且完整覆盖 5000cm 光柱的 3.8x 衰减包络。
	constexpr double MaxSafeHalfFloatDistCm = 25000.0;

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
		const bool bHasUV1 = (InOutMeshData.UV1.Num() == InOutMeshData.Vertices.Num());
		const bool bHasUV2 = (InOutMeshData.UV2.Num() == InOutMeshData.Vertices.Num());
		const int32 BottomBaseVertIdx = InOutMeshData.Vertices.Num();
		InOutMeshData.Vertices.Reserve(BottomBaseVertIdx + NumTopVerts);
		InOutMeshData.Normals.Reserve(BottomBaseVertIdx + NumTopVerts);
		InOutMeshData.UVs.Reserve(BottomBaseVertIdx + NumTopVerts);
		if (bHasUV1)
		{
			InOutMeshData.UV1.Reserve(BottomBaseVertIdx + NumTopVerts);
		}
		if (bHasUV2)
		{
			InOutMeshData.UV2.Reserve(BottomBaseVertIdx + NumTopVerts);
		}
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
			if (bHasUV1)
			{
				const FVector2D CopyUV1 = InOutMeshData.UV1[TopBaseVertIdx + v];
				InOutMeshData.UV1.Add(CopyUV1);
			}
			if (bHasUV2)
			{
				const FVector2D CopyUV2 = InOutMeshData.UV2[TopBaseVertIdx + v];
				InOutMeshData.UV2.Add(CopyUV2);
			}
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
		TConstArrayView<FVector2d> ExtraInteriorPoints,
		TArray<FVector2d>& OutVertices,
		TArray<FIndex3i>& OutTriangles,
		bool& bOutUsedEnhancedInterior)
	{
		OutVertices.Reset();
		OutTriangles.Reset();
		bOutUsedEnhancedInterior = false;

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

		// 2) 沿每段直道有效区间注入中心线脊柱点（确保中轴 V=0.5 与 UV2.x=1.0 精确顶起，防止极短直道内部塌缩）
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
			const double EdgePad = FMath::Min(SafeStep * 0.35, HalfWidthCm * 0.65);
			const double UsableStart = TrimS + EdgePad;
			const double UsableEnd = SegLen - TrimE - EdgePad;
			const FVector2d Dir = (B - A) / FMath::Max(1e-4, SegLen);

			if (UsableEnd > UsableStart)
			{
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
			else if (SegLen > TrimS + TrimE + 4.0)
			{
				const FVector2d MidPt = A + Dir * ((TrimS + (SegLen - TrimE)) * 0.5);
				if (IsPointSafeInterior(MidPt))
				{
					CDT.Vertices.Add(MidPt);
				}
			}
		}

		// 2.2) 为平切起端（以及无箭头时的平切末端）补充贴近端帽的安全内点，保证 UV2.x 外轮廓距离场呈规整矩形无三角凸起
		if (!Cache.bClosed && NumPts >= 2)
		{
			const double StartSegLen = FVector2d::Distance(Cache.Points2D[0], Cache.Points2D[1]);
			if (StartSegLen > HalfWidthCm * 0.6)
			{
				const FVector2d StartDir = (Cache.Points2D[1] - Cache.Points2D[0]) / StartSegLen;
				const FVector2d StartLeft(-StartDir.Y, StartDir.X);
				const FVector2d StartAnchors[3] = {
					Cache.Points2D[0] + StartDir * (HalfWidthCm * 0.28),
					Cache.Points2D[0] + StartDir * (HalfWidthCm * 0.32) + StartLeft * (HalfWidthCm * 0.45),
					Cache.Points2D[0] + StartDir * (HalfWidthCm * 0.32) - StartLeft * (HalfWidthCm * 0.45)
				};
				for (const FVector2d& Pt : StartAnchors)
				{
					if (IsPointSafeInterior(Pt))
					{
						CDT.Vertices.Add(Pt);
					}
				}
			}

			if (ExtraInteriorPoints.IsEmpty())
			{
				const double EndSegLen = FVector2d::Distance(Cache.Points2D[NumPts - 2], Cache.Points2D[NumPts - 1]);
				if (EndSegLen > HalfWidthCm * 0.6)
				{
					const FVector2d EndDir = (Cache.Points2D[NumPts - 1] - Cache.Points2D[NumPts - 2]) / EndSegLen;
					const FVector2d EndLeft(-EndDir.Y, EndDir.X);
					const FVector2d EndAnchors[3] = {
						Cache.Points2D[NumPts - 1] - EndDir * (HalfWidthCm * 0.28),
						Cache.Points2D[NumPts - 1] - EndDir * (HalfWidthCm * 0.32) + EndLeft * (HalfWidthCm * 0.45),
						Cache.Points2D[NumPts - 1] - EndDir * (HalfWidthCm * 0.32) - EndLeft * (HalfWidthCm * 0.45)
					};
					for (const FVector2d& Pt : EndAnchors)
					{
						if (IsPointSafeInterior(Pt))
						{
							CDT.Vertices.Add(Pt);
						}
					}
				}
			}
		}

		// 2.5) 注入末端箭头腹心对称骨架点（确保箭头与燕尾双翼内部三角形对称饱满、UV2 外轮廓距离场平滑无奇点）
		for (const FVector2d& ExtraPt : ExtraInteriorPoints)
		{
			if (IsPointSafeInterior(ExtraPt))
			{
				CDT.Vertices.Add(ExtraPt);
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
				bOutUsedEnhancedInterior = true;
				return true;
			}
		}

		// 极端复杂退化几何兜底：回退标准 UE ConstrainedDelaunayTriangulateWithVertices，100% 保证零丢面
		OutTriangles = ConstrainedDelaunayTriangulateWithVertices<double>(GeneralPoly, OutVertices);
		bOutUsedEnhancedInterior = false;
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

	// 二次贝塞尔曲线在 T=0.5 处的高度偏移为 0.5 * ControlZ，因此控制点 Z 偏移需取 2 * PeakHeightCm 以使曲线顶点精确达到 PeakHeightCm
	const FVector MidControl = (StartPos + EndPos) * 0.5 + FVector(0.0, 0.0, static_cast<double>(PeakHeightCm) * 2.0);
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

	const int32 SafeArcSegs = FMath::Clamp(CornerArcSegments, 1, 16);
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

		// SafeArcSegs == 1 时直接连接切入点与切出点，形成精准 45° 斜切倒角（ChamferedCorner）
		if (SafeArcSegs == 1)
		{
			if (OutFilletedPoints.IsEmpty() || FVector::DistSquared(OutFilletedPoints.Last(), TangentPtA) > 1.0)
			{
				OutFilletedPoints.Add(TangentPtA);
			}
			if (OutFilletedPoints.IsEmpty() || FVector::DistSquared(OutFilletedPoints.Last(), TangentPtB) > 1.0)
			{
				OutFilletedPoints.Add(TangentPtB);
			}
			continue;
		}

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

float FRVDGeometryBuilder::ComputePolylineLength3D(TConstArrayView<FVector> InputPoints, const bool bClosedLoop)
{
	const int32 N = InputPoints.Num();
	if (N < 2)
	{
		return 0.0f;
	}
	double Total = 0.0;
	const int32 Segs = bClosedLoop ? N : (N - 1);
	for (int32 i = 0; i < Segs; ++i)
	{
		Total += FVector::Distance(InputPoints[i], InputPoints[(i + 1) % N]);
	}
	return static_cast<float>(Total);
}

void FRVDGeometryBuilder::TrimPolylineByPercent(
	TConstArrayView<FVector> InputPoints,
	const float StartPercent,
	const float EndPercent,
	TArray<FVector>& OutTrimmedPoints)
{
	OutTrimmedPoints.Reset();
	const int32 N = InputPoints.Num();
	if (N < 2)
	{
		OutTrimmedPoints.Append(InputPoints.GetData(), N);
		return;
	}

	const float ClampedS = FMath::Clamp(StartPercent, 0.0f, 1.0f);
	const float ClampedE = FMath::Clamp(EndPercent, 0.0f, 1.0f);
	if (ClampedE <= ClampedS + 1e-4f)
	{
		return;
	}
	if (ClampedS <= 1e-4f && ClampedE >= 1.0f - 1e-4f)
	{
		OutTrimmedPoints.Append(InputPoints.GetData(), N);
		return;
	}

	TArray<double> CumDist;
	CumDist.SetNum(N);
	CumDist[0] = 0.0;
	for (int32 i = 1; i < N; ++i)
	{
		CumDist[i] = CumDist[i - 1] + FVector::Distance(InputPoints[i - 1], InputPoints[i]);
	}
	const double TotalLen = CumDist.Last();
	if (TotalLen <= 1e-3)
	{
		return;
	}

	const double StartDist = TotalLen * static_cast<double>(ClampedS);
	const double EndDist = TotalLen * static_cast<double>(ClampedE);

	auto EvalAt = [&](const double TargetDist) -> FVector
	{
		if (TargetDist <= 0.0) return InputPoints[0];
		if (TargetDist >= TotalLen) return InputPoints.Last();
		for (int32 i = 1; i < N; ++i)
		{
			if (CumDist[i] >= TargetDist)
			{
				const double SegLen = CumDist[i] - CumDist[i - 1];
				const double Alpha = (SegLen > 1e-5) ? ((TargetDist - CumDist[i - 1]) / SegLen) : 0.0;
				return FMath::Lerp(InputPoints[i - 1], InputPoints[i], Alpha);
			}
		}
		return InputPoints.Last();
	};

	OutTrimmedPoints.Reserve(N + 2);
	OutTrimmedPoints.Add(EvalAt(StartDist));
	for (int32 i = 1; i < N - 1; ++i)
	{
		if (CumDist[i] > StartDist + 0.5 && CumDist[i] < EndDist - 0.5)
		{
			OutTrimmedPoints.Add(InputPoints[i]);
		}
	}
	const FVector EndPt = EvalAt(EndDist);
	if (FVector::DistSquared(OutTrimmedPoints.Last(), EndPt) > 0.25)
	{
		OutTrimmedPoints.Add(EndPt);
	}
}

void FRVDGeometryBuilder::LimitPolylineByDistance(
	TConstArrayView<FVector> InputPoints,
	const float MaxDistanceCm,
	TArray<FVector>& OutLimitedPoints)
{
	OutLimitedPoints.Reset();
	if (InputPoints.Num() < 2 || MaxDistanceCm <= 1e-2f)
	{
		OutLimitedPoints.Append(InputPoints.GetData(), InputPoints.Num());
		return;
	}
	const float TotalLen = ComputePolylineLength3D(InputPoints, false);
	if (TotalLen <= MaxDistanceCm || TotalLen <= 1e-3f)
	{
		OutLimitedPoints.Append(InputPoints.GetData(), InputPoints.Num());
		return;
	}
	TrimPolylineByPercent(InputPoints, 0.0f, MaxDistanceCm / TotalLen, OutLimitedPoints);
}

void FRVDGeometryBuilder::RemoveSmallEndSegments(
	TConstArrayView<FVector> InputPoints,
	const float MinSegmentLengthCm,
	const bool bBothEnds,
	TArray<FVector>& OutCleanedPoints)
{
	OutCleanedPoints.Reset();
	OutCleanedPoints.Append(InputPoints.GetData(), InputPoints.Num());
	if (OutCleanedPoints.Num() <= 2 || MinSegmentLengthCm <= 1e-2f)
	{
		return;
	}
	const double MinLenSq = static_cast<double>(MinSegmentLengthCm) * static_cast<double>(MinSegmentLengthCm);
	// 清理末端碎段
	while (OutCleanedPoints.Num() > 2
		&& FVector::DistSquared(OutCleanedPoints.Last(), OutCleanedPoints[OutCleanedPoints.Num() - 2]) < MinLenSq)
	{
		OutCleanedPoints.RemoveAt(OutCleanedPoints.Num() - 2);
	}
	// 可选清理起端碎段
	if (bBothEnds)
	{
		while (OutCleanedPoints.Num() > 2
			&& FVector::DistSquared(OutCleanedPoints[0], OutCleanedPoints[1]) < MinLenSq)
		{
			OutCleanedPoints.RemoveAt(1);
		}
	}
}

bool FRVDGeometryBuilder::SamplePointAlongPolylineByDistance(
	TConstArrayView<FVector> InputPoints,
	const float DistanceCm,
	FVector& OutLocation,
	FVector& OutTangent)
{
	const int32 N = InputPoints.Num();
	if (N < 2)
	{
		return false;
	}

	const double Target = FMath::Max(0.0, static_cast<double>(DistanceCm));
	double Accum = 0.0;
	for (int32 i = 0; i < N - 1; ++i)
	{
		const FVector Delta = InputPoints[i + 1] - InputPoints[i];
		const double SegLen = Delta.Size();
		if (SegLen <= 1e-4)
		{
			continue;
		}
		if (Accum + SegLen >= Target || i == N - 2)
		{
			const double Alpha = FMath::Clamp((Target - Accum) / SegLen, 0.0, 1.0);
			OutLocation = FMath::Lerp(InputPoints[i], InputPoints[i + 1], Alpha);
			OutTangent = Delta / SegLen;
			return true;
		}
		Accum += SegLen;
	}
	OutLocation = InputPoints.Last();
	OutTangent = (InputPoints.Last() - InputPoints[N - 2]).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	return true;
}

bool FRVDGeometryBuilder::SamplePointAlongPolylineByPercent(
	TConstArrayView<FVector> InputPoints,
	const float Percent01,
	FVector& OutLocation,
	FVector& OutTangent)
{
	const float TotalLen = ComputePolylineLength3D(InputPoints, false);
	if (TotalLen <= 1e-3f)
	{
		return false;
	}
	return SamplePointAlongPolylineByDistance(InputPoints, TotalLen * FMath::Clamp(Percent01, 0.0f, 1.0f), OutLocation, OutTangent);
}

FLinearColor FRVDGeometryBuilder::EvaluateRibbonColorAtProgress(const FRVDRibbonStyle& Style, const float Progress01)
{
	const float P = FMath::Clamp(Progress01, 0.0f, 1.0f);
	const int32 NumStops = Style.ColorGradientStops.Num();
	if (NumStops >= 2)
	{
		const float Scaled = P * static_cast<float>(NumStops - 1);
		const int32 Idx0 = FMath::Clamp(FMath::FloorToInt(Scaled), 0, NumStops - 2);
		const float LocalAlpha = FMath::Clamp(Scaled - static_cast<float>(Idx0), 0.0f, 1.0f);
		return FMath::Lerp(Style.ColorGradientStops[Idx0], Style.ColorGradientStops[Idx0 + 1], LocalAlpha);
	}
	return FMath::Lerp(Style.StartColor, Style.EndColor, P);
}

namespace RVDGeometryInternal
{
	/**
	 * 立式垂直悬浮丝带构建器（对标 Simple Path Tracer Vertical Path & 全息数据流环形光幕）：
	 * 沿 +Z 方向竖直挤出带圆角/斜切角的连续双面丝带，写入完整 UV0、UV1(进度+拐角距离) 与多色渐变顶点色。
	 */
	static bool BuildVerticalUprightRibbonMesh(
		const TArray<FVector>& SpinePoints,
		const TArray<FVector>& AnchorPts3D,
		const FRVDRibbonStyle& Style,
		const bool bClosedLoop,
		FRVDMeshData& OutMeshData)
	{
		const int32 N = SpinePoints.Num();
		if (N < 2 || (bClosedLoop && N < 3))
		{
			OutMeshData.FailureReason = TEXT("立式丝带路径点不足");
			return false;
		}

		const double HeightCm = FMath::Max(4.0, static_cast<double>(Style.WidthCm));
		const double SafeTileCm = FMath::Max(10.0, static_cast<double>(Style.UVTileLengthCm));
		const int32 NumSegs = bClosedLoop ? N : (N - 1);

		TArray<double> AccumArc;
		AccumArc.SetNum(NumSegs + 1);
		AccumArc[0] = 0.0;
		for (int32 s = 0; s < NumSegs; ++s)
		{
			AccumArc[s + 1] = AccumArc[s] + FVector::Distance(SpinePoints[s], SpinePoints[(s + 1) % N]);
		}
		const double TotalLen = FMath::Max(1.0, AccumArc.Last());
		OutMeshData.PerimeterOrLengthCm = TotalLen;

		auto CalcMinAnchorDist = [&AnchorPts3D](const FVector& Pt) -> float
		{
			double BestSq = TNumericLimits<double>::Max();
			for (const FVector& A : AnchorPts3D)
			{
				BestSq = FMath::Min(BestSq, FVector::DistSquared(Pt, A));
			}
			return (BestSq < 1e20)
				? static_cast<float>(FMath::Min(FMath::Sqrt(BestSq), RVDGeometryInternal::MaxSafeHalfFloatDistCm))
				: static_cast<float>(RVDGeometryInternal::MaxSafeHalfFloatDistCm);
		};

		OutMeshData.Vertices.Reserve(NumSegs * 4 + 8);
		OutMeshData.Normals.Reserve(NumSegs * 4 + 8);
		OutMeshData.UVs.Reserve(NumSegs * 4 + 8);
		OutMeshData.UV1.Reserve(NumSegs * 4 + 8);
		OutMeshData.VertexColors.Reserve(NumSegs * 4 + 8);
		OutMeshData.Tangents.Reserve(NumSegs * 4 + 8);
		OutMeshData.Triangles.Reserve(NumSegs * 6 + 12);

		for (int32 s = 0; s < NumSegs; ++s)
		{
			const FVector& A = SpinePoints[s];
			const FVector& B = SpinePoints[(s + 1) % N];
			const FVector Edge = B - A;
			const double SegLen = Edge.Size();
			if (SegLen <= 1e-3)
			{
				continue;
			}

			const FVector EdgeDir = Edge / SegLen;
			const FVector SideNorm = FVector::CrossProduct(FVector::UpVector, EdgeDir).GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
			const FProcMeshTangent Tan(EdgeDir, false);

			const FVector BotA = A + FVector(0.0, 0.0, Style.HeightOffsetCm);
			const FVector BotB = B + FVector(0.0, 0.0, Style.HeightOffsetCm);
			const FVector TopA = BotA + FVector(0.0, 0.0, HeightCm);
			const FVector TopB = BotB + FVector(0.0, 0.0, HeightCm);

			const float ProgA = static_cast<float>(FMath::Clamp(AccumArc[s] / TotalLen, 0.0, 1.0));
			const float ProgB = static_cast<float>(FMath::Clamp(AccumArc[s + 1] / TotalLen, 0.0, 1.0));
			const float UA = (Style.UVMode == ERVDUVMode::NormalizedAlongPath) ? ProgA : static_cast<float>(AccumArc[s] / SafeTileCm);
			const float UB = (Style.UVMode == ERVDUVMode::NormalizedAlongPath) ? ProgB : static_cast<float>(AccumArc[s + 1] / SafeTileCm);

			const float DistA = CalcMinAnchorDist(A);
			const float DistB = CalcMinAnchorDist(B);
			const FLinearColor ColA = FRVDGeometryBuilder::EvaluateRibbonColorAtProgress(Style, ProgA);
			const FLinearColor ColB = FRVDGeometryBuilder::EvaluateRibbonColorAtProgress(Style, ProgB);

			const int32 Base = OutMeshData.Vertices.Num();
			OutMeshData.Vertices.Add(BotA);
			OutMeshData.Vertices.Add(BotB);
			OutMeshData.Vertices.Add(TopB);
			OutMeshData.Vertices.Add(TopA);

			OutMeshData.Normals.Add(SideNorm);
			OutMeshData.Normals.Add(SideNorm);
			OutMeshData.Normals.Add(SideNorm);
			OutMeshData.Normals.Add(SideNorm);

			OutMeshData.UVs.Add(FVector2D(UA, 0.0f));
			OutMeshData.UVs.Add(FVector2D(UB, 0.0f));
			OutMeshData.UVs.Add(FVector2D(UB, 1.0f));
			OutMeshData.UVs.Add(FVector2D(UA, 1.0f));

			OutMeshData.UV1.Add(FVector2D(ProgA, DistA));
			OutMeshData.UV1.Add(FVector2D(ProgB, DistB));
			OutMeshData.UV1.Add(FVector2D(ProgB, DistB));
			OutMeshData.UV1.Add(FVector2D(ProgA, DistA));

			OutMeshData.VertexColors.Add(ColA);
			OutMeshData.VertexColors.Add(ColB);
			OutMeshData.VertexColors.Add(ColB);
			OutMeshData.VertexColors.Add(ColA);

			OutMeshData.Tangents.Add(Tan);
			OutMeshData.Tangents.Add(Tan);
			OutMeshData.Tangents.Add(Tan);
			OutMeshData.Tangents.Add(Tan);

			OutMeshData.Triangles.Add(Base + 0);
			OutMeshData.Triangles.Add(Base + 2);
			OutMeshData.Triangles.Add(Base + 1);
			OutMeshData.Triangles.Add(Base + 0);
			OutMeshData.Triangles.Add(Base + 3);
			OutMeshData.Triangles.Add(Base + 2);

			OutMeshData.TriangulatedAreaCm2 += SegLen * HeightCm;
		}

		OutMeshData.ExpectedNetAreaCm2 = OutMeshData.TriangulatedAreaCm2;
		OutMeshData.OutputPolygonCount = 1;
		OutMeshData.bSucceeded = (OutMeshData.Vertices.Num() >= 4 && OutMeshData.Triangles.Num() >= 6);
		return OutMeshData.bSucceeded;
	}

	/**
	 * 3D 表面连续贴合爬墙丝带构建器（对标 Simple Path Tracer Horizontal & Vertical Surface Tracing）：
	 * 自动区分水平地面段与 90° 垂直墙面段并通过连续侧向向量展开，实现“平地 -> 垂直爬墙 -> 高台”无缝贴合条带。
	 */
	static bool BuildSurface3DFollowRibbonMesh(
		const TArray<FVector>& SpinePoints,
		const TArray<FVector>& AnchorPts3D,
		const FRVDRibbonStyle& Style,
		const bool bClosedLoop,
		FRVDMeshData& OutMeshData)
	{
		const int32 N = SpinePoints.Num();
		if (N < 2 || (bClosedLoop && N < 3))
		{
			OutMeshData.FailureReason = TEXT("3D爬墙丝带路径点不足");
			return false;
		}

		const double HalfW = FMath::Max(2.0, static_cast<double>(Style.WidthCm) * 0.5);
		const double SafeTileCm = FMath::Max(10.0, static_cast<double>(Style.UVTileLengthCm));
		const int32 NumSegs = bClosedLoop ? N : (N - 1);

		// 1) 为每段推导方向与合理横向展宽方向 SideVec：
		//    - 水平/斜坡段（|T.Z| < 0.72）：Up = +Z，Side = Normalize(Cross(Up, T))
		//    - 垂直爬墙段（|T.Z| >= 0.72）：继承前一段/后一段水平行进方向推导墙面外法线，保持横向宽度连续无翻转！
		TArray<FVector> SegDirs;
		TArray<FVector> SegSides;
		TArray<FVector> SegNormals;
		SegDirs.SetNum(NumSegs);
		SegSides.SetNum(NumSegs);
		SegNormals.SetNum(NumSegs);

		FVector LastValidSide = FVector::RightVector;
		for (int32 s = 0; s < NumSegs; ++s)
		{
			const FVector Delta = SpinePoints[(s + 1) % N] - SpinePoints[s];
			const FVector Dir = Delta.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
			SegDirs[s] = Dir;

			if (FMath::Abs(Dir.Z) < 0.72)
			{
				FVector Side = FVector::CrossProduct(FVector::UpVector, Dir).GetSafeNormal();
				if (Side.IsNearlyZero())
				{
					Side = LastValidSide;
				}
				SegSides[s] = Side;
				SegNormals[s] = FVector::CrossProduct(Dir, Side).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
				LastValidSide = Side;
			}
			else
			{
				// 垂直段：在水平投影面上寻找相邻水平段的横向向量
				FVector ChosenSide = LastValidSide;
				for (int32 Look = s + 1; Look < NumSegs; ++Look)
				{
					const FVector NextD = (SpinePoints[(Look + 1) % N] - SpinePoints[Look]).GetSafeNormal();
					if (FMath::Abs(NextD.Z) < 0.72)
					{
						const FVector NextSide = FVector::CrossProduct(FVector::UpVector, NextD).GetSafeNormal();
						if (!NextSide.IsNearlyZero())
						{
							if (s == 0)
							{
								ChosenSide = NextSide;
							}
							break;
						}
					}
				}
				// 保证 ChosenSide 垂直于当前垂直切线 Dir
				ChosenSide = (ChosenSide - Dir * FVector::DotProduct(ChosenSide, Dir)).GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
				SegSides[s] = ChosenSide;
				SegNormals[s] = FVector::CrossProduct(Dir, ChosenSide).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
				LastValidSide = ChosenSide;
			}
		}

		// 2) 计算各顶点连续展开横向向量（平滑衔接并钳位斜接倍率防尖刺）
		TArray<double> AccumArc;
		AccumArc.SetNum(N);
		AccumArc[0] = 0.0;
		for (int32 i = 1; i < N; ++i)
		{
			AccumArc[i] = AccumArc[i - 1] + FVector::Distance(SpinePoints[i - 1], SpinePoints[i]);
		}
		const double TotalLen = FMath::Max(1.0, AccumArc.Last() + (bClosedLoop ? FVector::Distance(SpinePoints.Last(), SpinePoints[0]) : 0.0));
		OutMeshData.PerimeterOrLengthCm = TotalLen;

		auto CalcMinAnchorDist = [&AnchorPts3D](const FVector& Pt) -> float
		{
			double BestSq = TNumericLimits<double>::Max();
			for (const FVector& A : AnchorPts3D)
			{
				BestSq = FMath::Min(BestSq, FVector::DistSquared(Pt, A));
			}
			return (BestSq < 1e20)
				? static_cast<float>(FMath::Min(FMath::Sqrt(BestSq), RVDGeometryInternal::MaxSafeHalfFloatDistCm))
				: static_cast<float>(RVDGeometryInternal::MaxSafeHalfFloatDistCm);
		};

		const int32 RingVertCount = bClosedLoop ? (N + 1) : N;
		OutMeshData.Vertices.Reserve(RingVertCount * 2);
		OutMeshData.Normals.Reserve(RingVertCount * 2);
		OutMeshData.UVs.Reserve(RingVertCount * 2);
		OutMeshData.UV1.Reserve(RingVertCount * 2);
		OutMeshData.VertexColors.Reserve(RingVertCount * 2);
		OutMeshData.Tangents.Reserve(RingVertCount * 2);
		OutMeshData.Triangles.Reserve(NumSegs * 6);

		for (int32 r = 0; r < RingVertCount; ++r)
		{
			const int32 PtIdx = r % N;
			const double ArcHere = (r == N && bClosedLoop) ? TotalLen : AccumArc[PtIdx];
			const int32 PrevSeg = (r == 0) ? (bClosedLoop ? NumSegs - 1 : 0) : ((r - 1) % NumSegs);
			const int32 NextSeg = (r >= NumSegs) ? (bClosedLoop ? 0 : NumSegs - 1) : r;

			FVector SideAvg = SegSides[PrevSeg] + SegSides[NextSeg];
			if (SideAvg.SizeSquared() < 1e-4)
			{
				SideAvg = SegSides[NextSeg];
			}
			SideAvg.Normalize();

			// 斜接补偿（限幅至 1.8x 防止极限折角拉长刺）
			const double CosProj = FMath::Max(0.55, FMath::Abs(FVector::DotProduct(SideAvg, SegSides[NextSeg])));
			const double MiterHalfW = HalfW / CosProj;

			FVector NormAvg = (SegNormals[PrevSeg] + SegNormals[NextSeg]).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
			const FVector CenterPt = SpinePoints[PtIdx] + NormAvg * static_cast<double>(Style.HeightOffsetCm);
			const FVector LeftPt = CenterPt - SideAvg * MiterHalfW;
			const FVector RightPt = CenterPt + SideAvg * MiterHalfW;

			const float Prog = static_cast<float>(FMath::Clamp(ArcHere / TotalLen, 0.0, 1.0));
			const float U = (Style.UVMode == ERVDUVMode::NormalizedAlongPath) ? Prog : static_cast<float>(ArcHere / SafeTileCm);
			const float DistA = CalcMinAnchorDist(SpinePoints[PtIdx]);
			const FLinearColor Col = FRVDGeometryBuilder::EvaluateRibbonColorAtProgress(Style, Prog);
			const FProcMeshTangent Tan(SegDirs[NextSeg], false);

			OutMeshData.Vertices.Add(LeftPt);
			OutMeshData.Vertices.Add(RightPt);
			OutMeshData.Normals.Add(NormAvg);
			OutMeshData.Normals.Add(NormAvg);
			OutMeshData.UVs.Add(FVector2D(U, 0.0f));
			OutMeshData.UVs.Add(FVector2D(U, 1.0f));
			OutMeshData.UV1.Add(FVector2D(Prog, DistA));
			OutMeshData.UV1.Add(FVector2D(Prog, DistA));
			OutMeshData.VertexColors.Add(Col);
			OutMeshData.VertexColors.Add(Col);
			OutMeshData.Tangents.Add(Tan);
			OutMeshData.Tangents.Add(Tan);
		}

		for (int32 s = 0; s < NumSegs; ++s)
		{
			const int32 V0 = s * 2;
			const int32 V1 = V0 + 1;
			const int32 V2 = V0 + 2;
			const int32 V3 = V0 + 3;
			OutMeshData.Triangles.Add(V0);
			OutMeshData.Triangles.Add(V2);
			OutMeshData.Triangles.Add(V1);
			OutMeshData.Triangles.Add(V1);
			OutMeshData.Triangles.Add(V2);
			OutMeshData.Triangles.Add(V3);
			OutMeshData.TriangulatedAreaCm2 += FVector::Distance(SpinePoints[s], SpinePoints[(s + 1) % N]) * (HalfW * 2.0);
		}

		OutMeshData.ExpectedNetAreaCm2 = OutMeshData.TriangulatedAreaCm2;
		OutMeshData.OutputPolygonCount = 1;
		OutMeshData.bSucceeded = (OutMeshData.Vertices.Num() >= 4 && OutMeshData.Triangles.Num() >= 6);
		return OutMeshData.bSucceeded;
	}
}

bool FRVDGeometryBuilder::BuildRibbonMesh(
	TConstArrayView<FVector> ControlPoints,
	const FRVDRibbonStyle& Style,
	FRVDMeshData& OutMeshData)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_BuildRibbonMesh);

	using namespace UE::Geometry;

	// UE 5.3 UProceduralMeshComponent 默认 bUseFullPrecisionUVs = false（FP16 最大 65504.0，超界编码为 +Inf）。
	// 所有写入 UV1 的物理距离统一钳位至 25000cm，确保任意千米级场景零 +Inf/NaN 且完整覆盖 5000cm 光柱的 3.8x 衰减包络。
	constexpr double MaxSafeHalfFloatDistCm = 25000.0;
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

	// 动态路径预处理：清除首尾过短碎段 -> 按百分比裁剪 -> 按最大距离限长（参考 Simple Path Tracer）
	if (!bIsClosedLoop)
	{
		if (Style.RemoveShortEndSegmentCm > 1e-2f && CleanedPoints3D.Num() > 2)
		{
			TArray<FVector> EndCleaned;
			RemoveSmallEndSegments(CleanedPoints3D, Style.RemoveShortEndSegmentCm, true, EndCleaned);
			CleanedPoints3D = MoveTemp(EndCleaned);
		}
		if (Style.TrimStartPercent > 1e-4f || Style.TrimEndPercent < 1.0f - 1e-4f)
		{
			TArray<FVector> Trimmed;
			TrimPolylineByPercent(CleanedPoints3D, Style.TrimStartPercent, Style.TrimEndPercent, Trimmed);
			CleanedPoints3D = MoveTemp(Trimmed);
		}
		if (Style.MaxDistanceCm > 1e-2f && CleanedPoints3D.Num() >= 2)
		{
			TArray<FVector> Limited;
			LimitPolylineByDistance(CleanedPoints3D, Style.MaxDistanceCm, Limited);
			CleanedPoints3D = MoveTemp(Limited);
		}
		if (CleanedPoints3D.Num() < 2)
		{
			OutMeshData.FailureReason = TEXT("路径裁剪后有效长度不足");
			return false;
		}
	}

	// 记录倒角前的真实路径拐角与起止点（3D 与 2D，供 UV1.y 拐点距离通道使用）
	TArray<FVector> RawCornerAnchors3D;
	TArray<FVector2d> RawCornerAnchors2D;
	{
		const int32 RawN = CleanedPoints3D.Num();
		RawCornerAnchors3D.Reserve(RawN);
		RawCornerAnchors2D.Reserve(RawN);
		for (int32 i = 0; i < RawN; ++i)
		{
			if (!bIsClosedLoop && (i == 0 || i == RawN - 1))
			{
				RawCornerAnchors3D.Add(CleanedPoints3D[i]);
				RawCornerAnchors2D.Add(FVector2d(CleanedPoints3D[i].X, CleanedPoints3D[i].Y));
				continue;
			}
			if (RawN >= 3)
			{
				const FVector D1 = (CleanedPoints3D[i] - CleanedPoints3D[(i - 1 + RawN) % RawN]).GetSafeNormal();
				const FVector D2 = (CleanedPoints3D[(i + 1) % RawN] - CleanedPoints3D[i]).GetSafeNormal();
				if (FVector::DotProduct(D1, D2) < 0.996)
				{
					RawCornerAnchors3D.Add(CleanedPoints3D[i]);
					RawCornerAnchors2D.Add(FVector2d(CleanedPoints3D[i].X, CleanedPoints3D[i].Y));
				}
			}
		}
	}

	// 若启用中心折线倒角（CornerFilletRadiusCm > 0），先对中心线拐点做斜切(ArcSegs=1)或圆弧倒角(ArcSegs>=2)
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

	// 非平地朝向（立式垂直悬浮丝带 / 3D 表面爬墙丝带）直接路由到对应空间展开构建器
	if (Style.OrientationMode == ERVDRibbonOrientationMode::VerticalUpright)
	{
		return BuildVerticalUprightRibbonMesh(CleanedPoints3D, RawCornerAnchors3D, Style, bIsClosedLoop, OutMeshData);
	}
	if (Style.OrientationMode == ERVDRibbonOrientationMode::Surface3DFollow)
	{
		return BuildSurface3DFollowRibbonMesh(CleanedPoints3D, RawCornerAnchors3D, Style, bIsClosedLoop, OutMeshData);
	}

	FCenterlineProjectionCache ProjectionCache;
	ProjectionCache.Build(CleanedPoints3D, static_cast<double>(Style.HeightOffsetCm), bIsClosedLoop);
	OutMeshData.PerimeterOrLengthCm = ProjectionCache.TotalArcLength3D;

	// 将倒角前的真实拐点重投影到最终中心线上，确保启用圆角/斜切后拐点信标依然精确落于条带正中
	TArray<FVector2d> CornerAnchors2D;
	CornerAnchors2D.Reserve(RawCornerAnchors2D.Num());
	const int32 NumCachePts = ProjectionCache.Points2D.Num();
	const int32 NumCacheSegs = bIsClosedLoop ? NumCachePts : (NumCachePts - 1);
	for (const FVector2d& RawA : RawCornerAnchors2D)
	{
		if (Style.CornerFilletRadiusCm > 1.0f && NumCacheSegs >= 1)
		{
			double BestDistSq = TNumericLimits<double>::Max();
			FVector2d BestProj = RawA;
			for (int32 s = 0; s < NumCacheSegs; ++s)
			{
				const FVector2d& P0 = ProjectionCache.Points2D[s];
				const FVector2d& P1 = ProjectionCache.Points2D[(s + 1) % NumCachePts];
				const FVector2d Dir = P1 - P0;
				const double LenSq = Dir.SquaredLength();
				const double T = (LenSq > 1e-6) ? FMath::Clamp(FVector2d::DotProduct(RawA - P0, Dir) / LenSq, 0.0, 1.0) : 0.0;
				const FVector2d Cand = P0 + Dir * T;
				const double D2 = FVector2d::DistSquared(RawA, Cand);
				if (D2 < BestDistSq)
				{
					BestDistSq = D2;
					BestProj = Cand;
				}
			}
			CornerAnchors2D.Add(BestProj);
		}
		else
		{
			CornerAnchors2D.Add(RawA);
		}
	}

	if (ProjectionCache.TotalArcLength2D <= 1.0)
	{
		OutMeshData.FailureReason = TEXT("折线在 XY 平面投影长度过短（<= 1cm）");
		return false;
	}

	// 末端一体化箭头预处理（记录箭头局部坐标系供 UV2 轮廓距离场与腹心骨架点注入使用）
	TArray<FVector2d> OffsetInputPath2D = ProjectionCache.Points2D;
	bool bBuildEndArrow = Style.bEnableEndArrowHead && !bIsClosedLoop;
	FGeneralPolygon2d ArrowHeadPolygon;
	FVector2d ArrowTip2D = FVector2d::ZeroVector;
	FVector2d ArrowBaseCenter2D = FVector2d::ZeroVector;
	FVector2d ArrowTailDir2D = FVector2d::UnitX();
	FVector2d ArrowLeft2D = FVector2d::UnitY();
	double ArrowLenCm = 0.0;
	double ArrowHalfWCm = 0.0;
	double EffectiveArrowShaftTrimCm = 0.0;
	TArray<FVector2d> ArrowInteriorSkeletonPts;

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

			// 严格解析保连通公式：在所有合法 ArrowWidthRatio 下均保证 NotchDepth < ShaftPenetrationFromBase < MaxSafeShaftX，
			// 使主干末端扎实越过燕尾凹口进入箭头腹腔（零物理三角缝隙），同时不顶破箭头前斜边
			const double MaxSafeShaftX = ArrowLen * FMath::Clamp(1.0 - (HalfWidth / FMath::Max(HalfWidth * 1.05, ArrowHalfW)), 0.08, 0.80);
			const double NotchDepth = FMath::Min(ArrowLen * 0.24, MaxSafeShaftX * 0.65);
			const double ShaftPenetrationFromBase = FMath::Lerp(NotchDepth, MaxSafeShaftX, 0.45);
			const double ShaftTrimLen = Style.bSwallowtailArrowBase
				? FMath::Clamp(ArrowLen - ShaftPenetrationFromBase, ArrowLen * 0.35, ArrowLen * 0.90)
				: FMath::Clamp(ArrowLen - FMath::Min(ArrowLen * 0.14, MaxSafeShaftX * 0.50), ArrowLen * 0.45, ArrowLen * 0.92);

			TArray<FVector2d> TrimmedPath2D;
			if (!TailDir2D.IsNearlyZero() && TrimPolylineTail2D(ProjectionCache.Points2D, ShaftTrimLen, TrimmedPath2D))
			{
				OffsetInputPath2D = MoveTemp(TrimmedPath2D);

				const FVector2d BaseCenter = Tip2D - TailDir2D * ArrowLen;
				const FVector2d Left2D(-TailDir2D.Y, TailDir2D.X);
				TArray<FVector2d> ArrowVerts;
				if (Style.bSwallowtailArrowBase)
				{
					const FVector2d NotchCenter = BaseCenter + TailDir2D * NotchDepth;
					ArrowVerts.Reserve(4);
					ArrowVerts.Add(Tip2D);
					ArrowVerts.Add(BaseCenter + Left2D * ArrowHalfW);
					ArrowVerts.Add(NotchCenter);
					ArrowVerts.Add(BaseCenter - Left2D * ArrowHalfW);
				}
				else
				{
					ArrowVerts.Reserve(3);
					ArrowVerts.Add(Tip2D);
					ArrowVerts.Add(BaseCenter + Left2D * ArrowHalfW);
					ArrowVerts.Add(BaseCenter - Left2D * ArrowHalfW);
				}

				FPolygon2d ArrowOuter(ArrowVerts);
				if (ArrowOuter.SignedArea() < 0.0)
				{
					ArrowOuter.Reverse();
				}
				ArrowHeadPolygon = FGeneralPolygon2d(ArrowOuter);

				ArrowTip2D = Tip2D;
				ArrowBaseCenter2D = BaseCenter;
				ArrowTailDir2D = TailDir2D;
				ArrowLeft2D = Left2D;
				ArrowLenCm = ArrowLen;
				ArrowHalfWCm = ArrowHalfW;
				EffectiveArrowShaftTrimCm = ShaftTrimLen;

				// 注入对称的箭头腹心与双翼骨架点，确保箭头内部三角网对称、UV2 外轮廓 SDF 光滑无奇点
				const double SpineStartFrac = Style.bSwallowtailArrowBase ? FMath::Max(0.32, (NotchDepth / ArrowLen) + 0.12) : 0.16;
				const double SpineFracs[4] = { SpineStartFrac, 0.50, 0.66, 0.80 };
				for (const double Frac : SpineFracs)
				{
					ArrowInteriorSkeletonPts.Add(BaseCenter + TailDir2D * (ArrowLen * Frac));
				}
				const double WingAlong = ArrowLen * (Style.bSwallowtailArrowBase ? 0.26 : 0.20);
				const double WingLat = ArrowHalfW * 0.46;
				ArrowInteriorSkeletonPts.Add(BaseCenter + TailDir2D * WingAlong + Left2D * WingLat);
				ArrowInteriorSkeletonPts.Add(BaseCenter + TailDir2D * WingAlong - Left2D * WingLat);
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
	const double EndArrowTrimLenCm = bBuildEndArrow ? EffectiveArrowShaftTrimCm : 0.0;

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
		bool bUsedEnhancedInterior = false;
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
				ArrowInteriorSkeletonPts,
				TriVerts2D,
				Tris,
				bUsedEnhancedInterior))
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

		// 预计算 UV2 通道：UV2.x = 到合并后外轮廓/孔洞真实边界的归一化欧氏距离（外边严格=0.0, 主干中轴=1.0），
		// UV2.y = 1.0 + 末端箭头区域推进度[0..1]（0.0 表示退化网格未启用 UV2，Shader 无缝降级）
		TArray<FVector2D> BaseUV2;
		BaseUV2.SetNum(NumPolyVerts);
		if (bUsedEnhancedInterior)
		{
			TArray<TPair<FVector2d, FVector2d>> BoundarySegs;
			auto AppendRingSegs = [&BoundarySegs](const FPolygon2d& Ring)
			{
				const int32 RN = Ring.VertexCount();
				if (RN < 2) return;
				BoundarySegs.Reserve(BoundarySegs.Num() + RN);
				for (int32 i = 0; i < RN; ++i)
				{
					BoundarySegs.Emplace(Ring[i], Ring[(i + 1) % RN]);
				}
			};
			AppendRingSegs(GeneralPoly.GetOuter());
			for (const FPolygon2d& Hole : GeneralPoly.GetHoles())
			{
				AppendRingSegs(Hole);
			}

			for (int32 v = 0; v < NumPolyVerts; ++v)
			{
				const FVector2d& V2 = TriVerts2D[v];
				double MinEdgeDistSq = TNumericLimits<double>::Max();
				for (const TPair<FVector2d, FVector2d>& Edge : BoundarySegs)
				{
					MinEdgeDistSq = FMath::Min(MinEdgeDistSq, PointToSegmentDistSq2D(V2, Edge.Key, Edge.Value));
				}
				const float EdgeDistNorm = (MinEdgeDistSq < 1e20)
					? static_cast<float>(FMath::Clamp(FMath::Sqrt(MinEdgeDistSq) / FMath::Max(1.0, HalfWidth), 0.0, 1.8))
					: 1.0f;

				float ArrowProg = 0.0f;
				if (bBuildEndArrow && ArrowLenCm > 1.0)
				{
					const FVector2d RelArrow = V2 - ArrowBaseCenter2D;
					const double AlongArrow = FVector2d::DotProduct(RelArrow, ArrowTailDir2D);
					const double LatArrow = FMath::Abs(FVector2d::DotProduct(RelArrow, ArrowLeft2D));
					const double NearEndThreshold = FMath::Max(0.0, ProjectionCache.TotalArcLength2D - ArrowLenCm * 1.32);
					if (BaseProj[v].ArcLengthCm >= NearEndThreshold
						&& AlongArrow >= -HalfWidth * 0.12
						&& AlongArrow <= ArrowLenCm + 8.0
						&& LatArrow <= ArrowHalfWCm + 10.0)
					{
						ArrowProg = static_cast<float>(FMath::Clamp((AlongArrow + HalfWidth * 0.06) / (ArrowLenCm + HalfWidth * 0.06), 0.0, 1.0));
					}
				}
				BaseUV2[v] = FVector2D(EdgeDistNorm, 1.0f + ArrowProg);
			}
		}
		else
		{
			for (int32 v = 0; v < NumPolyVerts; ++v)
			{
				BaseUV2[v] = FVector2D(0.0f, 0.0f);
			}
		}

		const int32 TopBaseVertIdx = OutMeshData.Vertices.Num();
		const int32 TopBaseTriIdx = OutMeshData.Triangles.Num();
		const int32 Mult = Style.bGenerateBottomFace ? 2 : 1;

		OutMeshData.Vertices.Reserve(OutMeshData.Vertices.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.Normals.Reserve(OutMeshData.Normals.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.UVs.Reserve(OutMeshData.UVs.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.UV1.Reserve(OutMeshData.UV1.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
		OutMeshData.UV2.Reserve(OutMeshData.UV2.Num() + (NumPolyVerts + CornerSectors.Num() * 10) * Mult);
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

			double MinAnchorDistSq = TNumericLimits<double>::Max();
			for (const FVector2d& Anchor2D : CornerAnchors2D)
			{
				MinAnchorDistSq = FMath::Min(MinAnchorDistSq, FVector2d::DistSquared(V2, Anchor2D));
			}
			const float DistToAnchorCm = (MinAnchorDistSq < 1e20)
				? static_cast<float>(FMath::Min(FMath::Sqrt(MinAnchorDistSq), RVDGeometryInternal::MaxSafeHalfFloatDistCm))
				: static_cast<float>(RVDGeometryInternal::MaxSafeHalfFloatDistCm);
			const float ClampedProg = FMath::Clamp(ProgressAlpha, 0.0f, 1.0f);

			OutMeshData.Vertices.Add(FVector(V2.X, V2.Y, BP.HeightZ));
			OutMeshData.Normals.Add(FVector::UpVector);
			OutMeshData.Tangents.Add(FProcMeshTangent(BP.Tangent3D, false));
			OutMeshData.UVs.Add(UV);
			// UV1.x = 沿全线归一化进度 [0,1]（驱动起止渐隐与彗星单向巡航），UV1.y = 距最近真实拐角/起止点物理距离(cm)
			OutMeshData.UV1.Add(FVector2D(ClampedProg, DistToAnchorCm));
			// UV2.x = 到外轮廓真实边界的归一化欧氏距离（外边=0, 中轴=1），UV2.y = 1.0 + 箭头区推进度[0..1]
			OutMeshData.UV2.Add(BaseUV2[OrigIdx]);
			OutMeshData.VertexColors.Add(FRVDGeometryBuilder::EvaluateRibbonColorAtProgress(Style, ClampedProg));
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

	// UE 5.3 UProceduralMeshComponent 默认 bUseFullPrecisionUVs = false（FP16 最大 65504.0，超界编码为 +Inf）。
	// 所有写入 UV1 的物理距离统一钳位至 25000cm，确保任意千米级场景零 +Inf/NaN 且完整覆盖 5000cm 光柱的 3.8x 衰减包络。
	constexpr double MaxSafeHalfFloatDistCm = 25000.0;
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

			// 预计算每条有效边的长度与方向，识别真实拐角顶点（转角 > ~5°，避免直边上的共线细分点误出光柱）
			TArray<double> EdgeLens;
			TArray<FVector2d> EdgeDirs;
			EdgeLens.SetNumZeroed(N);
			EdgeDirs.SetNum(N);
			for (int32 i = 0; i < N; ++i)
			{
				const FVector2d Edge2D = RingVerts[(i + 1) % N] - RingVerts[i];
				EdgeLens[i] = Edge2D.Length();
				EdgeDirs[i] = (EdgeLens[i] > 1e-4) ? (Edge2D / EdgeLens[i]) : FVector2d(1.0, 0.0);
			}

			TArray<bool> bIsTrueCorner;
			bIsTrueCorner.Init(false, N);
			int32 TrueCornerCount = 0;
			for (int32 i = 0; i < N; ++i)
			{
				const int32 PrevIdx = (i + N - 1) % N;
				if (EdgeLens[PrevIdx] <= 1e-3 || EdgeLens[i] <= 1e-3)
				{
					continue;
				}
				const double DirDot = FVector2d::DotProduct(EdgeDirs[PrevIdx], EdgeDirs[i]);
				if (DirDot < 0.996) // 转角 > ~5.1° 视为真实多边形拐角
				{
					bIsTrueCorner[i] = true;
					++TrueCornerCount;
				}
			}
			if (TrueCornerCount == 0)
			{
				bIsTrueCorner.Init(true, N);
			}

			// 预计算每个顶点沿轮廓距“前一个真实拐角”与“后一个真实拐角”的精确物理距离（cm）
			TArray<double> DistFromPrevCorner;
			TArray<double> DistToNextCorner;
			DistFromPrevCorner.SetNumZeroed(N);
			DistToNextCorner.SetNumZeroed(N);
			for (int32 i = 0; i < N; ++i)
			{
				double BackDist = 0.0;
				int32 Cur = i;
				for (int32 Step = 0; Step < N && !bIsTrueCorner[Cur]; ++Step)
				{
					const int32 Prev = (Cur + N - 1) % N;
					BackDist += EdgeLens[Prev];
					Cur = Prev;
				}
				DistFromPrevCorner[i] = BackDist;

				double FwdDist = 0.0;
				Cur = i;
				for (int32 Step = 0; Step < N && !bIsTrueCorner[Cur]; ++Step)
				{
					FwdDist += EdgeLens[Cur];
					Cur = (Cur + 1) % N;
				}
				DistToNextCorner[i] = FwdDist;
			}

			double AccumPerim = 0.0;
			// 拐角保真分带宽度（严格 <= MaxSafeHalfFloatDistCm=25000cm，确保 FP16 零溢出且完整覆盖最大 5000cm 光柱的 3.8x 衰减区）
			// 常规街道边（<=2500cm）仍保持 1 个 Quad；千米级长边自动拆成最多 3 个子 Quad（起角带 + 平坦中段 + 终角带），C0 连续零拉伸零泛白
			const double CornerStripSpanCm = FMath::Clamp(
				FMath::Max(static_cast<double>(Style.CornerBeamWidthCm) * 5.0, 2500.0),
				2500.0,
				MaxSafeHalfFloatDistCm);

			OutOptionalWallMeshData->Vertices.Reserve(OutOptionalWallMeshData->Vertices.Num() + N * 12);
			OutOptionalWallMeshData->Normals.Reserve(OutOptionalWallMeshData->Normals.Num() + N * 12);
			OutOptionalWallMeshData->UVs.Reserve(OutOptionalWallMeshData->UVs.Num() + N * 12);
			OutOptionalWallMeshData->UV1.Reserve(OutOptionalWallMeshData->UV1.Num() + N * 12);
			OutOptionalWallMeshData->VertexColors.Reserve(OutOptionalWallMeshData->VertexColors.Num() + N * 12);
			OutOptionalWallMeshData->Tangents.Reserve(OutOptionalWallMeshData->Tangents.Num() + N * 12);
			OutOptionalWallMeshData->Triangles.Reserve(OutOptionalWallMeshData->Triangles.Num() + N * 18);

			for (int32 i = 0; i < N; ++i)
			{
				const int32 NextIdx = (i + 1) % N;
				const FVector2d& A2 = RingVerts[i];
				const FVector2d& B2 = RingVerts[NextIdx];
				const FVector2d Edge2D = B2 - A2;
				const double SegLen = EdgeLens[i];
				if (SegLen <= 1e-3)
				{
					continue;
				}

				const double ZA = (BoundaryCache.ZSpan > 1.0) ? BoundaryCache.Project2DPoint(A2).HeightZ : BoundaryCache.AvgZ;
				const double ZB = (BoundaryCache.ZSpan > 1.0) ? BoundaryCache.Project2DPoint(B2).HeightZ : BoundaryCache.AvgZ;

				const FVector EdgeDir3D = (FVector(B2.X, B2.Y, ZB) - FVector(A2.X, A2.Y, ZA)).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
				const FVector OutNormal = FVector(Edge2D.Y, -Edge2D.X, 0.0).GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
				const FProcMeshTangent WallTan(EdgeDir3D, false);

				// 超大周长（如 500km 围栏）防止 UV0.x 超过 FP16 范围：按偶数倍 2048 周期折返，兼容 1.5/2.5/4.5/8.5 等全部纹样倍率
				if ((AccumPerim / SafeTileCm) > 16384.0)
				{
					AccumPerim = FMath::Fmod(AccumPerim, SafeTileCm * 2048.0);
				}

				const double DPrevAtA = DistFromPrevCorner[i];
				const double DNextAtB = DistToNextCorner[NextIdx];

				TArray<double, TInlineAllocator<4>> Stations;
				Stations.Add(0.0);
				Stations.Add(SegLen);
				const double SplitLeft = CornerStripSpanCm - DPrevAtA;
				if (SplitLeft > 1.0 && SplitLeft < SegLen - 1.0)
				{
					Stations.Add(SplitLeft);
				}
				const double SplitRight = SegLen - (CornerStripSpanCm - DNextAtB);
				if (SplitRight > 1.0 && SplitRight < SegLen - 1.0)
				{
					Stations.Add(SplitRight);
				}
				Stations.Sort();

				TArray<double, TInlineAllocator<4>> CleanStations;
				for (const double S : Stations)
				{
					if (CleanStations.IsEmpty() || (S - CleanStations.Last()) > 1.0)
					{
						CleanStations.Add(S);
					}
					else
					{
						CleanStations.Last() = S;
					}
				}

				for (int32 SubIdx = 0; SubIdx + 1 < CleanStations.Num(); ++SubIdx)
				{
					const double S0 = CleanStations[SubIdx];
					const double S1 = CleanStations[SubIdx + 1];
					const double SubLen = S1 - S0;
					if (SubLen <= 1e-3)
					{
						continue;
					}

					const double Alpha0 = S0 / SegLen;
					const double Alpha1 = S1 / SegLen;
					const FVector2d SubA2 = FMath::Lerp(A2, B2, Alpha0);
					const FVector2d SubB2 = FMath::Lerp(A2, B2, Alpha1);
					const double SubZA = FMath::Lerp(ZA, ZB, Alpha0);
					const double SubZB = FMath::Lerp(ZA, ZB, Alpha1);

					const FVector BotA(SubA2.X, SubA2.Y, SubZA);
					const FVector BotB(SubB2.X, SubB2.Y, SubZB);
					const FVector TopA(SubA2.X, SubA2.Y, SubZA + WallH);
					const FVector TopB(SubB2.X, SubB2.Y, SubZB + WallH);

					// 若单个超长中段 UV0.x 跨度逼近 FP16 安全上限，仅做单子段起点安全取值
					const double SubUStartRaw = (AccumPerim + S0) / SafeTileCm;
					const double SubUOffset = (SubUStartRaw > 24576.0) ? (FMath::FloorToDouble(SubUStartRaw / 2048.0) * 2048.0) : 0.0;
					const float U0 = static_cast<float>(SubUStartRaw - SubUOffset);
					const float U1 = static_cast<float>(((AccumPerim + S1) / SafeTileCm) - SubUOffset);

					// UV1.x = 距前真实拐角物理距离(cm), UV1.y = 距后真实拐角物理距离(cm)，严格 C0 连续且 <= CornerStripSpanCm
					const float CornerLeftAtA = static_cast<float>(FMath::Min(DPrevAtA + S0, CornerStripSpanCm));
					const float CornerRightAtA = static_cast<float>(FMath::Min((SegLen - S0) + DNextAtB, CornerStripSpanCm));
					const float CornerLeftAtB = static_cast<float>(FMath::Min(DPrevAtA + S1, CornerStripSpanCm));
					const float CornerRightAtB = static_cast<float>(FMath::Min((SegLen - S1) + DNextAtB, CornerStripSpanCm));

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

					OutOptionalWallMeshData->UV1.Add(FVector2D(CornerLeftAtA, CornerRightAtA));
					OutOptionalWallMeshData->UV1.Add(FVector2D(CornerLeftAtB, CornerRightAtB));
					OutOptionalWallMeshData->UV1.Add(FVector2D(CornerLeftAtB, CornerRightAtB));
					OutOptionalWallMeshData->UV1.Add(FVector2D(CornerLeftAtA, CornerRightAtA));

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
					OutOptionalWallMeshData->TriangulatedAreaCm2 += SubLen * WallH;
				}
				AccumPerim += SegLen;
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

				// 平滑圆形/椭圆曲面墙体无尖锐拐角，UV1 写入 FP16 安全大值（<=25000cm，杜绝 >65504 溢出成 +Inf）确保绝不误触发多边形拐角光柱
				static const FVector2D NoCornerDistUV1(25000.0f, 25000.0f);
				OutOptionalWallMeshData->UV1.Add(NoCornerDistUV1);
				OutOptionalWallMeshData->UV1.Add(NoCornerDistUV1);
				OutOptionalWallMeshData->UV1.Add(NoCornerDistUV1);
				OutOptionalWallMeshData->UV1.Add(NoCornerDistUV1);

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
