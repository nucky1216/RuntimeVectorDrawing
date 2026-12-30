// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDPrimitivesComponent.h"

#include "Components/SplineComponent.h"
#include "Engine/Engine.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RVDGeometryBuilder.h"

namespace RVDPrimCompInternal
{
	static const FName Param_Color(TEXT("Color"));
	static const FName Param_EmissiveColor(TEXT("EmissiveColor"));
	static const FName Param_BaseColor(TEXT("BaseColor"));
	static const FName Param_EmissiveStrength(TEXT("EmissiveStrength"));
	static const FName Param_Opacity(TEXT("Opacity"));
	static const FName Param_AnimSpeed(TEXT("AnimSpeed"));
	static const FName Param_GridDensity(TEXT("GridDensity"));
	static const FName Param_WaveSpeed(TEXT("WaveSpeed"));
	static const FName Param_PatternMode(TEXT("PatternMode"));
	static const FName Param_DashRatio(TEXT("DashRatio"));
	static const FName Param_GradientPower(TEXT("GradientPower"));
	static const FName Param_ScanSpeed(TEXT("ScanSpeed"));

	static const TCHAR* GetBuiltInMaterialPath(const ERVDBuiltInMaterialSlot Slot)
	{
		switch (Slot)
		{
		case ERVDBuiltInMaterialSlot::RibbonFlow:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow");
		case ERVDBuiltInMaterialSlot::RibbonFlowThroughWall:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_ThroughWall.M_RVD_RibbonFlow_ThroughWall");
		case ERVDBuiltInMaterialSlot::PipeEnergy:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy.M_RVD_PipeEnergy");
		case ERVDBuiltInMaterialSlot::PolygonZone:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone.M_RVD_PolygonZone");
		case ERVDBuiltInMaterialSlot::PolygonWall:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall.M_RVD_PolygonWall");
		case ERVDBuiltInMaterialSlot::POIPulseRing:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_POIPulseRing.M_RVD_POIPulseRing");
		default:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow");
		}
	}
}

URVDVectorMeshComponent::URVDVectorMeshComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

