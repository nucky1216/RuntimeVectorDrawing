// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "RVDTypes.h"
#include "RVDVectorShapeActor.generated.h"

class URVDVectorMeshComponent;
class USplineComponent;

/**
 * 通用矢量图形容器 Actor（支持无折叠条带线、3D 管道线、无自交多边形面三态无缝切换）：
 * - 在编辑器视口中拖放即可拉动 Spline 控制点、实时拉大宽度/管径观察零折叠穿模重构；
 * - 在运行期由 URVDDrawingSubsystem 或蓝图动态设置控制点与样式即时生成。
 */
UCLASS(Blueprintable, ClassGroup = (RuntimeVectorDrawing), meta = (DisplayName = "通用矢量图形Actor(条带/管道/面)"))
class RUNTIMEVECTORDRAWING_API ARVDVectorShapeActor : public AActor
{
	GENERATED_BODY()

public:
	ARVDVectorShapeActor();

	/** 编辑器调试预览台生成的临时预览 Actor 统一标签（便于一键识别与清理） */
	static const FName EditorPreviewActorTag;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Shape", meta = (DisplayName = "中心样条组件"))
	TObjectPtr<USplineComponent> CenterSpline = nullptr;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Shape", meta = (DisplayName = "矢量网格渲染组件"))
	TObjectPtr<URVDVectorMeshComponent> VectorMeshComp = nullptr;

	/** 当前图元形态（Ribbon / Pipe / Polygon） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "图元类型"))
	ERVDPrimitiveType ShapeType = ERVDPrimitiveType::Ribbon;

	/** 是否使用 Spline 曲线插值采样（false 时直接按线性折线控制点构网，适合鼠标点选的折线与多边形） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "使用Spline平滑采样", EditCondition = "ShapeType != ERVDPrimitiveType::Polygon", EditConditionHides))
	bool bUseSplineSampling = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "条带线样式", EditCondition = "ShapeType == ERVDPrimitiveType::Ribbon", EditConditionHides))
	FRVDRibbonStyle RibbonStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "管道线样式", EditCondition = "ShapeType == ERVDPrimitiveType::Pipe", EditConditionHides))
	FRVDPipeStyle PipeStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "多边形面样式", EditCondition = "ShapeType == ERVDPrimitiveType::Polygon", EditConditionHides))
	FRVDPolygonStyle PolygonStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "编辑期实时重建"))
	bool bAutoRebuildInConstruction = true;

	/** 编辑器快速测试预设（切换该下拉选项即可立即套用对应控制点与样式并预览） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|EditorPreview", meta = (DisplayName = "快捷测试预设"))
	ERVDEditorShapePreset QuickPreset = ERVDEditorShapePreset::RightAngle90;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Shape", meta = (DisplayName = "图元唯一ID"))
	FGuid ItemId;

	// ==================== 实时几何诊断统计（只读，调参时即时刷新） ====================

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "总三角面数"))
	int32 LastTriangleCount = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "总顶点数"))
	int32 LastVertexCount = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "活跃网格段数"))
	int32 LastActiveSectionCount = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "路径长度/周长(米)"))
	float LastLengthOrPerimeterMeters = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "净面积(平方米)"))
	float LastAreaSquareMeters = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "最近一次构建状态"))
	FString LastBuildStatus;

	/** 按当前 Spline 控制点与样式立即重建网格 */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "立即重建矢量网格"))
	bool RebuildShape();

	/** 应用指定编辑器测试预设（生成对应测试控制点并重建网格） */
	UFUNCTION(BlueprintCallable, Category = "RVD|EditorPreview", meta = (DisplayName = "应用编辑器测试预设"))
	bool ApplyEditorPreset(ERVDEditorShapePreset Preset);

	/** 一键应用 90° 直角急弯预设 */
	UFUNCTION(CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "预设:90°直角急弯"))
	void PresetRightAngle90() { ApplyEditorPreset(ERVDEditorShapePreset::RightAngle90); }

	/** 一键应用 30° 锐角发卡弯（极端防折叠测试） */
	UFUNCTION(CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "预设:30°锐角发卡弯"))
	void PresetHairpin30() { ApplyEditorPreset(ERVDEditorShapePreset::Hairpin30); }

	/** 一键应用 S 形平滑曲线预设 */
	UFUNCTION(CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "预设:S形平滑曲线"))
	void PresetSCurve() { ApplyEditorPreset(ERVDEditorShapePreset::SCurveSmooth); }

	/** 一键应用闭合环形赛道预设 */
	UFUNCTION(CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "预设:闭合环形赛道"))
	void PresetClosedLoop() { ApplyEditorPreset(ERVDEditorShapePreset::ClosedLoopTrack); }

	/** 一键应用自交 8 字多边形预设 */
	UFUNCTION(CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "预设:自交8字多边形"))
	void PresetFigure8Polygon() { ApplyEditorPreset(ERVDEditorShapePreset::SelfIntersectingFigure8); }

	/** 一键应用带全息围墙+顶盖的 3D 电子围栏预设 */
	UFUNCTION(CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "预设:3D电子围栏(带盖)"))
	void PresetHologramWallWithCap() { ApplyEditorPreset(ERVDEditorShapePreset::HologramWallWithCap); }

	/** 运行时替换世界坐标控制点并重建指定形态图形 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Shape", meta = (DisplayName = "设置世界控制点并重建"))
	bool SetWorldPointsAndRebuild(const TArray<FVector>& WorldPoints, ERVDPrimitiveType InShapeType, bool bSmoothSpline = false);

	UFUNCTION(BlueprintPure, Category = "RVD|Shape", meta = (DisplayName = "获取全部世界控制点"))
	void GetWorldControlPoints(TArray<FVector>& OutWorldPoints) const;

protected:
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void PostRegisterAllComponents() override;
	virtual void BeginPlay() override;
	virtual void BeginDestroy() override;
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
	virtual void PostEditMove(bool bFinished) override;
#endif

private:
	void RefreshDiagnosticsFromMeshComponent(bool bBuildResult);
#if WITH_EDITOR
	void BindEditorMeshPropertyDelegate();
	void UnbindEditorMeshPropertyDelegate();
	void HandleEditorMeshPropertyChanged();
	FDelegateHandle EditorMeshPropertyChangedHandle;
#endif
};
