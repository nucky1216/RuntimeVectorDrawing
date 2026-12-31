// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RVDTypes.h"
#include "RVDMaterialPresetLibrary.generated.h"

class ARVDVectorShapeActor;
class UDataTable;

/**
 * 通用材质预设 DataTable 关键字检索与应用函数库：
 * - 默认加载插件内置 /RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets，亦可传入项目自定义 DataTable；
 * - 支持通过 RowName / 语义键精确查找，或通过中英文关键字模糊检索（匹配 PresetKey / DisplayName / Keywords / Description）；
 * - 支持一键将匹配预设（材质 + 推荐配色/发光/透明度/动效速度/纹样缩放）自动套用到 ARVDVectorShapeActor 对应槽位。
 */
UCLASS()
class RUNTIMEVECTORDRAWING_API URVDMaterialPresetLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	static constexpr const TCHAR* DefaultPresetTablePath = TEXT("/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets.DT_RVD_MaterialPresets");

	/** 加载插件内置默认材质预设 DataTable（/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets） */
	UFUNCTION(BlueprintPure, Category = "RVD|Materials", meta = (DisplayName = "获取内置材质预设DataTable"))
	static UDataTable* GetDefaultMaterialPresetTable();

	/** 按精确 RowName / PresetKey 查找材质预设 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Materials", meta = (DisplayName = "按Key查找材质预设"))
	static bool FindMaterialPresetByKey(
		FName PresetKey,
		FRVDMaterialPresetRow& OutPreset,
		UDataTable* OptionalPresetTable = nullptr);

	/**
	 * 按中英文关键字模糊检索材质预设（空关键字返回该分类下全部预设）：
	 * - 支持空格分隔多关键字（全部命中才返回）；
	 * - FilterByCategory 为 false 时跨全部分类检索。
	 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Materials", meta = (DisplayName = "按关键字搜索材质预设"))
	static void SearchMaterialPresetsByKeyword(
		const FString& KeywordQuery,
		bool bFilterByCategory,
		ERVDMaterialCategory CategoryFilter,
		TArray<FRVDMaterialPresetRow>& OutMatches,
		UDataTable* OptionalPresetTable = nullptr);

	/** 将一条材质预设应用到目标 ARVDVectorShapeActor（自动按预设分类填充对应材质与推荐配色参数并立即重建） */
	UFUNCTION(BlueprintCallable, Category = "RVD|Materials", meta = (DisplayName = "将材质预设应用到矢量图形Actor"))
	static bool ApplyMaterialPresetToShapeActor(
		ARVDVectorShapeActor* TargetActor,
		const FRVDMaterialPresetRow& Preset,
		bool bApplyRecommendedParams = true);

	/** 按关键字（支持 RowName 精确命中或首条模糊命中）直接为 ARVDVectorShapeActor 换肤并重建 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Materials", meta = (DisplayName = "按关键字为矢量图形Actor应用材质预设"))
	static bool ApplyMaterialPresetByKeywordToShapeActor(
		ARVDVectorShapeActor* TargetActor,
		const FString& KeywordOrKey,
		UDataTable* OptionalPresetTable = nullptr,
		bool bApplyRecommendedParams = true);
};
