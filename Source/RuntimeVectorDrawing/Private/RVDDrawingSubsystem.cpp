// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDDrawingSubsystem.h"

#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "Layout/WidgetPath.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RVDPOIActor.h"
#include "RVDPrimitivesComponent.h"
#include "RVDRuntimeToolbarWidget.h"
#include "RVDVectorShapeActor.h"
#include "RuntimeVectorDrawingModule.h"
#include "Widgets/SViewport.h"

/**
 * 零入侵 Slate 键鼠输入预处理器：
 * - 仅在 URVDDrawingSubsystem 处于活跃绘制模式时注册；
 * - 自动避让工具栏与其他交互 UI 控件，防止点击按钮时穿透落点；
 * - 右键短按（位移 < 6px）完成绘制，右键长按拖拽仍可自由旋转视角！
 */
class FRVDDrawInputProcessor : public IInputProcessor
{
public:
	explicit FRVDDrawInputProcessor(URVDDrawingSubsystem* InOwnerSubsystem)
		: OwnerSubsystem(InOwnerSubsystem)
	{
	}

	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}

	virtual const TCHAR* GetDebugName() const override { return TEXT("RuntimeVectorDrawingInputProcessor"); }

	virtual bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		URVDDrawingSubsystem* Sub = OwnerSubsystem.Get();
		if (!Sub || Sub->GetDrawToolMode() == ERVDDrawToolMode::None)
		{
			return false;
		}

		const FVector2D ScreenPos = MouseEvent.GetScreenSpacePosition();
		if (Sub->IsCursorOverBlockingUI(ScreenPos))
		{
			return false;
		}

		const FKey Button = MouseEvent.GetEffectingButton();
		if (Button == EKeys::LeftMouseButton)
		{
			Sub->HandleInternalLeftClick();
			return true;
		}
		if (Button == EKeys::RightMouseButton)
		{
			bRightMouseTracking = true;
			RightMouseDownPos = ScreenPos;
			// 不拦截 Down 事件，保留右键按住拖拽旋转摄像机的能力
			return false;
		}
		return false;
	}

	virtual bool HandleMouseButtonUpEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		URVDDrawingSubsystem* Sub = OwnerSubsystem.Get();
		if (!Sub || Sub->GetDrawToolMode() == ERVDDrawToolMode::None)
		{
			bRightMouseTracking = false;
			return false;
		}

		if (MouseEvent.GetEffectingButton() == EKeys::RightMouseButton && bRightMouseTracking)
		{
			bRightMouseTracking = false;
			const float DragDist = FVector2D::Distance(RightMouseDownPos, MouseEvent.GetScreenSpacePosition());
			if (DragDist < 6.0f && !Sub->IsCursorOverBlockingUI(MouseEvent.GetScreenSpacePosition()))
			{
				Sub->HandleInternalFinishAction();
				return true;
			}
		}
		return false;
	}

	virtual bool HandleMouseButtonDoubleClickEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override
	{
		URVDDrawingSubsystem* Sub = OwnerSubsystem.Get();
		if (!Sub || Sub->GetDrawToolMode() == ERVDDrawToolMode::None)
		{
			return false;
		}
		if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton && !Sub->IsCursorOverBlockingUI(MouseEvent.GetScreenSpacePosition()))
		{
			if (Sub->GetDrawToolMode() != ERVDDrawToolMode::POI)
			{
				Sub->HandleInternalFinishAction();
				return true;
			}
		}
		return false;
	}

	virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
	{
		URVDDrawingSubsystem* Sub = OwnerSubsystem.Get();
		if (!Sub || Sub->GetDrawToolMode() == ERVDDrawToolMode::None)
		{
			return false;
		}

		const FKey Key = InKeyEvent.GetKey();
		if (Key == EKeys::Enter)
		{
			Sub->HandleInternalFinishAction();
			return true;
		}
		if (Key == EKeys::BackSpace || (Key == EKeys::Z && InKeyEvent.IsControlDown()))
		{
			Sub->HandleInternalUndoAction();
			return true;
		}
		if (Key == EKeys::Escape)
		{
			Sub->HandleInternalCancelAction();
			return true;
		}
		return false;
	}

private:
	TWeakObjectPtr<URVDDrawingSubsystem> OwnerSubsystem;
	bool bRightMouseTracking = false;
	FVector2D RightMouseDownPos = FVector2D::ZeroVector;
};