UMaterialInterface* URVDVectorMeshComponent::LoadBuiltInMaterial(const ERVDBuiltInMaterialSlot Slot)
{
	if (UMaterialInterface* PluginMat = LoadObject<UMaterialInterface>(nullptr, RVDPrimCompInternal::GetBuiltInMaterialPath(Slot)))
	{
		return PluginMat;
	}
	if (GEngine && IsValid(GEngine->EmissiveMeshMaterial))
	{
		return GEngine->EmissiveMeshMaterial;
	}
	if (UMaterialInterface* EngineEmissive = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/EmissiveMeshMaterial.EmissiveMeshMaterial")))
	{
		return EngineEmissive;
	}
	return LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
}

void URVDVectorMeshComponent::OnRegister()
{
	Super::OnRegister();
	EnsureMeshComponent();
}

void URVDVectorMeshComponent::OnComponentDestroyed(const bool bDestroyingHierarchy)
{
	ClearAllSections();
	if (IsValid(ProcMeshComp))
	{
		ProcMeshComp->DestroyComponent();
		ProcMeshComp = nullptr;
	}
	SectionMIDCache.Reset();
	SectionMIDParentMap.Reset();
	Super::OnComponentDestroyed(bDestroyingHierarchy);
}

void URVDVectorMeshComponent::SetRuntimeMaterialOverride(UMaterialInterface* NewMaterial)
{
	if (RuntimeMaterialOverride == NewMaterial)
	{
		return;
	}
	RuntimeMaterialOverride = NewMaterial;
	SectionMIDCache.Reset();
	SectionMIDParentMap.Reset();
}

UProceduralMeshComponent* URVDVectorMeshComponent::EnsureMeshComponent()
{
	if (IsValid(ProcMeshComp))
	{
		if (ProcMeshComp->GetAttachParent() != this)
		{
			ProcMeshComp->AttachToComponent(this, FAttachmentTransformRules::KeepRelativeTransform);
		}
		if (!ProcMeshComp->IsRegistered() && IsRegistered())
		{
			ProcMeshComp->RegisterComponent();
		}
		return ProcMeshComp;
	}

	AActor* Owner = GetOwner();
	if (!IsValid(Owner))
	{
		return nullptr;
	}

	UProceduralMeshComponent* NewProc = NewObject<UProceduralMeshComponent>(Owner, NAME_None, RF_Transient);
	if (!NewProc)
	{
		return nullptr;
	}

	NewProc->SetMobility(EComponentMobility::Movable);
	NewProc->SetupAttachment(this);
	NewProc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	NewProc->SetGenerateOverlapEvents(false);
	NewProc->SetCastShadow(false);
	NewProc->bUseComplexAsSimpleCollision = false;
	NewProc->bReceivesDecals = false;
	// 禁止动态自发光矢量条带参与 Lumen GI/DistanceField/硬件光追追踪，根除光追间接光与反射噪点闪烁
	NewProc->bAffectDynamicIndirectLighting = false;
	NewProc->bAffectDistanceFieldLighting = false;
	NewProc->bVisibleInRayTracing = false;
	NewProc->bVisibleInRealTimeSkyCaptures = false;
	NewProc->SetTranslucentSortPriority(10);
	NewProc->SetBoundsScale(4.0f);

	if (IsRegistered())
	{
		NewProc->RegisterComponent();
	}

	ProcMeshComp = NewProc;
	return ProcMeshComp;
}

UMaterialInterface* URVDVectorMeshComponent::ResolveMaterialForSlot(
	const TSoftObjectPtr<UMaterialInterface>& StyleMat,
	const ERVDBuiltInMaterialSlot FallbackSlot)
{
	if (!StyleMat.IsNull())
	{
		if (UMaterialInterface* Loaded = StyleMat.Get())
		{
			return Loaded;
		}
		if (UMaterialInterface* SyncLoaded = StyleMat.LoadSynchronous())
		{
			return SyncLoaded;
		}
	}
	if (IsValid(RuntimeMaterialOverride))
	{
		return RuntimeMaterialOverride;
	}
	if (!DefaultMaterialOverride.IsNull())
	{
		if (UMaterialInterface* Loaded = DefaultMaterialOverride.Get())
		{
			return Loaded;
		}
		if (UMaterialInterface* SyncLoaded = DefaultMaterialOverride.LoadSynchronous())
		{
			return SyncLoaded;
		}
	}
	return LoadBuiltInMaterial(FallbackSlot);
}

void URVDVectorMeshComponent::ApplySectionMID(
	const int32 SectionIndex,
	UMaterialInterface* BaseMaterial,
	const FLinearColor& PrimaryColor,
	const float EmissiveStrength,
	const float Opacity,
	const float AnimSpeed,
	const float GridOrGradientScalar,
	const float PatternMode,
	const float DashRatio)
{
	UProceduralMeshComponent* MeshComp = EnsureMeshComponent();
	if (!IsValid(MeshComp) || !IsValid(BaseMaterial))
	{
		return;
	}

	UMaterialInstanceDynamic* MID = nullptr;
	const TWeakObjectPtr<UMaterialInterface>* ExistingParent = SectionMIDParentMap.Find(SectionIndex);
	if (ExistingParent && ExistingParent->Get() == BaseMaterial)
	{
		if (TObjectPtr<UMaterialInstanceDynamic>* Cached = SectionMIDCache.Find(SectionIndex))
		{
			if (IsValid(*Cached))
			{
				MID = *Cached;
			}
		}
	}

	if (!IsValid(MID))
	{
		MID = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		if (IsValid(MID))
		{
			SectionMIDCache.Add(SectionIndex, MID);
			SectionMIDParentMap.Add(SectionIndex, BaseMaterial);
		}
	}

	if (IsValid(MID))
	{
		const FLinearColor DrivenColor(PrimaryColor.R, PrimaryColor.G, PrimaryColor.B, Opacity);
		const FLinearColor EmissiveColor(
			PrimaryColor.R * EmissiveStrength,
			PrimaryColor.G * EmissiveStrength,
			PrimaryColor.B * EmissiveStrength,
			Opacity);

		MID->SetVectorParameterValue(RVDPrimCompInternal::Param_Color, DrivenColor);
		MID->SetVectorParameterValue(RVDPrimCompInternal::Param_EmissiveColor, EmissiveColor);
		MID->SetVectorParameterValue(RVDPrimCompInternal::Param_BaseColor, PrimaryColor);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_EmissiveStrength, EmissiveStrength);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_Opacity, Opacity);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_AnimSpeed, AnimSpeed);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_GridDensity, GridOrGradientScalar);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_GradientPower, GridOrGradientScalar);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_WaveSpeed, AnimSpeed);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_ScanSpeed, AnimSpeed);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_PatternMode, PatternMode);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_DashRatio, FMath::Clamp(DashRatio, 0.15f, 0.88f));
		MeshComp->SetMaterial(SectionIndex, MID);
	}
	else
	{
		MeshComp->SetMaterial(SectionIndex, BaseMaterial);
	}
}

