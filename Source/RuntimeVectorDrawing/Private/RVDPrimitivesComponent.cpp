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
	static const FName Param_ScaleUV(TEXT("ScaleUV"));
	static const FName Param_BackgroundFill(TEXT("BackgroundFill"));
	static const FName Param_AnimSpeedVertical(TEXT("AnimSpeedVertical"));
	static const FName Param_AnimSpeedHorizontal(TEXT("AnimSpeedHorizontal"));
	static const FName Param_Brightness(TEXT("Brightness"));
	static const FName Param_CornerBeamStrength(TEXT("CornerBeamStrength"));
	static const FName Param_CornerBeamWidthCm(TEXT("CornerBeamWidthCm"));
	static const FName Param_EndFadeRatio(TEXT("EndFadeRatio"));
	static const FName Param_NodeRadiusCm(TEXT("NodeRadiusCm"));
	static const FName Param_OccludedColor(TEXT("OccludedColor"));
	static const FName Param_CapMarks(TEXT("CapMarks"));

	static ERVDBuiltInMaterialSlot ResolveRibbonMaterialSlot(const FRVDRibbonStyle& Style)
	{
		switch (Style.MaterialStyle)
		{
		case ERVDRibbonMaterialStyle::ThroughWallXRay:
			return ERVDBuiltInMaterialSlot::RibbonFlowThroughWall;
		case ERVDRibbonMaterialStyle::LaserDualRail:
			return ERVDBuiltInMaterialSlot::RibbonFlowLaserPulse;
		case ERVDRibbonMaterialStyle::WarningChevron:
			return ERVDBuiltInMaterialSlot::RibbonFlowWarningChevron;
		case ERVDRibbonMaterialStyle::NeonGlowCore:
			return ERVDBuiltInMaterialSlot::RibbonNeonGlow;
		case ERVDRibbonMaterialStyle::CometEnergyPulse:
			return ERVDBuiltInMaterialSlot::RibbonCometPulse;
		case ERVDRibbonMaterialStyle::CornerNodesConnector:
			return ERVDBuiltInMaterialSlot::RibbonCornerNodes;
		case ERVDRibbonMaterialStyle::DashDotTactical:
			return ERVDBuiltInMaterialSlot::RibbonDashDot;
		case ERVDRibbonMaterialStyle::HollowSymbolTrail:
			return ERVDBuiltInMaterialSlot::RibbonSymbolArray;
		case ERVDRibbonMaterialStyle::SlimArrowTrail:
			return ERVDBuiltInMaterialSlot::RibbonSlimArrow;
		case ERVDRibbonMaterialStyle::HollowDoubleOutline:
			return ERVDBuiltInMaterialSlot::RibbonHollowOutline;
		case ERVDRibbonMaterialStyle::ShadedOccludedXRay:
			return ERVDBuiltInMaterialSlot::RibbonOccludedXRay;
		case ERVDRibbonMaterialStyle::TransverseTicks:
			return ERVDBuiltInMaterialSlot::RibbonTransverseTicks;
		case ERVDRibbonMaterialStyle::CyberHexStream:
			return ERVDBuiltInMaterialSlot::RibbonCyberHexStream;
		case ERVDRibbonMaterialStyle::HoloDataStream:
			return ERVDBuiltInMaterialSlot::RibbonHoloDataStream;
		case ERVDRibbonMaterialStyle::FlowStandard:
		default:
			return Style.bThroughWall
				? ERVDBuiltInMaterialSlot::RibbonFlowThroughWall
				: ERVDBuiltInMaterialSlot::RibbonFlow;
		}
	}

	static ERVDBuiltInMaterialSlot ResolvePolygonWallMaterialSlot(const ERVDPolygonWallStyle WallStyle)
	{
		switch (WallStyle)
		{
		case ERVDPolygonWallStyle::HexEnergyShield:
			return ERVDBuiltInMaterialSlot::PolygonWallHexShield;
		case ERVDPolygonWallStyle::HazardStripe:
			return ERVDBuiltInMaterialSlot::PolygonWallHazardStripe;
		case ERVDPolygonWallStyle::DualLayerCrossGrid:
			return ERVDBuiltInMaterialSlot::PolygonWallCrossGrid;
		case ERVDPolygonWallStyle::FogDotMatrix:
			return ERVDBuiltInMaterialSlot::PolygonWallFogDotMatrix;
		case ERVDPolygonWallStyle::EnergyCurtain:
			return ERVDBuiltInMaterialSlot::PolygonWallEnergyCurtain;
		case ERVDPolygonWallStyle::SmartCityBoundary:
			return ERVDBuiltInMaterialSlot::PolygonWallCityBoundary;
		case ERVDPolygonWallStyle::KineticCubeMatrix:
			return ERVDBuiltInMaterialSlot::PolygonWallCubeMatrix;
		case ERVDPolygonWallStyle::DualToneHexArmor:
			return ERVDBuiltInMaterialSlot::PolygonWallDualHexArmor;
		case ERVDPolygonWallStyle::FrostedDataBus:
			return ERVDBuiltInMaterialSlot::PolygonWallFrostedDataBus;
		case ERVDPolygonWallStyle::VoronoiFracture:
			return ERVDBuiltInMaterialSlot::PolygonWallVoronoiFracture;
		case ERVDPolygonWallStyle::CyberPCBTrace:
			return ERVDBuiltInMaterialSlot::PolygonWallCyberPCB;
		case ERVDPolygonWallStyle::HologramScan:
		default:
			return ERVDBuiltInMaterialSlot::PolygonWall;
		}
	}

	static ERVDBuiltInMaterialSlot ResolveZoneFillMaterialSlot(const ERVDZoneFillStyle FillStyle)
	{
		switch (FillStyle)
		{
		case ERVDZoneFillStyle::RadarSweep:
			return ERVDBuiltInMaterialSlot::PolygonZoneRadarSweep;
		case ERVDZoneFillStyle::TechGrid:
		default:
			return ERVDBuiltInMaterialSlot::PolygonZone;
		}
	}

	static const TCHAR* GetBuiltInMaterialPath(const ERVDBuiltInMaterialSlot Slot)
	{
		switch (Slot)
		{
		case ERVDBuiltInMaterialSlot::RibbonFlow:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow");
		case ERVDBuiltInMaterialSlot::RibbonFlowThroughWall:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_ThroughWall.M_RVD_RibbonFlow_ThroughWall");
		case ERVDBuiltInMaterialSlot::RibbonFlowLaserPulse:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_LaserPulse.M_RVD_RibbonFlow_LaserPulse");
		case ERVDBuiltInMaterialSlot::RibbonFlowWarningChevron:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_WarningChevron.M_RVD_RibbonFlow_WarningChevron");
		case ERVDBuiltInMaterialSlot::RibbonNeonGlow:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_NeonGlow.M_RVD_Ribbon_NeonGlow");
		case ERVDBuiltInMaterialSlot::RibbonCometPulse:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CometPulse.M_RVD_Ribbon_CometPulse");
		case ERVDBuiltInMaterialSlot::RibbonCornerNodes:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CornerNodes.M_RVD_Ribbon_CornerNodes");
		case ERVDBuiltInMaterialSlot::RibbonDashDot:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_DashDot.M_RVD_Ribbon_DashDot");
		case ERVDBuiltInMaterialSlot::RibbonSymbolArray:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_SymbolArray.M_RVD_Ribbon_SymbolArray");
		case ERVDBuiltInMaterialSlot::RibbonSlimArrow:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_SlimArrow.M_RVD_Ribbon_SlimArrow");
		case ERVDBuiltInMaterialSlot::RibbonHollowOutline:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_HollowOutline.M_RVD_Ribbon_HollowOutline");
		case ERVDBuiltInMaterialSlot::RibbonOccludedXRay:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_OccludedXRay.M_RVD_Ribbon_OccludedXRay");
		case ERVDBuiltInMaterialSlot::RibbonTransverseTicks:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_TransverseTicks.M_RVD_Ribbon_TransverseTicks");
		case ERVDBuiltInMaterialSlot::RibbonCyberHexStream:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CyberHexStream.M_RVD_Ribbon_CyberHexStream");
		case ERVDBuiltInMaterialSlot::RibbonHoloDataStream:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_HoloDataStream.M_RVD_Ribbon_HoloDataStream");
		case ERVDBuiltInMaterialSlot::PipeEnergy:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy.M_RVD_PipeEnergy");
		case ERVDBuiltInMaterialSlot::PipeEnergyHelix:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy_Helix.M_RVD_PipeEnergy_Helix");
		case ERVDBuiltInMaterialSlot::PolygonZone:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone.M_RVD_PolygonZone");
		case ERVDBuiltInMaterialSlot::PolygonZoneRadarSweep:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone_RadarSweep.M_RVD_PolygonZone_RadarSweep");
		case ERVDBuiltInMaterialSlot::PolygonWall:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall.M_RVD_PolygonWall");
		case ERVDBuiltInMaterialSlot::PolygonWallHexShield:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HexShield.M_RVD_PolygonWall_HexShield");
		case ERVDBuiltInMaterialSlot::PolygonWallHazardStripe:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HazardStripe.M_RVD_PolygonWall_HazardStripe");
		case ERVDBuiltInMaterialSlot::PolygonWallCrossGrid:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CrossGrid.M_RVD_PolygonWall_CrossGrid");
		case ERVDBuiltInMaterialSlot::PolygonWallFogDotMatrix:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_FogDotMatrix.M_RVD_PolygonWall_FogDotMatrix");
		case ERVDBuiltInMaterialSlot::PolygonWallEnergyCurtain:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_EnergyCurtain.M_RVD_PolygonWall_EnergyCurtain");
		case ERVDBuiltInMaterialSlot::PolygonWallCityBoundary:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CityBoundary.M_RVD_PolygonWall_CityBoundary");
		case ERVDBuiltInMaterialSlot::PolygonWallCubeMatrix:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CubeMatrix.M_RVD_PolygonWall_CubeMatrix");
		case ERVDBuiltInMaterialSlot::PolygonWallDualHexArmor:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_DualHexArmor.M_RVD_PolygonWall_DualHexArmor");
		case ERVDBuiltInMaterialSlot::PolygonWallFrostedDataBus:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_FrostedDataBus.M_RVD_PolygonWall_FrostedDataBus");
		case ERVDBuiltInMaterialSlot::PolygonWallVoronoiFracture:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_VoronoiFracture.M_RVD_PolygonWall_VoronoiFracture");
		case ERVDBuiltInMaterialSlot::PolygonWallCyberPCB:
			return TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CyberPCB.M_RVD_PolygonWall_CyberPCB");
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

#if WITH_EDITOR
void URVDVectorMeshComponent::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	SectionMIDCache.Reset();
	SectionMIDParentMap.Reset();
	OnEditorVisualPropertyChanged.Broadcast();
}
#endif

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
	const float DashRatio,
	const float PatternScaleUV,
	const float BackgroundFill,
	const float CornerBeamStrength,
	const float CornerBeamWidthCm,
	const float EndFadeRatio,
	const float NodeRadiusCm,
	const FLinearColor& OccludedColor,
	const float CapMarksEncoded)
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
		// 同步驱动内置围墙纹样参数，并兼容 MapBorderCollection 自定义实例常用参数名
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_ScaleUV, FMath::Clamp(PatternScaleUV, 0.2f, 8.0f));
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_BackgroundFill, FMath::Clamp(BackgroundFill, 0.0f, 1.0f));
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_AnimSpeedVertical, AnimSpeed);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_AnimSpeedHorizontal, AnimSpeed * 0.5f);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_Brightness, EmissiveStrength);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_CornerBeamStrength, FMath::Max(0.0f, CornerBeamStrength));
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_CornerBeamWidthCm, FMath::Clamp(CornerBeamWidthCm, 4.0f, 5000.0f));
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_EndFadeRatio, FMath::Clamp(EndFadeRatio, 0.0f, 0.45f));
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_NodeRadiusCm, FMath::Clamp(NodeRadiusCm, 4.0f, 300.0f));
		MID->SetVectorParameterValue(RVDPrimCompInternal::Param_OccludedColor, OccludedColor);
		MID->SetScalarParameterValue(RVDPrimCompInternal::Param_CapMarks, CapMarksEncoded);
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
	const float DashRatio,
	const float PatternScaleUV,
	const float BackgroundFill,
	const float CornerBeamStrength,
	const float CornerBeamWidthCm,
	const float EndFadeRatio,
	const float NodeRadiusCm,
	const FLinearColor& OccludedColor,
	const float CapMarksEncoded)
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

	if (MeshData.UV1.Num() == MeshData.Vertices.Num())
	{
		static const TArray<FVector2D> EmptyUVs;
		const TArray<FVector2D>& UseUV2 = (MeshData.UV2.Num() == MeshData.Vertices.Num()) ? MeshData.UV2 : EmptyUVs;
		MeshComp->CreateMeshSection_LinearColor(
			SectionIndex,
			MeshData.Vertices,
			MeshData.Triangles,
			MeshData.Normals,
			MeshData.UVs,
			MeshData.UV1,
			UseUV2,
			EmptyUVs,
			MeshData.VertexColors,
			MeshData.Tangents,
			false);
	}
	else
	{
		MeshComp->CreateMeshSection_LinearColor(
			SectionIndex,
			MeshData.Vertices,
			MeshData.Triangles,
			MeshData.Normals,
			MeshData.UVs,
			MeshData.VertexColors,
			MeshData.Tangents,
			false);
	}

	ApplySectionMID(
		SectionIndex,
		BaseMaterial,
		PrimaryColor,
		EmissiveStrength,
		Opacity,
		AnimSpeed,
		ExtraScalarParam,
		PatternMode,
		DashRatio,
		PatternScaleUV,
		BackgroundFill,
		CornerBeamStrength,
		CornerBeamWidthCm,
		EndFadeRatio,
		NodeRadiusCm,
		OccludedColor,
		CapMarksEncoded);
	SectionTriangleCounts.Add(SectionIndex, MeshData.GetTriangleCount());
	SectionVertexCounts.Add(SectionIndex, MeshData.Vertices.Num());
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
	const float CapMarksEncoded = static_cast<float>(static_cast<uint8>(Style.StartCapMark) + static_cast<uint8>(Style.EndCapMark) * 8);
	const float ComputedNodeRadiusCm = FMath::Max(8.0f, Style.WidthCm * 0.5f * FMath::Clamp(Style.NodeRadiusRatio, 0.15f, 0.95f));

	// 若配置了 SegmentOverrides（分段独立配色/材质覆写，参考 Simple Path Tracer Colored Segmented Path），自动拆分多 Section 构建
	if (Style.SegmentOverrides.Num() > 0 && Style.EndType != ERVDRibbonEndType::ClosedLoop)
	{
		// 先对整条路径应用全局 Trim / MaxDistance，使各段百分比相对全局有效路径对齐
		TArray<FVector> GlobalPts = LocalPoints;
		if (Style.RemoveShortEndSegmentCm > 1e-2f && GlobalPts.Num() > 2)
		{
			TArray<FVector> Cleaned;
			FRVDGeometryBuilder::RemoveSmallEndSegments(GlobalPts, Style.RemoveShortEndSegmentCm, true, Cleaned);
			GlobalPts = MoveTemp(Cleaned);
		}
		if (Style.TrimStartPercent > 1e-4f || Style.TrimEndPercent < 1.0f - 1e-4f)
		{
			TArray<FVector> Trimmed;
			FRVDGeometryBuilder::TrimPolylineByPercent(GlobalPts, Style.TrimStartPercent, Style.TrimEndPercent, Trimmed);
			GlobalPts = MoveTemp(Trimmed);
		}
		if (Style.MaxDistanceCm > 1e-2f && GlobalPts.Num() >= 2)
		{
			TArray<FVector> Limited;
			FRVDGeometryBuilder::LimitPolylineByDistance(GlobalPts, Style.MaxDistanceCm, Limited);
			GlobalPts = MoveTemp(Limited);
		}

		// 清理潜在残留的旧段
		TArray<int32> ExistingSections;
		SectionTriangleCounts.GetKeys(ExistingSections);
		for (const int32 OldSec : ExistingSections)
		{
			if (OldSec >= SectionIndex)
			{
				ClearSection(OldSec);
			}
		}

		int32 BuiltCount = 0;
		int32 TotalTris = 0;
		int32 TotalVerts = 0;
		double TotalLenCm = 0.0;
		double TotalAreaCm2 = 0.0;

		const int32 NumSegs = Style.SegmentOverrides.Num();
		for (int32 i = 0; i < NumSegs; ++i)
		{
			const FRVDRibbonSegmentOverride& Seg = Style.SegmentOverrides[i];
			TArray<FVector> SegPts;
			FRVDGeometryBuilder::TrimPolylineByPercent(GlobalPts, Seg.StartPercent, Seg.EndPercent, SegPts);
			if (SegPts.Num() < 2)
			{
				continue;
			}

			FRVDRibbonStyle SegStyle = Style;
			SegStyle.SegmentOverrides.Reset();
			SegStyle.ColorGradientStops.Reset();
			SegStyle.TrimStartPercent = 0.0f;
			SegStyle.TrimEndPercent = 1.0f;
			SegStyle.MaxDistanceCm = 0.0f;
			SegStyle.RemoveShortEndSegmentCm = 0.0f;
			SegStyle.StartColor = Seg.SegmentColor;
			SegStyle.EndColor = Seg.SegmentColor;
			SegStyle.bEnableEndArrowHead = (i == NumSegs - 1) ? Style.bEnableEndArrowHead : false;
			if (Seg.bOverrideMaterialStyle)
			{
				SegStyle.CustomMaterial.Reset();
				SegStyle.MaterialStyle = Seg.MaterialStyle;
			}
			if (Seg.bOverridePatternMode)
			{
				SegStyle.PatternMode = Seg.PatternMode;
			}

			FRVDMeshData SegMesh;
			if (!FRVDGeometryBuilder::BuildRibbonMesh(SegPts, SegStyle, SegMesh))
			{
				continue;
			}

			const ERVDBuiltInMaterialSlot SegSlot = RVDPrimCompInternal::ResolveRibbonMaterialSlot(SegStyle);
			UMaterialInterface* SegMat = ResolveMaterialForSlot(SegStyle.CustomMaterial, SegSlot);
			const float SegCapMarks = static_cast<float>(
				(i == 0 ? static_cast<uint8>(Style.StartCapMark) : 0)
				+ ((i == NumSegs - 1) ? static_cast<uint8>(Style.EndCapMark) : 0) * 8);

			if (CommitMeshDataToSection(
				SegMesh,
				SectionIndex + BuiltCount,
				SegMat,
				SegStyle.StartColor,
				SegStyle.EmissiveStrength,
				SegStyle.Opacity,
				SegStyle.AnimSpeed,
				1.0f,
				static_cast<float>(static_cast<uint8>(SegStyle.PatternMode)),
				SegStyle.DashRatio,
				1.0f,
				0.22f,
				0.0f,
				32.0f,
				SegStyle.EndFadeRatio,
				ComputedNodeRadiusCm,
				SegStyle.OccludedColor,
				SegCapMarks))
			{
				++BuiltCount;
				TotalTris += SegMesh.GetTriangleCount();
				TotalVerts += SegMesh.Vertices.Num();
				TotalLenCm += SegMesh.PerimeterOrLengthCm;
				TotalAreaCm2 += SegMesh.TriangulatedAreaCm2;
			}
		}

		LastLengthOrPerimeterCm = static_cast<float>(TotalLenCm);
		LastAreaSquareMeters = static_cast<float>(TotalAreaCm2 * 0.0001);
		bLastBuildSucceeded = (BuiltCount > 0);
		LastBuildSummary = bLastBuildSucceeded
			? FString::Printf(TEXT("成功 | 分段条带(%d段) | %d 面 / %d 顶点 | 长 %.2fm | 宽 %.0fcm"),
				BuiltCount, TotalTris, TotalVerts, LastLengthOrPerimeterCm * 0.01f, Style.WidthCm)
			: TEXT("失败: 分段条带未产出有效段");
		return bLastBuildSucceeded;
	}

	FRVDMeshData MeshData;
	if (!FRVDGeometryBuilder::BuildRibbonMesh(LocalPoints, Style, MeshData))
	{
		ClearSection(SectionIndex);
		bLastBuildSucceeded = false;
		LastLengthOrPerimeterCm = 0.0f;
		LastAreaSquareMeters = 0.0f;
		LastBuildSummary = FString::Printf(TEXT("失败: %s"), MeshData.FailureReason.IsEmpty() ? TEXT("控制点不足或几何退化") : *MeshData.FailureReason);
		return false;
	}

	LastLengthOrPerimeterCm = static_cast<float>(MeshData.PerimeterOrLengthCm);
	LastAreaSquareMeters = static_cast<float>(MeshData.TriangulatedAreaCm2 * 0.0001);

	const ERVDBuiltInMaterialSlot MatSlot = RVDPrimCompInternal::ResolveRibbonMaterialSlot(Style);
	UMaterialInterface* BaseMat = ResolveMaterialForSlot(Style.CustomMaterial, MatSlot);

	const bool bCommitted = CommitMeshDataToSection(
		MeshData,
		SectionIndex,
		BaseMat,
		Style.StartColor,
		Style.EmissiveStrength,
		Style.Opacity,
		Style.AnimSpeed,
		1.0f,
		static_cast<float>(static_cast<uint8>(Style.PatternMode)),
		Style.DashRatio,
		1.0f,
		0.22f,
		0.0f,
		32.0f,
		Style.EndFadeRatio,
		ComputedNodeRadiusCm,
		Style.OccludedColor,
		CapMarksEncoded);
	bLastBuildSucceeded = bCommitted;
	LastBuildSummary = bCommitted
		? FString::Printf(TEXT("成功 | 条带 | %d 面 / %d 顶点 | 长 %.2fm | 宽 %.0fcm"),
			MeshData.GetTriangleCount(), MeshData.Vertices.Num(), LastLengthOrPerimeterCm * 0.01f, Style.WidthCm)
		: TEXT("失败: 网格段提交失败");
	return bCommitted;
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
		bLastBuildSucceeded = false;
		LastLengthOrPerimeterCm = 0.0f;
		LastAreaSquareMeters = 0.0f;
		LastBuildSummary = FString::Printf(TEXT("失败: %s"), MeshData.FailureReason.IsEmpty() ? TEXT("管道控制点不足") : *MeshData.FailureReason);
		return false;
	}

	LastLengthOrPerimeterCm = static_cast<float>(MeshData.PerimeterOrLengthCm);
	LastAreaSquareMeters = 0.0f;

	UMaterialInterface* BaseMat = ResolveMaterialForSlot(Style.CustomMaterial, ERVDBuiltInMaterialSlot::PipeEnergy);
	const bool bCommitted = CommitMeshDataToSection(
		MeshData,
		SectionIndex,
		BaseMat,
		Style.StartColor,
		Style.EmissiveStrength,
		Style.Opacity,
		Style.AnimSpeed,
		1.0f);
	bLastBuildSucceeded = bCommitted;
	LastBuildSummary = bCommitted
		? FString::Printf(TEXT("成功 | 3D管道 | %d 面 / %d 顶点 | 长 %.2fm | 管径 %.0fcm"),
			MeshData.GetTriangleCount(), MeshData.Vertices.Num(), LastLengthOrPerimeterCm * 0.01f, Style.RadiusCm * 2.0f)
		: TEXT("失败: 管道段提交失败");
	return bCommitted;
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
		bLastBuildSucceeded = false;
		LastLengthOrPerimeterCm = 0.0f;
		LastAreaSquareMeters = 0.0f;
		LastBuildSummary = FString::Printf(TEXT("失败: %s"), FillData.FailureReason.IsEmpty() ? TEXT("多边形点集不足或面积退化") : *FillData.FailureReason);
		return false;
	}

	LastLengthOrPerimeterCm = static_cast<float>(FillData.PerimeterOrLengthCm);
	LastAreaSquareMeters = static_cast<float>(FillData.ExpectedNetAreaCm2 * 0.0001);

	const ERVDBuiltInMaterialSlot FillSlot = RVDPrimCompInternal::ResolveZoneFillMaterialSlot(Style.FillStyle);
	UMaterialInterface* FillMat = ResolveMaterialForSlot(Style.FillMaterial, FillSlot);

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
			0.45f,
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
		const ERVDBuiltInMaterialSlot WallSlot = RVDPrimCompInternal::ResolvePolygonWallMaterialSlot(Style.WallStyle);
		UMaterialInterface* WallMat = ResolveMaterialForSlot(Style.WallMaterial, WallSlot);
		bAnyCommitted |= CommitMeshDataToSection(
			WallData,
			WallSectionIndex,
			WallMat,
			Style.WallColor,
			Style.EmissiveStrength * 1.15f,
			Style.WallColor.A,
			Style.WallScanSpeed,
			Style.WallGradientPower,
			0.0f,
			0.52f,
			Style.WallPatternScale,
			Style.WallBackgroundFill,
			Style.bEnableCornerBeams ? Style.CornerBeamStrength : 0.0f,
			Style.CornerBeamWidthCm);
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

	bLastBuildSucceeded = bAnyCommitted;
	LastBuildSummary = bAnyCommitted
		? FString::Printf(TEXT("成功 | 多边形(%s%s) | %d 面 / %d 顶点 | 周长 %.2fm | 净面积 %.1fm²"),
			bWantWall ? TEXT("含围墙") : TEXT("平面"),
			bWantTopCap ? TEXT("+顶盖") : TEXT(""),
			GetTotalTriangleCount(), GetTotalVertexCount(), LastLengthOrPerimeterCm * 0.01f, LastAreaSquareMeters)
		: TEXT("失败: 多边形无有效输出段");
	return bAnyCommitted;
}