namespace RVDConsoleCommands
{
	static FAutoConsoleCommandWithWorldAndArgs CmdToggleToolbar(
		TEXT("RVD.Toolbar"),
		TEXT("打开/关闭通用矢量绘制运行时工具栏。用法: RVD.Toolbar [1|0]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* InWorld)
		{
			if (!InWorld)
			{
				return;
			}
			URVDDrawingSubsystem* Sub = InWorld->GetSubsystem<URVDDrawingSubsystem>();
			if (!Sub)
			{
				return;
			}
			if (Args.Num() > 0)
			{
				const int32 Val = FCString::Atoi(*Args[0]);
				if (Val != 0)
				{
					Sub->ShowRuntimeToolbar();
				}
				else
				{
					Sub->HideRuntimeToolbar();
				}
			}
			else
			{
				Sub->ToggleRuntimeToolbar();
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs CmdSetMode(
		TEXT("RVD.Mode"),
		TEXT("切换运行时矢量绘制模式。用法: RVD.Mode [None|POI|Ribbon|Pipe|Polygon]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* InWorld)
		{
			if (!InWorld || Args.IsEmpty())
			{
				return;
			}
			URVDDrawingSubsystem* Sub = InWorld->GetSubsystem<URVDDrawingSubsystem>();
			if (!Sub)
			{
				return;
			}
			const FString ModeStr = Args[0].ToLower();
			if (ModeStr == TEXT("poi")) { Sub->SetDrawToolMode(ERVDDrawToolMode::POI); }
			else if (ModeStr == TEXT("ribbon")) { Sub->SetDrawToolMode(ERVDDrawToolMode::Ribbon); }
			else if (ModeStr == TEXT("pipe")) { Sub->SetDrawToolMode(ERVDDrawToolMode::Pipe); }
			else if (ModeStr == TEXT("polygon")) { Sub->SetDrawToolMode(ERVDDrawToolMode::Polygon); }
			else { Sub->SetDrawToolMode(ERVDDrawToolMode::None); }
		}));

	static FAutoConsoleCommandWithWorld CmdClearAll(
		TEXT("RVD.Clear"),
		TEXT("清空当前世界中全部运行时已绘制矢量图元。"),
		FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* InWorld)
		{
			if (InWorld)
			{
				if (URVDDrawingSubsystem* Sub = InWorld->GetSubsystem<URVDDrawingSubsystem>())
				{
					Sub->ClearAllDrawnItems();
				}
			}
		}));
}

URVDDrawingSubsystem* URVDDrawingSubsystem::Get(const UObject* WorldContextObject)
{
	if (!WorldContextObject)
	{
		return nullptr;
	}
	UWorld* World = WorldContextObject->GetWorld();
	return World ? World->GetSubsystem<URVDDrawingSubsystem>() : nullptr;
}

void URVDDrawingSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	ActiveDrawMode = ERVDDrawToolMode::None;
	PendingPoints.Reset();
	bHasHoverPoint = false;
	RunningSerialCounter = 0;
}

void URVDDrawingSubsystem::Deinitialize()
{
	UnregisterInputProcessor();
	HideRuntimeToolbar();
	ClearLivePreviewVisuals();

	if (IsValid(PreviewShapeActor))
	{
		PreviewShapeActor->Destroy();
		PreviewShapeActor = nullptr;
	}
	if (IsValid(PreviewCursorActor))
	{
		PreviewCursorActor->Destroy();
		PreviewCursorActor = nullptr;
	}

	ClearAllDrawnItems();
	Super::Deinitialize();
}

bool URVDDrawingSubsystem::IsTickable() const
{
	return !IsTemplate() && ActiveDrawMode != ERVDDrawToolMode::None;
}

TStatId URVDDrawingSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(URVDDrawingSubsystem, STATGROUP_Tickables);
}

void URVDDrawingSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (ActiveDrawMode == ERVDDrawToolMode::None || !InteractionConfig.bEnableBuiltInMouseInput)
	{
		return;
	}

	TRACE_CPUPROFILER_EVENT_SCOPE(RVD_DrawingSubsystemPreviewTick);

	FVector HitPos = FVector::ZeroVector;
	if (TraceWorldUnderMouse(HitPos))
	{
		// 仅当悬停点移动超过 2cm 时才刷新实时预览，避免静止光标重复构网
		if (!bHasHoverPoint || FVector::DistSquared(HitPos, LastPreviewedHoverPoint) > 4.0)
		{
			UpdateHoverPreviewPoint(HitPos);
		}
	}
}

void URVDDrawingSubsystem::SetDrawToolMode(const ERVDDrawToolMode NewMode)
{
	if (ActiveDrawMode == NewMode)
	{
		return;
	}

	PendingPoints.Reset();
	bHasHoverPoint = false;
	ClearLivePreviewVisuals();

	ActiveDrawMode = NewMode;
	if (ActiveDrawMode != ERVDDrawToolMode::None)
	{
		RegisterInputProcessorIfNeeded();
		// 进入绘制模式时确保游戏视口显示鼠标光标
		if (UWorld* World = GetWorld())
		{
			if (APlayerController* PC = World->GetFirstPlayerController())
			{
				PC->bShowMouseCursor = true;
			}
		}
	}
	else
	{
		UnregisterInputProcessor();
	}

	OnDrawModeChanged.Broadcast(ActiveDrawMode);
	OnPreviewUpdated.Broadcast(0, 0.0f, 0.0f);
}

bool URVDDrawingSubsystem::AddDrawPoint(const FVector& WorldLocation)
{
	if (ActiveDrawMode == ERVDDrawToolMode::None)
	{
		return false;
	}

	// POI 模式单击一次直接落地生成
	if (ActiveDrawMode == ERVDDrawToolMode::POI)
	{
		FRVDPOIStyle POICopy = ActivePOIStyle;
		if (POICopy.Title.IsEmpty())
		{
			POICopy.Title = FText::FromString(FString::Printf(TEXT("POI #%d"), RunningSerialCounter + 1));
		}
		const FGuid CreatedId = SpawnPOI(WorldLocation, POICopy);
		if (!InteractionConfig.bStayInModeAfterCommit)
		{
			SetDrawToolMode(ERVDDrawToolMode::None);
		}
		return CreatedId.IsValid();
	}

	// 防抖：过滤距上一个已落点过近的重复点击
	const double MinDistSq = static_cast<double>(InteractionConfig.MinPointSpacingCm) * static_cast<double>(InteractionConfig.MinPointSpacingCm);
	if (!PendingPoints.IsEmpty() && FVector::DistSquared(PendingPoints.Last(), WorldLocation) < MinDistSq)
	{
		return false;
	}

	PendingPoints.Add(WorldLocation);
	CurrentHoverPoint = WorldLocation;
	bHasHoverPoint = true;

	// 圆形/椭圆快捷自动提交：正圆模式落第 2 点（半径点）立即成圆；椭圆模式落第 3 点（短轴点）立即成椭圆
	if (ActiveDrawMode == ERVDDrawToolMode::CircleEllipse)
	{
		const int32 AutoCommitPts = ActiveCircleStyle.bUniformCircle ? 2 : 3;
		if (PendingPoints.Num() >= AutoCommitPts)
		{
			FGuid CreatedId;
			return CommitCurrentDrawing(CreatedId);
		}
	}

	RefreshLivePreviewVisuals();
	return true;
}