void URVDVectorMeshComponent::TransformWorldPointsToLocal(TConstArrayView<FVector> WorldPoints, TArray<FVector>& OutLocalPoints) const
{
	OutLocalPoints.Reset(WorldPoints.Num());
	const FTransform InvTM = GetComponentTransform().Inverse();
	for (const FVector& WP : WorldPoints)
	{
		OutLocalPoints.Add(InvTM.TransformPosition(WP));
	}
}

bool URVDVectorMeshComponent::CommitMeshDataToSection(
	const FRVDMeshData& MeshData,
	const int32 SectionIndex,
	UMaterialInterface* BaseMaterial,
	const FLinearColor& PrimaryColor,
	const float EmissiveStrength,
	const float Opacity,
	const float AnimSpeed,
	const float ExtraScalarParam,
	const float PatternMode,
	const float DashRatio)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_VectorMeshCommitSection);

	if (SectionIndex < 0)
	{
		return false;
	}
	UProceduralMeshComponent* MeshComp = EnsureMeshComponent();
	if (!IsValid(MeshComp))
	{
		return false;
	}

	if (!MeshData.IsValidMesh())
	{
		ClearSection(SectionIndex);
		return false;
	}

	MeshComp->CreateMeshSection_LinearColor(
		SectionIndex,
		MeshData.Vertices,
		MeshData.Triangles,
		MeshData.Normals,
		MeshData.UVs,
		MeshData.VertexColors,
		MeshData.Tangents,
		false);

	ApplySectionMID(SectionIndex, BaseMaterial, PrimaryColor, EmissiveStrength, Opacity, AnimSpeed, ExtraScalarParam, PatternMode, DashRatio);
	SectionTriangleCounts.Add(SectionIndex, MeshData.GetTriangleCount());
	return true;
}

bool URVDVectorMeshComponent::BuildRibbonFromSpline(
	const USplineComponent* SplineComponent,
	const FRVDRibbonStyle& Style,
	const int32 SectionIndex)
{
	if (!IsValid(SplineComponent))
	{
		ClearSection(SectionIndex);
		return false;
	}

	TArray<FVector> WorldPoints;
	FRVDGeometryBuilder::SampleSplinePoints(SplineComponent, Style.SplineSampleStepCm, WorldPoints, ESplineCoordinateSpace::World);

	FRVDRibbonStyle EffectiveStyle = Style;
	if (SplineComponent->IsClosedLoop())
	{
		EffectiveStyle.EndType = ERVDRibbonEndType::ClosedLoop;
		EffectiveStyle.bEnableEndArrowHead = false;
	}
	return BuildRibbonFromWorldPoints(WorldPoints, EffectiveStyle, SectionIndex);
}

bool URVDVectorMeshComponent::BuildRibbonFromWorldPoints(
	const TArray<FVector>& WorldPoints,
	const FRVDRibbonStyle& Style,
	const int32 SectionIndex)
{
	if (WorldPoints.Num() < 2)
	{
		ClearSection(SectionIndex);
		return false;
	}

	TArray<FVector> LocalPoints;
	TransformWorldPointsToLocal(WorldPoints, LocalPoints);
	return BuildRibbonFromLocalPoints(LocalPoints, Style, SectionIndex);
}

bool URVDVectorMeshComponent::BuildRibbonFromLocalPoints(
	const TArray<FVector>& LocalPoints,
	const FRVDRibbonStyle& Style,
	const int32 SectionIndex)
{
	FRVDMeshData MeshData;
	if (!FRVDGeometryBuilder::BuildRibbonMesh(LocalPoints, Style, MeshData))
	{
		ClearSection(SectionIndex);
		return false;
	}

	LastLengthOrPerimeterCm = static_cast<float>(MeshData.PerimeterOrLengthCm);
	LastAreaSquareMeters = static_cast<float>(MeshData.TriangulatedAreaCm2 * 0.0001);

	const ERVDBuiltInMaterialSlot MatSlot = Style.bThroughWall
		? ERVDBuiltInMaterialSlot::RibbonFlowThroughWall
		: ERVDBuiltInMaterialSlot::RibbonFlow;
	UMaterialInterface* BaseMat = ResolveMaterialForSlot(Style.CustomMaterial, MatSlot);

	return CommitMeshDataToSection(
		MeshData,
		SectionIndex,
		BaseMat,
		Style.StartColor,
		Style.EmissiveStrength,
		Style.Opacity,
		Style.AnimSpeed,
		1.0f,
		static_cast<float>(static_cast<uint8>(Style.PatternMode)),
		Style.DashRatio);
}

