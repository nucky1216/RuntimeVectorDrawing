// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDRuntimeToolbarWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "RVDDrawingSubsystem.h"

namespace RVDToolbarColors
{
	static const FLinearColor PanelBg(0.06f, 0.09f, 0.13f, 0.92f);
	static const FLinearColor BtnIdle(0.14f, 0.19f, 0.27f, 1.0f);
	static const FLinearColor BtnActive(0.10f, 0.56f, 0.92f, 1.0f);
	static const FLinearColor BtnAction(0.16f, 0.24f, 0.34f, 1.0f);
	static const FLinearColor BtnDanger(0.68f, 0.18f, 0.22f, 1.0f);

	static const FLinearColor SwatchBlue(0.12f, 0.56f, 0.96f, 1.0f);
	static const FLinearColor SwatchGreen(0.08f, 0.74f, 0.46f, 1.0f);
	static const FLinearColor SwatchAmber(0.96f, 0.62f, 0.14f, 1.0f);
	static const FLinearColor SwatchCoral(0.92f, 0.28f, 0.34f, 1.0f);
	static const FLinearColor SwatchViolet(0.62f, 0.36f, 0.96f, 1.0f);
}

TSharedRef<SWidget> URVDRuntimeToolbarWidget::RebuildWidget()
{
	if (WidgetTree && WidgetTree->RootWidget == nullptr)
	{
		UCanvasPanel* RootCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("RVDToolbarCanvas"));
		RootCanvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);

		UBorder* PanelBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("RVDToolbarPanel"));
		PanelBorder->SetBrushColor(RVDToolbarColors::PanelBg);
		PanelBorder->SetPadding(FMargin(10.0f, 8.0f));
		PanelBorder->SetVisibility(ESlateVisibility::Visible);
		InteractivePanelBorder = PanelBorder;

		if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(PanelBorder))
		{
			PanelSlot->SetAnchors(FAnchors(0.5f, 0.0f, 0.5f, 0.0f));
			PanelSlot->SetAlignment(FVector2D(0.5f, 0.0f));
			PanelSlot->SetPosition(FVector2D(0.0f, 18.0f));
			PanelSlot->SetAutoSize(true);
		}

		UVerticalBox* MainVBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("RVDToolbarVBox"));
		PanelBorder->SetContent(MainVBox);

		UHorizontalBox* TopRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("RVDToolbarTopRow"));
		MainVBox->AddChildToVerticalBox(TopRow);

		auto MakeButton = [this, TopRow](const TCHAR* Name, const FString& Label, const FLinearColor& BgColor, const float MinWidth = 0.0f) -> UButton*
		{
			UButton* Btn = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
			Btn->SetBackgroundColor(BgColor);

			UTextBlock* Txt = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), *FString::Printf(TEXT("%s_Txt"), Name));
			Txt->SetText(FText::FromString(Label));
			Txt->SetColorAndOpacity(FSlateColor(FLinearColor(0.96f, 0.98f, 1.0f, 1.0f)));
			FSlateFontInfo FontInfo = Txt->GetFont();
			FontInfo.Size = 10;
			Txt->SetFont(FontInfo);
			Btn->SetContent(Txt);

			if (MinWidth > 0.0f)
			{
				USizeBox* SB = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), *FString::Printf(TEXT("%s_Box"), Name));
				SB->SetMinDesiredWidth(MinWidth);
				SB->SetContent(Btn);
				if (UHorizontalBoxSlot* Slot = TopRow->AddChildToHorizontalBox(SB))
				{
					Slot->SetPadding(FMargin(2.0f, 0.0f));
					Slot->SetVerticalAlignment(VAlign_Center);
				}
			}
			else if (UHorizontalBoxSlot* Slot = TopRow->AddChildToHorizontalBox(Btn))
			{
				Slot->SetPadding(FMargin(2.0f, 0.0f));
				Slot->SetVerticalAlignment(VAlign_Center);
			}
			return Btn;
		};

		// 1. 模式切换按钮组
		BtnModeNone = MakeButton(TEXT("BtnNone"), TEXT("指针"), RVDToolbarColors::BtnActive);
		BtnModeNone->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickModeNone);

		BtnModePOI = MakeButton(TEXT("BtnPOI"), TEXT("POI点位"), RVDToolbarColors::BtnIdle);
		BtnModePOI->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickModePOI);

		BtnModeRibbon = MakeButton(TEXT("BtnRibbon"), TEXT("条带线"), RVDToolbarColors::BtnIdle);
		BtnModeRibbon->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickModeRibbon);

		BtnModePipe = MakeButton(TEXT("BtnPipe"), TEXT("3D管道"), RVDToolbarColors::BtnIdle);
		BtnModePipe->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickModePipe);

		BtnModePolygon = MakeButton(TEXT("BtnPolygon"), TEXT("多边形面"), RVDToolbarColors::BtnIdle);
		BtnModePolygon->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickModePolygon);

		// 2. 线宽 / 管径快速调节
		UButton* BtnMinus = MakeButton(TEXT("BtnSizeMinus"), TEXT("-"), RVDToolbarColors::BtnAction, 26.0f);
		BtnMinus->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickSizeMinus);

		UTextBlock* SizeTxt = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SizeValText"));
		SizeTxt->SetText(FText::FromString(TEXT("宽 140cm")));
		SizeTxt->SetColorAndOpacity(FSlateColor(FLinearColor(0.82f, 0.92f, 1.0f, 1.0f)));
		{
			FSlateFontInfo FontInfo = SizeTxt->GetFont();
			FontInfo.Size = 10;
			SizeTxt->SetFont(FontInfo);
		}
		if (UHorizontalBoxSlot* SizeSlot = TopRow->AddChildToHorizontalBox(SizeTxt))
		{
			SizeSlot->SetPadding(FMargin(5.0f, 0.0f));
			SizeSlot->SetVerticalAlignment(VAlign_Center);
		}
		SizeValueText = SizeTxt;

		UButton* BtnPlus = MakeButton(TEXT("BtnSizePlus"), TEXT("+"), RVDToolbarColors::BtnAction, 26.0f);
		BtnPlus->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickSizePlus);

		BtnThroughWall = MakeButton(TEXT("BtnThroughWall"), TEXT("透视:关"), RVDToolbarColors::BtnAction);
		BtnThroughWall->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickToggleThroughWall);

		// 3. 5 色快捷色板
		auto MakeSwatch = [this, TopRow](const TCHAR* Name, const FLinearColor& SwatchColor) -> UButton*
		{
			USizeBox* SB = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), *FString::Printf(TEXT("%s_SB"), Name));
			SB->SetWidthOverride(20.0f);
			SB->SetHeightOverride(20.0f);
			UButton* Btn = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
			Btn->SetBackgroundColor(SwatchColor);
			SB->SetContent(Btn);
			if (UHorizontalBoxSlot* Slot = TopRow->AddChildToHorizontalBox(SB))
			{
				Slot->SetPadding(FMargin(2.0f, 0.0f));
				Slot->SetVerticalAlignment(VAlign_Center);
			}
			return Btn;
		};

		MakeSwatch(TEXT("SwatchBlue"), RVDToolbarColors::SwatchBlue)->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleColorBlue);
		MakeSwatch(TEXT("SwatchGreen"), RVDToolbarColors::SwatchGreen)->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleColorGreen);
		MakeSwatch(TEXT("SwatchAmber"), RVDToolbarColors::SwatchAmber)->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleColorAmber);
		MakeSwatch(TEXT("SwatchCoral"), RVDToolbarColors::SwatchCoral)->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleColorCoral);
		MakeSwatch(TEXT("SwatchViolet"), RVDToolbarColors::SwatchViolet)->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleColorViolet);

		// 4. 操作按钮组
		UButton* BtnUndo = MakeButton(TEXT("BtnUndo"), TEXT("撤销点"), RVDToolbarColors::BtnAction);
		BtnUndo->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickUndo);

		UButton* BtnCommit = MakeButton(TEXT("BtnCommit"), TEXT("完成"), RVDToolbarColors::BtnAction);
		BtnCommit->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickCommit);

		UButton* BtnClear = MakeButton(TEXT("BtnClear"), TEXT("清空全部"), RVDToolbarColors::BtnDanger);
		BtnClear->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickClearAll);

		UButton* BtnClose = MakeButton(TEXT("BtnClose"), TEXT("×"), RVDToolbarColors::BtnIdle, 26.0f);
		BtnClose->OnClicked.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleClickCloseToolbar);

		// 5. 底部实时操作提示与量测状态行
		UTextBlock* HintTxt = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("RVDStatusHint"));
		HintTxt->SetColorAndOpacity(FSlateColor(FLinearColor(0.74f, 0.85f, 0.96f, 0.95f)));
		{
			FSlateFontInfo FontInfo = HintTxt->GetFont();
			FontInfo.Size = 9;
			HintTxt->SetFont(FontInfo);
		}
		MainVBox->AddChildToVerticalBox(HintTxt);
		StatusHintText = HintTxt;

		WidgetTree->RootWidget = RootCanvas;
	}

	SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	RefreshVisualState();
	return Super::RebuildWidget();
}

