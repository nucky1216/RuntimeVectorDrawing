// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDVectorShapeActor.h"

#include "Components/SplineComponent.h"
#include "RVDPrimitivesComponent.h"

ARVDVectorShapeActor::ARVDVectorShapeActor()
{
	PrimaryActorTick.bCanEverTick = false;
	PrimaryActorTick.bStartWithTickEnabled = false;

	CenterSpline = CreateDefaultSubobject<USplineComponent>(TEXT("CenterSpline"));
	SetRootComponent(CenterSpline);
	CenterSpline->SetMobility(EComponentMobility::Movable);

	// 默认预置 90° L 形折线，拖入场景即可立即观察宽条带/管道拐角零折叠重构效果
	CenterSpline->ClearSplinePoints(false);
	CenterSpline->AddSplinePoint(FVector(0.0, 0.0, 0.0), ESplineCoordinateSpace::Local, false);
	CenterSpline->AddSplinePoint(FVector(700.0, 0.0, 0.0), ESplineCoordinateSpace::Local, false);
	CenterSpline->AddSplinePoint(FVector(700.0, 700.0, 0.0), ESplineCoordinateSpace::Local, false);
	CenterSpline->SetSplinePointType(0, ESplinePointType::Linear, false);
	CenterSpline->SetSplinePointType(1, ESplinePointType::Linear, false);
	CenterSpline->SetSplinePointType(2, ESplinePointType::Linear, true);

	VectorMeshComp = CreateDefaultSubobject<URVDVectorMeshComponent>(TEXT("VectorMeshComp"));
	VectorMeshComp->SetupAttachment(CenterSpline);
}

void ARVDVectorShapeActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	if (bAutoRebuildInConstruction)
	{
		RebuildShape();
	}
}

void ARVDVectorShapeActor::BeginPlay()
{
	Super::BeginPlay();
	if (IsValid(VectorMeshComp) && VectorMeshComp->GetActiveSectionCount() == 0)
	{
		RebuildShape();
	}
}

bool ARVDVectorShapeActor::RebuildShape()
{
	if (!IsValid(CenterSpline) || !IsValid(VectorMeshComp))
	{
		return false;
	}

	VectorMeshComp->ClearAllSections();

	TArray<FVector> WorldPoints;
	GetWorldControlPoints(WorldPoints);

	switch (ShapeType)
	{
	case ERVDPrimitiveType::Ribbon:
		if (bUseSplineSampling)
		{
			return VectorMeshComp->BuildRibbonFromSpline(CenterSpline, RibbonStyle, 0);
		}
		return VectorMeshComp->BuildRibbonFromWorldPoints(WorldPoints, RibbonStyle, 0);

	case ERVDPrimitiveType::Pipe:
		if (bUseSplineSampling)
		{
			return VectorMeshComp->BuildPipeFromSpline(CenterSpline, PipeStyle, 0);
		}
		return VectorMeshComp->BuildPipeFromWorldPoints(WorldPoints, PipeStyle, 0);

	case ERVDPrimitiveType::Polygon:
		return VectorMeshComp->BuildPolygonFromWorldPoints(WorldPoints, PolygonStyle, 0, 1, 2, 3);

	default:
		return false;
	}
}

bool ARVDVectorShapeActor::SetWorldPointsAndRebuild(
	const TArray<FVector>& WorldPoints,
	const ERVDPrimitiveType InShapeType,
	const bool bSmoothSpline)
{
	if (!IsValid(CenterSpline) || !IsValid(VectorMeshComp))
	{
		return false;
	}

	ShapeType = InShapeType;
	bUseSplineSampling = bSmoothSpline && (InShapeType != ERVDPrimitiveType::Polygon);

	CenterSpline->ClearSplinePoints(false);
	for (int32 i = 0; i < WorldPoints.Num(); ++i)
	{
		CenterSpline->AddSplinePoint(WorldPoints[i], ESplineCoordinateSpace::World, false);
		CenterSpline->SetSplinePointType(i, bSmoothSpline ? ESplinePointType::Curve : ESplinePointType::Linear, false);
	}
	CenterSpline->SetClosedLoop(InShapeType == ERVDPrimitiveType::Polygon, true);
	return RebuildShape();
}

void ARVDVectorShapeActor::GetWorldControlPoints(TArray<FVector>& OutWorldPoints) const
{
	OutWorldPoints.Reset();
	if (!IsValid(CenterSpline))
	{
		return;
	}
	const int32 NumPts = CenterSpline->GetNumberOfSplinePoints();
	OutWorldPoints.Reserve(NumPts);
	for (int32 i = 0; i < NumPts; ++i)
	{
		OutWorldPoints.Add(CenterSpline->GetLocationAtSplinePoint(i, ESplineCoordinateSpace::World));
	}
}
