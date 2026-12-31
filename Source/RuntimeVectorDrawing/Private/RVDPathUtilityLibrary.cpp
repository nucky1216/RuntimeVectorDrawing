// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDPathUtilityLibrary.h"
#include "RVDGeometryBuilder.h"

float URVDPathUtilityLibrary::ComputePathLength(const TArray<FVector>& Points, const bool bClosedLoop)
{
	return FRVDGeometryBuilder::ComputePolylineLength3D(Points, bClosedLoop);
}

TArray<FVector> URVDPathUtilityLibrary::TrimPathByPercent(
	const TArray<FVector>& Points,
	const float StartPercent,
	const float EndPercent)
{
	TArray<FVector> Out;
	FRVDGeometryBuilder::TrimPolylineByPercent(Points, StartPercent, EndPercent, Out);
	return Out;
}

TArray<FVector> URVDPathUtilityLibrary::LimitPathByDistance(
	const TArray<FVector>& Points,
	const float MaxDistanceCm)
{
	TArray<FVector> Out;
	FRVDGeometryBuilder::LimitPolylineByDistance(Points, MaxDistanceCm, Out);
	return Out;
}

TArray<FVector> URVDPathUtilityLibrary::RemoveSmallEndSegments(
	const TArray<FVector>& Points,
	const float MinSegmentLengthCm,
	const bool bBothEnds)
{
	TArray<FVector> Out;
	FRVDGeometryBuilder::RemoveSmallEndSegments(Points, MinSegmentLengthCm, bBothEnds, Out);
	return Out;
}

bool URVDPathUtilityLibrary::GetPointAlongPathByDistance(
	const TArray<FVector>& Points,
	const float DistanceCm,
	FVector& OutLocation,
	FVector& OutTangent)
{
	return FRVDGeometryBuilder::SamplePointAlongPolylineByDistance(Points, DistanceCm, OutLocation, OutTangent);
}

bool URVDPathUtilityLibrary::GetPointAlongPathByPercent(
	const TArray<FVector>& Points,
	const float Percent01,
	FVector& OutLocation,
	FVector& OutTangent)
{
	return FRVDGeometryBuilder::SamplePointAlongPolylineByPercent(Points, Percent01, OutLocation, OutTangent);
}

TArray<FVector> URVDPathUtilityLibrary::BuildArcPathPoints(
	const FVector& StartPos,
	const FVector& EndPos,
	const float PeakHeightCm,
	const int32 Segments)
{
	TArray<FVector> Out;
	FRVDGeometryBuilder::BuildArcControlPoints(StartPos, EndPos, PeakHeightCm, Segments, Out);
	return Out;
}
