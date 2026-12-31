// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RVDTypes.h"
#include "Widgets/SCompoundWidget.h"

class AActor;
class ARVDPOIActor;
class ARVDVectorShapeActor;
class IDetailsView;
class SWrapBox;
class UWorld;

/**
 * 独立编辑器矢量预览调试台（Nomad Tab：Tools -> RVD 矢量预览调试台）：
 * - 一键在当前编辑关卡的视口前方安全生成/聚焦条带、3D管道、围栏多边形、圆形/椭圆雷达区、POI 预览 Actor（自动标记 RVD_EditorPreview）；
 * - 快捷切换 8 套几何极限测试预设、4 种条带线型、6 种围墙光幕材质、顶点竖向光束开关及 JSON 示例一键复制；
 * - 内置材质预设关键字搜索栏（读取 DT_RVD_MaterialPresets），支持中英文模糊检索与一键换肤；
 * - 内嵌 UE 原生 IDetailsView（配合 FRVDVectorShapeActorDetails 按当前图元类型自动显隐参数），实时展示三角面/顶点/长度/面积。
 */
class RUNTIMEVECTORDRAWINGEDITOR_API SRVDPreviewStudioPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SRVDPreviewStudioPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~SRVDPreviewStudioPanel() override;

	/** 查找或同步当前关卡编辑器选中的 RVD Actor 到内嵌 Details 面板 */
	void SyncFromEditorSelection();

private:
	UWorld* GetEditorWorld() const;
	FVector ComputeSafeSpawnLocationInFrontOfCamera() const;
	ARVDVectorShapeActor* GetActiveShapeActor() const;
	ARVDPOIActor* GetActivePOIActor() const;
	void SelectAndInspectActor(AActor* TargetActor, bool bFocusCamera);

	// ==================== 工具栏操作回调 ====================
	FReply OnSpawnOrFocusShapeClicked(ERVDPrimitiveType ShapeType);
	FReply OnSpawnOrFocusPOIClicked();
	FReply OnApplyPresetClicked(ERVDEditorShapePreset Preset);
	FReply OnApplyRibbonPatternClicked(ERVDRibbonPatternMode PatternMode);
	FReply OnApplyRibbonMaterialStyleClicked(ERVDRibbonMaterialStyle MaterialStyle);
	FReply OnApplyPolygonWallStyleClicked(ERVDPolygonWallStyle WallStyle);
	FReply OnToggleThroughWallClicked();
	FReply OnCycleRibbonOrientationClicked();
	FReply OnBakeShapeToStaticMeshClicked();
	FReply OnTogglePolygonCornerBeamsClicked();
	FReply OnCopyExampleJsonClicked();
	FReply OnFocusTargetClicked();
	FReply OnEnableViewportRealtimeClicked();
	FReply OnRebuildAllBuiltInMaterialsClicked();
	FReply OnClearEditorPreviewActorsClicked();

	// ==================== 材质预设 DataTable 关键字检索 ====================
	void OnMaterialSearchTextChanged(const FText& NewText);
	void RefreshMaterialPresetButtons();
	FReply OnApplyMaterialPresetKeyClicked(FName PresetKey);

	// ==================== 状态文本绑定 ====================
	FText GetActiveTargetTitleText() const;
	FText GetDiagnosticsSummaryText() const;
	FText GetFeedbackBannerText() const;
	bool HasActiveShapeActor() const;

	void HandleEditorSelectionChanged(UObject* NewSelection);
	void HandleObjectPropertyChanged(UObject* ObjectBeingModified, struct FPropertyChangedEvent& PropertyChangedEvent);
	void SetStatusFeedback(const FString& InMessage);

	TWeakObjectPtr<AActor> InspectedActor;
	TSharedPtr<IDetailsView> DetailsView;
	TSharedPtr<SWrapBox> MaterialPresetButtonsBox;
	FString CurrentMaterialSearchQuery;
	FString LastStatusFeedback;

	FDelegateHandle SelectionChangedHandle;
	FDelegateHandle ObjectPropertyChangedHandle;
};
