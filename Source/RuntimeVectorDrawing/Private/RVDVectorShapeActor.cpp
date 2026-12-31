// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDVectorShapeActor.h"

#include "Components/SplineComponent.h"
#include "Engine/DataTable.h"
#include "RVDMaterialPresetLibrary.h"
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
	if (MemberPropName == GET_MEMBER_NAME_CHECKED(ARVDVectorShapeActor, MaterialPresetKeyword))
	{
		if (!MaterialPresetKeyword.TrimStartAndEnd().IsEmpty())
		{
			ApplyMaterialPresetByCurrentKeyword();
			return;
		}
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

void ARVDVectorShapeActor::CollectVertexBeamAnchorWorldPoints(
	const TArray<FVector>& ControlWorldPoints,
	TArray<FVector>& OutAnchors) const
{
	OutAnchors.Reset();
	if (!VertexBeamStyle.bEnableVertexBeams)
	{
		return;
	}

	if (ShapeType == ERVDPrimitiveType::CircleEllipse)
	{
		const FVector Center = GetActorLocation();
		const double Rx = FMath::Max(10.0, static_cast<double>(CircleStyle.RadiusXCm));
		const double Ry = CircleStyle.bUniformCircle ? Rx : FMath::Max(10.0, static_cast<double>(CircleStyle.RadiusYCm));
		const double YawRad = CircleStyle.bUniformCircle ? 0.0 : FMath::DegreesToRadians(static_cast<double>(CircleStyle.EllipseYawDeg));
		const FVector AxisX(FMath::Cos(YawRad), FMath::Sin(YawRad), 0.0);
		const FVector AxisY(-FMath::Sin(YawRad), FMath::Cos(YawRad), 0.0);
		const FQuat ActorQuat = GetActorQuat();
		const FVector WorldAxisX = ActorQuat.RotateVector(AxisX);
		const FVector WorldAxisY = ActorQuat.RotateVector(AxisY);

		switch (VertexBeamStyle.Placement)
		{
		case ERVDVertexBeamPlacement::CenterOnly:
			OutAnchors.Add(Center);
			break;
		case ERVDVertexBeamPlacement::EndpointsOnly:
			OutAnchors.Add(Center);
			OutAnchors.Add(Center + WorldAxisX * Rx);
			break;
		case ERVDVertexBeamPlacement::CornersOnly:
			OutAnchors.Add(Center + WorldAxisX * Rx);
			OutAnchors.Add(Center - WorldAxisX * Rx);
			OutAnchors.Add(Center + WorldAxisY * Ry);
			OutAnchors.Add(Center - WorldAxisY * Ry);
			break;
		case ERVDVertexBeamPlacement::AllVertices:
		default:
			OutAnchors.Add(Center);
			OutAnchors.Add(Center + WorldAxisX * Rx);
			OutAnchors.Add(Center - WorldAxisX * Rx);
			OutAnchors.Add(Center + WorldAxisY * Ry);
			OutAnchors.Add(Center - WorldAxisY * Ry);
			break;
		}
		return;
	}

	if (ControlWorldPoints.IsEmpty())
	{
		return;
	}

	auto ComputeCentroid = [&ControlWorldPoints]() -> FVector
	{
		FVector Sum = FVector::ZeroVector;
		for (const FVector& P : ControlWorldPoints)
		{
			Sum += P;
		}
		return Sum / static_cast<double>(ControlWorldPoints.Num());
	};

	switch (VertexBeamStyle.Placement)
	{
	case ERVDVertexBeamPlacement::CenterOnly:
		OutAnchors.Add(ComputeCentroid());
		break;

	case ERVDVertexBeamPlacement::EndpointsOnly:
		OutAnchors.Add(ControlWorldPoints[0]);
		if (ControlWorldPoints.Num() >= 2)
		{
			if (ShapeType == ERVDPrimitiveType::Polygon)
			{
				OutAnchors.Add(ComputeCentroid());
			}
			else
			{
				OutAnchors.Add(ControlWorldPoints.Last());
			}
		}
		break;

	case ERVDVertexBeamPlacement::CornersOnly:
		if (ShapeType == ERVDPrimitiveType::Polygon)
		{
			OutAnchors.Append(ControlWorldPoints);
		}
		else if (ControlWorldPoints.Num() >= 3)
		{
			for (int32 i = 1; i < ControlWorldPoints.Num() - 1; ++i)
			{
				OutAnchors.Add(ControlWorldPoints[i]);
			}
		}
		else
		{
			OutAnchors.Append(ControlWorldPoints);
		}
		break;

	case ERVDVertexBeamPlacement::AllVertices:
	default:
		OutAnchors.Append(ControlWorldPoints);
		break;
	}
}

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
	if (VertexBeamStyle.bEnableVertexBeams && bBuildResult)
	{
		LastBuildStatus += TEXT(" + 顶点光束");
	}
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

	// 圆形/椭圆形态下隐藏 Spline 线条可视化（避免无关折线干扰视口）
	CenterSpline->SetVisibility(ShapeType != ERVDPrimitiveType::CircleEllipse, false);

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

	case ERVDPrimitiveType::CircleEllipse:
		bBuilt = VectorMeshComp->BuildCircleEllipseFromWorldCenter(GetActorLocation(), CircleStyle, 0, 1, 2, 3);
		break;

	default:
		bBuilt = false;
		break;
	}

	// 可选顶点/拐点竖向全息光束（批处理至 Section 4 柱体 + Section 5 底部光环）
	if (bBuilt && VertexBeamStyle.bEnableVertexBeams)
	{
		TArray<FVector> BeamAnchors;
		CollectVertexBeamAnchorWorldPoints(WorldPoints, BeamAnchors);
		VectorMeshComp->BuildVertexBeamsFromWorldPoints(BeamAnchors, VertexBeamStyle, 4, 5);
	}

	RefreshDiagnosticsFromMeshComponent(bBuilt);
	return bBuilt;
}