void URVDDrawingSubsystem::UpdateHoverPreviewPoint(const FVector& WorldLocation)
{
	bHasHoverPoint = true;
	CurrentHoverPoint = WorldLocation;
	LastPreviewedHoverPoint = WorldLocation;
	RefreshLivePreviewVisuals();
}

bool URVDDrawingSubsystem::UndoLastPoint()
{
	if (PendingPoints.IsEmpty())
	{
		return false;
	}
	PendingPoints.Pop();
	RefreshLivePreviewVisuals();
	return true;
}

bool URVDDrawingSubsystem::CommitCurrentDrawing(FGuid& OutCreatedItemId)
{
	OutCreatedItemId.Invalidate();
	if (ActiveDrawMode == ERVDDrawToolMode::None || ActiveDrawMode == ERVDDrawToolMode::POI)
	{
		return false;
	}

	const int32 MinPts = (ActiveDrawMode == ERVDDrawToolMode::Polygon) ? 3 : 2;
	if (PendingPoints.Num() < MinPts)
	{
		UE_LOG(LogRuntimeVectorDrawing, Log,
			TEXT("URVDDrawingSubsystem: 当前已落点 %d 个，少于 %d 个，取消提交。"),
			PendingPoints.Num(), MinPts);
		CancelCurrentDrawing(false);
		return false;
	}

	switch (ActiveDrawMode)
	{
	case ERVDDrawToolMode::Ribbon:
		OutCreatedItemId = SpawnRibbon(PendingPoints, ActiveRibbonStyle, false);
		break;
	case ERVDDrawToolMode::Pipe:
		OutCreatedItemId = SpawnPipe(PendingPoints, ActivePipeStyle, false);
		break;
	case ERVDDrawToolMode::Polygon:
		OutCreatedItemId = SpawnPolygon(PendingPoints, ActivePolygonStyle);
		break;
	case ERVDDrawToolMode::CircleEllipse:
	{
		FRVDCircleStyle BuiltStyle = ActiveCircleStyle;
		const FVector Center = PendingPoints[0];
		const FVector2D DeltaA(PendingPoints[1].X - Center.X, PendingPoints[1].Y - Center.Y);
		BuiltStyle.RadiusXCm = FMath::Max(20.0f, static_cast<float>(DeltaA.Size()));
		if (!BuiltStyle.bUniformCircle)
		{
			BuiltStyle.EllipseYawDeg = FMath::RadiansToDegrees(FMath::Atan2(DeltaA.Y, DeltaA.X));
			if (PendingPoints.Num() >= 3)
			{
				const FVector2D DirX = DeltaA.GetSafeNormal();
				const FVector2D DirY(-DirX.Y, DirX.X);
				const FVector2D DeltaB(PendingPoints[2].X - Center.X, PendingPoints[2].Y - Center.Y);
				BuiltStyle.RadiusYCm = FMath::Max(20.0f, FMath::Abs(static_cast<float>(FVector2D::DotProduct(DeltaB, DirY))));
			}
			else
			{
				BuiltStyle.RadiusYCm = FMath::Max(20.0f, BuiltStyle.RadiusXCm * 0.60f);
			}
		}
		OutCreatedItemId = SpawnCircleEllipse(Center, BuiltStyle);
		break;
	}
	default:
		break;
	}

	PendingPoints.Reset();
	ClearLivePreviewVisuals();
	OnPreviewUpdated.Broadcast(0, 0.0f, 0.0f);

	if (!InteractionConfig.bStayInModeAfterCommit)
	{
		SetDrawToolMode(ERVDDrawToolMode::None);
	}
	return OutCreatedItemId.IsValid();
}

void URVDDrawingSubsystem::CancelCurrentDrawing(const bool bExitDrawMode)
{
	PendingPoints.Reset();
	bHasHoverPoint = false;
	ClearLivePreviewVisuals();
	OnPreviewUpdated.Broadcast(0, 0.0f, 0.0f);

	if (bExitDrawMode)
	{
		SetDrawToolMode(ERVDDrawToolMode::None);
	}
}

bool URVDDrawingSubsystem::TraceWorldUnderMouse(FVector& OutWorldLocation) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (!PC)
	{
		return false;
	}

	FVector RayOrigin = FVector::ZeroVector;
	FVector RayDir = FVector::ForwardVector;
	if (!PC->DeprojectMousePositionToWorld(RayOrigin, RayDir))
	{
		return false;
	}

	FCollisionQueryParams Params(SCENE_QUERY_STAT(RVDMouseTrace), false);
	if (IsValid(PreviewShapeActor))
	{
		Params.AddIgnoredActor(PreviewShapeActor);
	}
	if (IsValid(PreviewCursorActor))
	{
		Params.AddIgnoredActor(PreviewCursorActor);
	}

	FHitResult Hit;
	const FVector RayEnd = RayOrigin + RayDir * static_cast<double>(InteractionConfig.MaxTraceDistanceCm);
	if (World->LineTraceSingleByChannel(Hit, RayOrigin, RayEnd, InteractionConfig.TraceChannel, Params))
	{
		OutWorldLocation = Hit.ImpactPoint;
		return true;
	}

	// 射线未命中任何碰撞体时，按配置自动与水平参考平面 Z = FallbackPlaneZCm 求交
	if (InteractionConfig.bFallbackToHorizontalPlane && FMath::Abs(RayDir.Z) > 1e-4)
	{
		const double T = (static_cast<double>(InteractionConfig.FallbackPlaneZCm) - RayOrigin.Z) / RayDir.Z;
		if (T > 0.0 && T <= static_cast<double>(InteractionConfig.MaxTraceDistanceCm))
		{
			OutWorldLocation = RayOrigin + RayDir * T;
			return true;
		}
	}
	return false;
}

