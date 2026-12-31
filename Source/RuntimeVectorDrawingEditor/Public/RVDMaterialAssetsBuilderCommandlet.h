// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "RVDMaterialAssetsBuilderCommandlet.generated.h"

/**
 * 纯 Editor 程序化材质与预设表构建 Commandlet：
 * 参考项目 Content/PathTracer 与 Content/MapBorderCollection 材质体系（BLEND_Translucent + MSM_Unlit + MTP_AfterDOF +
 * 能量守恒防闪烁 + fwidth 远景抗锯齿低通），在插件内容目录生成 16 套零外部依赖自包含材质资产
 * 以及 1 张关键字检索 DataTable 预设表（/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets）：
 *   [条带类]
 *     1. M_RVD_RibbonFlow                  （标准流光箭头/虚线/圆点/实线）
 *     2. M_RVD_RibbonFlow_ThroughWall      （透视穿墙版条带）
 *     3. M_RVD_RibbonFlow_LaserPulse       （激光双轨核心流光）
 *     4. M_RVD_RibbonFlow_WarningChevron   （高警示双尖头警戒带）
 *   [3D管道类]
 *     5. M_RVD_PipeEnergy                  （Fresnel 能量脉冲管道）
 *     6. M_RVD_PipeEnergy_Helix            （双螺旋 DNA 流光管道）
 *   [区域填充类]
 *     7. M_RVD_PolygonZone                 （科技抗锯齿细网格面）
 *     8. M_RVD_PolygonZone_RadarSweep      （极坐标同心距圈+旋转雷达扫描面）
 *   [3D围墙/光幕类 — 全系内置 UV1 多边形拐角垂直光柱着色]
 *     9. M_RVD_PolygonWall                 （全息光柱围栏幕墙）
 *    10. M_RVD_PolygonWall_HexShield       （蜂窝六边形能量护盾墙+拐角光柱）
 *    11. M_RVD_PolygonWall_HazardStripe    （45° 斜向警示光幕+拐角光柱）
 *    12. M_RVD_PolygonWall_CrossGrid       （双层视差科技网格墙+拐角光柱）
 *    13. M_RVD_PolygonWall_FogDotMatrix    （柔雾波点边界幕+拐角光柱）
 *    14. M_RVD_PolygonWall_EnergyCurtain   （垂直能量光柱幕帘+拐角光柱）
 *    15. M_RVD_PolygonWall_CityBoundary    （智慧城市光针边界：粗亮霓虹底带+纯净玻璃幕+腰部上沿细线+刺破上沿的拐角垂直光针与柔光柱）
 *   [POI类]
 *    16. M_RVD_POIPulseRing                （SDF 脉冲雷达波纹圆环）
 *   [材质预设 DataTable]
 *    - /RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets（20 行中英文关键字索引预设）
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

	/** 重建并保存插件全部 16 套内置材质资产及关键字 DataTable 预设表（可供 Commandlet 与编辑器调试台复用） */
	static bool RebuildAllBuiltInMaterials(int32* OutSavedCount = nullptr);
};
