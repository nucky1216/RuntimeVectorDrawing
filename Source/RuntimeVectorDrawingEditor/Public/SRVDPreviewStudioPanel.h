// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RVDTypes.h"
#include "Widgets/SCompoundWidget.h"

class AActor;
class ARVDPOIActor;
class ARVDVectorShapeActor;
class IDetailsView;
class UWorld;

/**
 * 独立编辑器矢量预览调试台（Nomad Tab：Tools -> RVD 矢量预览调试台）：
 * - 一键在当前编辑关卡的视口前方安全生成/聚焦条带、管道、围栏多边形、POI 预览 Actor（自动标记 RVD_EditorPreview）；
 * - 快捷切换 6 套几何极限测试预设与 4 种条带线型，实时展示三角面数/顶点数/长度/面积诊断指标；
 * - 内嵌 UE 原生 IDetailsView，自动跟随场景中选中的 ARVDVectorShapeActor / ARVDPOIActor 实时调参；
 * - 支持一键开启视口 Realtime 动效预览、重烘焙 6 套内置材质、支持 Ctrl+Z 撤销的一键清理预览 Actor。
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
	FReply OnApplyPolygonWallStyleClicked(ERVDPolygonWallStyle WallStyle);
	FReply OnToggleThroughWallClicked();
	FReply OnFocusTargetClicked();
	FReply OnEnableViewportRealtimeClicked();
	FReply OnRebuildAllBuiltInMaterialsClicked();
	FReply OnClearEditorPreviewActorsClicked();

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
	FString LastStatusFeedback;

	FDelegateHandle SelectionChangedHandle;
	FDelegateHandle ObjectPropertyChangedHandle;
};
