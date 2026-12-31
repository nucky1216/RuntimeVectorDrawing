// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/SplineComponent.h"
#include "RVDTypes.h"

/**
 * 通用纯几何构建核心（零 World / Actor / 业务插件耦合，完全线程安全，支持编辑期、运行期与自动化测试）：
 * 1. 无折叠宽条带线（BuildRibbonMesh）：基于 UE 5.3 Clipper2 扫描线偏移 + 箭头布尔并集 + 约束 Delaunay 三角化（CDT）；
 * 2. 无扭转防穿模 3D 管道线（BuildPipeMesh）：拐角自适应 3D 倒圆角（Fillet） + Bishop 平行传输标架 + 端帽封闭；
 * 3. 无自交多边形面（BuildPolygonMesh）：Clipper2 非零绕数自交净化 + 约束 Delaunay 三角化 + 面积/周长量测 + 可选无折叠边框。
 */
class RUNTIMEVECTORDRAWING_API FRVDGeometryBuilder
{
public:
	/** 从 USplineComponent 按步长与原始控制点合并采样出 3D 折线点集（保留所有尖角控制点） */
	static void SampleSplinePoints(
		const USplineComponent* SplineComp,
		float SampleStepCm,
		TArray<FVector>& OutPoints,
		ESplineCoordinateSpace::Type CoordinateSpace = ESplineCoordinateSpace::World);

	/** 对 3D 折线执行连续重合点清理 + Ramer-Douglas-Peucker（RDP）抽稀 */
	static void SimplifyPolylineRDP(
		TConstArrayView<FVector> InputPoints,
		float ToleranceCm,
		TArray<FVector>& OutSimplified,
		bool bKeepClosedLoop = false);

	/** 生成平滑 3D 二次贝塞尔拱形弧线控制点 */
	static void BuildArcControlPoints(
		const FVector& StartPos,
		const FVector& EndPos,
		float PeakHeightCm,
		int32 Segments,
		TArray<FVector>& OutPoints);

	/** 对 3D 折线的所有锐角拐点执行自适应圆弧倒角（Fillet），防止宽管道在急弯处内侧自交折叠 */
	static void BuildFilletedPolyline3D(
		TConstArrayView<FVector> InputPoints,
		float DesiredFilletRadiusCm,
		int32 CornerArcSegments,
		bool bClosedLoop,
		TArray<FVector>& OutFilletedPoints);

	/** 计算 3D 折线总弧长（cm） */
	static float ComputePolylineLength3D(TConstArrayView<FVector> InputPoints, bool bClosedLoop = false);

	/** 按起止百分比 [StartPercent, EndPercent] 精确裁剪 3D 折线（支持 Sequencer 与运行时路径生长/收缩） */
	static void TrimPolylineByPercent(
		TConstArrayView<FVector> InputPoints,
		float StartPercent,
		float EndPercent,
		TArray<FVector>& OutTrimmedPoints);

	/** 按最大长度（cm）从起点截断 3D 折线（参考 Simple Path Tracer LimitPathByDistance） */
	static void LimitPolylineByDistance(
		TConstArrayView<FVector> InputPoints,
		float MaxDistanceCm,
		TArray<FVector>& OutLimitedPoints);

	/** 清除首尾长度小于阈值的微碎线段（参考 RemoveSmallSegmentsCloseToEnd） */
	static void RemoveSmallEndSegments(
		TConstArrayView<FVector> InputPoints,
		float MinSegmentLengthCm,
		bool bBothEnds,
		TArray<FVector>& OutCleanedPoints);

	/** 按沿线物理距离（cm）查询精确 3D 位置与单位切向量 */
	static bool SamplePointAlongPolylineByDistance(
		TConstArrayView<FVector> InputPoints,
		float DistanceCm,
		FVector& OutLocation,
		FVector& OutTangent);

	/** 按沿线归一化进度 [0..1] 查询精确 3D 位置与单位切向量 */
	static bool SamplePointAlongPolylineByPercent(
		TConstArrayView<FVector> InputPoints,
		float Percent01,
		FVector& OutLocation,
		FVector& OutTangent);

	/** 按条带样式（支持 ColorGradientStops 多停靠点渐变或 StartColor->EndColor）采样进度 [0..1] 处颜色 */
	static FLinearColor EvaluateRibbonColorAtProgress(const FRVDRibbonStyle& Style, float Progress01);

	/** 1) 构建无折叠宽条带线网格（方案 1：Clipper2 + CDT；同步支持立式垂直丝带与 3D 表面贴合爬墙模式） */
	static bool BuildRibbonMesh(
		TConstArrayView<FVector> ControlPoints,
		const FRVDRibbonStyle& Style,
		FRVDMeshData& OutMeshData);

	/** 2) 构建防扭转、拐角平滑无穿模的 3D 管道线网格 */
	static bool BuildPipeMesh(
		TConstArrayView<FVector> ControlPoints,
		const FRVDPipeStyle& Style,
		FRVDMeshData& OutMeshData);

	/**
	 * 3) 构建无自交多边形面网格（自动处理凹多边形与交叉自交边）：
	 * - OutFillMeshData：地面填充面网格（即使 bGenerateGroundFill == false 仍会写入净面积/周长统计）；
	 * - OutOptionalOutlineMeshData：可选无折叠闭合高光边框网格（bDrawOutline）；
	 * - OutOptionalWallMeshData：可选垂直拉伸围墙/全息光幕立面网格（WallHeightCm > 0）；
	 * - OutOptionalTopCapMeshData：可选顶部封闭盖板网格（WallHeightCm > 0 && bGenerateTopCap）。
	 */
	static bool BuildPolygonMesh(
		TConstArrayView<FVector> BoundaryPoints,
		const FRVDPolygonStyle& Style,
		FRVDMeshData& OutFillMeshData,
		FRVDMeshData* OutOptionalOutlineMeshData = nullptr,
		FRVDMeshData* OutOptionalWallMeshData = nullptr,
		FRVDMeshData* OutOptionalTopCapMeshData = nullptr);

	/**
	 * 4) 构建圆形 / 椭圆形区域网格（支持正圆、椭圆、空心圆环、全息围墙、顶部封盖、极坐标中心雷达 UV 与闭合边框）：
	 * - CenterPoint 为圆/椭圆中心坐标；
	 * - OutFillMeshData 始终写入精确净面积（cm²）与外周长（cm）。
	 */
	static bool BuildCircleEllipseMesh(
		const FVector& CenterPoint,
		const FRVDCircleStyle& Style,
		FRVDMeshData& OutFillMeshData,
		FRVDMeshData* OutOptionalOutlineMeshData = nullptr,
		FRVDMeshData* OutOptionalWallMeshData = nullptr,
		FRVDMeshData* OutOptionalTopCapMeshData = nullptr);
};
