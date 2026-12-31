// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "RVDTypes.h"
#include "RVDDrawingSubsystem.generated.h"

class AActor;
class ARVDPOIActor;
class ARVDVectorShapeActor;
class FRVDDrawInputProcessor;
class SWidget;
class URVDRuntimeToolbarWidget;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnRVDDrawModeChanged, ERVDDrawToolMode, NewMode);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnRVDItemCreated, const FRVDDrawnItemRecord&, ItemRecord);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnRVDItemRemoved, FGuid, RemovedItemId);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FOnRVDPreviewUpdated, int32, PlacedPointCount, float, PreviewLengthOrPerimeterCm, float, PreviewAreaSquareMeters);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnRVDRegisteredPOIClicked, FGuid, ItemId, ARVDPOIActor*, POIActor);

/**
 * 通用运行时矢量标绘世界子系统（零业务耦合，可跨项目直接使用）：
 * - 统一管理 POI 点位、无折叠条带线、3D 管道线、多边形面的运行时创建、查询与销毁；
 * - 内置零入侵 Slate 鼠标/键盘交互状态机：悬停实时橡皮筋预览、左键落点、右键短按/Enter 完成、Backspace/Ctrl+Z 撤销、Esc 取消；
 * - 非绘制态严格 IsTickable() == false（零空转 CPU 消耗）；
 * - 附带一键呼出的开箱即用运行时绘制工具栏（控制台命令 `RVD.Toolbar` 或蓝图调用 ShowRuntimeToolbar）。
 */
