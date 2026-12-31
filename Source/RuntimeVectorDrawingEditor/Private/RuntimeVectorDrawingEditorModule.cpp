// Copyright Epic Games, Inc. All Rights Reserved.

#include "RuntimeVectorDrawingEditorModule.h"

#include "Framework/Docking/TabManager.h"
#include "Modules/ModuleManager.h"
#include "PropertyEditorModule.h"
#include "RVDVectorShapeActor.h"
#include "RVDVectorShapeActorDetails.h"
#include "SRVDPreviewStudioPanel.h"
#include "Styling/AppStyle.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"

#define LOCTEXT_NAMESPACE "FRuntimeVectorDrawingEditorModule"

const FName FRuntimeVectorDrawingEditorModule::PreviewStudioTabName(TEXT("RVDPreviewStudio"));

void FRuntimeVectorDrawingEditorModule::StartupModule()
{
	if (IsRunningCommandlet())
	{
		return;
	}

	if (FPropertyEditorModule* PropertyEditor = FModuleManager::LoadModulePtr<FPropertyEditorModule>(TEXT("PropertyEditor")))
	{
		PropertyEditor->RegisterCustomClassLayout(
			ARVDVectorShapeActor::StaticClass()->GetFName(),
			FOnGetDetailCustomizationInstance::CreateStatic(&FRVDVectorShapeActorDetails::MakeInstance));
		PropertyEditor->NotifyCustomizationModuleChanged();
	}

	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(
		PreviewStudioTabName,
		FOnSpawnTab::CreateRaw(this, &FRuntimeVectorDrawingEditorModule::SpawnPreviewStudioTab))
		.SetDisplayName(LOCTEXT("PreviewStudioTabTitle", "RVD 矢量预览调试台"))
		.SetTooltipText(LOCTEXT("PreviewStudioTabTooltip", "打开 RuntimeVectorDrawing 编辑器态实时预览与调参调试台"))
		.SetGroup(WorkspaceMenu::GetMenuStructure().GetToolsCategory())
		.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("LevelEditor.Tabs.Viewports")));

	UToolMenus::RegisterStartupCallback(
		FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FRuntimeVectorDrawingEditorModule::RegisterMenus));
}

void FRuntimeVectorDrawingEditorModule::ShutdownModule()
{
	if (!IsRunningCommandlet())
	{
		if (FPropertyEditorModule* PropertyEditor = FModuleManager::GetModulePtr<FPropertyEditorModule>(TEXT("PropertyEditor")))
		{
			PropertyEditor->UnregisterCustomClassLayout(ARVDVectorShapeActor::StaticClass()->GetFName());
			PropertyEditor->NotifyCustomizationModuleChanged();
		}

		UToolMenus::UnRegisterStartupCallback(this);
		UToolMenus::UnregisterOwner(this);
		FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(PreviewStudioTabName);
	}
}

void FRuntimeVectorDrawingEditorModule::OpenPreviewStudioTab()
{
	if (!IsRunningCommandlet())
	{
		FGlobalTabmanager::Get()->TryInvokeTab(PreviewStudioTabName);
	}
}

void FRuntimeVectorDrawingEditorModule::RegisterMenus()
{
	FToolMenuOwnerScoped OwnerScoped(this);

	if (UToolMenu* ToolsMenu = UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools")))
	{
		FToolMenuSection& Section = ToolsMenu->FindOrAddSection(TEXT("RuntimeVectorDrawing"));
		Section.Label = LOCTEXT("RVDMenuSection", "Runtime Vector Drawing");
		Section.AddMenuEntry(
			TEXT("OpenRVDPreviewStudio"),
			LOCTEXT("OpenRVDPreviewStudioLabel", "RVD 矢量预览调试台"),
			LOCTEXT("OpenRVDPreviewStudioTip", "打开矢量条带/管道/多边形/圆形/POI 编辑器实时预览、材质预设检索与调参面板"),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("LevelEditor.Tabs.Viewports")),
			FUIAction(FExecuteAction::CreateStatic(&FRuntimeVectorDrawingEditorModule::OpenPreviewStudioTab)));
	}
}

TSharedRef<SDockTab> FRuntimeVectorDrawingEditorModule::SpawnPreviewStudioTab(const FSpawnTabArgs& SpawnTabArgs)
{
	return SNew(SDockTab)
		.TabRole(ETabRole::NomadTab)
		[
			SNew(SRVDPreviewStudioPanel)
		];
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FRuntimeVectorDrawingEditorModule, RuntimeVectorDrawingEditor)