bool ARVDVectorShapeActor::ApplyMaterialPresetByCurrentKeyword()
{
	UDataTable* Table = MaterialPresetTable.IsNull() ? nullptr : MaterialPresetTable.LoadSynchronous();
	return URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(this, MaterialPresetKeyword, Table, true);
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
		RibbonStyle.CustomMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = true;
		VertexBeamStyle.Placement = ERVDVertexBeamPlacement::AllVertices;
		VertexBeamStyle.BeamHeightCm = 320.0f;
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
		RibbonStyle.CustomMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = false;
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
		RibbonStyle.CustomMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = false;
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
		RibbonStyle.CustomMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = false;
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
		PolygonStyle.FillStyle = ERVDZoneFillStyle::TechGrid;
		PolygonStyle.bDrawOutline = true;
		PolygonStyle.WallHeightCm = 0.0f;
		PolygonStyle.bGenerateTopCap = false;
		PolygonStyle.FillMaterial.Reset();
		PolygonStyle.WallMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = false;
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
		PolygonStyle.FillStyle = ERVDZoneFillStyle::TechGrid;
		PolygonStyle.bDrawOutline = true;
		PolygonStyle.WallHeightCm = 260.0f;
		PolygonStyle.bGenerateTopCap = true;
		PolygonStyle.WallStyle = ERVDPolygonWallStyle::HologramScan;
		PolygonStyle.WallGradientPower = 1.55f;
		PolygonStyle.WallScanSpeed = 0.55f;
		PolygonStyle.FillMaterial.Reset();
		PolygonStyle.WallMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = true;
		VertexBeamStyle.Placement = ERVDVertexBeamPlacement::AllVertices;
		VertexBeamStyle.BeamHeightCm = 420.0f;
		LocalPts = {
			FVector(0.0, 0.0, 0.0),
			FVector(900.0, 0.0, 0.0),
			FVector(900.0, 620.0, 0.0),
			FVector(460.0, 620.0, 0.0),
			FVector(460.0, 980.0, 0.0),
			FVector(0.0, 980.0, 0.0)
		};
		break;

	case ERVDEditorShapePreset::CircleRadarZone:
		ShapeType = ERVDPrimitiveType::CircleEllipse;
		CircleStyle.bUniformCircle = true;
		CircleStyle.RadiusXCm = 460.0f;
		CircleStyle.InnerHoleRadiusRatio = 0.0f;
		CircleStyle.CircleSegments = 56;
		CircleStyle.bGenerateGroundFill = true;
		CircleStyle.FillStyle = ERVDZoneFillStyle::RadarSweep;
		CircleStyle.WallHeightCm = 240.0f;
		CircleStyle.bGenerateTopCap = false;
		CircleStyle.WallStyle = ERVDPolygonWallStyle::HexEnergyShield;
		CircleStyle.bDrawOutline = true;
		CircleStyle.FillMaterial.Reset();
		CircleStyle.WallMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = true;
		VertexBeamStyle.Placement = ERVDVertexBeamPlacement::CenterOnly;
		VertexBeamStyle.BeamHeightCm = 460.0f;
		return RebuildShape();

	case ERVDEditorShapePreset::EllipseEnergyFence:
		ShapeType = ERVDPrimitiveType::CircleEllipse;
		CircleStyle.bUniformCircle = false;
		CircleStyle.RadiusXCm = 620.0f;
		CircleStyle.RadiusYCm = 340.0f;
		CircleStyle.EllipseYawDeg = 20.0f;
		CircleStyle.InnerHoleRadiusRatio = 0.0f;
		CircleStyle.CircleSegments = 64;
		CircleStyle.bGenerateGroundFill = true;
		CircleStyle.FillStyle = ERVDZoneFillStyle::TechGrid;
		CircleStyle.WallHeightCm = 280.0f;
		CircleStyle.bGenerateTopCap = true;
		CircleStyle.WallStyle = ERVDPolygonWallStyle::EnergyCurtain;
		CircleStyle.WallColor = FLinearColor(0.14f, 0.86f, 0.72f, 0.84f);
		CircleStyle.bDrawOutline = true;
		CircleStyle.FillMaterial.Reset();
		CircleStyle.WallMaterial.Reset();
		VertexBeamStyle.bEnableVertexBeams = true;
		VertexBeamStyle.Placement = ERVDVertexBeamPlacement::CornersOnly;
		VertexBeamStyle.BeamHeightCm = 440.0f;
		return RebuildShape();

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
	bUseSplineSampling = bSmoothSpline && (InShapeType == ERVDPrimitiveType::Ribbon || InShapeType == ERVDPrimitiveType::Pipe);

	CenterSpline->ClearSplinePoints(false);
	for (int32 i = 0; i < WorldPoints.Num(); ++i)
	{
		CenterSpline->AddSplinePoint(WorldPoints[i], ESplineCoordinateSpace::World, false);
		CenterSpline->SetSplinePointType(i, bSmoothSpline ? ESplinePointType::Curve : ESplinePointType::Linear, false);
	}
	CenterSpline->SetClosedLoop(InShapeType == ERVDPrimitiveType::Polygon, true);
	return RebuildShape();
}

bool ARVDVectorShapeActor::SetCircleCenterAndRebuild(const FVector& WorldCenter, const FRVDCircleStyle& InCircleStyle)
{
	SetActorLocation(WorldCenter);
	ShapeType = ERVDPrimitiveType::CircleEllipse;
	CircleStyle = InCircleStyle;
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
