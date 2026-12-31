// Copyright Epic Games, Inc. All Rights Reserved.

#include "SRVDPreviewStudioPanel.h"

#include "Components/SplineComponent.h"
#include "Editor.h"
#include "EditorViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/PlatformApplicationMisc.h"
#include "IDetailsView.h"
#include "LevelEditorViewport.h"
#include "Modules/ModuleManager.h"
#include "PropertyEditorModule.h"
#include "RVDJsonBlueprintLibrary.h"
#include "RVDMaterialAssetsBuilderCommandlet.h"
#include "RVDMaterialPresetLibrary.h"
#include "RVDPOIActor.h"
#include "RVDPrimitivesComponent.h"
#include "RVDStaticMeshBaker.h"
#include "RVDVectorShapeActor.h"
#include "ScopedTransaction.h"
#include "Selection.h"
#include "Styling/AppStyle.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "SRVDPreviewStudioPanel"

namespace RVDStudioInternal
{
	static bool IsInspectableRVDActor(const AActor* Actor)
	{
		if (!IsValid(Actor))
		{
			return false;
		}
		return Actor->IsA<ARVDVectorShapeActor>()
			|| Actor->IsA<ARVDPOIActor>()
			|| Actor->FindComponentByClass<URVDVectorMeshComponent>() != nullptr;
	}

	static FString GetCategoryShortLabel(const ERVDMaterialCategory Category)
	{
		switch (Category)
		{
		case ERVDMaterialCategory::Ribbon:     return TEXT("条带");
		case ERVDMaterialCategory::Pipe:       return TEXT("管道");
		case ERVDMaterialCategory::ZoneFill:   return TEXT("底面");
		case ERVDMaterialCategory::Wall:       return TEXT("围墙");
		case ERVDMaterialCategory::POI:        return TEXT("POI");
		default:                               return TEXT("通用");
		}
	}
}

