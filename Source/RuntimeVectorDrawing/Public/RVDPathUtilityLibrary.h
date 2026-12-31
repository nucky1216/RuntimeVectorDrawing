// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RVDPathUtilityLibrary.generated.h"

/**
 * 通用 3D 路径几何裁剪、限长、去碎段与沿线采样蓝图函数库（参考 Simple Path Tracer 工具函数集）：
 * 零 World / Actor 耦合，可直接用于蓝图、Sequencer 动画、RTS 单位行进路径动态缩短或相机沿线巡航。
 */
UCLASS()
class RUNTIMEVECTORDRAWING_API URVDPathUtilityLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** 计算 3D 折线总长度（cm） */
	UFUNCTION(BlueprintPure, Category = "RVD|PathUtils", meta = (DisplayName = "计算路径总长度(cm)"))
	static float ComputePathLength(const TArray<FVector>& Points, bool bClosedLoop = false);

	/** 按起止百分比 [StartPercent, EndPercent] 精确裁剪路径（支持动态生长/收缩） */
	UFUNCTION(BlueprintPure, Category = "RVD|PathUtils", meta = (DisplayName = "按百分比裁剪路径(Trim)"))
	static TArray<FVector> TrimPathByPercent(const TArray<FVector>& Points, float StartPercent = 0.0f, float EndPercent = 1.0f);

	/** 按最大长度（cm）从起点截断路径（LimitByDistance） */
	UFUNCTION(BlueprintPure, Category = "RVD|PathUtils", meta = (DisplayName = "按最大长度截断路径(LimitDistance)"))
	static TArray<FVector> LimitPathByDistance(const TArray<FVector>& Points, float MaxDistanceCm);

	/** 清除起止端过短的微碎线段（RemoveSmallSegments） */
	UFUNCTION(BlueprintPure, Category = "RVD|PathUtils", meta = (DisplayName = "清除路径首尾微碎段"))
	static TArray<FVector> RemoveSmallEndSegments(const TArray<FVector>& Points, float MinSegmentLengthCm = 20.0f, bool bBothEnds = true);

	/** 按物理距离（cm）查询路径上的精确世界位置与切向 */
	UFUNCTION(BlueprintPure, Category = "RVD|PathUtils", meta = (DisplayName = "按距离获取路径上的点与方向"))
	static bool GetPointAlongPathByDistance(const TArray<FVector>& Points, float DistanceCm, FVector& OutLocation, FVector& OutTangent);

	/** 按归一化百分比 [0..1] 查询路径上的精确世界位置与切向 */
	UFUNCTION(BlueprintPure, Category = "RVD|PathUtils", meta = (DisplayName = "按百分比获取路径上的点与方向"))
	static bool GetPointAlongPathByPercent(const TArray<FVector>& Points, float Percent01, FVector& OutLocation, FVector& OutTangent);

	/** 生成 3D 拱形飞线控制点集 */
	UFUNCTION(BlueprintPure, Category = "RVD|PathUtils", meta = (DisplayName = "生成3D拱形飞线控制点"))
	static TArray<FVector> BuildArcPathPoints(const FVector& StartPos, const FVector& EndPos, float PeakHeightCm = 220.0f, int32 Segments = 20);
};
