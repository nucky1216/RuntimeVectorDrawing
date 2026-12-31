// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDPOIActor.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/SceneComponent.h"
#include "Components/SizeBox.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/WidgetComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Framework/Application/SlateApplication.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "RVDPrimitivesComponent.h"

const FName ARVDPOIActor::EditorPreviewActorTag(TEXT("RVD_EditorPreview"));

TSharedRef<SWidget> URVDPOIWidget::RebuildWidget()
{
	if (WidgetTree && WidgetTree->RootWidget == nullptr)
	{
		UBorder* OuterCard = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("POICardBorder"));
		OuterCard->SetBrushColor(FLinearColor(0.06f, 0.09f, 0.14f, 0.88f));
		OuterCard->SetPadding(FMargin(8.0f, 5.0f));
		OuterCard->SetVisibility(ESlateVisibility::HitTestInvisible);
		CardBorder = OuterCard;

		UHorizontalBox* HBox = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("POIHBox"));
		OuterCard->SetContent(HBox);

		USizeBox* IconBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("POIIconSize"));
		IconBox->SetWidthOverride(24.0f);
		IconBox->SetHeightOverride(24.0f);
		if (UHorizontalBoxSlot* IconSlot = HBox->AddChildToHorizontalBox(IconBox))
		{
			IconSlot->SetPadding(FMargin(0.0f, 0.0f, 7.0f, 0.0f));
			IconSlot->SetVerticalAlignment(VAlign_Center);
		}

		UBorder* Badge = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("POIIconBadge"));
		Badge->SetBrushColor(FLinearColor(0.96f, 0.58f, 0.14f, 1.0f));
		Badge->SetPadding(FMargin(2.0f));
		IconBox->SetContent(Badge);
		IconBadgeBorder = Badge;

		UImage* Img = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(), TEXT("POIIconImage"));
		Img->SetVisibility(ESlateVisibility::Collapsed);
		Badge->SetContent(Img);
		IconImage = Img;

		UVerticalBox* TextCol = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("POITextCol"));
		if (UHorizontalBoxSlot* TextSlot = HBox->AddChildToHorizontalBox(TextCol))
		{
			TextSlot->SetVerticalAlignment(VAlign_Center);
		}

		UTextBlock* Title = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("POITitle"));
		Title->SetText(NSLOCTEXT("RVD", "DefaultPOITitle", "POI"));
		Title->SetColorAndOpacity(FSlateColor(FLinearColor(0.97f, 0.98f, 1.0f, 1.0f)));
		{
			FSlateFontInfo FontInfo = Title->GetFont();
			FontInfo.Size = 12;
			Title->SetFont(FontInfo);
		}
		TextCol->AddChildToVerticalBox(Title);
		TitleText = Title;

		UTextBlock* Sub = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("POISubtitle"));
		Sub->SetColorAndOpacity(FSlateColor(FLinearColor(0.70f, 0.82f, 0.94f, 0.92f)));
		Sub->SetVisibility(ESlateVisibility::Collapsed);
		{
			FSlateFontInfo FontInfo = Sub->GetFont();
			FontInfo.Size = 9;
			Sub->SetFont(FontInfo);
		}
		TextCol->AddChildToVerticalBox(Sub);
		SubtitleText = Sub;

		WidgetTree->RootWidget = OuterCard;
	}
	SetVisibility(ESlateVisibility::HitTestInvisible);
	return Super::RebuildWidget();
}

