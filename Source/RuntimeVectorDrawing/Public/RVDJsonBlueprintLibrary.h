// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RVDTypes.h"
#include "RVDJsonBlueprintLibrary.generated.h"

class FJsonObject;

/**
 * 零第三方依赖的通用 JSON 矢量几何快速生成、更新、导出与可选结构体桥接库（仅依赖 UE 5.3 原生 Json / JsonUtilities）：
 * 1. 标准 JSON 字符串接口（蓝图/HTTP/WebSocket/前端通用）：
 *    SpawnFromJsonString / SpawnBatchFromJsonString / UpdateItemFromJsonString / ExportDrawnItemsToJsonString / ValidateJsonString；
 * 2. 零依赖运行时反射可选桥接（CustomThunk，无需在 .uplugin 强依赖任何第三方 JSON 插件）：
 *    - 宿主项目若安装了 JsonLibrary，蓝图可直接把 FJsonLibraryObject / FJsonLibraryList / FJsonLibraryValue 连入节点，零手动 Stringify；
 *    - 宿主项目若使用 UE 5.3 原生 JsonBlueprintUtilities，蓝图可直接连入 FJsonObjectWrapper（内部优先零拷贝直取 FJsonObject）；
 *    - 宿主项目还可直接连入任意自定义 USTRUCT，自动经由 FJsonObjectConverter 转译生成矢量几何；
 * 3. 纯 C++ 高性能接口：
 *    提供直接传入原生 TSharedPtr<FJsonObject> 的零拷贝重载，以及 SpawnFromStruct<T> / SpawnBatchFromStruct<T> / UpdateItemFromStruct<T> 模板。
 */
