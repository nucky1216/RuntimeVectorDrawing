// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "RVDMaterialAssetsBuilderCommandlet.generated.h"

/**
 * 纯 Editor 程序化材质构建 Commandlet：
 * 参考项目 Content/PathTracer 材质体系（BLEND_Translucent + MSM_Unlit + EyeAdaptationInverse +
 * 流动箭头虚线 / ThroughWall 透视 / 3D Fresnel 能量管壁 / 半透网格面 / SDF 脉冲雷达波纹环），
 * 在插件自身内容目录 /RuntimeVectorDrawing/Materials/ 下生成 5 个零外部依赖的自包含材质资产：
 *   1. M_RVD_RibbonFlow
 *   2. M_RVD_RibbonFlow_ThroughWall
 *   3. M_RVD_PipeEnergy
 *   4. M_RVD_PolygonZone
 *   5. M_RVD_POIPulseRing
 *
 * 运行命令：
 *   UnrealEditor-Cmd.exe <Project.uproject> -run=RVDMaterialAssetsBuilder -unattended -nop4 -nosplash
 */
UCLASS()
class RUNTIMEVECTORDRAWINGEDITOR_API URVDMaterialAssetsBuilderCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	URVDMaterialAssetsBuilderCommandlet();
	virtual int32 Main(const FString& Params) override;
};
