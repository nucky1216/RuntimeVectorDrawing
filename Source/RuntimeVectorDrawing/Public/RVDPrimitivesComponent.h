// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "RVDTypes.h"
#include "RVDPrimitivesComponent.generated.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;
class UProceduralMeshComponent;
class USplineComponent;

/** 内置插件材质预设槽位（对应 /RuntimeVectorDrawing/Materials/*，缺失时自动安全回退引擎自发光材质） */
UENUM(BlueprintType)
enum class ERVDBuiltInMaterialSlot : uint8
{
	RibbonFlow,
	RibbonFlowThroughWall,
	RibbonFlowLaserPulse,
	RibbonFlowWarningChevron,
	RibbonNeonGlow,
	RibbonCometPulse,
	RibbonCornerNodes,
	RibbonDashDot,
	RibbonSymbolArray,
	RibbonSlimArrow,
	RibbonHollowOutline,
	RibbonOccludedXRay,
	RibbonTransverseTicks,
	RibbonCyberHexStream,
	RibbonHoloDataStream,
	PipeEnergy,
	PipeEnergyHelix,
	PolygonZone,
	PolygonZoneRadarSweep,
	PolygonWall,
	PolygonWallHexShield,
	PolygonWallHazardStripe,
	PolygonWallCrossGrid,
	PolygonWallFogDotMatrix,
	PolygonWallEnergyCurtain,
	PolygonWallCityBoundary,
	PolygonWallCubeMatrix,
	PolygonWallDualHexArmor,
	PolygonWallFrostedDataBus,
	PolygonWallVoronoiFracture,
	PolygonWallCyberPCB,
	POIPulseRing
};

/**
 * 通用矢量网格动态渲染组件：
 * - 统一承载无折叠条带线、3D 管道线、多边形面（及多边形闭合高光边框）的动态构建与渲染；
 * - 按 SectionIndex 支持多图元混合管理与 MID 缓存复用（严禁每帧重建材质实例）；
 * - 默认零 Tick、NoCollision、不投射阴影，可零耦合挂载到任意 Actor 或由外部业务插件（如 TrafficSIm）直接复用。
 */