bool URVDVectorMeshComponent::BuildArcRibbon(
	const FVector& StartWorldPos,
	const FVector& EndWorldPos,
	const float PeakHeightCm,
	const int32 ArcSegments,
	const FRVDRibbonStyle& Style,
	const int32 SectionIndex)
{
	if (StartWorldPos.Equals(EndWorldPos, 20.0))
	{
		ClearSection(SectionIndex);
		return false;
	}

	TArray<FVector> ArcPoints;
	FRVDGeometryBuilder::BuildArcControlPoints(StartWorldPos, EndWorldPos, PeakHeightCm, ArcSegments, ArcPoints);
	return BuildRibbonFromWorldPoints(ArcPoints, Style, SectionIndex);
}

bool URVDVectorMeshComponent::BuildPipeFromSpline(
	const USplineComponent* SplineComponent,
	const FRVDPipeStyle& Style,
	const int32 SectionIndex)
{
	if (!IsValid(SplineComponent))
	{
		ClearSection(SectionIndex);
		return false;
	}

	TArray<FVector> WorldPoints;
	FRVDGeometryBuilder::SampleSplinePoints(SplineComponent, Style.SplineSampleStepCm, WorldPoints, ESplineCoordinateSpace::World);

	FRVDPipeStyle EffectiveStyle = Style;
	if (SplineComponent->IsClosedLoop())
	{
		EffectiveStyle.bClosedLoop = true;
	}
	return BuildPipeFromWorldPoints(WorldPoints, EffectiveStyle, SectionIndex);
}

bool URVDVectorMeshComponent::BuildPipeFromWorldPoints(
	const TArray<FVector>& WorldPoints,
	const FRVDPipeStyle& Style,
	const int32 SectionIndex)
{
	if (WorldPoints.Num() < 2)
	{
		ClearSection(SectionIndex);
		return false;
	}

	TArray<FVector> LocalPoints;
	TransformWorldPointsToLocal(WorldPoints, LocalPoints);
	return BuildPipeFromLocalPoints(LocalPoints, Style, SectionIndex);
}

bool URVDVectorMeshComponent::BuildPipeFromLocalPoints(
	const TArray<FVector>& LocalPoints,
	const FRVDPipeStyle& Style,
	const int32 SectionIndex)
{
	FRVDMeshData MeshData;
	if (!FRVDGeometryBuilder::BuildPipeMesh(LocalPoints, Style, MeshData))
	{
		ClearSection(SectionIndex);
		return false;
	}

	LastLengthOrPerimeterCm = static_cast<float>(MeshData.PerimeterOrLengthCm);
	LastAreaSquareMeters = 0.0f;

	UMaterialInterface* BaseMat = ResolveMaterialForSlot(Style.CustomMaterial, ERVDBuiltInMaterialSlot::PipeEnergy);
	return CommitMeshDataToSection(
		MeshData,
		SectionIndex,
		BaseMat,
		Style.StartColor,
		Style.EmissiveStrength,
		Style.Opacity,
		Style.AnimSpeed,
		1.0f);
}

bool URVDVectorMeshComponent::BuildPolygonFromWorldPoints(
	const TArray<FVector>& WorldBoundaryPoints,
	const FRVDPolygonStyle& Style,
	const int32 FillSectionIndex,
	const int32 OutlineSectionIndex,
	const int32 WallSectionIndex,
	const int32 TopCapSectionIndex)
{
	if (WorldBoundaryPoints.Num() < 3)
	{
		if (FillSectionIndex >= 0) { ClearSection(FillSectionIndex); }
		if (OutlineSectionIndex >= 0) { ClearSection(OutlineSectionIndex); }
		if (WallSectionIndex >= 0) { ClearSection(WallSectionIndex); }
		if (TopCapSectionIndex >= 0) { ClearSection(TopCapSectionIndex); }
		return false;
	}

	TArray<FVector> LocalPoints;
	TransformWorldPointsToLocal(WorldBoundaryPoints, LocalPoints);
	return BuildPolygonFromLocalPoints(LocalPoints, Style, FillSectionIndex, OutlineSectionIndex, WallSectionIndex, TopCapSectionIndex);
}