UCLASS(DisplayName = "运行时通用矢量绘制子系统")
class RUNTIMEVECTORDRAWING_API URVDDrawingSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** 通过 WorldContextObject 安全获取当前世界的矢量绘制子系统 */
	UFUNCTION(BlueprintPure, Category = "RVD", meta = (WorldContext = "WorldContextObject", DisplayName = "获取矢量绘制子系统"))
	static URVDDrawingSubsystem* Get(const UObject* WorldContextObject);

	//~ Begin UWorldSubsystem & FTickableGameObject Interface
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual bool IsTickable() const override;
	virtual TStatId GetStatId() const override;
	//~ End UWorldSubsystem & FTickableGameObject Interface

	// ==================== 事件委托 ====================

	UPROPERTY(BlueprintAssignable, Category = "RVD|Event", meta = (DisplayName = "绘制模式变更回调"))
	FOnRVDDrawModeChanged OnDrawModeChanged;

	UPROPERTY(BlueprintAssignable, Category = "RVD|Event", meta = (DisplayName = "图元创建完成回调"))
	FOnRVDItemCreated OnItemCreated;

	UPROPERTY(BlueprintAssignable, Category = "RVD|Event", meta = (DisplayName = "图元移除回调"))
	FOnRVDItemRemoved OnItemRemoved;

	UPROPERTY(BlueprintAssignable, Category = "RVD|Event", meta = (DisplayName = "草稿预览实时更新回调"))
	FOnRVDPreviewUpdated OnPreviewUpdated;

	UPROPERTY(BlueprintAssignable, Category = "RVD|Event", meta = (DisplayName = "点击已注册POI回调"))
	FOnRVDRegisteredPOIClicked OnPOIClicked;

	// ==================== 运行时鼠标绘制控制 ====================

	/** 进入指定绘制工具模式（POI / 条带线 / 管道线 / 多边形面 / None指针） */
	UFUNCTION(BlueprintCallable, Category = "RVD|Drawing", meta = (DisplayName = "切换运行时绘制模式"))
	void SetDrawToolMode(ERVDDrawToolMode NewMode);

	UFUNCTION(BlueprintPure, Category = "RVD|Drawing", meta = (DisplayName = "获取当前绘制模式"))
	ERVDDrawToolMode GetDrawToolMode() const { return ActiveDrawMode; }

	/** 手动追加一个世界坐标控制点（内置鼠标点击自动调用，亦可供外部蓝图/测试直接驱动） */
	UFUNCTION(BlueprintCallable, Category = "RVD|Drawing", meta = (DisplayName = "追加绘制控制点"))
	bool AddDrawPoint(const FVector& WorldLocation);

	/** 手动更新悬停预览点坐标并刷新实时橡皮筋预览 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Drawing", meta = (DisplayName = "更新悬停预览点"))
	void UpdateHoverPreviewPoint(const FVector& WorldLocation);

	/** 撤销上一个已落下的控制点 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Drawing", meta = (DisplayName = "撤销上一个控制点"))
	bool UndoLastPoint();

	/** 提交并固化当前正在绘制的条带/管道/多边形为正式图元 */
	UFUNCTION(BlueprintCallable, Category = "RVD|Drawing", meta = (DisplayName = "完成并提交当前绘制"))
	bool CommitCurrentDrawing(FGuid& OutCreatedItemId);

	/** 取消当前未完成的草稿（可选同时退出绘制模式回到指针态） */
	UFUNCTION(BlueprintCallable, Category = "RVD|Drawing", meta = (DisplayName = "取消当前绘制草稿"))
	void CancelCurrentDrawing(bool bExitDrawMode = false);

	UFUNCTION(BlueprintPure, Category = "RVD|Drawing", meta = (DisplayName = "获取当前草稿已落点数"))
	int32 GetPendingPointCount() const { return PendingPoints.Num(); }

	/** 使用当前鼠标屏幕坐标执行场景射线拾取（未命中时按配置回退水平参考平面） */
	UFUNCTION(BlueprintCallable, Category = "RVD|Drawing", meta = (DisplayName = "拾取鼠标当前世界坐标"))
	bool TraceWorldUnderMouse(FVector& OutWorldLocation) const;

	// ==================== 样式与交互配置 ====================

	UFUNCTION(BlueprintCallable, Category = "RVD|Config", meta = (DisplayName = "设置鼠标交互配置"))
	void SetInteractionConfig(const FRVDDrawInteractionConfig& InConfig);

	UFUNCTION(BlueprintPure, Category = "RVD|Config", meta = (DisplayName = "获取鼠标交互配置"))
	const FRVDDrawInteractionConfig& GetInteractionConfig() const { return InteractionConfig; }

	UFUNCTION(BlueprintCallable, Category = "RVD|Style", meta = (DisplayName = "设置当前条带绘制样式"))
	void SetActiveRibbonStyle(const FRVDRibbonStyle& InStyle);

	UFUNCTION(BlueprintPure, Category = "RVD|Style", meta = (DisplayName = "获取当前条带绘制样式"))
	const FRVDRibbonStyle& GetActiveRibbonStyle() const { return ActiveRibbonStyle; }

	UFUNCTION(BlueprintCallable, Category = "RVD|Style", meta = (DisplayName = "设置当前管道绘制样式"))
	void SetActivePipeStyle(const FRVDPipeStyle& InStyle);

	UFUNCTION(BlueprintPure, Category = "RVD|Style", meta = (DisplayName = "获取当前管道绘制样式"))
	const FRVDPipeStyle& GetActivePipeStyle() const { return ActivePipeStyle; }

	UFUNCTION(BlueprintCallable, Category = "RVD|Style", meta = (DisplayName = "设置当前多边形绘制样式"))
	void SetActivePolygonStyle(const FRVDPolygonStyle& InStyle);

	UFUNCTION(BlueprintPure, Category = "RVD|Style", meta = (DisplayName = "获取当前多边形绘制样式"))
	const FRVDPolygonStyle& GetActivePolygonStyle() const { return ActivePolygonStyle; }

	UFUNCTION(BlueprintCallable, Category = "RVD|Style", meta = (DisplayName = "设置当前圆形/椭圆绘制样式"))
	void SetActiveCircleStyle(const FRVDCircleStyle& InStyle);

	UFUNCTION(BlueprintPure, Category = "RVD|Style", meta = (DisplayName = "获取当前圆形/椭圆绘制样式"))
	const FRVDCircleStyle& GetActiveCircleStyle() const { return ActiveCircleStyle; }

	UFUNCTION(BlueprintCallable, Category = "RVD|Style", meta = (DisplayName = "设置当前顶点光束样式"))
	void SetActiveVertexBeamStyle(const FRVDVertexBeamStyle& InStyle);

	UFUNCTION(BlueprintPure, Category = "RVD|Style", meta = (DisplayName = "获取当前顶点光束样式"))
	const FRVDVertexBeamStyle& GetActiveVertexBeamStyle() const { return ActiveVertexBeamStyle; }

	UFUNCTION(BlueprintCallable, Category = "RVD|Style", meta = (DisplayName = "设置当前POI绘制样式"))
	void SetActivePOIStyle(const FRVDPOIStyle& InStyle);

	UFUNCTION(BlueprintPure, Category = "RVD|Style", meta = (DisplayName = "获取当前POI绘制样式"))
	const FRVDPOIStyle& GetActivePOIStyle() const { return ActivePOIStyle; }

	// ==================== 程序化图元创建与管理 ====================

	UFUNCTION(BlueprintCallable, Category = "RVD|Spawn", meta = (DisplayName = "生成POI点位图标"))
	FGuid SpawnPOI(const FVector& WorldLocation, const FRVDPOIStyle& Style);

	UFUNCTION(BlueprintCallable, Category = "RVD|Spawn", meta = (DisplayName = "生成无折叠条带线"))
	FGuid SpawnRibbon(const TArray<FVector>& WorldPoints, const FRVDRibbonStyle& Style, bool bSmoothSpline = false);

	UFUNCTION(BlueprintCallable, Category = "RVD|Spawn", meta = (DisplayName = "生成3D管道线"))
	FGuid SpawnPipe(const TArray<FVector>& WorldPoints, const FRVDPipeStyle& Style, bool bSmoothSpline = false);

	UFUNCTION(BlueprintCallable, Category = "RVD|Spawn", meta = (DisplayName = "生成无自交多边形面"))
	FGuid SpawnPolygon(const TArray<FVector>& WorldBoundaryPoints, const FRVDPolygonStyle& Style);

	UFUNCTION(BlueprintCallable, Category = "RVD|Spawn", meta = (DisplayName = "生成圆形/椭圆形区域"))
	FGuid SpawnCircleEllipse(const FVector& WorldCenter, const FRVDCircleStyle& Style);

	/** 按 ID 查找已生成图元对应的场景 Actor（供 JSON 更新或高级控制） */
	UFUNCTION(BlueprintPure, Category = "RVD|Registry", meta = (DisplayName = "按ID查找已生成图元Actor"))
	AActor* FindDrawnItemActor(FGuid ItemId) const;

	/** 按 ID 获取已生成图元记录快照 */
	UFUNCTION(BlueprintPure, Category = "RVD|Registry", meta = (DisplayName = "按ID查询图元元数据"))
	bool GetDrawnItemRecord(FGuid ItemId, FRVDDrawnItemRecord& OutRecord) const;

	/** 刷新已注册图元的快照元数据（在外部直接修改 Actor 后同步） */
	bool RefreshDrawnItemRecordFromActor(FGuid ItemId);

	UFUNCTION(BlueprintCallable, Category = "RVD|Registry", meta = (DisplayName = "按ID移除图元"))
	bool RemoveDrawnItem(FGuid ItemId);

	UFUNCTION(BlueprintCallable, Category = "RVD|Registry", meta = (DisplayName = "清空全部已绘制图元"))
	void ClearAllDrawnItems();

	UFUNCTION(BlueprintCallable, Category = "RVD|Registry", meta = (DisplayName = "设置图元可见性"))
	bool SetItemVisible(FGuid ItemId, bool bVisible);

	UFUNCTION(BlueprintPure, Category = "RVD|Registry", meta = (DisplayName = "获取全部已绘制图元快照"))
	void GetAllDrawnItems(TArray<FRVDDrawnItemRecord>& OutItems) const;

	UFUNCTION(BlueprintPure, Category = "RVD|Registry", meta = (DisplayName = "获取已绘制图元总数"))
	int32 GetDrawnItemCount() const { return DrawnItems.Num(); }

	// ==================== 开箱即用运行时工具栏 ====================

	UFUNCTION(BlueprintCallable, Category = "RVD|UI", meta = (DisplayName = "显示运行时绘制工具栏"))
	void ShowRuntimeToolbar();

	UFUNCTION(BlueprintCallable, Category = "RVD|UI", meta = (DisplayName = "隐藏运行时绘制工具栏"))
	void HideRuntimeToolbar();

	UFUNCTION(BlueprintCallable, Category = "RVD|UI", meta = (DisplayName = "切换运行时绘制工具栏显隐"))
	void ToggleRuntimeToolbar();

	UFUNCTION(BlueprintPure, Category = "RVD|UI", meta = (DisplayName = "运行时绘制工具栏是否已显示"))
	bool IsRuntimeToolbarVisible() const;

	/** 供内置 Slate InputProcessor 判定光标是否悬停在工具栏或交互 UI 上，防止误落点 */
	bool IsCursorOverBlockingUI(const FVector2D& ScreenSpacePos) const;

	/** 供内部输入处理器通知鼠标点击/快捷键事件 */
	void HandleInternalLeftClick();
	void HandleInternalFinishAction();
	void HandleInternalUndoAction();
	void HandleInternalCancelAction();