bool URVDVectorMeshComponent::BuildCircleEllipseFromWorldCenter(
	const FVector& WorldCenter,
	const FRVDCircleStyle& Style,
	const int32 FillSectionIndex,
	const int32 OutlineSectionIndex,
	const int32 WallSectionIndex,
	const int32 TopCapSectionIndex)
{
	const FVector LocalCenter = GetComponentTransform().InverseTransformPosition(WorldCenter);
	return BuildCircleEllipseFromLocalCenter(LocalCenter, Style, FillSectionIndex, OutlineSectionIndex, WallSectionIndex, TopCapSectionIndex);
}

bool URVDVectorMeshComponent::BuildCircleEllipseFromLocalCenter(
	const FVector& LocalCenter,
	const FRVDCircleStyle& Style,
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
	if (!FRVDGeometryBuilder::BuildCircleEllipseMesh(
		LocalCenter,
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
		bLastBuildSucceeded = false;
		LastLengthOrPerimeterCm = 0.0f;
		LastAreaSquareMeters = 0.0f;
		LastBuildSummary = TEXT("失败: 圆形/椭圆参数无效");
		return false;
	}

	LastLengthOrPerimeterCm = static_cast<float>(FillData.PerimeterOrLengthCm);
	LastAreaSquareMeters = static_cast<float>(FillData.ExpectedNetAreaCm2 * 0.0001);

	const ERVDBuiltInMaterialSlot FillSlot = RVDPrimCompInternal::ResolveZoneFillMaterialSlot(Style.FillStyle);
	UMaterialInterface* FillMat = ResolveMaterialForSlot(Style.FillMaterial, FillSlot);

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
			Style.FillAnimSpeed,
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
			Style.EmissiveStrength * 1.3f,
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
		const ERVDBuiltInMaterialSlot WallSlot = RVDPrimCompInternal::ResolvePolygonWallMaterialSlot(Style.WallStyle);
		UMaterialInterface* WallMat = ResolveMaterialForSlot(Style.WallMaterial, WallSlot);
		bAnyCommitted |= CommitMeshDataToSection(
			WallData,
			WallSectionIndex,
			WallMat,
			Style.WallColor,
			Style.EmissiveStrength * 1.15f,
			Style.WallColor.A,
			Style.WallScanSpeed,
			Style.WallGradientPower,
			0.0f,
			0.52f,
			Style.WallPatternScale,
			Style.WallBackgroundFill,
			0.0f,
			32.0f);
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
			Style.FillAnimSpeed,
			Style.GridDensity);
	}
	else if (TopCapSectionIndex >= 0)
	{
		ClearSection(TopCapSectionIndex);
	}

	bLastBuildSucceeded = bAnyCommitted;
	LastBuildSummary = bAnyCommitted
		? FString::Printf(TEXT("成功 | %s(%s%s) | %d 面 / %d 顶点 | 周长 %.2fm | 净面积 %.1fm²"),
			Style.bUniformCircle ? TEXT("圆形") : TEXT("椭圆"),
			bWantWall ? TEXT("含围墙") : TEXT("平面"),
			bWantTopCap ? TEXT("+顶盖") : TEXT(""),
			GetTotalTriangleCount(), GetTotalVertexCount(), LastLengthOrPerimeterCm * 0.01f, LastAreaSquareMeters)
		: TEXT("失败: 圆形/椭圆无有效输出段");
	return bAnyCommitted;
}

void URVDVectorMeshComponent::ClearSection(const int32 SectionIndex)
{
	if (IsValid(ProcMeshComp))
	{
		ProcMeshComp->ClearMeshSection(SectionIndex);
	}
	SectionTriangleCounts.Remove(SectionIndex);
	SectionVertexCounts.Remove(SectionIndex);
}

void URVDVectorMeshComponent::ClearAllSections()
{
	if (IsValid(ProcMeshComp))
	{
		ProcMeshComp->ClearAllMeshSections();
	}
	SectionTriangleCounts.Reset();
	SectionVertexCounts.Reset();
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

int32 URVDVectorMeshComponent::GetTotalVertexCount() const
{
	int32 Sum = 0;
	for (const TPair<int32, int32>& Pair : SectionVertexCounts)
	{
		Sum += Pair.Value;
	}
	return Sum;
}