void URVDDrawingSubsystem::SetInteractionConfig(const FRVDDrawInteractionConfig& InConfig)
{
	InteractionConfig = InConfig;
	if (ActiveDrawMode != ERVDDrawToolMode::None)
	{
		if (InteractionConfig.bEnableBuiltInMouseInput)
		{
			RegisterInputProcessorIfNeeded();
		}
		else
		{
			UnregisterInputProcessor();
		}
	}
}

void URVDDrawingSubsystem::SetActiveRibbonStyle(const FRVDRibbonStyle& InStyle)
{
	ActiveRibbonStyle = InStyle;
	if (ActiveDrawMode == ERVDDrawToolMode::Ribbon)
	{
		RefreshLivePreviewVisuals();
	}
}

void URVDDrawingSubsystem::SetActivePipeStyle(const FRVDPipeStyle& InStyle)
{
	ActivePipeStyle = InStyle;
	if (ActiveDrawMode == ERVDDrawToolMode::Pipe)
	{
		RefreshLivePreviewVisuals();
	}
}

void URVDDrawingSubsystem::SetActivePolygonStyle(const FRVDPolygonStyle& InStyle)
{
	ActivePolygonStyle = InStyle;
	if (ActiveDrawMode == ERVDDrawToolMode::Polygon)
	{
		RefreshLivePreviewVisuals();
	}
}

void URVDDrawingSubsystem::SetActiveCircleStyle(const FRVDCircleStyle& InStyle)
{
	ActiveCircleStyle = InStyle;
	if (ActiveDrawMode == ERVDDrawToolMode::CircleEllipse)
	{
		RefreshLivePreviewVisuals();
	}
}

void URVDDrawingSubsystem::SetActiveVertexBeamStyle(const FRVDVertexBeamStyle& InStyle)
{
	ActiveVertexBeamStyle = InStyle;
	if (ActiveDrawMode != ERVDDrawToolMode::None && ActiveDrawMode != ERVDDrawToolMode::POI)
	{
		RefreshLivePreviewVisuals();
	}
}

void URVDDrawingSubsystem::SetActivePOIStyle(const FRVDPOIStyle& InStyle)
{
	ActivePOIStyle = InStyle;
	if (ActiveDrawMode == ERVDDrawToolMode::POI)
	{
		RefreshLivePreviewVisuals();
	}
}

FGuid URVDDrawingSubsystem::SpawnPOI(const FVector& WorldLocation, const FRVDPOIStyle& Style)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return FGuid();
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ARVDPOIActor* NewPOI = World->SpawnActor<ARVDPOIActor>(ARVDPOIActor::StaticClass(), FTransform(WorldLocation), SpawnParams);
	if (!IsValid(NewPOI))
	{
		return FGuid();
	}

	const FGuid NewId = FGuid::NewGuid();
	++RunningSerialCounter;

	FRVDPOIStyle FinalStyle = Style;
	if (FinalStyle.Title.IsEmpty())
	{
		FinalStyle.Title = FText::FromString(FString::Printf(TEXT("POI #%d"), RunningSerialCounter));
	}

	NewPOI->ItemId = NewId;
	NewPOI->ApplyStyle(FinalStyle);
	NewPOI->OnPOIClicked.AddDynamic(this, &URVDDrawingSubsystem::HandleSpawnedPOIClicked);

	FRVDDrawnItemRecord Record;
	Record.ItemId = NewId;
	Record.PrimitiveType = ERVDPrimitiveType::POI;
	Record.DisplayName = FinalStyle.Title;
	Record.WorldPoints = { WorldLocation };
	Record.SpawnedActor = NewPOI;

	DrawnItems.Add(NewId, Record);
	OnItemCreated.Broadcast(Record);
	return NewId;
}

