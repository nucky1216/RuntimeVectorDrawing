// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "RVDMaterialAssetsBuilderCommandlet.generated.h"

/**
 * 纯 Editor 程序化材质构建 Commandlet：
 * 参考项目 Content/PathTracer 与 Content/MapBorderCollection 材质体系（BLEND_Translucent + MSM_Unlit + MTP_AfterDOF +
 * 能量守恒流光箭头/虚线 / ThroughWall 透视 / 3D Fresnel 能量管壁 / 半透网格面 / 5 套多边形围墙示例材质 / SDF 脉冲雷达波纹环），
 * 在插件自身内容目录 /RuntimeVectorDrawing/Materials/ 下生成 10 套零外部依赖的自包含材质资产：
 *   1. M_RVD_RibbonFlow
 *   2. M_RVD_RibbonFlow_ThroughWall
 *   3. M_RVD_PipeEnergy
 *   4. M_RVD_PolygonZone
 *   5. M_RVD_PolygonWall              （全息渐变扫描幕）
 *   6. M_RVD_PolygonWall_HexShield    （蜂窝六边形能量护盾墙）
 *   7. M_RVD_PolygonWall_HazardStripe （斜向警示光幕）
 *   8. M_RVD_PolygonWall_CrossGrid    （双层视差科技网格墙）
 *   9. M_RVD_PolygonWall_FogDotMatrix （柔雾波点边界幕）
 *  10. M_RVD_POIPulseRing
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

	/** 重建并保存插件全部 10 套内置材质资产（可供 Commandlet 与编辑器调试台直接复用） */
	static bool RebuildAllBuiltInMaterials(int32* OutSavedCount = nullptr);
};