private:
	void RegisterInputProcessorIfNeeded();
	void UnregisterInputProcessor();
	void RefreshLivePreviewVisuals();
	void ClearLivePreviewVisuals();
	ARVDVectorShapeActor* EnsurePreviewShapeActor();
	ARVDPOIActor* EnsurePreviewCursorMarker();

	UFUNCTION()
	void HandleSpawnedPOIClicked(ARVDPOIActor* ClickedPOI);

	ERVDDrawToolMode ActiveDrawMode = ERVDDrawToolMode::None;
	FRVDDrawInteractionConfig InteractionConfig;
	FRVDRibbonStyle ActiveRibbonStyle;
	FRVDPipeStyle ActivePipeStyle;
	FRVDPolygonStyle ActivePolygonStyle;
	FRVDCircleStyle ActiveCircleStyle;
	FRVDVertexBeamStyle ActiveVertexBeamStyle;
	FRVDPOIStyle ActivePOIStyle;

	/** 当前绘制会话中已确认落下的世界坐标点 */
	TArray<FVector> PendingPoints;
	bool bHasHoverPoint = false;
	FVector CurrentHoverPoint = FVector::ZeroVector;
	FVector LastPreviewedHoverPoint = FVector::ZeroVector;

	/** 已提交图元注册表 */
	TMap<FGuid, FRVDDrawnItemRecord> DrawnItems;
	int32 RunningSerialCounter = 0;

	/** 瞬态实时预览载体 */
	UPROPERTY(Transient)
	TObjectPtr<ARVDVectorShapeActor> PreviewShapeActor = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<ARVDPOIActor> PreviewCursorActor = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<URVDRuntimeToolbarWidget> RuntimeToolbarWidget = nullptr;

	TSharedPtr<FRVDDrawInputProcessor> InputProcessor;
	bool bInputProcessorRegistered = false;
};