bool URVDVectorMeshComponent::BuildPolygonFromLocalPoints(
	const TArray<FVector>& LocalBoundaryPoints,
	const FRVDPolygonStyle& Style,
	const int32 FillSectionIndex,
	const int32 OutlineSectionIndex,
	const int32 WallSectionIndex,
	const int32 TopCapSectionIndex)
{
	const bool bWantWall = (Style.WallHeightCm > 1.0f) && (WallSectionIndex >= 0);
	const bool bWantTopCap = bWantWall && Style.bGenerateTopCap && (TopCapSectionIndex >= 0);

	FRVDMeshData FillData;
	FRVDMeshData OutlineData;
	FRVDMeshData WallData;
	FRVDMeshData TopCapData;
	if (!FRVDGeometryBuilder::BuildPolygonMesh(
		LocalBoundaryPoints,
		Style,
		FillData,
		(Style.bDrawOutline && OutlineSectionIndex >= 0) ? &OutlineData : nullptr,
		bWantWall ? &WallData : nullptr,
		bWantTopCap ? &TopCapData : nullptr))
	{
		if (FillSectionIndex >= 0) { ClearSection(FillSectionIndex); }
		if (OutlineSectionIndex >= 0) { ClearSection(OutlineSectionIndex); }
		if (WallSectionIndex >= 0) { ClearSection(WallSectionIndex); }
		if (TopCapSectionIndex >= 0) { ClearSection(TopCapSectionIndex); }
		return false;
	}

	LastLengthOrPerimeterCm = static_cast<float>(FillData.PerimeterOrLengthCm);
	LastAreaSquareMeters = static_cast<float>(FillData.ExpectedNetAreaCm2 * 0.0001);

	UMaterialInterface* FillMat = ResolveMaterialForSlot(Style.FillMaterial, ERVDBuiltInMaterialSlot::PolygonZone);

	bool bAnyCommitted = false;
	if (Style.bGenerateGroundFill && FillSectionIndex >= 0 && FillData.IsValidMesh())
	{
		bAnyCommitted |= CommitMeshDataToSection(
			FillData,
			FillSectionIndex,
			FillMat,
			Style.FillColor,
			Style.EmissiveStrength,
			Style.FillColor.A,
			0.0f,
			Style.GridDensity);
	}
	else if (FillSectionIndex >= 0)
	{
		ClearSection(FillSectionIndex);
	}

	if (Style.bDrawOutline && OutlineSectionIndex >= 0 && OutlineData.IsValidMesh())
	{
		UMaterialInterface* OutlineMat = ResolveMaterialForSlot(Style.OutlineMaterial, ERVDBuiltInMaterialSlot::RibbonFlow);
		bAnyCommitted |= CommitMeshDataToSection(
			OutlineData,
			OutlineSectionIndex,
			OutlineMat,
			Style.OutlineColor,
			Style.EmissiveStrength * 1.4f,
			Style.OutlineColor.A,
			0.0f,
			1.0f,
			static_cast<float>(static_cast<uint8>(ERVDRibbonPatternMode::Solid)),
			0.52f);
	}
	else if (OutlineSectionIndex >= 0)
	{
		ClearSection(OutlineSectionIndex);
	}

	if (bWantWall && WallData.IsValidMesh())
	{
		UMaterialInterface* WallMat = ResolveMaterialForSlot(Style.WallMaterial, ERVDBuiltInMaterialSlot::PolygonWall);
		bAnyCommitted |= CommitMeshDataToSection(
			WallData,
			WallSectionIndex,
			WallMat,
			Style.WallColor,
			Style.EmissiveStrength * 1.15f,
			Style.WallColor.A,
			Style.WallScanSpeed,
			Style.WallGradientPower);
	}
	else if (WallSectionIndex >= 0)
	{
		ClearSection(WallSectionIndex);
	}

	if (bWantTopCap && TopCapData.IsValidMesh())
	{
		bAnyCommitted |= CommitMeshDataToSection(
			TopCapData,
			TopCapSectionIndex,
			FillMat,
			Style.FillColor,
			Style.EmissiveStrength * 1.05f,
			FMath::Clamp(Style.FillColor.A * 1.08f, 0.08f, 0.95f),
			0.0f,
			Style.GridDensity);
	}
	else if (TopCapSectionIndex >= 0)
	{
		ClearSection(TopCapSectionIndex);
	}

	return bAnyCommitted;
}

void URVDVectorMeshComponent::ClearSection(const int32 SectionIndex)
{
	if (IsValid(ProcMeshComp))
	{
		ProcMeshComp->ClearMeshSection(SectionIndex);
	}
	SectionTriangleCounts.Remove(SectionIndex);
}

void URVDVectorMeshComponent::ClearAllSections()
{
	if (IsValid(ProcMeshComp))
	{
		ProcMeshComp->ClearAllMeshSections();
	}
	SectionTriangleCounts.Reset();
}

int32 URVDVectorMeshComponent::GetTotalTriangleCount() const
{
	int32 Sum = 0;
	for (const TPair<int32, int32>& Pair : SectionTriangleCounts)
	{
		Sum += Pair.Value;
	}
	return Sum;
}