void URVDPOIWidget::ApplyPOIStyle(const FRVDPOIStyle& Style)
{
	if (IconBadgeBorder.IsValid())
	{
		IconBadgeBorder->SetBrushColor(Style.AccentColor);
		if (USizeBox* ParentSize = Cast<USizeBox>(IconBadgeBorder->GetParent()))
		{
			const float ClampedPx = FMath::Clamp(Style.IconPixelSize, 12.0f, 128.0f);
			ParentSize->SetWidthOverride(ClampedPx);
			ParentSize->SetHeightOverride(ClampedPx);
		}
	}

	if (IconImage.IsValid())
	{
		UTexture2D* LoadedIcon = Style.IconTexture.IsNull() ? nullptr : Style.IconTexture.LoadSynchronous();
		if (IsValid(LoadedIcon))
		{
			IconImage->SetBrushFromTexture(LoadedIcon, false);
			IconImage->SetVisibility(ESlateVisibility::HitTestInvisible);
			if (IconBadgeBorder.IsValid())
			{
				IconBadgeBorder->SetBrushColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
			}
		}
		else
		{
			IconImage->SetVisibility(ESlateVisibility::Collapsed);
		}
	}

	if (TitleText.IsValid())
	{
		TitleText->SetText(Style.Title.IsEmpty() ? NSLOCTEXT("RVD", "DefaultPOITitle", "POI") : Style.Title);
	}

	if (SubtitleText.IsValid())
	{
		if (Style.Subtitle.IsEmpty())
		{
			SubtitleText->SetVisibility(ESlateVisibility::Collapsed);
		}
		else
		{
			SubtitleText->SetText(Style.Subtitle);
			SubtitleText->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
	}
}

ARVDPOIActor::ARVDPOIActor()
{
	PrimaryActorTick.bCanEverTick = false;
	PrimaryActorTick.bStartWithTickEnabled = false;

	POIRoot = CreateDefaultSubobject<USceneComponent>(TEXT("POIRoot"));
	SetRootComponent(POIRoot);
	POIRoot->SetMobility(EComponentMobility::Movable);

	GroundPulseDiskMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("GroundPulseDiskMesh"));
	GroundPulseDiskMesh->SetupAttachment(POIRoot);
	GroundPulseDiskMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GroundPulseDiskMesh->SetGenerateOverlapEvents(false);
	GroundPulseDiskMesh->SetCastShadow(false);
	GroundPulseDiskMesh->bReceivesDecals = false;

	PinStemMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PinStemMesh"));
	PinStemMesh->SetupAttachment(POIRoot);
	PinStemMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	PinStemMesh->SetGenerateOverlapEvents(false);
	PinStemMesh->SetCastShadow(false);

	ScreenBadgeWidgetComp = CreateDefaultSubobject<UWidgetComponent>(TEXT("ScreenBadgeWidgetComp"));
	ScreenBadgeWidgetComp->SetupAttachment(POIRoot);
	ScreenBadgeWidgetComp->SetWidgetSpace(EWidgetSpace::Screen);
	ScreenBadgeWidgetComp->SetDrawAtDesiredSize(true);
	ScreenBadgeWidgetComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ScreenBadgeWidgetComp->SetGenerateOverlapEvents(false);
	ScreenBadgeWidgetComp->SetPivot(FVector2D(0.5f, 1.0f));
	ScreenBadgeWidgetComp->SetWidgetClass(URVDPOIWidget::StaticClass());

	ClickHitSphere = CreateDefaultSubobject<USphereComponent>(TEXT("ClickHitSphere"));
	ClickHitSphere->SetupAttachment(POIRoot);
	ClickHitSphere->InitSphereRadius(55.0f);
	ClickHitSphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	ClickHitSphere->SetCollisionResponseToAllChannels(ECR_Ignore);
	ClickHitSphere->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	ClickHitSphere->SetGenerateOverlapEvents(false);
}

void ARVDPOIActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	RefreshVisuals();
}

void ARVDPOIActor::BeginPlay()
{
	Super::BeginPlay();
	if (IsValid(ClickHitSphere))
	{
		ClickHitSphere->OnClicked.RemoveAll(this);
		ClickHitSphere->OnClicked.AddDynamic(this, &ARVDPOIActor::HandleHitSphereClicked);
	}
	RefreshVisuals();
}

void ARVDPOIActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (IsValid(ClickHitSphere))
	{
		ClickHitSphere->OnClicked.RemoveAll(this);
	}
	Super::EndPlay(EndPlayReason);
}

#if WITH_EDITOR
void ARVDPOIActor::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	if (!HasAnyFlags(RF_ClassDefaultObject))
	{
		RefreshVisuals();
	}
}
#endif

