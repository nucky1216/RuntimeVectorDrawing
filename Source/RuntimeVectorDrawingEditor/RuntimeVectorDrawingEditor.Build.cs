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
				"MeshDescription",
				"StaticMeshDescription",
				"ProceduralMeshComponent",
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