void URVDRuntimeToolbarWidget::NativeDestruct()
{
	UnbindSubsystem();
	Super::NativeDestruct();
}

void URVDRuntimeToolbarWidget::BindToDrawingSubsystem(URVDDrawingSubsystem* InSubsystem)
{
	UnbindSubsystem();
	BoundSubsystem = InSubsystem;
	if (IsValid(InSubsystem))
	{
		InSubsystem->OnDrawModeChanged.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleSubsystemModeChanged);
		InSubsystem->OnPreviewUpdated.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleSubsystemPreviewUpdated);
		InSubsystem->OnItemCreated.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleSubsystemItemCreated);
		InSubsystem->OnItemRemoved.AddDynamic(this, &URVDRuntimeToolbarWidget::HandleSubsystemItemRemoved);
	}
	RefreshVisualState();
}

void URVDRuntimeToolbarWidget::UnbindSubsystem()
{
	if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get())
	{
		Sub->OnDrawModeChanged.RemoveAll(this);
		Sub->OnPreviewUpdated.RemoveAll(this);
		Sub->OnItemCreated.RemoveAll(this);
		Sub->OnItemRemoved.RemoveAll(this);
	}
	BoundSubsystem.Reset();
}

TSharedPtr<SWidget> URVDRuntimeToolbarWidget::GetInteractiveBarSlateWidget() const
{
	if (UBorder* Panel = InteractivePanelBorder.Get())
	{
		return Panel->GetCachedWidget();
	}
	return nullptr;
}

