// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class RuntimeVectorDrawingEditor : ModuleRules
{
	public RuntimeVectorDrawingEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"RuntimeVectorDrawing"
			}
		);

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"UnrealEd",
				"ApplicationCore",
				"AssetRegistry",
				"RenderCore",
				"Slate",
				"SlateCore",
				"InputCore",
				"PropertyEditor",
				"ToolMenus",
				"WorkspaceMenuStructure",
				"LevelEditor"
			}
		);
	}
}