void SRVDPreviewStudioPanel::Construct(const FArguments& InArgs)
{
	FPropertyEditorModule& PropertyEditorModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>(TEXT("PropertyEditor"));
	FDetailsViewArgs DetailsArgs;
	DetailsArgs.bUpdatesFromSelection = false;
	DetailsArgs.bLockable = false;
	DetailsArgs.bAllowSearch = true;
	DetailsArgs.NameAreaSettings = FDetailsViewArgs::ObjectsUseNameArea;
	DetailsArgs.bHideSelectionTip = true;
	DetailsArgs.bShowOptions = true;
	DetailsView = PropertyEditorModule.CreateDetailView(DetailsArgs);

	SelectionChangedHandle = USelection::SelectionChangedEvent.AddRaw(this, &SRVDPreviewStudioPanel::HandleEditorSelectionChanged);
	ObjectPropertyChangedHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddRaw(this, &SRVDPreviewStudioPanel::HandleObjectPropertyChanged);

	auto MakeToolButton = [](const FText& Label, const FText& Tooltip, FOnClicked OnClickedDelegate, TAttribute<bool> IsEnabledAttr = true) -> TSharedRef<SWidget>
	{
		return SNew(SButton)
			.Text(Label)
			.ToolTipText(Tooltip)
			.IsEnabled(IsEnabledAttr)
			.ContentPadding(FMargin(8.0f, 4.0f))
			.OnClicked(OnClickedDelegate);
	};

	ChildSlot
	[
		SNew(SVerticalBox)

		// 1. 顶部操作区：生成与视口控制
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(6.0f, 6.0f, 6.0f, 3.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
			.Padding(6.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("CreateHeader", "快速生成 / 视口控制（自动在当前相机前方地面落点并开启实时调参）"))
					.Font(FAppStyle::GetFontStyle(TEXT("DetailsView.CategoryFontStyle")))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(SWrapBox)
					.UseAllottedSize(true)
					.InnerSlotPadding(FVector2D(4.0f, 4.0f))

					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnSpawnRibbon", "+ 条带线预览"),
							LOCTEXT("TipSpawnRibbon", "在当前编辑器视口前方生成一个无折叠宽条带线预览 Actor"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnSpawnOrFocusShapeClicked, ERVDPrimitiveType::Ribbon))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnSpawnPipe", "+ 3D管道预览"),
							LOCTEXT("TipSpawnPipe", "在当前编辑器视口前方生成一个防扭转 3D 管道预览 Actor"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnSpawnOrFocusShapeClicked, ERVDPrimitiveType::Pipe))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnSpawnPolygon", "+ 围栏多边形预览"),
							LOCTEXT("TipSpawnPolygon", "在当前编辑器视口前方生成一个带全息围墙与顶盖的 3D 多边形预览 Actor"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnSpawnOrFocusShapeClicked, ERVDPrimitiveType::Polygon))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnSpawnCircle", "+ 圆形/椭圆预览"),
							LOCTEXT("TipSpawnCircle", "在当前编辑器视口前方生成一个带极坐标雷达扫描与能量围墙的圆形/椭圆预览 Actor"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnSpawnOrFocusShapeClicked, ERVDPrimitiveType::CircleEllipse))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnSpawnPOI", "+ POI点位预览"),
							LOCTEXT("TipSpawnPOI", "在当前编辑器视口前方生成一个带 3D 标牌与脉冲波纹盘的 POI 预览 Actor"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnSpawnOrFocusPOIClicked))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnFocus", "聚焦镜头"),
							LOCTEXT("TipFocus", "将当前编辑器主视口镜头平滑聚焦到正在调试的图元 Actor"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnFocusTargetClicked))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnRealtime", "开启视口实时动效"),
							LOCTEXT("TipRealtime", "开启全部关卡视口 Realtime 刷新，确保非 PIE 下可实时观察流光与脉冲动画"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnEnableViewportRealtimeClicked))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnCopyJson", "复制JSON示例"),
							LOCTEXT("TipCopyJson", "按当前调试图元类型复制标准 JSON 生成示例到剪贴板"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnCopyExampleJsonClicked))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnRebakeMat", "重烘焙27材质+预设表"),
							LOCTEXT("TipRebakeMat", "重新生成并保存插件全部 27 套内置材质（15套条带 + 2套管道 + 2套区域 + 7套围墙 + 1套POI）与 38 行关键字 DataTable"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnRebuildAllBuiltInMaterialsClicked))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnBakeStaticMesh", "烘焙为StaticMesh"),
							LOCTEXT("TipBakeStaticMesh", "将当前选中的 RVD 矢量图形完整保留 UV0/UV1/顶点色与多材质槽烘焙为标准 UStaticMesh 资产到 /Game/RVD_BakedMeshes/"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnBakeShapeToStaticMeshClicked),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(
							LOCTEXT("BtnClearPreview", "清理全部预览Actor"),
							LOCTEXT("TipClearPreview", "一键删除当前关卡中所有带有 RVD_EditorPreview 标签的临时预览 Actor（支持 Ctrl+Z 撤销）"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnClearEditorPreviewActorsClicked))
					]
				]
			]
		]

		// 2. 快捷几何与样式预设区
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(6.0f, 3.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
			.Padding(6.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("PresetHeader", "快捷几何验收预设 / 线型 / 围墙光幕与墙角光柱快切（未选中时自动新建预览Actor）"))
					.Font(FAppStyle::GetFontStyle(TEXT("DetailsView.CategoryFontStyle")))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SNew(SWrapBox)
					.UseAllottedSize(true)
					.InnerSlotPadding(FVector2D(4.0f, 4.0f))

					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("Pre90", "90°直角急弯"), LOCTEXT("TipPre90", "应用 90° L 形宽条带测试预设"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::RightAngle90))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PreHairpin", "30°发卡弯(防折叠)"), LOCTEXT("TipPreHairpin", "应用 30° 锐角极限宽度发卡弯，验证无折叠穿模重构"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::Hairpin30))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PreSCurve", "S形曲线"), LOCTEXT("TipPreSCurve", "应用平滑 Spline S 形弯道测试预设"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::SCurveSmooth))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PreLoop", "闭合环"), LOCTEXT("TipPreLoop", "应用首尾闭合环形虚线赛道测试预设"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::ClosedLoopTrack))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PreFig8", "自交8字面"), LOCTEXT("TipPreFig8", "应用自交蝴蝶结 8 字多边形，验证 Clipper2 自交净化"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::SelfIntersectingFigure8))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PreWall", "3D围栏+顶盖"), LOCTEXT("TipPreWall", "应用带垂直光幕围墙、顶点光束与顶盖的 3D 多边形柱体预设"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::HologramWallWithCap))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PreCircleRadar", "圆形雷达区"), LOCTEXT("TipPreCircleRadar", "应用极坐标旋转雷达扫描面 + 光柱幕帘围墙 + 中心光束预设"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::CircleRadarZone))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PreEllipseFence", "椭圆能量围栏"), LOCTEXT("TipPreEllipseFence", "应用带旋转角的椭圆形六边护盾围墙 + 轴端点竖向光束预设"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPresetClicked, ERVDEditorShapePreset::EllipseEnergyFence))
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SNew(SWrapBox)
					.UseAllottedSize(true)
					.InnerSlotPadding(FVector2D(4.0f, 4.0f))

					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PatFlow", "线型:流光箭头"), LOCTEXT("TipPatFlow", "切换当前条带为正向流光箭头图案"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonPatternClicked, ERVDRibbonPatternMode::FlowChevron),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PatDash", "线型:矩形虚线"), LOCTEXT("TipPatDash", "切换当前条带为矩形虚线段"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonPatternClicked, ERVDRibbonPatternMode::Dashed),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PatDot", "线型:圆点虚线"), LOCTEXT("TipPatDot", "切换当前条带为圆点/胶囊虚点线"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonPatternClicked, ERVDRibbonPatternMode::Dotted),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PatSolid", "线型:纯实线带"), LOCTEXT("TipPatSolid", "切换当前条带为均匀发光纯实线带"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonPatternClicked, ERVDRibbonPatternMode::Solid),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("PatThroughWall", "切换透视穿墙"), LOCTEXT("TipPatThroughWall", "切换当前条带是否启用 ThroughWall 透视显示"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnToggleThroughWallClicked),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibNeon", "条带:霓虹电弧"), LOCTEXT("TipRibNeon", "参考 PathTracer：切换为纯白核心+彩色光晕霓虹发光带"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::NeonGlowCore))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibComet", "条带:彗星脉冲"), LOCTEXT("TipRibComet", "参考 PathTracer：切换为细导线+高速彗星光团巡航线"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::CometEnergyPulse))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibNodes", "条带:拐点信标"), LOCTEXT("TipRibNodes", "参考 PathTracer CornerPointsWithLine：纯 UV1 拐点发光环+连线"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::CornerNodesConnector))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibDashDot", "条带:战术点划"), LOCTEXT("TipRibDashDot", "参考 PathTracer：经典 — · — · 长短点划线"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::DashDotTactical))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibSymbol", "条带:空心符号阵"), LOCTEXT("TipRibSymbol", "参考 PathTracer：空心圆环○ / 菱形◇ / 方框□ / 圆珠● 符号阵列"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::HollowSymbolTrail))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibSlimArrow", "条带:纤细箭头"), LOCTEXT("TipRibSlimArrow", "参考 PathTracer：纤细带杆矢量小箭头 → 阵列"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::SlimArrowTrail))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibHollow", "条带:空心双边"), LOCTEXT("TipRibHollow", "复刻 Simple Path Tracer：空心双边轮廓线 + 燕尾箭头"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::HollowDoubleOutline))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibOccluded", "条带:遮挡变色"), LOCTEXT("TipRibOccluded", "复刻 Simple Path Tracer：前景实线，被柱体/建筑遮挡自动变为异色透视虚线"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::ShadedOccludedXRay))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibTicks", "条带:横向刻度"), LOCTEXT("TipRibTicks", "复刻 Simple Path Tracer：横向刻度短杠 / ×交叉 / +十字 / 铁道枕木 + 纯着色器起止端标"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::TransverseTicks))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibCyberHex", "条带:赛博蜂窝"), LOCTEXT("TipRibCyberHex", "概念图1复刻：绯红裂变双框六边形蜂窝 + 闪烁LED点阵 + 边缘激光彗星丝"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::CyberHexStream))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibHoloData", "条带:全息数据幕"), LOCTEXT("TipRibHoloData", "概念图2复刻：3层半透玻璃HUD数据卡 + 警示红条 + 炽热流金银白光轨（绝配立式丝带）"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked, ERVDRibbonMaterialStyle::HoloDataStream))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("RibOrientation", "切换立式/3D爬墙"), LOCTEXT("TipRibOrientation", "在 贴地水平 -> 立式垂直悬浮丝带 -> 3D表面贴合爬墙 之间循环切换"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnCycleRibbonOrientationClicked),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("BtnToggleBeams", "切换多边形墙角光柱"), LOCTEXT("TipToggleBeams", "一键开关多边形围墙材质上的拐角垂直光柱（仅作用于多边形墙面，不在线/点上实例几何）"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnTogglePolygonCornerBeamsClicked),
							TAttribute<bool>::CreateSP(this, &SRVDPreviewStudioPanel::HasActiveShapeActor))
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(SWrapBox)
					.UseAllottedSize(true)
					.InnerSlotPadding(FVector2D(4.0f, 4.0f))

					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("WallHolo", "墙体:全息扫描"), LOCTEXT("TipWallHolo", "切换围墙为内置全息渐变扫描幕 (M_RVD_PolygonWall)"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked, ERVDPolygonWallStyle::HologramScan))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("WallHex", "墙体:六边护盾"), LOCTEXT("TipWallHex", "切换围墙为内置蜂窝六边形能量护盾墙 (M_RVD_PolygonWall_HexShield)"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked, ERVDPolygonWallStyle::HexEnergyShield))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("WallHazard", "墙体:警示斜纹"), LOCTEXT("TipWallHazard", "切换围墙为内置 45° 斜向警示光幕 (M_RVD_PolygonWall_HazardStripe)"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked, ERVDPolygonWallStyle::HazardStripe))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("WallCross", "墙体:双层网格"), LOCTEXT("TipWallCross", "切换围墙为内置双层视差科技网格墙 (M_RVD_PolygonWall_CrossGrid)"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked, ERVDPolygonWallStyle::DualLayerCrossGrid))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("WallFog", "墙体:柔雾点阵"), LOCTEXT("TipWallFog", "切换围墙为内置柔雾波点矩阵边界幕 (M_RVD_PolygonWall_FogDotMatrix)"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked, ERVDPolygonWallStyle::FogDotMatrix))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("WallCurtain", "墙体:光柱幕帘"), LOCTEXT("TipWallCurtain", "切换围墙为内置垂直能量光柱幕帘 (M_RVD_PolygonWall_EnergyCurtain)"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked, ERVDPolygonWallStyle::EnergyCurtain))
					]
					+ SWrapBox::Slot()
					[
						MakeToolButton(LOCTEXT("WallCity", "墙体:城市光针(复刻)"), LOCTEXT("TipWallCity", "1:1 复刻智慧城市光针边界：粗亮霓虹底边 + 纯净玻璃幕 + 腰部上沿细线 + 刺破上沿的拐角光针 (M_RVD_PolygonWall_CityBoundary)"),
							FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked, ERVDPolygonWallStyle::SmartCityBoundary))
					]
				]
			]
		]

		// 2.5 材质预设 DataTable 关键字检索与一键套用区
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(6.0f, 3.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
			.Padding(6.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(0.0f, 0.0f, 8.0f, 0.0f)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("MatSearchLabel", "材质预设表检索 (DT_RVD_MaterialPresets):"))
						.Font(FAppStyle::GetFontStyle(TEXT("DetailsView.CategoryFontStyle")))
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.0f)
					[
						SNew(SEditableTextBox)
						.HintText(LOCTEXT("MatSearchHint", "输入中英文关键字过滤（如：雷达 / 蜂窝 / 激光 / 警示 / 螺旋 / 光束 / 幕帘 / 虚线），点击下方标签一键换肤"))
						.OnTextChanged(this, &SRVDPreviewStudioPanel::OnMaterialSearchTextChanged)
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(SBox)
					.MaxDesiredHeight(84.0f)
					[
						SNew(SScrollBox)
						+ SScrollBox::Slot()
						[
							SAssignNew(MaterialPresetButtonsBox, SWrapBox)
							.UseAllottedSize(true)
							.InnerSlotPadding(FVector2D(4.0f, 3.0f))
						]
					]
				]
			]
		]

		// 3. 实时诊断信息栏
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(6.0f, 3.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.DarkGroupBorder")))
			.Padding(8.0f, 6.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock)
					.Text(this, &SRVDPreviewStudioPanel::GetActiveTargetTitleText)
					.Font(FAppStyle::GetFontStyle(TEXT("DetailsView.CategoryFontStyle")))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 3.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock)
					.Text(this, &SRVDPreviewStudioPanel::GetDiagnosticsSummaryText)
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 2.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock)
					.Text(this, &SRVDPreviewStudioPanel::GetFeedbackBannerText)
					.ColorAndOpacity(FSlateColor(FLinearColor(0.55f, 0.85f, 1.0f, 1.0f)))
					.AutoWrapText(true)
				]
			]
		]

		// 4. 底部主区域：原生 Details 属性实时调试器
		+ SVerticalBox::Slot()
		.FillHeight(1.0f)
		.Padding(6.0f, 3.0f, 6.0f, 6.0f)
		[
			DetailsView.IsValid() ? DetailsView.ToSharedRef() : StaticCastSharedRef<SWidget>(SNullWidget::NullWidget)
		]
	];

	RefreshMaterialPresetButtons();
	SyncFromEditorSelection();
}

