// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "RVDTypes.h"
#include "RVDRuntimeToolbarWidget.generated.h"

class SWidget;
class UBorder;
class UButton;
class UHorizontalBox;
class UTextBlock;
class URVDDrawingSubsystem;

/**
 * 轻量级开箱即用运行时矢量绘制工具栏（纯 C++ WidgetTree 构建，零外部蓝图依赖）：
 * - 在任意 PIE 关卡中可通过控制台命令 `RVD.Toolbar` 或蓝图调用 ShowRuntimeToolbar() 立即呼出；
 * - 一键切换 指针 / POI点位 / 无折叠条带线 / 3D管道线 / 多边形面，支持实时增减宽/径、切换透视穿墙、换色、撤销点、完成与清空。
 */
UCLASS(Blueprintable)
class RUNTIMEVECTORDRAWING_API URVDRuntimeToolbarWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	void BindToDrawingSubsystem(URVDDrawingSubsystem* InSubsystem);

	/** 返回交互工具栏根 Border 对应的底层 Slate 控件，供绘制子系统防点击穿透误落点 */
	TSharedPtr<SWidget> GetInteractiveBarSlateWidget() const;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeDestruct() override;

private:
	void UnbindSubsystem();
	void RefreshVisualState();
	void ApplyActivePresetColor(const FLinearColor& NewColor);

	UFUNCTION() void HandleClickModeNone();
	UFUNCTION() void HandleClickModePOI();
	UFUNCTION() void HandleClickModeRibbon();
	UFUNCTION() void HandleClickModePipe();
	UFUNCTION() void HandleClickModePolygon();
	UFUNCTION() void HandleClickModeCircle();
	UFUNCTION() void HandleClickTogglePolygonCornerBeams();
	UFUNCTION() void HandleClickToggleCircleEllipseShape();
	UFUNCTION() void HandleClickSizeMinus();
	UFUNCTION() void HandleClickSizePlus();
	UFUNCTION() void HandleClickToggleThroughWall();
	UFUNCTION() void HandleClickCycleRibbonPattern();
	UFUNCTION() void HandleClickToggleRibbonFillet();
	UFUNCTION() void HandleClickWallHeightMinus();
	UFUNCTION() void HandleClickWallHeightPlus();
	UFUNCTION() void HandleClickTogglePolygonTopCap();
	UFUNCTION() void HandleClickTogglePolygonGroundFill();
	UFUNCTION() void HandleClickUndo();
	UFUNCTION() void HandleClickCommit();
	UFUNCTION() void HandleClickClearAll();
	UFUNCTION() void HandleClickCloseToolbar();

	UFUNCTION() void HandleColorBlue();
	UFUNCTION() void HandleColorGreen();
	UFUNCTION() void HandleColorAmber();
	UFUNCTION() void HandleColorCoral();
	UFUNCTION() void HandleColorViolet();

	UFUNCTION() void HandleSubsystemModeChanged(ERVDDrawToolMode NewMode);
	UFUNCTION() void HandleSubsystemPreviewUpdated(int32 PlacedCount, float PreviewLenCm, float PreviewAreaSqM);
	UFUNCTION() void HandleSubsystemItemCreated(const FRVDDrawnItemRecord& Record);
	UFUNCTION() void HandleSubsystemItemRemoved(FGuid RemovedId);

	TWeakObjectPtr<URVDDrawingSubsystem> BoundSubsystem;

	TWeakObjectPtr<UBorder> InteractivePanelBorder;
	TWeakObjectPtr<UButton> BtnModeNone;
	TWeakObjectPtr<UButton> BtnModePOI;
	TWeakObjectPtr<UButton> BtnModeRibbon;
	TWeakObjectPtr<UButton> BtnModePipe;
	TWeakObjectPtr<UButton> BtnModePolygon;
	TWeakObjectPtr<UButton> BtnModeCircle;
	TWeakObjectPtr<UButton> BtnThroughWall;
	TWeakObjectPtr<UHorizontalBox> SubStyleRow;
	TWeakObjectPtr<UButton> BtnRibbonPattern;
	TWeakObjectPtr<UButton> BtnRibbonFillet;
	TWeakObjectPtr<UButton> BtnCircleShapeToggle;
	TWeakObjectPtr<UButton> BtnWallMinus;
	TWeakObjectPtr<UTextBlock> WallHeightValueText;
	TWeakObjectPtr<UButton> BtnWallPlus;
	TWeakObjectPtr<UButton> BtnPolygonTopCap;
	TWeakObjectPtr<UButton> BtnPolygonGroundFill;
	TWeakObjectPtr<UButton> BtnPolygonCornerBeams;
	TWeakObjectPtr<UTextBlock> SizeValueText;
	TWeakObjectPtr<UTextBlock> StatusHintText;

	int32 CachedPendingPoints = 0;
	float CachedPreviewLenCm = 0.0f;
	float CachedPreviewAreaSqM = 0.0f;
};
