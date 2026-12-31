// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "JsonLibraryList.h"
#include "JsonLibraryObject.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RVDTypes.h"
#include "RVDJsonBlueprintLibrary.generated.h"

/**
 * 通用 JSON / JsonLibrary 矢量几何快速生成与更新接口库：
 * - 同时提供 JsonLibrary（FJsonLibraryObject / FJsonLibraryList）原生蓝图/C++ 入口，以及标准 JSON 字符串入口；
 * - 支持一键生成/热更新全部 5 种图元（poi / ribbon / pipe / polygon / circle / ellipse），
 *   完整支持顶点竖向光束（vertexBeams）、围墙/顶盖、圆环内孔、Hex 颜色字符串（如 "#1EC8FFCC"）以及
 *   DataTable 关键字材质换肤（materialPreset / materialKeyword）；
 * - 全部图元统一注册进 URVDDrawingSubsystem，支持按 FGuid 随时更新、显隐与清理。
 */
UCLASS()
class RUNTIMEVECTORDRAWING_API URVDJsonBlueprintLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** 使用 JsonLibrary 的 FJsonLibraryObject 快速生成指定样式的 3D 矢量几何图元 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "从JsonLibrary对象生成矢量几何"))
	static bool SpawnFromJsonLibraryObject(
		const UObject* WorldContextObject,
		const FJsonLibraryObject& JsonObject,
		FGuid& OutItemId,
		FString& OutError);

	/** 使用 JsonLibrary 的 FJsonLibraryList 批量生成多个矢量几何图元 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "从JsonLibrary数组批量生成矢量几何"))
	static int32 SpawnBatchFromJsonLibraryList(
		const UObject* WorldContextObject,
		const FJsonLibraryList& JsonList,
		TArray<FGuid>& OutItemIds,
		FString& OutError);

	/** 使用 JsonLibrary 的 FJsonLibraryObject 原地热更新已有图元的几何点位、样式或材质预设 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "用JsonLibrary对象更新已有图元"))
	static bool UpdateItemFromJsonLibraryObject(
		const UObject* WorldContextObject,
		FGuid ItemId,
		const FJsonLibraryObject& JsonObject,
		FString& OutError);

	/** 将当前世界所有已绘制图元导出为 JsonLibrary 数组（便于序列化保存或回传外部系统） */
	UFUNCTION(BlueprintPure, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "导出全部已绘制图元为JsonLibrary数组"))
	static FJsonLibraryList ExportDrawnItemsToJsonLibraryList(const UObject* WorldContextObject);

	/** 使用标准 JSON 字符串快速生成单个矢量几何图元 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "从JSON字符串生成矢量几何"))
	static bool SpawnFromJsonString(
		const UObject* WorldContextObject,
		const FString& JsonString,
		FGuid& OutItemId,
		FString& OutError);

	/** 使用标准 JSON 数组字符串（或含 "items":[...] 的对象字符串）批量生成多个矢量几何图元 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "从JSON字符串批量生成矢量几何"))
	static int32 SpawnBatchFromJsonString(
		const UObject* WorldContextObject,
		const FString& JsonString,
		TArray<FGuid>& OutItemIds,
		FString& OutError);

	/** 获取指定图元类型的完整标准 JSON 示例字符串（可直接复制测试或传给 SpawnFromJsonString） */
	UFUNCTION(BlueprintPure, Category = "RVD|JSON", meta = (DisplayName = "获取图元标准JSON示例字符串"))
	static FString GetExampleJsonString(ERVDPrimitiveType PrimitiveType);

	/** 构造指定图元类型的标准 FJsonLibraryObject 示例对象（蓝图连线即可直接驱动生成） */
	UFUNCTION(BlueprintPure, Category = "RVD|JSON", meta = (DisplayName = "构造图元示例JsonLibrary对象"))
	static FJsonLibraryObject BuildExampleJsonLibraryObject(ERVDPrimitiveType PrimitiveType);
};