FGuid URVDDrawingSubsystem::SpawnRibbon(const TArray<FVector>& WorldPoints, const FRVDRibbonStyle& Style, const bool bSmoothSpline)
{
	UWorld* World = GetWorld();
	if (!World || WorldPoints.Num() < 2)
	{
		return FGuid();
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ARVDVectorShapeActor* ShapeActor = World->SpawnActor<ARVDVectorShapeActor>(ARVDVectorShapeActor::StaticClass(), FTransform(WorldPoints[0]), SpawnParams);
	if (!IsValid(ShapeActor))
	{
		return FGuid();
	}

	const FGuid NewId = FGuid::NewGuid();
	++RunningSerialCounter;

	ShapeActor->ItemId = NewId;
	ShapeActor->bAutoRebuildInConstruction = false;
	ShapeActor->RibbonStyle = Style;
	ShapeActor->VertexBeamStyle = ActiveVertexBeamStyle;
	if (!ShapeActor->SetWorldPointsAndRebuild(WorldPoints, ERVDPrimitiveType::Ribbon, bSmoothSpline))
	{
		ShapeActor->Destroy();
		return FGuid();
	}

	FRVDDrawnItemRecord Record;
	Record.ItemId = NewId;
	Record.PrimitiveType = ERVDPrimitiveType::Ribbon;
	Record.DisplayName = FText::FromString(FString::Printf(TEXT("条带线 #%d"), RunningSerialCounter));
	Record.WorldPoints = WorldPoints;
	Record.LengthOrPerimeterCm = IsValid(ShapeActor->VectorMeshComp) ? ShapeActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm() : 0.0f;
	Record.AreaSquareMeters = IsValid(ShapeActor->VectorMeshComp) ? ShapeActor->VectorMeshComp->GetLastBuiltAreaSquareMeters() : 0.0f;
	Record.SpawnedActor = ShapeActor;

	DrawnItems.Add(NewId, Record);
	OnItemCreated.Broadcast(Record);
	return NewId;
}

FGuid URVDDrawingSubsystem::SpawnPipe(const TArray<FVector>& WorldPoints, const FRVDPipeStyle& Style, const bool bSmoothSpline)
{
	UWorld* World = GetWorld();
	if (!World || WorldPoints.Num() < 2)
	{
		return FGuid();
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ARVDVectorShapeActor* ShapeActor = World->SpawnActor<ARVDVectorShapeActor>(ARVDVectorShapeActor::StaticClass(), FTransform(WorldPoints[0]), SpawnParams);
	if (!IsValid(ShapeActor))
	{
		return FGuid();
	}

	const FGuid NewId = FGuid::NewGuid();
	++RunningSerialCounter;

	ShapeActor->ItemId = NewId;
	ShapeActor->bAutoRebuildInConstruction = false;
	ShapeActor->PipeStyle = Style;
	ShapeActor->VertexBeamStyle = ActiveVertexBeamStyle;
	if (!ShapeActor->SetWorldPointsAndRebuild(WorldPoints, ERVDPrimitiveType::Pipe, bSmoothSpline))
	{
		ShapeActor->Destroy();
		return FGuid();
	}

	FRVDDrawnItemRecord Record;
	Record.ItemId = NewId;
	Record.PrimitiveType = ERVDPrimitiveType::Pipe;
	Record.DisplayName = FText::FromString(FString::Printf(TEXT("管道线 #%d"), RunningSerialCounter));
	Record.WorldPoints = WorldPoints;
	Record.LengthOrPerimeterCm = IsValid(ShapeActor->VectorMeshComp) ? ShapeActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm() : 0.0f;
	Record.SpawnedActor = ShapeActor;

	DrawnItems.Add(NewId, Record);
	OnItemCreated.Broadcast(Record);
	return NewId;
}

FGuid URVDDrawingSubsystem::SpawnPolygon(const TArray<FVector>& WorldBoundaryPoints, const FRVDPolygonStyle& Style)
{
	UWorld* World = GetWorld();
	if (!World || WorldBoundaryPoints.Num() < 3)
	{
		return FGuid();
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ARVDVectorShapeActor* ShapeActor = World->SpawnActor<ARVDVectorShapeActor>(ARVDVectorShapeActor::StaticClass(), FTransform(WorldBoundaryPoints[0]), SpawnParams);
	if (!IsValid(ShapeActor))
	{
		return FGuid();
	}

	const FGuid NewId = FGuid::NewGuid();
	++RunningSerialCounter;

	ShapeActor->ItemId = NewId;
	ShapeActor->bAutoRebuildInConstruction = false;
	ShapeActor->PolygonStyle = Style;
	ShapeActor->VertexBeamStyle = ActiveVertexBeamStyle;
	if (!ShapeActor->SetWorldPointsAndRebuild(WorldBoundaryPoints, ERVDPrimitiveType::Polygon, false))
	{
		ShapeActor->Destroy();
		return FGuid();
	}

	FRVDDrawnItemRecord Record;
	Record.ItemId = NewId;
	Record.PrimitiveType = ERVDPrimitiveType::Polygon;
	Record.DisplayName = FText::FromString(FString::Printf(TEXT("多边形面 #%d"), RunningSerialCounter));
	Record.WorldPoints = WorldBoundaryPoints;
	Record.LengthOrPerimeterCm = IsValid(ShapeActor->VectorMeshComp) ? ShapeActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm() : 0.0f;
	Record.AreaSquareMeters = IsValid(ShapeActor->VectorMeshComp) ? ShapeActor->VectorMeshComp->GetLastBuiltAreaSquareMeters() : 0.0f;
	Record.SpawnedActor = ShapeActor;

	DrawnItems.Add(NewId, Record);
	OnItemCreated.Broadcast(Record);
	return NewId;
}

FGuid URVDDrawingSubsystem::SpawnCircleEllipse(const FVector& WorldCenter, const FRVDCircleStyle& Style)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return FGuid();
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ARVDVectorShapeActor* ShapeActor = World->SpawnActor<ARVDVectorShapeActor>(ARVDVectorShapeActor::StaticClass(), FTransform(WorldCenter), SpawnParams);
	if (!IsValid(ShapeActor))
	{
		return FGuid();
	}

	const FGuid NewId = FGuid::NewGuid();
	++RunningSerialCounter;

	ShapeActor->ItemId = NewId;
	ShapeActor->bAutoRebuildInConstruction = false;
	ShapeActor->VertexBeamStyle = ActiveVertexBeamStyle;
	if (!ShapeActor->SetCircleCenterAndRebuild(WorldCenter, Style))
	{
		ShapeActor->Destroy();
		return FGuid();
	}

	FRVDDrawnItemRecord Record;
	Record.ItemId = NewId;
	Record.PrimitiveType = ERVDPrimitiveType::CircleEllipse;
	Record.DisplayName = FText::FromString(FString::Printf(TEXT("%s #%d"), Style.bUniformCircle ? TEXT("圆形区域") : TEXT("椭圆区域"), RunningSerialCounter));
	Record.WorldPoints = { WorldCenter };
	Record.LengthOrPerimeterCm = IsValid(ShapeActor->VectorMeshComp) ? ShapeActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm() : 0.0f;
	Record.AreaSquareMeters = IsValid(ShapeActor->VectorMeshComp) ? ShapeActor->VectorMeshComp->GetLastBuiltAreaSquareMeters() : 0.0f;
	Record.SpawnedActor = ShapeActor;

	DrawnItems.Add(NewId, Record);
	OnItemCreated.Broadcast(Record);
	return NewId;
}

AActor* URVDDrawingSubsystem::FindDrawnItemActor(const FGuid ItemId) const
{
	if (const FRVDDrawnItemRecord* Rec = DrawnItems.Find(ItemId))
	{
		return Rec->SpawnedActor.Get();
	}
	return nullptr;
}

bool URVDDrawingSubsystem::GetDrawnItemRecord(const FGuid ItemId, FRVDDrawnItemRecord& OutRecord) const
{
	if (const FRVDDrawnItemRecord* Rec = DrawnItems.Find(ItemId))
	{
		OutRecord = *Rec;
		return true;
	}
	return false;
}

bool URVDDrawingSubsystem::RefreshDrawnItemRecordFromActor(const FGuid ItemId)
{
	FRVDDrawnItemRecord* Rec = DrawnItems.Find(ItemId);
	if (!Rec)
	{
		return false;
	}
	if (ARVDVectorShapeActor* ShapeActor = Cast<ARVDVectorShapeActor>(Rec->SpawnedActor.Get()))
	{
		Rec->PrimitiveType = ShapeActor->ShapeType;
		if (ShapeActor->ShapeType == ERVDPrimitiveType::CircleEllipse)
		{
			Rec->WorldPoints = { ShapeActor->GetActorLocation() };
		}
		else
		{
			ShapeActor->GetWorldControlPoints(Rec->WorldPoints);
		}
		if (IsValid(ShapeActor->VectorMeshComp))
		{
			Rec->LengthOrPerimeterCm = ShapeActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm();
			Rec->AreaSquareMeters = ShapeActor->VectorMeshComp->GetLastBuiltAreaSquareMeters();
		}
		return true;
	}
	if (ARVDPOIActor* POIActor = Cast<ARVDPOIActor>(Rec->SpawnedActor.Get()))
	{
		Rec->PrimitiveType = ERVDPrimitiveType::POI;
		Rec->DisplayName = POIActor->POIStyle.Title;
		Rec->WorldPoints = { POIActor->GetActorLocation() };
		return true;
	}
	return false;
}

bool URVDDrawingSubsystem::RemoveDrawnItem(const FGuid ItemId)
{
	FRVDDrawnItemRecord Existing;
	if (!DrawnItems.RemoveAndCopyValue(ItemId, Existing))
	{
		return false;
	}
	if (AActor* Actor = Existing.SpawnedActor.Get())
	{
		if (IsValid(Actor))
		{
			Actor->Destroy();
		}
	}
	OnItemRemoved.Broadcast(ItemId);
	return true;
}

void URVDDrawingSubsystem::ClearAllDrawnItems()
{
	TArray<FGuid> Keys;
	DrawnItems.GetKeys(Keys);
	for (const FGuid& Key : Keys)
	{
		if (FRVDDrawnItemRecord* Rec = DrawnItems.Find(Key))
		{
			if (AActor* Actor = Rec->SpawnedActor.Get())
			{
				if (IsValid(Actor))
				{
					Actor->Destroy();
				}
			}
		}
	}
	DrawnItems.Reset();
	for (const FGuid& Key : Keys)
	{
		OnItemRemoved.Broadcast(Key);
	}
}

bool URVDDrawingSubsystem::SetItemVisible(const FGuid ItemId, const bool bVisible)
{
	const FRVDDrawnItemRecord* Rec = DrawnItems.Find(ItemId);
	if (!Rec)
	{
		return false;
	}
	if (AActor* Actor = Rec->SpawnedActor.Get())
	{
		if (IsValid(Actor))
		{
			Actor->SetActorHiddenInGame(!bVisible);
			return true;
		}
	}
	return false;
}

void URVDDrawingSubsystem::GetAllDrawnItems(TArray<FRVDDrawnItemRecord>& OutItems) const
{
	OutItems.Reset(DrawnItems.Num());
	for (const TPair<FGuid, FRVDDrawnItemRecord>& Pair : DrawnItems)
	{
		OutItems.Add(Pair.Value);
	}
}

void URVDDrawingSubsystem::ShowRuntimeToolbar()
{
	UWorld* World = GetWorld();
	if (!World || !World->IsGameWorld())
	{
		return;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (!PC)
	{
		return;
	}

	if (!IsValid(RuntimeToolbarWidget))
	{
		RuntimeToolbarWidget = CreateWidget<URVDRuntimeToolbarWidget>(PC, URVDRuntimeToolbarWidget::StaticClass());
		if (IsValid(RuntimeToolbarWidget))
		{
			RuntimeToolbarWidget->BindToDrawingSubsystem(this);
		}
	}

	if (IsValid(RuntimeToolbarWidget))
	{
		if (!RuntimeToolbarWidget->IsInViewport())
		{
			RuntimeToolbarWidget->AddToViewport(80);
		}
		RuntimeToolbarWidget->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		PC->bShowMouseCursor = true;
	}
}

void URVDDrawingSubsystem::HideRuntimeToolbar()
{
	if (IsValid(RuntimeToolbarWidget))
	{
		RuntimeToolbarWidget->RemoveFromParent();
		RuntimeToolbarWidget = nullptr;
	}
}

void URVDDrawingSubsystem::ToggleRuntimeToolbar()
{
	if (IsRuntimeToolbarVisible())
	{
		HideRuntimeToolbar();
	}
	else
	{
		ShowRuntimeToolbar();
	}
}

bool URVDDrawingSubsystem::IsRuntimeToolbarVisible() const
{
	return IsValid(RuntimeToolbarWidget) && RuntimeToolbarWidget->IsInViewport();
}

bool URVDDrawingSubsystem::IsCursorOverBlockingUI(const FVector2D& ScreenSpacePos) const
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return true;
	}
	UGameViewportClient* ViewportClient = World->GetGameViewport();
	if (!ViewportClient)
	{
		return true;
	}
	TSharedPtr<SViewport> GameViewport = ViewportClient->GetGameViewportWidget();
	if (!GameViewport.IsValid())
	{
		return true;
	}

	FSlateApplication& SlateApp = FSlateApplication::Get();
	const FWidgetPath WidgetPath = SlateApp.LocateWindowUnderMouse(
		ScreenSpacePos,
		SlateApp.GetInteractiveTopLevelWindows(),
		false);

	if (!WidgetPath.IsValid() || !WidgetPath.ContainsWidget(GameViewport.Get()))
	{
		return true;
	}

	// 若光标命中自定义运行时绘制工具栏面板，放行给 UI
	if (IsValid(RuntimeToolbarWidget))
	{
		TSharedPtr<SWidget> ToolbarBarWidget = RuntimeToolbarWidget->GetInteractiveBarSlateWidget();
		if (ToolbarBarWidget.IsValid() && WidgetPath.ContainsWidget(ToolbarBarWidget.Get()))
		{
			return true;
		}
	}

	// 检查最顶层命中控件：若落在场景视口/非交互透传层上允许画点，若落在任意按钮/滑块/输入框/可见 HUD 卡片上则拦截放行
	const TSharedRef<SWidget> LeafWidget = WidgetPath.GetLastWidget();
	if (LeafWidget == GameViewport.ToSharedRef())
	{
		return false;
	}
	const FName LeafType = LeafWidget->GetType();
	if (LeafType == TEXT("SViewport") || LeafType == TEXT("SGameLayerManager") || LeafType == TEXT("SObjectWidget"))
	{
		return false;
	}
	return true;
}

void URVDDrawingSubsystem::HandleInternalLeftClick()
{
	FVector HitPos = FVector::ZeroVector;
	if (TraceWorldUnderMouse(HitPos))
	{
		AddDrawPoint(HitPos);
	}
}

void URVDDrawingSubsystem::HandleInternalFinishAction()
{
	if (ActiveDrawMode == ERVDDrawToolMode::POI)
	{
		SetDrawToolMode(ERVDDrawToolMode::None);
		return;
	}
	FGuid CreatedId;
	CommitCurrentDrawing(CreatedId);
}

void URVDDrawingSubsystem::HandleInternalUndoAction()
{
	UndoLastPoint();
}

void URVDDrawingSubsystem::HandleInternalCancelAction()
{
	CancelCurrentDrawing(true);
}

void URVDDrawingSubsystem::RegisterInputProcessorIfNeeded()
{
	if (bInputProcessorRegistered || !InteractionConfig.bEnableBuiltInMouseInput || !FSlateApplication::IsInitialized())
	{
		return;
	}
	UWorld* World = GetWorld();
	if (!World || !World->IsGameWorld())
	{
		return;
	}

	if (!InputProcessor.IsValid())
	{
		InputProcessor = MakeShared<FRVDDrawInputProcessor>(this);
	}
	FSlateApplication::Get().RegisterInputPreProcessor(InputProcessor, 0);
	bInputProcessorRegistered = true;
}

void URVDDrawingSubsystem::UnregisterInputProcessor()
{
	if (!bInputProcessorRegistered)
	{
		return;
	}
	if (FSlateApplication::IsInitialized() && InputProcessor.IsValid())
	{
		FSlateApplication::Get().UnregisterInputPreProcessor(InputProcessor);
	}
	bInputProcessorRegistered = false;
}

ARVDVectorShapeActor* URVDDrawingSubsystem::EnsurePreviewShapeActor()
{
	if (IsValid(PreviewShapeActor))
	{
		return PreviewShapeActor;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.ObjectFlags |= RF_Transient;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	PreviewShapeActor = World->SpawnActor<ARVDVectorShapeActor>(ARVDVectorShapeActor::StaticClass(), FTransform::Identity, SpawnParams);
	if (IsValid(PreviewShapeActor))
	{
		PreviewShapeActor->bAutoRebuildInConstruction = false;
		PreviewShapeActor->SetActorHiddenInGame(true);
	}
	return PreviewShapeActor;
}

ARVDPOIActor* URVDDrawingSubsystem::EnsurePreviewCursorMarker()
{
	if (IsValid(PreviewCursorActor))
	{
		return PreviewCursorActor;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.ObjectFlags |= RF_Transient;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	PreviewCursorActor = World->SpawnActor<ARVDPOIActor>(ARVDPOIActor::StaticClass(), FTransform::Identity, SpawnParams);
	if (IsValid(PreviewCursorActor))
	{
		FRVDPOIStyle MarkerStyle;
		MarkerStyle.Title = NSLOCTEXT("RVD", "PreviewCursorTip", "+ 落点");
		MarkerStyle.AnchorRadiusCm = 32.0f;
		MarkerStyle.PinHeightCm = 80.0f;
		MarkerStyle.bEnableClickHit = false;
		MarkerStyle.AccentColor = FLinearColor(0.20f, 0.86f, 0.98f, 1.0f);
		PreviewCursorActor->ApplyStyle(MarkerStyle);
		PreviewCursorActor->SetActorHiddenInGame(true);
	}
	return PreviewCursorActor;
}

void URVDDrawingSubsystem::ClearLivePreviewVisuals()
{
	if (IsValid(PreviewShapeActor))
	{
		if (IsValid(PreviewShapeActor->VectorMeshComp))
		{
			PreviewShapeActor->VectorMeshComp->ClearAllSections();
		}
		PreviewShapeActor->SetActorHiddenInGame(true);
	}
	if (IsValid(PreviewCursorActor))
	{
		PreviewCursorActor->SetActorHiddenInGame(true);
	}
}

void URVDDrawingSubsystem::RefreshLivePreviewVisuals()
{
	if (ActiveDrawMode == ERVDDrawToolMode::None)
	{
		ClearLivePreviewVisuals();
		return;
	}

	// 1. 悬停光标锚点指示器
	if (bHasHoverPoint)
	{
		if (ARVDPOIActor* CursorMarker = EnsurePreviewCursorMarker())
		{
			CursorMarker->SetActorLocation(CurrentHoverPoint);
			CursorMarker->SetActorHiddenInGame(false);
		}
	}

	if (ActiveDrawMode == ERVDDrawToolMode::POI)
	{
		if (IsValid(PreviewShapeActor))
		{
			PreviewShapeActor->SetActorHiddenInGame(true);
		}
		OnPreviewUpdated.Broadcast(0, 0.0f, 0.0f);
		return;
	}

	// 2. 拼接橡皮筋预览点集 = 已落点 + 当前鼠标悬停虚拟点
	TArray<FVector> PreviewPoints = PendingPoints;
	if (bHasHoverPoint)
	{
		if (PreviewPoints.IsEmpty() || FVector::DistSquared(PreviewPoints.Last(), CurrentHoverPoint) > 9.0)
		{
			PreviewPoints.Add(CurrentHoverPoint);
		}
	}

	if (PreviewPoints.Num() < 2)
	{
		if (IsValid(PreviewShapeActor))
		{
			PreviewShapeActor->SetActorHiddenInGame(true);
		}
		OnPreviewUpdated.Broadcast(PendingPoints.Num(), 0.0f, 0.0f);
		return;
	}

	ARVDVectorShapeActor* PreviewActor = EnsurePreviewShapeActor();
	if (!IsValid(PreviewActor))
	{
		return;
	}

	PreviewActor->SetActorLocation(PreviewPoints[0]);
	PreviewActor->SetActorHiddenInGame(false);
	PreviewActor->VertexBeamStyle = ActiveVertexBeamStyle;

	float PreviewLenCm = 0.0f;
	float PreviewAreaSqM = 0.0f;

	if (ActiveDrawMode == ERVDDrawToolMode::Ribbon)
	{
		PreviewActor->RibbonStyle = ActiveRibbonStyle;
		PreviewActor->RibbonStyle.Opacity = FMath::Clamp(ActiveRibbonStyle.Opacity * 0.78f, 0.2f, 0.85f);
		if (PreviewActor->SetWorldPointsAndRebuild(PreviewPoints, ERVDPrimitiveType::Ribbon, false) && IsValid(PreviewActor->VectorMeshComp))
		{
			PreviewLenCm = PreviewActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm();
		}
	}
	else if (ActiveDrawMode == ERVDDrawToolMode::Pipe)
	{
		PreviewActor->PipeStyle = ActivePipeStyle;
		PreviewActor->PipeStyle.Opacity = FMath::Clamp(ActivePipeStyle.Opacity * 0.78f, 0.2f, 0.85f);
		if (PreviewActor->SetWorldPointsAndRebuild(PreviewPoints, ERVDPrimitiveType::Pipe, false) && IsValid(PreviewActor->VectorMeshComp))
		{
			PreviewLenCm = PreviewActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm();
		}
	}
	else if (ActiveDrawMode == ERVDDrawToolMode::Polygon)
	{
		if (PreviewPoints.Num() >= 3)
		{
			PreviewActor->PolygonStyle = ActivePolygonStyle;
			if (PreviewActor->SetWorldPointsAndRebuild(PreviewPoints, ERVDPrimitiveType::Polygon, false) && IsValid(PreviewActor->VectorMeshComp))
			{
				PreviewLenCm = PreviewActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm();
				PreviewAreaSqM = PreviewActor->VectorMeshComp->GetLastBuiltAreaSquareMeters();
			}
		}
		else
		{
			// 仅 2 个点时先用边框宽度条带预览首条边，第 3 点立即实时成面
			FRVDRibbonStyle EdgePreviewStyle;
			EdgePreviewStyle.WidthCm = FMath::Max(16.0f, ActivePolygonStyle.OutlineWidthCm);
			EdgePreviewStyle.bEnableEndArrowHead = false;
			EdgePreviewStyle.StartColor = ActivePolygonStyle.OutlineColor;
			EdgePreviewStyle.EndColor = ActivePolygonStyle.OutlineColor;
			EdgePreviewStyle.HeightOffsetCm = ActivePolygonStyle.HeightOffsetCm + 2.0f;
			PreviewActor->RibbonStyle = EdgePreviewStyle;
			if (PreviewActor->SetWorldPointsAndRebuild(PreviewPoints, ERVDPrimitiveType::Ribbon, false) && IsValid(PreviewActor->VectorMeshComp))
			{
				PreviewLenCm = PreviewActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm();
			}
		}
	}
	else if (ActiveDrawMode == ERVDDrawToolMode::CircleEllipse)
	{
		FRVDCircleStyle PreviewCircle = ActiveCircleStyle;
		const FVector Center = PreviewPoints[0];
		const FVector2D DeltaA(PreviewPoints[1].X - Center.X, PreviewPoints[1].Y - Center.Y);
		PreviewCircle.RadiusXCm = FMath::Max(20.0f, static_cast<float>(DeltaA.Size()));
		if (!PreviewCircle.bUniformCircle)
		{
			PreviewCircle.EllipseYawDeg = FMath::RadiansToDegrees(FMath::Atan2(DeltaA.Y, DeltaA.X));
			if (PreviewPoints.Num() >= 3)
			{
				const FVector2D DirX = DeltaA.GetSafeNormal();
				const FVector2D DirY(-DirX.Y, DirX.X);
				const FVector2D DeltaB(PreviewPoints[2].X - Center.X, PreviewPoints[2].Y - Center.Y);
				PreviewCircle.RadiusYCm = FMath::Max(20.0f, FMath::Abs(static_cast<float>(FVector2D::DotProduct(DeltaB, DirY))));
			}
			else
			{
				PreviewCircle.RadiusYCm = FMath::Max(20.0f, PreviewCircle.RadiusXCm * 0.60f);
			}
		}
		if (PreviewActor->SetCircleCenterAndRebuild(Center, PreviewCircle) && IsValid(PreviewActor->VectorMeshComp))
		{
			PreviewLenCm = PreviewActor->VectorMeshComp->GetLastBuiltLengthOrPerimeterCm();
			PreviewAreaSqM = PreviewActor->VectorMeshComp->GetLastBuiltAreaSquareMeters();
		}
	}

	OnPreviewUpdated.Broadcast(PendingPoints.Num(), PreviewLenCm, PreviewAreaSqM);
}

void URVDDrawingSubsystem::HandleSpawnedPOIClicked(ARVDPOIActor* ClickedPOI)
{
	if (IsValid(ClickedPOI))
	{
		OnPOIClicked.Broadcast(ClickedPOI->ItemId, ClickedPOI);
	}
}