SRVDPreviewStudioPanel::~SRVDPreviewStudioPanel()
{
	if (SelectionChangedHandle.IsValid())
	{
		USelection::SelectionChangedEvent.Remove(SelectionChangedHandle);
		SelectionChangedHandle.Reset();
	}
	if (ObjectPropertyChangedHandle.IsValid())
	{
		FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(ObjectPropertyChangedHandle);
		ObjectPropertyChangedHandle.Reset();
	}
}

UWorld* SRVDPreviewStudioPanel::GetEditorWorld() const
{
	return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
}

FVector SRVDPreviewStudioPanel::ComputeSafeSpawnLocationInFrontOfCamera() const
{
	UWorld* World = GetEditorWorld();
	if (GCurrentLevelEditingViewportClient && World)
	{
		const FVector CamLoc = GCurrentLevelEditingViewportClient->GetViewLocation();
		const FVector CamFwd = GCurrentLevelEditingViewportClient->GetViewRotation().Vector();
		const FVector TraceEnd = CamLoc + CamFwd * 6000.0;

		FHitResult Hit;
		FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(RVDStudioSpawnTrace), false);
		if (World->LineTraceSingleByChannel(Hit, CamLoc, TraceEnd, ECC_Visibility, QueryParams))
		{
			return Hit.ImpactPoint + FVector(0.0, 0.0, 5.0);
		}

		if (FMath::Abs(CamFwd.Z) > 0.05)
		{
			const double T = (0.0 - CamLoc.Z) / CamFwd.Z;
			if (T > 200.0 && T < 4500.0)
			{
				return CamLoc + CamFwd * T;
			}
		}
		return CamLoc + CamFwd * 1200.0;
	}
	return FVector::ZeroVector;
}