UCLASS(ClassGroup = (RuntimeVectorDrawing), meta = (BlueprintSpawnableComponent, DisplayName = "通用矢量网格渲染组件"))
class RUNTIMEVECTORDRAWING_API URVDVectorMeshComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	URVDVectorMeshComponent();

	/** 全局可选材质覆写（非空时优先于内置默认材质；仍低于单次 Style 内的 CustomMaterial） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "默认材质覆写"))
	TSoftObjectPtr<UMaterialInterface> DefaultMaterialOverride;

	/** 解析并加载插件内置自包含材质（缺失时安全回退引擎 EmissiveMeshMaterial） */
	static UMaterialInterface* LoadBuiltInMaterial(ERVDBuiltInMaterialSlot Slot);

	UFUNCTION(BlueprintCallable, Category = "RVD|Visual", meta = (DisplayName = "设置运行时材质覆写"))
	void SetRuntimeMaterialOverride(UMaterialInterface* NewMaterial);

	/** 从 SplineComponent 构建无折叠条带线 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Ribbon", meta = (DisplayName = "从Spline构建条带线"))
	bool BuildRibbonFromSpline(
		const USplineComponent* SplineComponent,
		const FRVDRibbonStyle& Style,
		int32 SectionIndex = 0);

	/** 从世界坐标控制点构建无折叠条带线 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Ribbon", meta = (DisplayName = "从世界点构建条带线"))
	bool BuildRibbonFromWorldPoints(
		const TArray<FVector>& WorldPoints,
		const FRVDRibbonStyle& Style,
		int32 SectionIndex = 0);

	/** 从局部坐标控制点构建无折叠条带线 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Ribbon", meta = (DisplayName = "从局部点构建条带线"))
	bool BuildRibbonFromLocalPoints(
		const TArray<FVector>& LocalPoints,
		const FRVDRibbonStyle& Style,
		int32 SectionIndex = 0);

	/** 在起止世界点之间构建带拱高的 3D 弧形无折叠条带线 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Ribbon", meta = (DisplayName = "构建3D拱形条带线"))
	bool BuildArcRibbon(
		const FVector& StartWorldPos,
		const FVector& EndWorldPos,
		float PeakHeightCm,
		int32 ArcSegments,
		const FRVDRibbonStyle& Style,
		int32 SectionIndex = 0);

	/** 从 SplineComponent 构建防扭转 3D 管道线 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Pipe", meta = (DisplayName = "从Spline构建3D管道线"))
	bool BuildPipeFromSpline(
		const USplineComponent* SplineComponent,
		const FRVDPipeStyle& Style,
		int32 SectionIndex = 0);

	/** 从世界坐标控制点构建防扭转 3D 管道线 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Pipe", meta = (DisplayName = "从世界点构建3D管道线"))
	bool BuildPipeFromWorldPoints(
		const TArray<FVector>& WorldPoints,
		const FRVDPipeStyle& Style,
		int32 SectionIndex = 0);

	/** 从局部坐标控制点构建防扭转 3D 管道线 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Pipe", meta = (DisplayName = "从局部点构建3D管道线"))
	bool BuildPipeFromLocalPoints(
		const TArray<FVector>& LocalPoints,
		const FRVDPipeStyle& Style,
		int32 SectionIndex = 0);

	/** 从世界坐标边界点构建无自交多边形面（自动支持可选底面、闭合边框、垂直围墙/全息光幕与顶部封盖） */
	UFUNCTION(BlueprintCallable, Category = "RVD|Polygon", meta = (DisplayName = "从世界点构建多边形面"))
	bool BuildPolygonFromWorldPoints(
		const TArray<FVector>& WorldBoundaryPoints,
		const FRVDPolygonStyle& Style,
		int32 FillSectionIndex = 0,
		int32 OutlineSectionIndex = 1,
		int32 WallSectionIndex = 2,
		int32 TopCapSectionIndex = 3);

	/** 从局部坐标边界点构建无自交多边形面 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Polygon", meta = (DisplayName = "从局部点构建多边形面"))
	bool BuildPolygonFromLocalPoints(
		const TArray<FVector>& LocalBoundaryPoints,
		const FRVDPolygonStyle& Style,
		int32 FillSectionIndex = 0,
		int32 OutlineSectionIndex = 1,
		int32 WallSectionIndex = 2,
		int32 TopCapSectionIndex = 3);

	/** 以世界坐标为中心构建圆形 / 椭圆形区域（支持正圆、椭圆、空心环、围墙、顶盖与雷达扫描） */
	UFUNCTION(BlueprintCallable, Category = "RVD|Circle", meta = (DisplayName = "从世界中心构建圆形/椭圆区域"))
	bool BuildCircleEllipseFromWorldCenter(
		const FVector& WorldCenter,
		const FRVDCircleStyle& Style,
		int32 FillSectionIndex = 0,
		int32 OutlineSectionIndex = 1,
		int32 WallSectionIndex = 2,
		int32 TopCapSectionIndex = 3);

	/** 以局部坐标为中心构建圆形 / 椭圆形区域 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Circle", meta = (DisplayName = "从局部中心构建圆形/椭圆区域"))
	bool BuildCircleEllipseFromLocalCenter(
		const FVector& LocalCenter,
		const FRVDCircleStyle& Style,
		int32 FillSectionIndex = 0,
		int32 OutlineSectionIndex = 1,
		int32 WallSectionIndex = 2,
		int32 TopCapSectionIndex = 3);

	/** 直接提交预构建的 FRVDMeshData 至指定 Section（供高级/批处理调用） */
	bool CommitMeshDataToSection(
		const FRVDMeshData& MeshData,
		int32 SectionIndex,
		UMaterialInterface* BaseMaterial,
		const FLinearColor& PrimaryColor,
		float EmissiveStrength = 1.5f,
		float Opacity = 0.92f,
		float AnimSpeed = 1.0f,
		float ExtraScalarParam = 3.0f,
		float PatternMode = 0.0f,
		float DashRatio = 0.52f,
		float PatternScaleUV = 1.0f,
		float BackgroundFill = 0.22f,
		float CornerBeamStrength = 0.0f,
		float CornerBeamWidthCm = 32.0f,
		float EndFadeRatio = 0.0f,
		float NodeRadiusCm = 32.0f,
		const FLinearColor& OccludedColor = FLinearColor(0.10f, 0.94f, 0.58f, 0.85f),
		float CapMarksEncoded = 0.0f);

	UFUNCTION(BlueprintCallable, Category = "RVD|Mesh", meta = (DisplayName = "清除单个网格段"))
	void ClearSection(int32 SectionIndex);

	UFUNCTION(BlueprintCallable, Category = "RVD|Mesh", meta = (DisplayName = "清除全部矢量网格"))
	void ClearAllSections();

	UFUNCTION(BlueprintPure, Category = "RVD|Mesh", meta = (DisplayName = "获取活跃段数量"))
	int32 GetActiveSectionCount() const { return SectionTriangleCounts.Num(); }

	UFUNCTION(BlueprintPure, Category = "RVD|Mesh", meta = (DisplayName = "获取总三角面数"))
	int32 GetTotalTriangleCount() const;

	UFUNCTION(BlueprintPure, Category = "RVD|Mesh", meta = (DisplayName = "获取总顶点数"))
	int32 GetTotalVertexCount() const;

	UFUNCTION(BlueprintPure, Category = "RVD|Mesh", meta = (DisplayName = "获取最近一次构建长度或周长(cm)"))
	float GetLastBuiltLengthOrPerimeterCm() const { return LastLengthOrPerimeterCm; }

	UFUNCTION(BlueprintPure, Category = "RVD|Mesh", meta = (DisplayName = "获取最近一次构建净面积(平方米)"))
	float GetLastBuiltAreaSquareMeters() const { return LastAreaSquareMeters; }

	UFUNCTION(BlueprintPure, Category = "RVD|Mesh", meta = (DisplayName = "最近一次构建是否成功"))
	bool GetLastBuildSucceeded() const { return bLastBuildSucceeded; }

	UFUNCTION(BlueprintPure, Category = "RVD|Mesh", meta = (DisplayName = "获取最近一次构建摘要"))
	FString GetLastBuildSummary() const { return LastBuildSummary; }

	UProceduralMeshComponent* GetProceduralMeshComponent() const { return ProcMeshComp; }