void ARVDPOIActor::EnsureDefaultMeshes()
{
	if (IsValid(GroundPulseDiskMesh) && !GroundPulseDiskMesh->GetStaticMesh())
	{
		if (UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")))
		{
			GroundPulseDiskMesh->SetStaticMesh(PlaneMesh);
		}
	}
	if (IsValid(PinStemMesh) && !PinStemMesh->GetStaticMesh())
	{
		if (UStaticMesh* CylMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder")))
		{
			PinStemMesh->SetStaticMesh(CylMesh);
		}
	}
}

void ARVDPOIActor::ApplyStyle(const FRVDPOIStyle& InStyle)
{
	POIStyle = InStyle;
	RefreshVisuals();
}

void ARVDPOIActor::RefreshVisuals()
{
	EnsureDefaultMeshes();

	const float SafeHeight = FMath::Max(10.0f, POIStyle.PinHeightCm);
	const float SafeRadius = FMath::Max(5.0f, POIStyle.AnchorRadiusCm);

	if (IsValid(GroundPulseDiskMesh))
	{
		GroundPulseDiskMesh->SetVisibility(POIStyle.bShowAnchorPinMesh);
		// Plane 默认边长 100cm，放大为 3.0 * Radius 以容纳向外扩散的脉冲波纹
		const float DiskScale = (SafeRadius * 3.0f) / 100.0f;
		GroundPulseDiskMesh->SetRelativeLocation(FVector(0.0, 0.0, 4.0));
		GroundPulseDiskMesh->SetRelativeScale3D(FVector(DiskScale, DiskScale, 1.0));

		UMaterialInterface* DiskBaseMat = !POIStyle.CustomPulseRingMaterial.IsNull()
			? POIStyle.CustomPulseRingMaterial.LoadSynchronous()
			: URVDVectorMeshComponent::LoadBuiltInMaterial(ERVDBuiltInMaterialSlot::POIPulseRing);

		if (IsValid(DiskBaseMat))
		{
			if (!IsValid(PulseDiskMID) || PulseDiskMID->Parent != DiskBaseMat)
			{
				PulseDiskMID = UMaterialInstanceDynamic::Create(DiskBaseMat, this);
			}
			if (IsValid(PulseDiskMID))
			{
				PulseDiskMID->SetVectorParameterValue(TEXT("Color"), POIStyle.AccentColor);
				PulseDiskMID->SetVectorParameterValue(TEXT("EmissiveColor"), POIStyle.AccentColor * 1.8f);
				PulseDiskMID->SetScalarParameterValue(TEXT("WaveSpeed"), POIStyle.PulseSpeed);
				PulseDiskMID->SetScalarParameterValue(TEXT("AnimSpeed"), POIStyle.PulseSpeed);
				PulseDiskMID->SetScalarParameterValue(TEXT("EmissiveStrength"), 1.8f);
				PulseDiskMID->SetScalarParameterValue(TEXT("Opacity"), 0.95f);
				GroundPulseDiskMesh->SetMaterial(0, PulseDiskMID);
			}
		}
	}

	if (IsValid(PinStemMesh))
	{
		PinStemMesh->SetVisibility(POIStyle.bShowAnchorPinMesh);
		// Cylinder 默认高 100cm、直径 100cm
		PinStemMesh->SetRelativeLocation(FVector(0.0, 0.0, SafeHeight * 0.5f));
		PinStemMesh->SetRelativeScale3D(FVector(0.05, 0.05, SafeHeight / 100.0));

		UMaterialInterface* StemBaseMat = URVDVectorMeshComponent::LoadBuiltInMaterial(ERVDBuiltInMaterialSlot::PipeEnergy);
		if (IsValid(StemBaseMat))
		{
			if (!IsValid(PinStemMID) || PinStemMID->Parent != StemBaseMat)
			{
				PinStemMID = UMaterialInstanceDynamic::Create(StemBaseMat, this);
			}
			if (IsValid(PinStemMID))
			{
				PinStemMID->SetVectorParameterValue(TEXT("Color"), POIStyle.AccentColor);
				PinStemMID->SetVectorParameterValue(TEXT("EmissiveColor"), POIStyle.AccentColor * 1.5f);
				PinStemMID->SetScalarParameterValue(TEXT("EmissiveStrength"), 1.5f);
				PinStemMID->SetScalarParameterValue(TEXT("Opacity"), 0.85f);
				PinStemMesh->SetMaterial(0, PinStemMID);
			}
		}
	}

	if (IsValid(ScreenBadgeWidgetComp))
	{
		ScreenBadgeWidgetComp->SetRelativeLocation(FVector(0.0, 0.0, SafeHeight + 18.0f));
		RefreshWidgetVisuals();
	}

	if (IsValid(ClickHitSphere))
	{
		ClickHitSphere->SetSphereRadius(FMath::Max(45.0f, SafeRadius));
		ClickHitSphere->SetRelativeLocation(FVector(0.0, 0.0, FMath::Min(SafeHeight * 0.5f, 80.0f)));
		ClickHitSphere->SetCollisionEnabled(POIStyle.bEnableClickHit ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
	}
}

void ARVDPOIActor::RefreshWidgetVisuals()
{
	if (!IsValid(ScreenBadgeWidgetComp))
	{
		return;
	}

	UClass* DesiredClass = URVDPOIWidget::StaticClass();
	if (!POIStyle.CustomWidgetClass.IsNull())
	{
		if (UClass* LoadedClass = POIStyle.CustomWidgetClass.LoadSynchronous())
		{
			DesiredClass = LoadedClass;
		}
	}

	if (ScreenBadgeWidgetComp->GetWidgetClass() != DesiredClass)
	{
		ScreenBadgeWidgetComp->SetWidgetClass(DesiredClass);
	}

	if (UWorld* World = GetWorld())
	{
		if (World->IsGameWorld())
		{
			// 运行态严格使用 Screen 空间保证标牌始终正向清晰、尺寸恒定
			if (ScreenBadgeWidgetComp->GetWidgetSpace() != EWidgetSpace::Screen)
			{
				ScreenBadgeWidgetComp->SetWidgetSpace(EWidgetSpace::Screen);
			}
			ScreenBadgeWidgetComp->SetRelativeScale3D(FVector::OneVector);
			ScreenBadgeWidgetComp->SetRelativeRotation(FRotator::ZeroRotator);
			ScreenBadgeWidgetComp->SetVisibility(true);
			ScreenBadgeWidgetComp->InitWidget();
			if (URVDPOIWidget* BuiltInWidget = Cast<URVDPOIWidget>(ScreenBadgeWidgetComp->GetUserWidgetObject()))
			{
				BuiltInWidget->ApplyPOIStyle(POIStyle);
			}
		}
		else
		{
			// 非 PIE 编辑器视口下：UE5 EWidgetSpace::Screen 不生成 SceneProxy，
			// 因此自动切换至双面 World 空间并触发 InitWidget + RequestRenderUpdate，实现标题/图标所见即所得预览
			ScreenBadgeWidgetComp->SetVisibility(bShowBadgePreviewInEditor);
			if (bShowBadgePreviewInEditor && FSlateApplication::IsInitialized() && !HasAnyFlags(RF_ClassDefaultObject))
			{
				if (ScreenBadgeWidgetComp->GetWidgetSpace() != EWidgetSpace::World)
				{
					ScreenBadgeWidgetComp->SetWidgetSpace(EWidgetSpace::World);
				}
				ScreenBadgeWidgetComp->SetTwoSided(true);
				ScreenBadgeWidgetComp->SetEditTimeUsable(true);
				ScreenBadgeWidgetComp->SetDrawAtDesiredSize(true);
				ScreenBadgeWidgetComp->SetPivot(FVector2D(0.5f, 1.0f));
				ScreenBadgeWidgetComp->SetRelativeScale3D(FVector(1.0, 1.5, 1.5));
				ScreenBadgeWidgetComp->InitWidget();
				if (URVDPOIWidget* BuiltInWidget = Cast<URVDPOIWidget>(ScreenBadgeWidgetComp->GetUserWidgetObject()))
				{
					BuiltInWidget->ApplyPOIStyle(POIStyle);
				}
				ScreenBadgeWidgetComp->RequestRenderUpdate();
			}
		}
	}
}

void ARVDPOIActor::HandleHitSphereClicked(UPrimitiveComponent* TouchedComponent, const FKey ButtonPressed)
{
	OnPOIClicked.Broadcast(this);
}
