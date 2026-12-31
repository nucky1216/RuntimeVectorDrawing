// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FRuntimeVectorDrawingEditorModule : public IModuleInterface
{
public:
	static const FName PreviewStudioTabName;

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	/** 在编辑器中唤起并聚焦 RVD 矢量预览调试台窗口 */
	static void OpenPreviewStudioTab();

private:
	void RegisterMenus();
	TSharedRef<class SDockTab> SpawnPreviewStudioTab(const class FSpawnTabArgs& SpawnTabArgs);
};
