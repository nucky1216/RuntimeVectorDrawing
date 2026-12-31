// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDVectorShapeActor.h"

#include "Components/SplineComponent.h"
#include "RVDPrimitivesComponent.h"

const FName ARVDVectorShapeActor::EditorPreviewActorTag(TEXT("RVD_EditorPreview"));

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
#if WITH_EDITOR
	BindEditorMeshPropertyDelegate();
#endif
	if (bAutoRebuildInConstruction)
	{
		RebuildShape();
	}
}

void ARVDVectorShapeActor::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();
#if WITH_EDITOR
	BindEditorMeshPropertyDelegate();
#endif
}

void ARVDVectorShapeActor::BeginPlay()
{
	Super::BeginPlay();
	if (IsValid(VectorMeshComp) && VectorMeshComp->GetActiveSectionCount() == 0)
	{
		RebuildShape();
	}
}

void ARVDVectorShapeActor::BeginDestroy()
{
#if WITH_EDITOR
	UnbindEditorMeshPropertyDelegate();
#endif
	Super::BeginDestroy();
}

#if WITH_EDITOR
void ARVDVectorShapeActor::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	if (HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}

	const FName MemberPropName = PropertyChangedEvent.GetMemberPropertyName();
	if (MemberPropName == GET_MEMBER_NAME_CHECKED(ARVDVectorShapeActor, QuickPreset))
	{
		ApplyEditorPreset(QuickPreset);
		return;
	}

	if (bAutoRebuildInConstruction)
	{
		RebuildShape();
	}
}

void ARVDVectorShapeActor::PostEditMove(const bool bFinished)
{
	Super::PostEditMove(bFinished);
	if (bAutoRebuildInConstruction && !HasAnyFlags(RF_ClassDefaultObject))
	{
		RebuildShape();
	}
}

void ARVDVectorShapeActor::BindEditorMeshPropertyDelegate()
{
	if (!IsValid(VectorMeshComp) || HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}
	if (!EditorMeshPropertyChangedHandle.IsValid())
	{
		EditorMeshPropertyChangedHandle = VectorMeshComp->OnEditorVisualPropertyChanged.AddUObject(
			this,
			&ARVDVectorShapeActor::HandleEditorMeshPropertyChanged);
	}
}

void ARVDVectorShapeActor::UnbindEditorMeshPropertyDelegate()
{
	if (IsValid(VectorMeshComp) && EditorMeshPropertyChangedHandle.IsValid())
	{
		VectorMeshComp->OnEditorVisualPropertyChanged.Remove(EditorMeshPropertyChangedHandle);
	}
	EditorMeshPropertyChangedHandle.Reset();
}

void ARVDVectorShapeActor::HandleEditorMeshPropertyChanged()
{
	if (bAutoRebuildInConstruction && !HasAnyFlags(RF_ClassDefaultObject))
	{
		RebuildShape();
	}
}
#endif

void ARVDVectorShapeActor::RefreshDiagnosticsFromMeshComponent(const bool bBuildResult)
{
	if (!IsValid(VectorMeshComp))
	{
		LastTriangleCount = 0;
		LastVertexCount = 0;
		LastActiveSectionCount = 0;
		LastLengthOrPerimeterMeters = 0.0f;
		LastAreaSquareMeters = 0.0f;
		LastBuildStatus = TEXT("未初始化网格组件");
		return;
	}

	LastTriangleCount = VectorMeshComp->GetTotalTriangleCount();
	LastVertexCount = VectorMeshComp->GetTotalVertexCount();
	LastActiveSectionCount = VectorMeshComp->GetActiveSectionCount();
	LastLengthOrPerimeterMeters = VectorMeshComp->GetLastBuiltLengthOrPerimeterCm() * 0.01f;
	LastAreaSquareMeters = VectorMeshComp->GetLastBuiltAreaSquareMeters();
	LastBuildStatus = VectorMeshComp->GetLastBuildSummary();
	if (LastBuildStatus.IsEmpty())
	{
		LastBuildStatus = bBuildResult ? TEXT("成功") : TEXT("失败");
	}
}

bool ARVDVectorShapeActor::RebuildShape()
{
	if (!IsValid(CenterSpline) || !IsValid(VectorMeshComp))
	{
		RefreshDiagnosticsFromMeshComponent(false);
		return false;
	}

	VectorMeshComp->ClearAllSections();

	TArray<FVector> WorldPoints;
	GetWorldControlPoints(WorldPoints);

	bool bBuilt = false;
	switch (ShapeType)
	{
	case ERVDPrimitiveType::Ribbon:
		if (bUseSplineSampling)
		{
			bBuilt = VectorMeshComp->BuildRibbonFromSpline(CenterSpline, RibbonStyle, 0);
		}
		else
		{
			bBuilt = VectorMeshComp->BuildRibbonFromWorldPoints(WorldPoints, RibbonStyle, 0);
		}
		break;

	case ERVDPrimitiveType::Pipe:
		if (bUseSplineSampling)
		{
			bBuilt = VectorMeshComp->BuildPipeFromSpline(CenterSpline, PipeStyle, 0);
		}
		else
		{
			bBuilt = VectorMeshComp->BuildPipeFromWorldPoints(WorldPoints, PipeStyle, 0);
		}
		break;

	case ERVDPrimitiveType::Polygon:
		bBuilt = VectorMeshComp->BuildPolygonFromWorldPoints(WorldPoints, PolygonStyle, 0, 1, 2, 3);
		break;

	default:
		bBuilt = false;
		break;
	}

	RefreshDiagnosticsFromMeshComponent(bBuilt);
	return bBuilt;
}