void URVDRuntimeToolbarWidget::RefreshVisualState()
{
	URVDDrawingSubsystem* Sub = BoundSubsystem.Get();
	const ERVDDrawToolMode Mode = Sub ? Sub->GetDrawToolMode() : ERVDDrawToolMode::None;

	auto SetActiveHighlight = [](const TWeakObjectPtr<UButton>& BtnPtr, const bool bActive)
	{
		if (UButton* Btn = BtnPtr.Get())
		{
			Btn->SetBackgroundColor(bActive ? RVDToolbarColors::BtnActive : RVDToolbarColors::BtnIdle);
		}
	};

	SetActiveHighlight(BtnModeNone, Mode == ERVDDrawToolMode::None);
	SetActiveHighlight(BtnModePOI, Mode == ERVDDrawToolMode::POI);
	SetActiveHighlight(BtnModeRibbon, Mode == ERVDDrawToolMode::Ribbon);
	SetActiveHighlight(BtnModePipe, Mode == ERVDDrawToolMode::Pipe);
	SetActiveHighlight(BtnModePolygon, Mode == ERVDDrawToolMode::Polygon);

	if (Sub && SizeValueText.IsValid())
	{
		if (Mode == ERVDDrawToolMode::Pipe)
		{
			SizeValueText->SetText(FText::FromString(FString::Printf(TEXT("半径 %.0fcm"), Sub->GetActivePipeStyle().RadiusCm)));
		}
		else if (Mode == ERVDDrawToolMode::Polygon)
		{
			SizeValueText->SetText(FText::FromString(FString::Printf(TEXT("边框 %.0fcm"), Sub->GetActivePolygonStyle().OutlineWidthCm)));
		}
		else
		{
			SizeValueText->SetText(FText::FromString(FString::Printf(TEXT("宽 %.0fcm"), Sub->GetActiveRibbonStyle().WidthCm)));
		}
	}

	if (Sub && BtnThroughWall.IsValid())
	{
		const bool bTW = Sub->GetActiveRibbonStyle().bThroughWall;
		BtnThroughWall->SetBackgroundColor(bTW ? RVDToolbarColors::BtnActive : RVDToolbarColors::BtnAction);
		if (UTextBlock* Txt = Cast<UTextBlock>(BtnThroughWall->GetContent()))
		{
			Txt->SetText(FText::FromString(bTW ? TEXT("透视:开") : TEXT("透视:关")));
		}
	}

	if (StatusHintText.IsValid())
	{
		const int32 TotalCount = Sub ? Sub->GetDrawnItemCount() : 0;
		FString Hint;
		switch (Mode)
		{
		case ERVDDrawToolMode::POI:
			Hint = FString::Printf(TEXT("【POI点位模式】左键点击场景放置点位图标 · Esc退出 | 已创建图元: %d"), TotalCount);
			break;
		case ERVDDrawToolMode::Ribbon:
			Hint = FString::Printf(TEXT("【条带线模式】左键加点 · 右键短按/Enter完成 · Backspace撤销 · 已落 %d 点 · 长度 %.1fm | 已创建: %d"),
				CachedPendingPoints, CachedPreviewLenCm * 0.01f, TotalCount);
			break;
		case ERVDDrawToolMode::Pipe:
			Hint = FString::Printf(TEXT("【3D管道模式】左键加点 · 右键短按/Enter完成 · Backspace撤销 · 已落 %d 点 · 长度 %.1fm | 已创建: %d"),
				CachedPendingPoints, CachedPreviewLenCm * 0.01f, TotalCount);
			break;
		case ERVDDrawToolMode::Polygon:
			Hint = FString::Printf(TEXT("【多边形面模式】左键加点(>=3点) · 右键短按/Enter闭合 · 已落 %d 点 · 面积 %.1fm² · 周长 %.1fm | 已创建: %d"),
				CachedPendingPoints, CachedPreviewAreaSqM, CachedPreviewLenCm * 0.01f, TotalCount);
			break;
		case ERVDDrawToolMode::None:
		default:
			Hint = FString::Printf(TEXT("【指针模式】选择上方工具开始动态绘制（支持按住右键旋转视角）| 已创建图元: %d"), TotalCount);
			break;
		}
		StatusHintText->SetText(FText::FromString(Hint));
	}
}