ARVDVectorShapeActor* SRVDPreviewStudioPanel::GetActiveShapeActor() const
{
	return Cast<ARVDVectorShapeActor>(InspectedActor.Get());
}

ARVDPOIActor* SRVDPreviewStudioPanel::GetActivePOIActor() const
{
	return Cast<ARVDPOIActor>(InspectedActor.Get());
}

bool SRVDPreviewStudioPanel::HasActiveShapeActor() const
{
	return IsValid(GetActiveShapeActor());
}

void SRVDPreviewStudioPanel::SelectAndInspectActor(AActor* TargetActor, const bool bFocusCamera)
{
	InspectedActor = TargetActor;
	if (DetailsView.IsValid())
	{
		DetailsView->SetObject(TargetActor);
	}

	if (GEditor && IsValid(TargetActor))
	{
		GEditor->SelectNone(false, true, false);
		GEditor->SelectActor(TargetActor, true, true, true);
		if (bFocusCamera)
		{
			GEditor->MoveViewportCamerasToActor(*TargetActor, false);
		}
	}
}

void SRVDPreviewStudioPanel::SyncFromEditorSelection()
{
	if (!GEditor)
	{
		return;
	}

	AActor* FoundActor = nullptr;
	if (USelection* SelectedActors = GEditor->GetSelectedActors())
	{
		for (FSelectionIterator It(*SelectedActors); It; ++It)
		{
			if (AActor* Actor = Cast<AActor>(*It))
			{
				if (RVDStudioInternal::IsInspectableRVDActor(Actor))
				{
					FoundActor = Actor;
					break;
				}
			}
		}
	}

	if (FoundActor)
	{
		InspectedActor = FoundActor;
		if (DetailsView.IsValid())
		{
			DetailsView->SetObject(FoundActor);
		}
	}
	else if (!InspectedActor.IsValid() && DetailsView.IsValid())
	{
		DetailsView->SetObject(nullptr);
	}
}

