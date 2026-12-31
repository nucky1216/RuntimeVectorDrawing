// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RVDStaticMeshBaker.generated.h"

class ARVDVectorShapeActor;
class UStaticMesh;

/**
 * 编辑器态矢量网格烘焙器（参考 Simple Path Tracer StaticMesh Bake）：
 * 将任意 ARVDVectorShapeActor（条带 / 3D管道 / 多边形围墙 / 圆形雷达围栏）完整保留 UV0、UV1、顶点色与多材质槽烘焙为标准 UStaticMesh 资产。
 */
UCLASS()
class RUNTIMEVECTORDRAWINGEDITOR_API URVDStaticMeshBaker : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * 将指定 ARVDVectorShapeActor 的全部活跃网格段烘焙为标准 UStaticMesh。
	 * @param SourceActor 源矢量图形 Actor
	 * @param TargetPackagePath 目标资产包路径（如 "/Game/RVD_Baked/SM_MyPath"，留空自动按 Actor 名称生成）
	 * @param bSavePackageToDisk 是否同时保存到磁盘 .uasset（自动化测试可设 false 仅在内存验证）
	 * @param OutError 失败时输出结构化原因
	 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Editor|Bake", meta = (DisplayName = "将矢量图形烘焙为StaticMesh资产"))
	static UStaticMesh* BakeShapeActorToStaticMesh(
		ARVDVectorShapeActor* SourceActor,
		const FString& TargetPackagePath,
		bool bSavePackageToDisk,
		FString& OutError);
};