void URVDRuntimeToolbarWidget::ApplyActivePresetColor(const FLinearColor& NewColor)
{
	URVDDrawingSubsystem* Sub = BoundSubsystem.Get();
	if (!Sub)
	{
		return;
	}

	FRVDRibbonStyle Ribbon = Sub->GetActiveRibbonStyle();
	Ribbon.StartColor = NewColor;
	Ribbon.EndColor = NewColor;
	Sub->SetActiveRibbonStyle(Ribbon);

	FRVDPipeStyle Pipe = Sub->GetActivePipeStyle();
	Pipe.StartColor = NewColor;
	Pipe.EndColor = NewColor;
	Sub->SetActivePipeStyle(Pipe);

	FRVDPolygonStyle Poly = Sub->GetActivePolygonStyle();
	Poly.FillColor = FLinearColor(NewColor.R, NewColor.G, NewColor.B, 0.42f);
	Poly.OutlineColor = NewColor;
	Sub->SetActivePolygonStyle(Poly);

	FRVDPOIStyle POI = Sub->GetActivePOIStyle();
	POI.AccentColor = NewColor;
	Sub->SetActivePOIStyle(POI);
}

void URVDRuntimeToolbarWidget::HandleClickModeNone()    { if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get()) { Sub->SetDrawToolMode(ERVDDrawToolMode::None); } }
void URVDRuntimeToolbarWidget::HandleClickModePOI()     { if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get()) { Sub->SetDrawToolMode(ERVDDrawToolMode::POI); } }
void URVDRuntimeToolbarWidget::HandleClickModeRibbon()  { if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get()) { Sub->SetDrawToolMode(ERVDDrawToolMode::Ribbon); } }
void URVDRuntimeToolbarWidget::HandleClickModePipe()    { if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get()) { Sub->SetDrawToolMode(ERVDDrawToolMode::Pipe); } }
void URVDRuntimeToolbarWidget::HandleClickModePolygon() { if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get()) { Sub->SetDrawToolMode(ERVDDrawToolMode::Polygon); } }

void URVDRuntimeToolbarWidget::HandleClickSizeMinus()
{
	URVDDrawingSubsystem* Sub = BoundSubsystem.Get();
	if (!Sub) return;

	if (Sub->GetDrawToolMode() == ERVDDrawToolMode::Pipe)
	{
		FRVDPipeStyle Style = Sub->GetActivePipeStyle();
		Style.RadiusCm = FMath::Max(10.0f, Style.RadiusCm - 10.0f);
		Style.HeightOffsetCm = Style.RadiusCm;
		Sub->SetActivePipeStyle(Style);
	}
	else if (Sub->GetDrawToolMode() == ERVDDrawToolMode::Polygon)
	{
		FRVDPolygonStyle Style = Sub->GetActivePolygonStyle();
		Style.OutlineWidthCm = FMath::Max(6.0f, Style.OutlineWidthCm - 8.0f);
		Sub->SetActivePolygonStyle(Style);
	}
	else
	{
		FRVDRibbonStyle Style = Sub->GetActiveRibbonStyle();
		Style.WidthCm = FMath::Max(20.0f, Style.WidthCm - 40.0f);
		Sub->SetActiveRibbonStyle(Style);
	}
	RefreshVisualState();
}