#if WITH_EDITOR
	/** 编辑器中修改组件可视化属性（如 DefaultMaterialOverride）时触发，供宿主 Actor 实时重建 */
	FSimpleMulticastDelegate OnEditorVisualPropertyChanged;
#endif

protected:
	virtual void OnRegister() override;
	virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

private:
	UProceduralMeshComponent* EnsureMeshComponent();
	UMaterialInterface* ResolveMaterialForSlot(const TSoftObjectPtr<UMaterialInterface>& StyleMat, ERVDBuiltInMaterialSlot FallbackSlot);
	void ApplySectionMID(
		int32 SectionIndex,
		UMaterialInterface* BaseMaterial,
		const FLinearColor& PrimaryColor,
		float EmissiveStrength,
		float Opacity,
		float AnimSpeed,
		float GridOrGradientScalar,
		float PatternMode,
		float DashRatio,
		float PatternScaleUV,
		float BackgroundFill,
		float CornerBeamStrength,
		float CornerBeamWidthCm,
		float EndFadeRatio,
		float NodeRadiusCm,
		const FLinearColor& OccludedColor,
		float CapMarksEncoded);
	void TransformWorldPointsToLocal(TConstArrayView<FVector> WorldPoints, TArray<FVector>& OutLocalPoints) const;

	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> ProcMeshComp = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> RuntimeMaterialOverride = nullptr;

	UPROPERTY(Transient)
	TMap<int32, TObjectPtr<UMaterialInstanceDynamic>> SectionMIDCache;

	TMap<int32, TWeakObjectPtr<UMaterialInterface>> SectionMIDParentMap;
	TMap<int32, int32> SectionTriangleCounts;
	TMap<int32, int32> SectionVertexCounts;

	float LastLengthOrPerimeterCm = 0.0f;
	float LastAreaSquareMeters = 0.0f;
	bool bLastBuildSucceeded = false;
	FString LastBuildSummary;
};
