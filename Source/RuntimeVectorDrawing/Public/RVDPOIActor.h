// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "GameFramework/Actor.h"
#include "RVDTypes.h"
#include "RVDPOIActor.generated.h"

class UBorder;
class UImage;
class UMaterialInstanceDynamic;
class USceneComponent;
class USphereComponent;
class UStaticMeshComponent;
class UTextBlock;
class UWidgetComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnRVDPOIClicked, ARVDPOIActor*, ClickedPOI);

/**
 * 纯 C++ 构建的默认屏幕空间 POI 图标与文字标牌控件（零外部蓝图资产依赖，开箱即显；亦支持蓝图子类覆写）。
 */
UCLASS(Blueprintable)
class RUNTIMEVECTORDRAWING_API URVDPOIWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "RVD|POI", meta = (DisplayName = "按POI样式更新标牌"))
	void ApplyPOIStyle(const FRVDPOIStyle& Style);

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	TWeakObjectPtr<UBorder> CardBorder;
	TWeakObjectPtr<UBorder> IconBadgeBorder;
	TWeakObjectPtr<UImage> IconImage;
	TWeakObjectPtr<UTextBlock> TitleText;
	TWeakObjectPtr<UTextBlock> SubtitleText;
};

/**
 * 通用 3D POI 点位图标标注 Actor：
 * - 地面全息脉冲波纹圆盘（内置 M_RVD_POIPulseRing，参考 PathTracer M_PT_Mark_Wave）+ 细导引柱 + 屏幕空间图标/文字标牌；
 * - 默认 bCanEverTick = false，全部动效由 GPU 材质驱动，零每帧 GameThread 消耗；
 * - 支持运行时点击触发 OnPOIClicked 委托。
 */
UCLASS(Blueprintable, ClassGroup = (RuntimeVectorDrawing), meta = (DisplayName = "通用POI点位图标Actor"))
class RUNTIMEVECTORDRAWING_API ARVDPOIActor : public AActor
{
	GENERATED_BODY()

public:
	ARVDPOIActor();

	/** 编辑器调试预览台生成的临时预览 Actor 统一标签 */
	static const FName EditorPreviewActorTag;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "POI点位样式"))
	FRVDPOIStyle POIStyle;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|POI", meta = (DisplayName = "图元唯一ID"))
	FGuid ItemId;

	/** 编辑器非 PIE 视口下是否以 3D World 空间实时预览 UMG 标牌（进入游戏/PIE 自动切回 Screen 空间） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|EditorPreview", meta = (DisplayName = "编辑器态预览标牌"))
	bool bShowBadgePreviewInEditor = true;

	UPROPERTY(BlueprintAssignable, Category = "RVD|POI|Event", meta = (DisplayName = "点击POI点位回调"))
	FOnRVDPOIClicked OnPOIClicked;

	/** 应用新样式并刷新 3D 锚点波纹盘、牵引柱与屏幕标牌 */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RVD|POI", meta = (DisplayName = "刷新POI点位外观"))
	void ApplyStyle(const FRVDPOIStyle& InStyle);

	/** 以当前 POIStyle 刷新外观 */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RVD|POI", meta = (DisplayName = "重建POI视觉"))
	void RefreshVisuals();

protected:
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

private:
	void EnsureDefaultMeshes();
	void RefreshWidgetVisuals();

	UFUNCTION()
	void HandleHitSphereClicked(UPrimitiveComponent* TouchedComponent, FKey ButtonPressed);

	UPROPERTY(VisibleAnywhere, Category = "RVD|POI")
	TObjectPtr<USceneComponent> POIRoot = nullptr;

	/** 地面脉冲波纹盘（贴 M_RVD_POIPulseRing，参考 PathTracer M_PT_Mark_Wave） */
	UPROPERTY(VisibleAnywhere, Category = "RVD|POI")
	TObjectPtr<UStaticMeshComponent> GroundPulseDiskMesh = nullptr;

	/** 竖向细导引柱 */
	UPROPERTY(VisibleAnywhere, Category = "RVD|POI")
	TObjectPtr<UStaticMeshComponent> PinStemMesh = nullptr;

	/** 屏幕空间图标 + 标题文字标牌 */
	UPROPERTY(VisibleAnywhere, Category = "RVD|POI")
	TObjectPtr<UWidgetComponent> ScreenBadgeWidgetComp = nullptr;

	/** 可选轻量化点击检测球 */
	UPROPERTY(VisibleAnywhere, Category = "RVD|POI")
	TObjectPtr<USphereComponent> ClickHitSphere = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> PulseDiskMID = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> PinStemMID = nullptr;
};