void URVDRuntimeToolbarWidget::HandleClickSizePlus()
{
	URVDDrawingSubsystem* Sub = BoundSubsystem.Get();
	if (!Sub) return;

	if (Sub->GetDrawToolMode() == ERVDDrawToolMode::Pipe)
	{
		FRVDPipeStyle Style = Sub->GetActivePipeStyle();
		Style.RadiusCm = FMath::Min(300.0f, Style.RadiusCm + 10.0f);
		Style.HeightOffsetCm = Style.RadiusCm;
		Sub->SetActivePipeStyle(Style);
	}
	else if (Sub->GetDrawToolMode() == ERVDDrawToolMode::Polygon)
	{
		FRVDPolygonStyle Style = Sub->GetActivePolygonStyle();
		Style.OutlineWidthCm = FMath::Min(200.0f, Style.OutlineWidthCm + 8.0f);
		Sub->SetActivePolygonStyle(Style);
	}
	else
	{
		FRVDRibbonStyle Style = Sub->GetActiveRibbonStyle();
		Style.WidthCm = FMath::Min(2000.0f, Style.WidthCm + 40.0f);
		Sub->SetActiveRibbonStyle(Style);
	}
	RefreshVisualState();
}

void URVDRuntimeToolbarWidget::HandleClickToggleThroughWall()
{
	if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get())
	{
		FRVDRibbonStyle Style = Sub->GetActiveRibbonStyle();
		Style.bThroughWall = !Style.bThroughWall;
		Sub->SetActiveRibbonStyle(Style);
		RefreshVisualState();
	}
}

void URVDRuntimeToolbarWidget::HandleClickUndo()   { if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get()) { Sub->UndoLastPoint(); } }
void URVDRuntimeToolbarWidget::HandleClickCommit()
{
	if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get())
	{
		FGuid CreatedId;
		Sub->CommitCurrentDrawing(CreatedId);
	}
}
void URVDRuntimeToolbarWidget::HandleClickClearAll()
{
	if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get())
	{
		Sub->CancelCurrentDrawing(false);
		Sub->ClearAllDrawnItems();
	}
}
void URVDRuntimeToolbarWidget::HandleClickCloseToolbar()
{
	if (URVDDrawingSubsystem* Sub = BoundSubsystem.Get())
	{
		Sub->SetDrawToolMode(ERVDDrawToolMode::None);
		Sub->HideRuntimeToolbar();
	}
}

void URVDRuntimeToolbarWidget::HandleColorBlue()   { ApplyActivePresetColor(RVDToolbarColors::SwatchBlue); }
void URVDRuntimeToolbarWidget::HandleColorGreen()  { ApplyActivePresetColor(RVDToolbarColors::SwatchGreen); }
void URVDRuntimeToolbarWidget::HandleColorAmber()  { ApplyActivePresetColor(RVDToolbarColors::SwatchAmber); }
void URVDRuntimeToolbarWidget::HandleColorCoral()  { ApplyActivePresetColor(RVDToolbarColors::SwatchCoral); }
void URVDRuntimeToolbarWidget::HandleColorViolet() { ApplyActivePresetColor(RVDToolbarColors::SwatchViolet); }

void URVDRuntimeToolbarWidget::HandleSubsystemModeChanged(ERVDDrawToolMode NewMode) { RefreshVisualState(); }
void URVDRuntimeToolbarWidget::HandleSubsystemPreviewUpdated(const int32 PlacedCount, const float PreviewLenCm, const float PreviewAreaSqM)
{
	CachedPendingPoints = PlacedCount;
	CachedPreviewLenCm = PreviewLenCm;
	CachedPreviewAreaSqM = PreviewAreaSqM;
	RefreshVisualState();
}
void URVDRuntimeToolbarWidget::HandleSubsystemItemCreated(const FRVDDrawnItemRecord& Record) { RefreshVisualState(); }
void URVDRuntimeToolbarWidget::HandleSubsystemItemRemoved(FGuid RemovedId) { RefreshVisualState(); }
