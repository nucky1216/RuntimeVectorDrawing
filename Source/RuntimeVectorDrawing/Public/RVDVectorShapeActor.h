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

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Shape", meta = (DisplayName = "中心样条组件"))
	TObjectPtr<USplineComponent> CenterSpline = nullptr;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Shape", meta = (DisplayName = "矢量网格渲染组件"))
	TObjectPtr<URVDVectorMeshComponent> VectorMeshComp = nullptr;

	/** 当前图元形态（Ribbon / Pipe / Polygon） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "图元类型"))
	ERVDPrimitiveType ShapeType = ERVDPrimitiveType::Ribbon;

	/** 是否使用 Spline 曲线插值采样（false 时直接按线性折线控制点构网，适合鼠标点选的折线与多边形） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "使用Spline平滑采样"))
	bool bUseSplineSampling = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "条带线样式"))
	FRVDRibbonStyle RibbonStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "管道线样式"))
	FRVDPipeStyle PipeStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "多边形面样式"))
	FRVDPolygonStyle PolygonStyle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Shape", meta = (DisplayName = "编辑期实时重建"))
	bool bAutoRebuildInConstruction = true;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Shape", meta = (DisplayName = "图元唯一ID"))
	FGuid ItemId;

	/** 按当前 Spline 控制点与样式立即重建网格 */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RVD|Shape", meta = (DisplayName = "立即重建矢量网格"))
	bool RebuildShape();

	/** 运行时替换世界坐标控制点并重建指定形态图形 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Shape", meta = (DisplayName = "设置世界控制点并重建"))
	bool SetWorldPointsAndRebuild(const TArray<FVector>& WorldPoints, ERVDPrimitiveType InShapeType, bool bSmoothSpline = false);

	UFUNCTION(BlueprintPure, Category = "RVD|Shape", meta = (DisplayName = "获取全部世界控制点"))
	void GetWorldControlPoints(TArray<FVector>& OutWorldPoints) const;

protected:
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
};
