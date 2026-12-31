// Copyright Epic Games, Inc. All Rights Reserved.

#include "Misc/AutomationTest.h"

#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "RVDStaticMeshBaker.h"
#include "RVDVectorShapeActor.h"
#include "StaticMeshResources.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDStaticMeshBakerTest,
	"RuntimeVectorDrawing.Editor.StaticMeshBakerMultiSectionUV1Clean",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDStaticMeshBakerTest::RunTest(const FString& Parameters)
{
	UWorld* EditorWorld = UWorld::CreateWorld(EWorldType::Editor, false, FName(TEXT("RVDBakerTestWorld")));
	if (!TestNotNull(TEXT("应成功创建独立 Editor World"), EditorWorld))
	{
		return false;
	}

	ARVDVectorShapeActor* ShapeActor = EditorWorld->SpawnActor<ARVDVectorShapeActor>();
	if (TestNotNull(TEXT("应成功生成 ARVDVectorShapeActor"), ShapeActor))
	{
		// 使用带底面+边框+围墙+顶盖的 4 段多边形体进行极限烘焙测试
		TestTrue(TEXT("应用 3D 围栏+顶盖预设应成功"), ShapeActor->ApplyEditorPreset(ERVDEditorShapePreset::HologramWallWithCap));
		ShapeActor->PolygonStyle.WallStyle = ERVDPolygonWallStyle::SmartCityBoundary;
		ShapeActor->PolygonStyle.bEnableCornerBeams = true;
		TestTrue(TEXT("重建多边形围墙应成功"), ShapeActor->RebuildShape());

		FString BakeErr;
		UStaticMesh* BakedMesh = URVDStaticMeshBaker::BakeShapeActorToStaticMesh(
			ShapeActor,
			TEXT("/Game/RVD_Baked/SM_RVD_UnitTestTransient"),
			/*bSavePackageToDisk=*/false,
			BakeErr);

		if (TestNotNull(FString::Printf(TEXT("烘焙出的 UStaticMesh 必须有效 (Err=%s)"), *BakeErr), BakedMesh))
		{
			TestNotNull(TEXT("RenderData 必须已构建完成"), BakedMesh->GetRenderData());
			if (BakedMesh->GetRenderData() && BakedMesh->GetRenderData()->LODResources.Num() > 0)
			{
				const FStaticMeshLODResources& LOD0 = BakedMesh->GetRenderData()->LODResources[0];
				TestTrue(FString::Printf(TEXT("LOD0 顶点数应 > 0 (实际=%d)"), LOD0.GetNumVertices()), LOD0.GetNumVertices() > 0);
				TestTrue(FString::Printf(TEXT("LOD0 三角面数应 > 0 (实际=%d)"), LOD0.GetNumTriangles()), LOD0.GetNumTriangles() > 0);
				TestTrue(FString::Printf(TEXT("LOD0 必须完整保留 UV0+UV1 至少 2 个贴图坐标通道 (实际=%d)"), LOD0.GetNumTexCoords()),
					LOD0.GetNumTexCoords() >= 2);
			}

			// 校验绝无 RF_Transient 的 UMaterialInstanceDynamic 残留污染静态网格材质槽
			bool bHasTransientMID = false;
			for (const FStaticMaterial& Slot : BakedMesh->GetStaticMaterials())
			{
				if (Cast<UMaterialInstanceDynamic>(Slot.MaterialInterface) != nullptr)
				{
					bHasTransientMID = true;
					break;
				}
			}
			TestFalse(TEXT("烘焙出的 StaticMesh 材质槽严禁残留 Transient MID（必须退回持久化父材质）"), bHasTransientMID);
		}
	}

	EditorWorld->DestroyWorld(false);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