bool ARVDVectorShapeActor::ApplyEditorPreset(const ERVDEditorShapePreset Preset)
{
	if (!IsValid(CenterSpline) || !IsValid(VectorMeshComp))
	{
		return false;
	}

	QuickPreset = Preset;
	TArray<FVector> LocalPts;
	bool bSmoothCurve = false;
	bool bClosedLoop = false;

	switch (Preset)
	{
	case ERVDEditorShapePreset::RightAngle90:
		ShapeType = ERVDPrimitiveType::Ribbon;
		bUseSplineSampling = false;
		RibbonStyle.WidthCm = 240.0f;
		RibbonStyle.JoinType = ERVDRibbonJoinType::Round;
		RibbonStyle.EndType = ERVDRibbonEndType::Butt;
		RibbonStyle.bEnableEndArrowHead = true;
		RibbonStyle.CornerFilletRadiusCm = 0.0f;
		RibbonStyle.PatternMode = ERVDRibbonPatternMode::FlowChevron;
		LocalPts = { FVector(0.0, 0.0, 0.0), FVector(750.0, 0.0, 0.0), FVector(750.0, 750.0, 0.0) };
		break;

	case ERVDEditorShapePreset::Hairpin30:
		ShapeType = ERVDPrimitiveType::Ribbon;
		bUseSplineSampling = false;
		RibbonStyle.WidthCm = 360.0f;
		RibbonStyle.JoinType = ERVDRibbonJoinType::Round;
		RibbonStyle.EndType = ERVDRibbonEndType::Butt;
		RibbonStyle.bEnableEndArrowHead = true;
		RibbonStyle.CornerFilletRadiusCm = 0.0f;
		RibbonStyle.PatternMode = ERVDRibbonPatternMode::FlowChevron;
		LocalPts = { FVector(0.0, 0.0, 0.0), FVector(850.0, 0.0, 0.0), FVector(160.0, 400.0, 0.0) };
		break;

	case ERVDEditorShapePreset::SCurveSmooth:
		ShapeType = ERVDPrimitiveType::Ribbon;
		bUseSplineSampling = true;
		bSmoothCurve = true;
		RibbonStyle.WidthCm = 220.0f;
		RibbonStyle.JoinType = ERVDRibbonJoinType::Round;
		RibbonStyle.EndType = ERVDRibbonEndType::Butt;
		RibbonStyle.bEnableEndArrowHead = true;
		RibbonStyle.PatternMode = ERVDRibbonPatternMode::FlowChevron;
		LocalPts = {
			FVector(0.0, 0.0, 0.0),
			FVector(450.0, 0.0, 0.0),
			FVector(900.0, 520.0, 0.0),
			FVector(1350.0, 520.0, 0.0),
			FVector(1800.0, 0.0, 0.0)
		};
		break;

	case ERVDEditorShapePreset::ClosedLoopTrack:
		ShapeType = ERVDPrimitiveType::Ribbon;
		bUseSplineSampling = true;
		bSmoothCurve = true;
		bClosedLoop = true;
		RibbonStyle.WidthCm = 200.0f;
		RibbonStyle.JoinType = ERVDRibbonJoinType::Round;
		RibbonStyle.EndType = ERVDRibbonEndType::ClosedLoop;
		RibbonStyle.bEnableEndArrowHead = false;
		RibbonStyle.PatternMode = ERVDRibbonPatternMode::Dashed;
		LocalPts = {
			FVector(0.0, 0.0, 0.0),
			FVector(900.0, 0.0, 0.0),
			FVector(1100.0, 450.0, 0.0),
			FVector(900.0, 900.0, 0.0),
			FVector(0.0, 900.0, 0.0),
			FVector(-200.0, 450.0, 0.0)
		};
		break;

	case ERVDEditorShapePreset::SelfIntersectingFigure8:
		ShapeType = ERVDPrimitiveType::Polygon;
		bUseSplineSampling = false;
		bClosedLoop = true;
		PolygonStyle.bGenerateGroundFill = true;
		PolygonStyle.bDrawOutline = true;
		PolygonStyle.WallHeightCm = 0.0f;
		PolygonStyle.bGenerateTopCap = false;
		LocalPts = {
			FVector(0.0, 0.0, 0.0),
			FVector(760.0, 0.0, 0.0),
			FVector(0.0, 760.0, 0.0),
			FVector(760.0, 760.0, 0.0)
		};
		break;

	case ERVDEditorShapePreset::HologramWallWithCap:
		ShapeType = ERVDPrimitiveType::Polygon;
		bUseSplineSampling = false;
		bClosedLoop = true;
		PolygonStyle.bGenerateGroundFill = true;
		PolygonStyle.bDrawOutline = true;
		PolygonStyle.WallHeightCm = 260.0f;
		PolygonStyle.bGenerateTopCap = true;
		PolygonStyle.WallGradientPower = 1.55f;
		PolygonStyle.WallScanSpeed = 0.55f;
		LocalPts = {
			FVector(0.0, 0.0, 0.0),
			FVector(900.0, 0.0, 0.0),
			FVector(900.0, 620.0, 0.0),
			FVector(460.0, 620.0, 0.0),
			FVector(460.0, 980.0, 0.0),
			FVector(0.0, 980.0, 0.0)
		};
		break;

	default:
		return false;
	}

	CenterSpline->ClearSplinePoints(false);
	for (int32 i = 0; i < LocalPts.Num(); ++i)
	{
		CenterSpline->AddSplinePoint(LocalPts[i], ESplineCoordinateSpace::Local, false);
		CenterSpline->SetSplinePointType(i, bSmoothCurve ? ESplinePointType::Curve : ESplinePointType::Linear, false);
	}
	CenterSpline->SetClosedLoop(bClosedLoop, true);
	return RebuildShape();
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