UCLASS()
class RUNTIMEVECTORDRAWING_API URVDJsonBlueprintLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	// ==================== 1. 标准 JSON 字符串接口（零第三方依赖） ====================

	/** 使用标准 JSON 对象字符串快速生成单个指定样式的 3D 矢量几何图元 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "从JSON字符串生成矢量几何"))
	static bool SpawnFromJsonString(
		const UObject* WorldContextObject,
		const FString& JsonString,
		FGuid& OutItemId,
		FString& OutError);

	/** 使用标准 JSON 数组字符串（[...] 或 {"items": [...]}）批量生成多个矢量几何图元 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "从JSON字符串批量生成矢量几何"))
	static int32 SpawnBatchFromJsonString(
		const UObject* WorldContextObject,
		const FString& JsonString,
		TArray<FGuid>& OutItemIds,
		FString& OutError);

	/** 使用标准 JSON 对象字符串按 FGuid 原地热更新已有图元的点位、样式、顶点光束或材质预设 */
	UFUNCTION(BlueprintCallable, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "用JSON字符串热更新已有图元"))
	static bool UpdateItemFromJsonString(
		const UObject* WorldContextObject,
		FGuid ItemId,
		const FString& JsonString,
		FString& OutError);

	/** 将当前世界全部已绘制图元导出为标准 JSON 数组字符串（bPrettyPrint 控制美化缩进或单行压缩） */
	UFUNCTION(BlueprintPure, Category = "RVD|JSON", meta = (WorldContext = "WorldContextObject", DisplayName = "导出全部已绘制图元为JSON字符串"))
	static FString ExportDrawnItemsToJsonString(
		const UObject* WorldContextObject,
		bool bPrettyPrint = true);

	/** 预校验 JSON 字符串语法与必填字段是否合法（不产生任何场景对象，适合外部接口入参校验） */
	UFUNCTION(BlueprintPure, Category = "RVD|JSON", meta = (DisplayName = "校验矢量几何JSON合法性"))
	static bool ValidateJsonString(
		const FString& JsonString,
		FString& OutError);

	/** 获取指定图元类型的标准可运行 JSON 示例字符串 */
	UFUNCTION(BlueprintPure, Category = "RVD|JSON", meta = (DisplayName = "获取单图元标准JSON示例"))
	static FString GetExampleJsonString(ERVDPrimitiveType PrimitiveType);

	/** 获取包含全部 5 类图元的完整批量 JSON 数组示例字符串 */
	UFUNCTION(BlueprintPure, Category = "RVD|JSON", meta = (DisplayName = "获取批量标准JSON示例"))
	static FString GetBatchExampleJsonString();

	// ==================== 2. 零依赖可选结构体自动桥接（兼容 JsonLibrary / FJsonObjectWrapper / 任意 USTRUCT） ====================

	/**
	 * 蓝图可选桥接：直接接入 FJsonLibraryObject、FJsonLibraryValue、UE 原生 FJsonObjectWrapper 或任意自定义 USTRUCT 快速生成矢量几何。
	 * 若目标项目未安装 JsonLibrary，本节点依然正常编译且无缝兼容原生 FJsonObjectWrapper 与自定义 USTRUCT。
	 */
	UFUNCTION(BlueprintCallable, CustomThunk, Category = "RVD|JSON|Bridge", meta = (WorldContext = "WorldContextObject", CustomStructureParam = "JsonStruct", DisplayName = "从JSON结构体生成矢量几何(可选桥接)"))
	static bool SpawnFromJsonStruct(
		const UObject* WorldContextObject,
		const int32& JsonStruct,
		FGuid& OutItemId,
		FString& OutError);

	/**
	 * 蓝图可选桥接：直接接入 FJsonLibraryList、FJsonLibraryObject（含 "items"）、FJsonObjectWrapper 等批量生成多个矢量几何。
	 */
	UFUNCTION(BlueprintCallable, CustomThunk, Category = "RVD|JSON|Bridge", meta = (WorldContext = "WorldContextObject", CustomStructureParam = "JsonListStruct", DisplayName = "从JSON数组结构体批量生成矢量几何(可选桥接)"))
	static int32 SpawnBatchFromJsonStruct(
		const UObject* WorldContextObject,
		const int32& JsonListStruct,
		TArray<FGuid>& OutItemIds,
		FString& OutError);

	/**
	 * 蓝图可选桥接：直接接入 FJsonLibraryObject、FJsonObjectWrapper 或任意自定义 USTRUCT 按 FGuid 原地热更新已有图元。
	 */
	UFUNCTION(BlueprintCallable, CustomThunk, Category = "RVD|JSON|Bridge", meta = (WorldContext = "WorldContextObject", CustomStructureParam = "JsonStruct", DisplayName = "用JSON结构体热更新已有图元(可选桥接)"))
	static bool UpdateItemFromJsonStruct(
		const UObject* WorldContextObject,
		FGuid ItemId,
		const int32& JsonStruct,
		FString& OutError);

	/**
	 * 蓝图可选桥接工具：从 FJsonLibraryObject / FJsonLibraryList / FJsonLibraryValue / FJsonObjectWrapper / 任意 USTRUCT 自动提取标准 JSON 字符串。
	 */
	UFUNCTION(BlueprintPure, CustomThunk, Category = "RVD|JSON|Bridge", meta = (CustomStructureParam = "JsonStruct", DisplayName = "从JSON结构体提取标准JSON字符串(可选桥接)"))
	static bool ExtractJsonStringFromStruct(
		const int32& JsonStruct,
		FString& OutJsonString,
		FString& OutError);

	DECLARE_FUNCTION(execSpawnFromJsonStruct);
	DECLARE_FUNCTION(execSpawnBatchFromJsonStruct);
	DECLARE_FUNCTION(execUpdateItemFromJsonStruct);
	DECLARE_FUNCTION(execExtractJsonStringFromStruct);

	// ==================== 3. 纯 C++ 原生 FJsonObject 零拷贝重载 & 泛用结构体桥接模板 ====================

	/** C++ 零拷贝接口：直接传入引擎原生 TSharedPtr<FJsonObject> 生成图元，免去 FString 往返 */
	static bool SpawnFromJsonObject(
		const UObject* WorldContextObject,
		const TSharedPtr<FJsonObject>& RootObj,
		FGuid& OutItemId,
		FString& OutError);

	/** C++ 零拷贝接口：直接传入引擎原生 TSharedPtr<FJsonObject> 原地热更新已有图元 */
	static bool UpdateItemFromJsonObject(
		const UObject* WorldContextObject,
		FGuid ItemId,
		const TSharedPtr<FJsonObject>& RootObj,
		FString& OutError);

	/** C++ 反射桥接核心：按 UScriptStruct 自动识别 JsonLibrary / FJsonObjectWrapper / 普通 USTRUCT 并提取 JSON 字符串 */
	static bool ExtractJsonStringFromUStruct(
		const UScriptStruct* StructDef,
		const void* StructPtr,
		FString& OutJsonString,
		FString& OutError);

	/** C++ 零依赖反射桥接：按 UScriptStruct + 指针直接生成单图元（对 FJsonObjectWrapper 自动走零拷贝快路径） */
	static bool SpawnFromUStruct(
		const UObject* WorldContextObject,
		const UScriptStruct* StructDef,
		const void* StructPtr,
		FGuid& OutItemId,
		FString& OutError);

	/** C++ 零依赖反射桥接：按 UScriptStruct + 指针批量生成图元 */
	static int32 SpawnBatchFromUStruct(
		const UObject* WorldContextObject,
		const UScriptStruct* StructDef,
		const void* StructPtr,
		TArray<FGuid>& OutItemIds,
		FString& OutError);

	/** C++ 零依赖反射桥接：按 UScriptStruct + 指针原地热更新图元 */
	static bool UpdateItemFromUStruct(
		const UObject* WorldContextObject,
		FGuid ItemId,
		const UScriptStruct* StructDef,
		const void* StructPtr,
		FString& OutError);

	/** C++ 便捷模板：可直接传 FJsonLibraryObject / FJsonObjectWrapper / 自定义 USTRUCT 零修改调用 */
	template <typename TStruct>
	static bool SpawnFromStruct(
		const UObject* WorldContextObject,
		const TStruct& InStruct,
		FGuid& OutItemId,
		FString& OutError)
	{
		return SpawnFromUStruct(WorldContextObject, TStruct::StaticStruct(), &InStruct, OutItemId, OutError);
	}

	/** C++ 便捷模板：可直接传 FJsonLibraryList / 含 items 字段的 USTRUCT 批量生成 */
	template <typename TStruct>
	static int32 SpawnBatchFromStruct(
		const UObject* WorldContextObject,
		const TStruct& InListStruct,
		TArray<FGuid>& OutItemIds,
		FString& OutError)
	{
		return SpawnBatchFromUStruct(WorldContextObject, TStruct::StaticStruct(), &InListStruct, OutItemIds, OutError);
	}

	/** C++ 便捷模板：可直接传 FJsonLibraryObject / FJsonObjectWrapper / 自定义 USTRUCT 热更新 */
	template <typename TStruct>
	static bool UpdateItemFromStruct(
		const UObject* WorldContextObject,
		const FGuid ItemId,
		const TStruct& InStruct,
		FString& OutError)
	{
		return UpdateItemFromUStruct(WorldContextObject, ItemId, TStruct::StaticStruct(), &InStruct, OutError);
	}
};
