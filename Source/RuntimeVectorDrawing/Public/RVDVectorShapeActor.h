// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "RVDTypes.h"
#include "RVDVectorShapeActor.generated.h"

class UDataTable;
class URVDVectorMeshComponent;
class USplineComponent;

/**
 * 通用矢量图形容器 Actor（支持无折叠条带线、3D 管道线、无自交多边形面、圆形/椭圆形区域四态无缝切换，并可选顶点竖向光束）：
 * - Details 面板严格按当前 ShapeType 与子开关动态显示/隐藏参数，零无关干扰项；
 * - 支持通过内置/自定义材质预设 DataTable 关键字一键检索并套用材质与配色。
 */
UCLASS(Blueprintable, ClassGroup = (RuntimeVectorDrawing), meta = (DisplayName = "通用矢量图形Actor(条带/管道/多边形/圆形)"))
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

	/** 当前图元形态（Ribbon / Pipe / Polygon / CircleEllipse；POI 请使用 ARVDPOIActor） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "图元类型", InvalidEnumValues = "POI"))
	ERVDPrimitiveType ShapeType = ERVDPrimitiveType::Ribbon;

	/** 是否使用 Spline 曲线插值采样（仅条带线与 3D 管道线显示；多边形与圆形自动隐藏） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "使用Spline平滑采样", EditCondition = "ShapeType == ERVDPrimitiveType::Ribbon || ShapeType == ERVDPrimitiveType::Pipe", EditConditionHides))
	bool bUseSplineSampling = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "条带线样式", EditCondition = "ShapeType == ERVDPrimitiveType::Ribbon", EditConditionHides))
	FRVDRibbonStyle RibbonStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "管道线样式", EditCondition = "ShapeType == ERVDPrimitiveType::Pipe", EditConditionHides))
	FRVDPipeStyle PipeStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "多边形面样式", EditCondition = "ShapeType == ERVDPrimitiveType::Polygon", EditConditionHides))
	FRVDPolygonStyle PolygonStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "圆形/椭圆区域样式", EditCondition = "ShapeType == ERVDPrimitiveType::CircleEllipse", EditConditionHides))
	FRVDCircleStyle CircleStyle;

	/** 顶点/拐点竖向全息光束配置（适用于全部形态，关闭时所有子参数自动隐藏） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "顶点竖向光束样式"))
	FRVDVertexBeamStyle VertexBeamStyle;

	/** 材质预设 DataTable（留空自动使用内置 /RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|MaterialPreset", meta = (DisplayName = "材质预设表(留空用内置表)"))
	TSoftObjectPtr<UDataTable> MaterialPresetTable;

	/** 输入中英文关键字或 PresetKey（如 "蜂窝"、"雷达"、"激光"、"警示"、"光束"），回车即可自动查表换肤 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|MaterialPreset", meta = (DisplayName = "按关键字套用材质预设"))
	FString MaterialPresetKeyword;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|EditorPreview", meta = (DisplayName = "编辑期实时重建"))
	bool bAutoRebuildInConstruction = true;

	/** 编辑器快速测试预设（切换该下拉选项即可立即套用对应控制点与样式并预览） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|EditorPreview", meta = (DisplayName = "快捷测试预设"))
	ERVDEditorShapePreset QuickPreset = ERVDEditorShapePreset::RightAngle90;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Diagnostics", meta = (DisplayName = "图元唯一ID"))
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

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "净面积(平方米)", EditCondition = "ShapeType != ERVDPrimitiveType::Pipe", EditConditionHides))
	float LastAreaSquareMeters = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "RVD|Diagnostics", meta = (DisplayName = "最近一次构建状态"))
	FString LastBuildStatus;

	/** 按当前参数与控制点立即重建网格 */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RVD|EditorPreview", meta = (DisplayName = "立即重建矢量网格"))
	bool RebuildShape();

	/** 应用指定编辑器测试预设（生成对应测试控制点并重建网格） */
	UFUNCTION(BlueprintCallable, Category = "RVD|EditorPreview", meta = (DisplayName = "应用编辑器测试预设"))
	bool ApplyEditorPreset(ERVDEditorShapePreset Preset);

	/** 按 MaterialPresetKeyword 查表并应用对应材质预设 */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RVD|MaterialPreset", meta = (DisplayName = "按关键字应用材质预设"))
	bool ApplyMaterialPresetByCurrentKeyword();

	/** 运行时替换世界坐标控制点并重建指定形态图形 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Shape", meta = (DisplayName = "设置世界控制点并重建"))
	bool SetWorldPointsAndRebuild(const TArray<FVector>& WorldPoints, ERVDPrimitiveType InShapeType, bool bSmoothSpline = false);

	/** 运行时以世界坐标中心构建圆形/椭圆区域 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Shape", meta = (DisplayName = "设置圆形/椭圆中心并重建"))
	bool SetCircleCenterAndRebuild(const FVector& WorldCenter, const FRVDCircleStyle& InCircleStyle);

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
	void CollectVertexBeamAnchorWorldPoints(const TArray<FVector>& ControlWorldPoints, TArray<FVector>& OutAnchors) const;
	void RefreshDiagnosticsFromMeshComponent(bool bBuildResult);
#if WITH_EDITOR
	void BindEditorMeshPropertyDelegate();
	void UnbindEditorMeshPropertyDelegate();
	void HandleEditorMeshPropertyChanged();
	FDelegateHandle EditorMeshPropertyChangedHandle;
#endif
};