FReply SRVDPreviewStudioPanel::OnSpawnOrFocusShapeClicked(const ERVDPrimitiveType ShapeType)
{
	UWorld* World = GetEditorWorld();
	if (!World)
	{
		SetStatusFeedback(TEXT("未找到有效的编辑器关卡世界。"));
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnSpawnRVDShape", "生成 RVD 编辑器预览图形"));
	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	const FVector SpawnLoc = ComputeSafeSpawnLocationInFrontOfCamera();
	ARVDVectorShapeActor* NewActor = World->SpawnActor<ARVDVectorShapeActor>(ARVDVectorShapeActor::StaticClass(), SpawnLoc, FRotator::ZeroRotator, SpawnParams);
	if (!IsValid(NewActor))
	{
		SetStatusFeedback(TEXT("生成 ARVDVectorShapeActor 失败。"));
		return FReply::Handled();
	}

	NewActor->Tags.AddUnique(ARVDVectorShapeActor::EditorPreviewActorTag);
	NewActor->SetFolderPath(FName(TEXT("RVD_EditorPreview")));

	if (ShapeType == ERVDPrimitiveType::Polygon)
	{
		NewActor->ApplyEditorPreset(ERVDEditorShapePreset::HologramWallWithCap);
		NewActor->SetActorLabel(TEXT("RVD_Preview_PolygonWall"));
	}
	else if (ShapeType == ERVDPrimitiveType::CircleEllipse)
	{
		NewActor->ApplyEditorPreset(ERVDEditorShapePreset::CircleRadarZone);
		NewActor->SetActorLabel(TEXT("RVD_Preview_CircleRadar"));
	}
	else if (ShapeType == ERVDPrimitiveType::Pipe)
	{
		NewActor->ApplyEditorPreset(ERVDEditorShapePreset::SCurveSmooth);
		NewActor->ShapeType = ERVDPrimitiveType::Pipe;
		NewActor->PipeStyle.RadiusCm = 36.0f;
		NewActor->RebuildShape();
		NewActor->SetActorLabel(TEXT("RVD_Preview_Pipe3D"));
	}
	else
	{
		NewActor->ApplyEditorPreset(ERVDEditorShapePreset::RightAngle90);
		NewActor->SetActorLabel(TEXT("RVD_Preview_Ribbon"));
	}

	SelectAndInspectActor(NewActor, true);
	SetStatusFeedback(FString::Printf(TEXT("已生成预览 Actor [%s]，下方 Details 面板已按当前类型隐藏无关参数。"), *NewActor->GetActorLabel()));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnSpawnOrFocusPOIClicked()
{
	UWorld* World = GetEditorWorld();
	if (!World)
	{
		SetStatusFeedback(TEXT("未找到有效的编辑器关卡世界。"));
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnSpawnRVDPOI", "生成 RVD 编辑器预览 POI"));
	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	const FVector SpawnLoc = ComputeSafeSpawnLocationInFrontOfCamera();
	ARVDPOIActor* NewPOI = World->SpawnActor<ARVDPOIActor>(ARVDPOIActor::StaticClass(), SpawnLoc, FRotator::ZeroRotator, SpawnParams);
	if (!IsValid(NewPOI))
	{
		SetStatusFeedback(TEXT("生成 ARVDPOIActor 失败。"));
		return FReply::Handled();
	}

	NewPOI->Tags.AddUnique(ARVDPOIActor::EditorPreviewActorTag);
	NewPOI->SetFolderPath(FName(TEXT("RVD_EditorPreview")));
	NewPOI->SetActorLabel(TEXT("RVD_Preview_POI"));
	NewPOI->POIStyle.Title = LOCTEXT("DefaultPreviewPOITitle", "示例 POI 标点");
	NewPOI->POIStyle.Subtitle = LOCTEXT("DefaultPreviewPOISub", "编辑器实时预览模式");
	NewPOI->bShowBadgePreviewInEditor = true;
	NewPOI->RefreshVisuals();

	SelectAndInspectActor(NewPOI, true);
	SetStatusFeedback(TEXT("已生成 POI 预览 Actor（编辑器视口已开启 3D 标牌实时预览）。"));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnApplyPresetClicked(const ERVDEditorShapePreset Preset)
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		const ERVDPrimitiveType DefaultType =
			(Preset == ERVDEditorShapePreset::CircleRadarZone || Preset == ERVDEditorShapePreset::EllipseEnergyFence)
			? ERVDPrimitiveType::CircleEllipse
			: ERVDPrimitiveType::Ribbon;
		OnSpawnOrFocusShapeClicked(DefaultType);
		ShapeActor = GetActiveShapeActor();
	}
	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnApplyRVDPreset", "应用 RVD 快捷测试预设"));
	ShapeActor->Modify();
	if (IsValid(ShapeActor->CenterSpline))
	{
		ShapeActor->CenterSpline->Modify();
	}
	ShapeActor->ApplyEditorPreset(Preset);
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	SetStatusFeedback(FString::Printf(TEXT("已应用测试预设：%s"), *ShapeActor->LastBuildStatus));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnApplyRibbonPatternClicked(const ERVDRibbonPatternMode PatternMode)
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnApplyRVDPattern", "切换 RVD 条带线型"));
	ShapeActor->Modify();
	ShapeActor->ShapeType = ERVDPrimitiveType::Ribbon;
	ShapeActor->RibbonStyle.PatternMode = PatternMode;
	ShapeActor->RebuildShape();
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	SetStatusFeedback(TEXT("已切换当前条带线型图案并刷新预览。"));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnApplyRibbonMaterialStyleClicked(const ERVDRibbonMaterialStyle MaterialStyle)
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		OnSpawnOrFocusShapeClicked(ERVDPrimitiveType::Ribbon);
		ShapeActor = GetActiveShapeActor();
	}
	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnApplyRVDRibbonMatStyle", "切换 RVD 条带 PathTracer 风格材质"));
	ShapeActor->Modify();
	if (ShapeActor->ShapeType != ERVDPrimitiveType::Ribbon)
	{
		ShapeActor->ApplyEditorPreset(ERVDEditorShapePreset::RightAngle90);
	}
	ShapeActor->RibbonStyle.CustomMaterial.Reset();
	ShapeActor->RibbonStyle.MaterialStyle = MaterialStyle;
	switch (MaterialStyle)
	{
	case ERVDRibbonMaterialStyle::NeonGlowCore:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(1.0f, 0.66f, 0.12f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.35f;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	case ERVDRibbonMaterialStyle::CometEnergyPulse:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(0.16f, 0.82f, 1.0f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.28f;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	case ERVDRibbonMaterialStyle::CornerNodesConnector:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(0.28f, 0.92f, 1.0f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.25f;
		ShapeActor->RibbonStyle.CornerFilletRadiusCm = 0.0f;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	case ERVDRibbonMaterialStyle::DashDotTactical:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(1.0f, 0.74f, 0.18f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.22f;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = true;
		break;
	case ERVDRibbonMaterialStyle::HollowSymbolTrail:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(1.0f, 0.76f, 0.22f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.24f;
		ShapeActor->RibbonStyle.PatternMode = ERVDRibbonPatternMode::FlowChevron;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	case ERVDRibbonMaterialStyle::SlimArrowTrail:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(1.0f, 0.80f, 0.28f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.24f;
		ShapeActor->RibbonStyle.PatternMode = ERVDRibbonPatternMode::FlowChevron;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	case ERVDRibbonMaterialStyle::HollowDoubleOutline:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(0.24f, 0.86f, 1.0f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.28f;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = true;
		ShapeActor->RibbonStyle.bSwallowtailArrowBase = true;
		break;
	case ERVDRibbonMaterialStyle::ShadedOccludedXRay:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(1.0f, 0.56f, 0.14f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.OccludedColor = FLinearColor(0.14f, 0.96f, 0.42f, 0.90f);
		ShapeActor->RibbonStyle.EmissiveStrength = 1.28f;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = true;
		break;
	case ERVDRibbonMaterialStyle::TransverseTicks:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(0.98f, 0.78f, 0.24f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.26f;
		ShapeActor->RibbonStyle.StartCapMark = ERVDRibbonEndCapMark::TBar;
		ShapeActor->RibbonStyle.EndCapMark = ERVDRibbonEndCapMark::CrossX;
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	case ERVDRibbonMaterialStyle::CyberHexStream:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(1.0f, 0.14f, 0.22f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.45f;
		ShapeActor->RibbonStyle.WidthCm = FMath::Max(ShapeActor->RibbonStyle.WidthCm, 220.0f);
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	case ERVDRibbonMaterialStyle::HoloDataStream:
		ShapeActor->RibbonStyle.StartColor = FLinearColor(1.0f, 0.92f, 0.82f, 1.0f);
		ShapeActor->RibbonStyle.EndColor = ShapeActor->RibbonStyle.StartColor;
		ShapeActor->RibbonStyle.EmissiveStrength = 1.40f;
		ShapeActor->RibbonStyle.OrientationMode = ERVDRibbonOrientationMode::VerticalUpright;
		ShapeActor->RibbonStyle.WidthCm = FMath::Max(ShapeActor->RibbonStyle.WidthCm, 220.0f);
		ShapeActor->RibbonStyle.bEnableEndArrowHead = false;
		break;
	default:
		break;
	}
	ShapeActor->RebuildShape();
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	SetStatusFeedback(FString::Printf(TEXT("已切换条带风格材质并刷新预览：%s"), *ShapeActor->LastBuildStatus));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnApplyPolygonWallStyleClicked(const ERVDPolygonWallStyle WallStyle)
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		OnSpawnOrFocusShapeClicked(ERVDPrimitiveType::Polygon);
		ShapeActor = GetActiveShapeActor();
	}
	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnApplyRVDWallStyle", "切换 RVD 围墙示例材质"));
	ShapeActor->Modify();

	FLinearColor WallCol(0.18f, 0.72f, 1.0f, 0.80f);
	switch (WallStyle)
	{
	case ERVDPolygonWallStyle::HazardStripe:       WallCol = FLinearColor(0.96f, 0.56f, 0.12f, 0.85f); break;
	case ERVDPolygonWallStyle::HexEnergyShield:    WallCol = FLinearColor(0.14f, 0.78f, 1.0f, 0.84f); break;
	case ERVDPolygonWallStyle::DualLayerCrossGrid: WallCol = FLinearColor(0.12f, 0.88f, 0.68f, 0.82f); break;
	case ERVDPolygonWallStyle::FogDotMatrix:       WallCol = FLinearColor(0.45f, 0.78f, 1.0f, 0.80f); break;
	case ERVDPolygonWallStyle::EnergyCurtain:      WallCol = FLinearColor(0.14f, 0.86f, 0.96f, 0.85f); break;
	case ERVDPolygonWallStyle::SmartCityBoundary:  WallCol = FLinearColor(0.10f, 0.78f, 1.0f, 0.92f); break;
	default: break;
	}

	if (ShapeActor->ShapeType == ERVDPrimitiveType::CircleEllipse)
	{
		if (ShapeActor->CircleStyle.WallHeightCm < 20.0f)
		{
			ShapeActor->CircleStyle.WallHeightCm = 240.0f;
		}
		ShapeActor->CircleStyle.WallMaterial.Reset();
		ShapeActor->CircleStyle.WallStyle = WallStyle;
		ShapeActor->CircleStyle.WallColor = WallCol;
	}
	else
	{
		if (ShapeActor->ShapeType != ERVDPrimitiveType::Polygon)
		{
			ShapeActor->ApplyEditorPreset(ERVDEditorShapePreset::HologramWallWithCap);
		}
		if (ShapeActor->PolygonStyle.WallHeightCm < 20.0f)
		{
			ShapeActor->PolygonStyle.WallHeightCm = 260.0f;
		}
		ShapeActor->PolygonStyle.WallMaterial.Reset();
		ShapeActor->PolygonStyle.WallStyle = WallStyle;
		ShapeActor->PolygonStyle.WallColor = WallCol;
		if (WallStyle == ERVDPolygonWallStyle::SmartCityBoundary)
		{
			ShapeActor->PolygonStyle.WallHeightCm = FMath::Max(ShapeActor->PolygonStyle.WallHeightCm, 380.0f);
			ShapeActor->PolygonStyle.bGenerateTopCap = false;
			ShapeActor->PolygonStyle.bDrawOutline = false;
			ShapeActor->PolygonStyle.WallScanSpeed = 1.15f;
			ShapeActor->PolygonStyle.bEnableCornerBeams = true;
			ShapeActor->PolygonStyle.CornerBeamStrength = 1.85f;
			ShapeActor->PolygonStyle.CornerBeamWidthCm = 42.0f;
		}
	}

	ShapeActor->RebuildShape();
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	SetStatusFeedback(FString::Printf(TEXT("已切换围墙示例材质并刷新预览：%s"), *ShapeActor->LastBuildStatus));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnToggleThroughWallClicked()
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnToggleRVDThroughWall", "切换 RVD 透视穿墙模式"));
	ShapeActor->Modify();
	ShapeActor->ShapeType = ERVDPrimitiveType::Ribbon;
	ShapeActor->RibbonStyle.bThroughWall = !ShapeActor->RibbonStyle.bThroughWall;
	ShapeActor->RebuildShape();
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	SetStatusFeedback(ShapeActor->RibbonStyle.bThroughWall ? TEXT("已启用 ThroughWall 透视穿墙材质。") : TEXT("已切回标准遮挡深度条带材质。"));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnCycleRibbonOrientationClicked()
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnCycleRVDRibbonOrient", "切换 RVD 条带空间展开朝向模式"));
	ShapeActor->Modify();
	ShapeActor->ShapeType = ERVDPrimitiveType::Ribbon;
	switch (ShapeActor->RibbonStyle.OrientationMode)
	{
	case ERVDRibbonOrientationMode::FlatGround:
		ShapeActor->RibbonStyle.OrientationMode = ERVDRibbonOrientationMode::VerticalUpright;
		break;
	case ERVDRibbonOrientationMode::VerticalUpright:
		ShapeActor->RibbonStyle.OrientationMode = ERVDRibbonOrientationMode::Surface3DFollow;
		break;
	default:
		ShapeActor->RibbonStyle.OrientationMode = ERVDRibbonOrientationMode::FlatGround;
		break;
	}
	ShapeActor->RebuildShape();
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	const TCHAR* ModeLabel = (ShapeActor->RibbonStyle.OrientationMode == ERVDRibbonOrientationMode::VerticalUpright)
		? TEXT("立式垂直悬浮丝带 (VerticalUpright)")
		: ((ShapeActor->RibbonStyle.OrientationMode == ERVDRibbonOrientationMode::Surface3DFollow)
			? TEXT("3D 表面贴合爬墙 (Surface3DFollow)")
			: TEXT("贴地水平展开 (FlatGround)"));
	SetStatusFeedback(FString::Printf(TEXT("已切换条带朝向模式为：%s"), ModeLabel));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnBakeShapeToStaticMeshClicked()
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		SetStatusFeedback(TEXT("请先选中一个 ARVDVectorShapeActor 再执行 StaticMesh 烘焙。"));
		return FReply::Handled();
	}

	FString BakeErr;
	UStaticMesh* BakedMesh = URVDStaticMeshBaker::BakeShapeActorToStaticMesh(ShapeActor, FString(), true, BakeErr);
	if (IsValid(BakedMesh))
	{
		SetStatusFeedback(FString::Printf(TEXT("StaticMesh 烘焙成功！已保存资产：%s"), *BakedMesh->GetPathName()));
	}
	else
	{
		SetStatusFeedback(FString::Printf(TEXT("StaticMesh 烘焙失败：%s"), *BakeErr));
	}
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnTogglePolygonCornerBeamsClicked()
{
	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnToggleRVDCornerBeams", "切换 RVD 多边形墙角垂直光柱"));
	ShapeActor->Modify();
	if (ShapeActor->ShapeType != ERVDPrimitiveType::Polygon)
	{
		ShapeActor->ApplyEditorPreset(ERVDEditorShapePreset::HologramWallWithCap);
	}
	ShapeActor->PolygonStyle.bEnableCornerBeams = !ShapeActor->PolygonStyle.bEnableCornerBeams;
	if (ShapeActor->PolygonStyle.bEnableCornerBeams && ShapeActor->PolygonStyle.WallHeightCm < 20.0f)
	{
		ShapeActor->PolygonStyle.WallHeightCm = 260.0f;
	}
	ShapeActor->RebuildShape();
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	SetStatusFeedback(ShapeActor->PolygonStyle.bEnableCornerBeams
		? TEXT("已开启多边形墙面材质上的拐角垂直光柱。")
		: TEXT("已关闭多边形墙面材质上的拐角垂直光柱。"));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnCopyExampleJsonClicked()
{
	ERVDPrimitiveType TargetType = ERVDPrimitiveType::Ribbon;
	if (const ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor())
	{
		TargetType = ShapeActor->ShapeType;
	}
	else if (GetActivePOIActor() != nullptr)
	{
		TargetType = ERVDPrimitiveType::POI;
	}

	const FString ExampleJson = URVDJsonBlueprintLibrary::GetExampleJsonString(TargetType);
	FPlatformApplicationMisc::ClipboardCopy(*ExampleJson);
	SetStatusFeedback(FString::Printf(TEXT("已复制当前图元类型的标准 JSON 生成示例（%d 字符）到剪贴板，可直接传入 SpawnFromJsonString。"), ExampleJson.Len()));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnFocusTargetClicked()
{
	if (GEditor && InspectedActor.IsValid())
	{
		GEditor->MoveViewportCamerasToActor(*InspectedActor.Get(), false);
		SetStatusFeedback(FString::Printf(TEXT("已将镜头聚焦到 [%s]。"), *InspectedActor->GetActorLabel()));
	}
	else
	{
		SetStatusFeedback(TEXT("请先选中或生成一个 RVD 预览 Actor。"));
	}
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnEnableViewportRealtimeClicked()
{
	if (!GEditor)
	{
		return FReply::Handled();
	}

	int32 UpdatedCount = 0;
	for (FLevelEditorViewportClient* ViewportClient : GEditor->GetLevelViewportClients())
	{
		if (ViewportClient)
		{
			ViewportClient->SetRealtime(true);
			++UpdatedCount;
		}
	}
	SetStatusFeedback(FString::Printf(TEXT("已为 %d 个编辑器视口开启 Realtime 实时刷新，流光/雷达/光束/脉冲材质动效现已生效。"), UpdatedCount));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnRebuildAllBuiltInMaterialsClicked()
{
	int32 SavedCount = 0;
	const bool bOk = URVDMaterialAssetsBuilderCommandlet::RebuildAllBuiltInMaterials(&SavedCount);

	RefreshMaterialPresetButtons();

	if (ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor())
	{
		if (IsValid(ShapeActor->VectorMeshComp))
		{
			ShapeActor->VectorMeshComp->SetRuntimeMaterialOverride(nullptr);
		}
		ShapeActor->RebuildShape();
	}
	else if (ARVDPOIActor* POIActor = GetActivePOIActor())
	{
		POIActor->RefreshVisuals();
	}

	SetStatusFeedback(bOk
		? FString::Printf(TEXT("已重新烘焙并保存全部 %d 套内置材质 + 关键字预设表 DT_RVD_MaterialPresets，并刷新预览。"), SavedCount)
		: FString::Printf(TEXT("内置材质或预设表重建存在异常（已保存 %d/27 套材质），请查看 Output Log。"), SavedCount));
	return FReply::Handled();
}

FReply SRVDPreviewStudioPanel::OnClearEditorPreviewActorsClicked()
{
	UWorld* World = GetEditorWorld();
	if (!World)
	{
		return FReply::Handled();
	}

	TArray<AActor*> ToDestroy;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (IsValid(Actor) && Actor->ActorHasTag(ARVDVectorShapeActor::EditorPreviewActorTag))
		{
			ToDestroy.Add(Actor);
		}
	}

	if (ToDestroy.IsEmpty())
	{
		SetStatusFeedback(TEXT("当前关卡中没有带 RVD_EditorPreview 标签的临时预览 Actor。"));
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnClearRVDPreviews", "清理全部 RVD 编辑器预览 Actor"));
	int32 RemovedCount = 0;
	for (AActor* Actor : ToDestroy)
	{
		if (InspectedActor.Get() == Actor)
		{
			InspectedActor.Reset();
		}
		if (World->EditorDestroyActor(Actor, true))
		{
			++RemovedCount;
		}
	}

	if (DetailsView.IsValid())
	{
		DetailsView->SetObject(InspectedActor.Get());
	}
	SetStatusFeedback(FString::Printf(TEXT("已清理 %d 个临时预览 Actor（可按 Ctrl+Z 撤销）。"), RemovedCount));
	return FReply::Handled();
}

void SRVDPreviewStudioPanel::OnMaterialSearchTextChanged(const FText& NewText)
{
	CurrentMaterialSearchQuery = NewText.ToString();
	RefreshMaterialPresetButtons();
}

void SRVDPreviewStudioPanel::RefreshMaterialPresetButtons()
{
	if (!MaterialPresetButtonsBox.IsValid())
	{
		return;
	}

	MaterialPresetButtonsBox->ClearChildren();

	TArray<FRVDMaterialPresetRow> Matches;
	URVDMaterialPresetLibrary::SearchMaterialPresetsByKeyword(
		CurrentMaterialSearchQuery,
		false,
		ERVDMaterialCategory::Ribbon,
		Matches);

	if (Matches.IsEmpty())
	{
		MaterialPresetButtonsBox->AddSlot()
		[
			SNew(STextBlock)
			.Text(LOCTEXT("NoMatPresetMatch", "未匹配到材质预设（如尚未烘焙请先点击上方“重烘焙27材质+预设表”）。"))
			.ColorAndOpacity(FSlateColor(FLinearColor(0.85f, 0.70f, 0.45f, 1.0f)))
		];
		return;
	}

	for (const FRVDMaterialPresetRow& Row : Matches)
	{
		const FString LabelStr = FString::Printf(
			TEXT("[%s] %s"),
			*RVDStudioInternal::GetCategoryShortLabel(Row.Category),
			*Row.DisplayName.ToString());
		const FString TipStr = FString::Printf(
			TEXT("PresetKey: %s\n关键词: %s\n说明: %s"),
			*Row.PresetKey.ToString(),
			*Row.Keywords,
			*Row.Description);

		MaterialPresetButtonsBox->AddSlot()
		[
			SNew(SButton)
			.Text(FText::FromString(LabelStr))
			.ToolTipText(FText::FromString(TipStr))
			.ContentPadding(FMargin(6.0f, 2.5f))
			.OnClicked(FOnClicked::CreateSP(this, &SRVDPreviewStudioPanel::OnApplyMaterialPresetKeyClicked, Row.PresetKey))
		];
	}
}

FReply SRVDPreviewStudioPanel::OnApplyMaterialPresetKeyClicked(const FName PresetKey)
{
	FRVDMaterialPresetRow Row;
	if (!URVDMaterialPresetLibrary::FindMaterialPresetByKey(PresetKey, Row))
	{
		SetStatusFeedback(FString::Printf(TEXT("未在 DT_RVD_MaterialPresets 找到预设 [%s]。"), *PresetKey.ToString()));
		return FReply::Handled();
	}

	ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor();
	if (!IsValid(ShapeActor))
	{
		ERVDPrimitiveType SpawnType = ERVDPrimitiveType::Ribbon;
		if (Row.Category == ERVDMaterialCategory::Pipe)
		{
			SpawnType = ERVDPrimitiveType::Pipe;
		}
		else if (Row.Category == ERVDMaterialCategory::Wall)
		{
			SpawnType = ERVDPrimitiveType::Polygon;
		}
		else if (Row.Category == ERVDMaterialCategory::ZoneFill)
		{
			SpawnType = PresetKey.ToString().Contains(TEXT("Radar")) ? ERVDPrimitiveType::CircleEllipse : ERVDPrimitiveType::Polygon;
		}
		OnSpawnOrFocusShapeClicked(SpawnType);
		ShapeActor = GetActiveShapeActor();
	}

	if (!IsValid(ShapeActor))
	{
		return FReply::Handled();
	}

	const FScopedTransaction Transaction(LOCTEXT("TxnApplyRVDMaterialPreset", "套用 RVD 材质预设"));
	ShapeActor->Modify();
	ShapeActor->MaterialPresetKeyword = PresetKey.ToString();
	const bool bApplied = URVDMaterialPresetLibrary::ApplyMaterialPresetToShapeActor(ShapeActor, Row, true);
	if (DetailsView.IsValid())
	{
		DetailsView->ForceRefresh();
	}
	SetStatusFeedback(bApplied
		? FString::Printf(TEXT("已一键套用材质预设 [%s]（%s）。"), *Row.DisplayName.ToString(), *PresetKey.ToString())
		: FString::Printf(TEXT("材质预设 [%s] 属于 POI 类别，请先选中 ARVDPOIActor 或改用矢量材质预设。"), *PresetKey.ToString()));
	return FReply::Handled();
}

FText SRVDPreviewStudioPanel::GetActiveTargetTitleText() const
{
	if (!InspectedActor.IsValid())
	{
		return LOCTEXT("NoTargetTitle", "当前调试对象：未选中（点击上方按钮快速生成，或在关卡中选中任意 ARVDVectorShapeActor / ARVDPOIActor）");
	}
	return FText::Format(
		LOCTEXT("ActiveTargetFmt", "当前调试对象：{0} ({1})"),
		FText::FromString(InspectedActor->GetActorLabel()),
		FText::FromString(InspectedActor->GetClass()->GetName()));
}

FText SRVDPreviewStudioPanel::GetDiagnosticsSummaryText() const
{
	if (const ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor())
	{
		return FText::Format(
			LOCTEXT("ShapeDiagFmt", "三角面: {0}  |  顶点: {1}  |  分段: {2}  |  长度/周长: {3} m  |  面积: {4} m²  |  状态: {5}"),
			FText::AsNumber(ShapeActor->LastTriangleCount),
			FText::AsNumber(ShapeActor->LastVertexCount),
			FText::AsNumber(ShapeActor->LastActiveSectionCount),
			FText::FromString(FString::Printf(TEXT("%.2f"), ShapeActor->LastLengthOrPerimeterMeters)),
			FText::FromString(FString::Printf(TEXT("%.1f"), ShapeActor->LastAreaSquareMeters)),
			FText::FromString(ShapeActor->LastBuildStatus));
	}
	if (const ARVDPOIActor* POIActor = GetActivePOIActor())
	{
		return FText::Format(
			LOCTEXT("POIDiagFmt", "POI 标牌高度: {0} cm  |  波纹盘半径: {1} cm  |  脉冲速度: {2}  |  编辑器3D标牌预览: {3}"),
			FText::FromString(FString::Printf(TEXT("%.0f"), POIActor->POIStyle.PinHeightCm)),
			FText::FromString(FString::Printf(TEXT("%.0f"), POIActor->POIStyle.AnchorRadiusCm)),
			FText::FromString(FString::Printf(TEXT("%.2f"), POIActor->POIStyle.PulseSpeed)),
			POIActor->bShowBadgePreviewInEditor ? LOCTEXT("On", "开启") : LOCTEXT("Off", "关闭"));
	}
	if (InspectedActor.IsValid())
	{
		if (const URVDVectorMeshComponent* MeshComp = InspectedActor->FindComponentByClass<URVDVectorMeshComponent>())
		{
			return FText::Format(
				LOCTEXT("CompDiagFmt", "挂载组件 URVDVectorMeshComponent | 三角面: {0} | 顶点: {1} | 状态: {2}"),
				FText::AsNumber(MeshComp->GetTotalTriangleCount()),
				FText::AsNumber(MeshComp->GetTotalVertexCount()),
				FText::FromString(MeshComp->GetLastBuildSummary()));
		}
	}
	return LOCTEXT("NoDiagText", "提示：选中任意 RVD 矢量图形或点击上方按钮生成样例后，此处将实时显示几何面数、长度、面积与构建状态。");
}

FText SRVDPreviewStudioPanel::GetFeedbackBannerText() const
{
	return LastStatusFeedback.IsEmpty()
		? LOCTEXT("DefaultHint", "提示：在编辑器视口勾选实时刷新（Ctrl+R 或点上方“开启视口实时动效”）即可无 PIE 预览流光、雷达与顶点光束动效。")
		: FText::FromString(LastStatusFeedback);
}

void SRVDPreviewStudioPanel::HandleEditorSelectionChanged(UObject* NewSelection)
{
	SyncFromEditorSelection();
}

void SRVDPreviewStudioPanel::HandleObjectPropertyChanged(UObject* ObjectBeingModified, FPropertyChangedEvent& PropertyChangedEvent)
{
	if (!ObjectBeingModified || !InspectedActor.IsValid())
	{
		return;
	}
	if (ObjectBeingModified == InspectedActor.Get() || ObjectBeingModified->GetOuter() == InspectedActor.Get())
	{
		if (ARVDVectorShapeActor* ShapeActor = GetActiveShapeActor())
		{
			ShapeActor->RebuildShape();
		}
	}
}

void SRVDPreviewStudioPanel::SetStatusFeedback(const FString& InMessage)
{
	LastStatusFeedback = InMessage;
}

#undef LOCTEXT_NAMESPACE
