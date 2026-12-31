// Copyright Epic Games, Inc. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/DataTable.h"
#include "Engine/World.h"
#include "JsonObjectWrapper.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "RVDDrawingSubsystem.h"
#include "RVDGeometryBuilder.h"
#include "RVDJsonBlueprintLibrary.h"
#include "RVDMaterialPresetLibrary.h"
#include "RVDPOIActor.h"
#include "RVDPathUtilityLibrary.h"
#include "RVDPrimitivesComponent.h"
#include "RVDVectorShapeActor.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace RVDTestHelpers
{
	static double Cross2D(const FVector2d& A, const FVector2d& B, const FVector2d& C)
	{
		return (B.X - A.X) * (C.Y - A.Y) - (B.Y - A.Y) * (C.X - A.X);
	}

	static bool IsPointStrictlyInsideTriangle2D(
		const FVector2d& P,
		const FVector2d& A,
		const FVector2d& B,
		const FVector2d& C,
		const double Eps = 1e-2)
	{
		const double C1 = Cross2D(A, B, P);
		const double C2 = Cross2D(B, C, P);
		const double C3 = Cross2D(C, A, P);
		return ((C1 > Eps) && (C2 > Eps) && (C3 > Eps)) || ((C1 < -Eps) && (C2 < -Eps) && (C3 < -Eps));
	}

	static bool VerifyTopSurface2DFoldFree(
		FAutomationTestBase& Test,
		const FRVDMeshData& MeshData,
		const TCHAR* CaseLabel,
		const int32 TopTriLimit = INDEX_NONE)
	{
		if (!Test.TestTrue(FString::Printf(TEXT("[%s] 网格构建必须有效"), CaseLabel), MeshData.IsValidMesh()))
		{
			return false;
		}

		const int32 NumTris = (TopTriLimit > 0) ? FMath::Min(TopTriLimit, MeshData.GetTriangleCount()) : MeshData.GetTriangleCount();
		int32 FlippedCount = 0;
		for (int32 t = 0; t < NumTris; ++t)
		{
			const FVector& A = MeshData.Vertices[MeshData.Triangles[t * 3 + 0]];
			const FVector& B = MeshData.Vertices[MeshData.Triangles[t * 3 + 1]];
			const FVector& C = MeshData.Vertices[MeshData.Triangles[t * 3 + 2]];
			if (Cross2D(FVector2d(A.X, A.Y), FVector2d(B.X, B.Y), FVector2d(C.X, C.Y)) >= 0.0)
			{
				++FlippedCount;
			}
		}
		Test.TestEqual(FString::Printf(TEXT("[%s] 顶面不得存在翻转三角形"), CaseLabel), FlippedCount, 0);

		const double AreaRelErr = (MeshData.ExpectedNetAreaCm2 > 1.0)
			? FMath::Abs(MeshData.TriangulatedAreaCm2 - MeshData.ExpectedNetAreaCm2) / MeshData.ExpectedNetAreaCm2
			: 0.0;
		Test.TestTrue(
			FString::Printf(TEXT("[%s] 面积守恒校验(三角面积=%.1f vs 净多边形=%.1f, 误差=%.3f%% < 1%%)"),
				CaseLabel, MeshData.TriangulatedAreaCm2, MeshData.ExpectedNetAreaCm2, AreaRelErr * 100.0),
			AreaRelErr < 0.01);

		int32 OverlapCount = 0;
		for (int32 i = 0; i < NumTris; ++i)
		{
			const FVector& A = MeshData.Vertices[MeshData.Triangles[i * 3 + 0]];
			const FVector& B = MeshData.Vertices[MeshData.Triangles[i * 3 + 1]];
			const FVector& C = MeshData.Vertices[MeshData.Triangles[i * 3 + 2]];
			const FVector2d Centroid((A.X + B.X + C.X) / 3.0, (A.Y + B.Y + C.Y) / 3.0);
			for (int32 j = 0; j < NumTris; ++j)
			{
				if (i == j) continue;
				const FVector& UA = MeshData.Vertices[MeshData.Triangles[j * 3 + 0]];
				const FVector& UB = MeshData.Vertices[MeshData.Triangles[j * 3 + 1]];
				const FVector& UC = MeshData.Vertices[MeshData.Triangles[j * 3 + 2]];
				if (IsPointStrictlyInsideTriangle2D(Centroid, FVector2d(UA.X, UA.Y), FVector2d(UB.X, UB.Y), FVector2d(UC.X, UC.Y)))
				{
					++OverlapCount;
					break;
				}
			}
		}
		Test.TestEqual(FString::Printf(TEXT("[%s] 任意三角形重心不得落入其他三角形内部(0重叠穿模)"), CaseLabel), OverlapCount, 0);
		return (FlippedCount == 0) && (AreaRelErr < 0.01) && (OverlapCount == 0);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDRibbonFoldFreeTest,
	"RuntimeVectorDrawing.Geometry.RibbonFoldFreeHairpinAndSelfIntersect",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDRibbonFoldFreeTest::RunTest(const FString& Parameters)
{
	using namespace RVDTestHelpers;

	// 1. 30° 超宽发卡弯（800cm 宽）
	{
		const TArray<FVector> Hairpin = { FVector(0, 0, 0), FVector(700, 0, 0), FVector(100, 340, 0) };
		FRVDRibbonStyle Style;
		Style.WidthCm = 800.0f;
		Style.bEnableEndArrowHead = true;

		FRVDMeshData Mesh;
		TestTrue(TEXT("超宽发卡弯条带构建应成功"), FRVDGeometryBuilder::BuildRibbonMesh(Hairpin, Style, Mesh));
		VerifyTopSurface2DFoldFree(*this, Mesh, TEXT("RVD超宽发卡弯"));
	}

	// 2. 全局自交环（自动识别内孔）
	{
		const TArray<FVector> Loop = {
			FVector(0, 0, 0), FVector(1200, 0, 0), FVector(1200, 1200, 0),
			FVector(0, 1200, 0), FVector(0, -300, 0)
		};
		FRVDRibbonStyle Style;
		Style.WidthCm = 240.0f;
		Style.bEnableEndArrowHead = false;

		FRVDMeshData Mesh;
		TestTrue(TEXT("全局自交闭环构建应成功"), FRVDGeometryBuilder::BuildRibbonMesh(Loop, Style, Mesh));
		TestTrue(TEXT("应识别出内部孔洞"), Mesh.OutputHoleCount >= 1);
		VerifyTopSurface2DFoldFree(*this, Mesh, TEXT("RVD全局自交环"));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDPipeFilletAndBishopFrameTest,
	"RuntimeVectorDrawing.Geometry.PipeFilletAndBishopFrameOutwardNormals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDPipeFilletAndBishopFrameTest::RunTest(const FString& Parameters)
{
	// 包含 90° 水平转角 + 90° 垂直爬升（考验 Bishop Parallel Transport 绝不发生万向锁翻转拧麻花）
	const TArray<FVector> PipePts = {
		FVector(0.0, 0.0, 0.0),
		FVector(800.0, 0.0, 0.0),
		FVector(800.0, 800.0, 0.0),
		FVector(800.0, 800.0, 800.0),
		FVector(1500.0, 800.0, 800.0)
	};

	FRVDPipeStyle Style;
	Style.RadiusCm = 60.0f;
	Style.RadialSegments = 16;
	Style.CornerArcSegments = 6;
	Style.bCapEnds = true;
	Style.HeightOffsetCm = 60.0f;

	FRVDMeshData Mesh;
	TestTrue(TEXT("3D 垂直爬升弯管构建应成功"), FRVDGeometryBuilder::BuildPipeMesh(PipePts, Style, Mesh));
	TestTrue(TEXT("拐角自适应倒角应平滑增加环数"), Mesh.ProcessedPointCount > PipePts.Num());
	TestTrue(TEXT("管道总长应大于 2000cm"), Mesh.PerimeterOrLengthCm > 2000.0);

	// 逐三角形校验 UE 左手系正面朝外绕序：Cross(V2 - V0, V1 - V0) 与顶点外法线点积必须严格 > 0
	const int32 NumTris = Mesh.GetTriangleCount();
	int32 InwardFacingTris = 0;
	for (int32 t = 0; t < NumTris; ++t)
	{
		const int32 I0 = Mesh.Triangles[t * 3 + 0];
		const int32 I1 = Mesh.Triangles[t * 3 + 1];
		const int32 I2 = Mesh.Triangles[t * 3 + 2];
		const FVector& V0 = Mesh.Vertices[I0];
		const FVector& V1 = Mesh.Vertices[I1];
		const FVector& V2 = Mesh.Vertices[I2];

		const FVector FaceFrontNormal = FVector::CrossProduct(V2 - V0, V1 - V0);
		const FVector AvgVertNormal = (Mesh.Normals[I0] + Mesh.Normals[I1] + Mesh.Normals[I2]).GetSafeNormal();
		if (FVector::DotProduct(FaceFrontNormal, AvgVertNormal) <= 0.0)
		{
			++InwardFacingTris;
		}
	}
	TestEqual(TEXT("所有管壁与端帽三角形必须严格朝外(0内翻穿模面)"), InwardFacingTris, 0);

	bool bAllUVFinite = true;
	for (const FVector2D& UV : Mesh.UVs)
	{
		if (!FMath::IsFinite(UV.X) || !FMath::IsFinite(UV.Y))
		{
			bAllUVFinite = false;
			break;
		}
	}
	TestTrue(TEXT("管道全部 UV 必须有限无 NaN"), bAllUVFinite);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDPolygonSelfIntersectAndConcaveTest,
	"RuntimeVectorDrawing.Geometry.PolygonSelfIntersectBowtieAndConcave",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDPolygonSelfIntersectAndConcaveTest::RunTest(const FString& Parameters)
{
	using namespace RVDTestHelpers;

	// 1. 凹 L 形多边形（理论面积 = 1000*1000 - 500*500 = 750000 cm² = 75 m²）
	{
		const TArray<FVector> ConcaveL = {
			FVector(0, 0, 0),
			FVector(1000, 0, 0),
			FVector(1000, 500, 0),
			FVector(500, 500, 0),
			FVector(500, 1000, 0),
			FVector(0, 1000, 0)
		};

		FRVDPolygonStyle Style;
		Style.bDrawOutline = true;
		Style.OutlineWidthCm = 30.0f;

		FRVDMeshData FillMesh;
		FRVDMeshData OutlineMesh;
		TestTrue(TEXT("凹 L 形多边形及边框应构建成功"), FRVDGeometryBuilder::BuildPolygonMesh(ConcaveL, Style, FillMesh, &OutlineMesh));
		VerifyTopSurface2DFoldFree(*this, FillMesh, TEXT("凹L形多边形填充"));
		VerifyTopSurface2DFoldFree(*this, OutlineMesh, TEXT("凹L形多边形边框"));

		const double ExpectedAreaCm2 = 750000.0;
		const double RelErr = FMath::Abs(FillMesh.ExpectedNetAreaCm2 - ExpectedAreaCm2) / ExpectedAreaCm2;
		TestTrue(FString::Printf(TEXT("凹L形面积(%.1f)应精准等于 750000cm²(误差=%.3f%%)"), FillMesh.ExpectedNetAreaCm2, RelErr * 100.0), RelErr < 0.01);
	}

	// 2. 交叉蝴蝶结自交多边形（模拟玩家鼠标画交叉边）
	{
		const TArray<FVector> Bowtie = {
			FVector(0, 0, 0),
			FVector(1000, 0, 0),
			FVector(0, 1000, 0),
			FVector(1000, 1000, 0)
		};

		FRVDPolygonStyle Style;
		Style.bDrawOutline = true;
		Style.OutlineWidthCm = 24.0f;

		FRVDMeshData FillMesh;
		FRVDMeshData OutlineMesh;
		TestTrue(TEXT("自交蝴蝶结多边形经 Clipper2 净化后应构建成功"), FRVDGeometryBuilder::BuildPolygonMesh(Bowtie, Style, FillMesh, &OutlineMesh));
		VerifyTopSurface2DFoldFree(*this, FillMesh, TEXT("自交蝴蝶结多边形"));
		TestTrue(TEXT("蝴蝶结外边框应有效生成"), OutlineMesh.IsValidMesh());
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDDrawingSubsystemLifecycleTest,
	"RuntimeVectorDrawing.Runtime.DrawingSubsystemSessionLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDDrawingSubsystemLifecycleTest::RunTest(const FString& Parameters)
{
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false, FName(TEXT("RVDTestWorld")));
	if (!TestNotNull(TEXT("应成功创建独立测试 World"), TestWorld))
	{
		return false;
	}

	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	WorldContext.SetCurrentWorld(TestWorld);

	URVDDrawingSubsystem* Sub = TestWorld->GetSubsystem<URVDDrawingSubsystem>();
	if (TestNotNull(TEXT("应获取到 URVDDrawingSubsystem"), Sub))
	{
		// 关闭内置 Slate 鼠标拦截，改为纯 API 确定性驱动状态机
		FRVDDrawInteractionConfig Cfg = Sub->GetInteractionConfig();
		Cfg.bEnableBuiltInMouseInput = false;
		Sub->SetInteractionConfig(Cfg);

		TestFalse(TEXT("空闲指针模式下 IsTickable() 必须为 false（零空转）"), Sub->IsTickable());

		// 1) POI 模式落点
		Sub->SetDrawToolMode(ERVDDrawToolMode::POI);
		TestTrue(TEXT("活跃绘制模式下 IsTickable() 应为 true"), Sub->IsTickable());
		TestTrue(TEXT("POI 模式单击应立即落地创建 POI"), Sub->AddDrawPoint(FVector(100, 200, 0)));
		TestEqual(TEXT("图元总数应为 1"), Sub->GetDrawnItemCount(), 1);

		// 2) 条带线模式：落 3 点 -> 撤销 1 点 -> 补 1 点 -> 提交
		Sub->SetDrawToolMode(ERVDDrawToolMode::Ribbon);
		TestTrue(TEXT("条带第 1 点"), Sub->AddDrawPoint(FVector(0, 0, 0)));
		TestTrue(TEXT("条带第 2 点"), Sub->AddDrawPoint(FVector(500, 0, 0)));
		TestTrue(TEXT("条带第 3 点"), Sub->AddDrawPoint(FVector(500, 500, 0)));
		TestEqual(TEXT("当前草稿点数应为 3"), Sub->GetPendingPointCount(), 3);
		TestTrue(TEXT("撤销最后一点应成功"), Sub->UndoLastPoint());
		TestEqual(TEXT("撤销后草稿点数应为 2"), Sub->GetPendingPointCount(), 2);
		TestTrue(TEXT("重新补第 3 点"), Sub->AddDrawPoint(FVector(500, 600, 0)));

		FGuid RibbonId;
		TestTrue(TEXT("提交条带线应成功"), Sub->CommitCurrentDrawing(RibbonId));
		TestTrue(TEXT("返回的条带线 ID 应有效"), RibbonId.IsValid());
		TestEqual(TEXT("图元总数应为 2"), Sub->GetDrawnItemCount(), 2);

		// 3) 3D 管道模式
		Sub->SetDrawToolMode(ERVDDrawToolMode::Pipe);
		Sub->AddDrawPoint(FVector(0, 0, 100));
		Sub->AddDrawPoint(FVector(400, 0, 100));
		Sub->AddDrawPoint(FVector(400, 400, 300));
		FGuid PipeId;
		TestTrue(TEXT("提交 3D 管道应成功"), Sub->CommitCurrentDrawing(PipeId));
		TestTrue(TEXT("返回的管道 ID 应有效"), PipeId.IsValid());

		// 4) 多边形面模式
		Sub->SetDrawToolMode(ERVDDrawToolMode::Polygon);
		Sub->AddDrawPoint(FVector(0, 0, 0));
		Sub->AddDrawPoint(FVector(600, 0, 0));
		Sub->AddDrawPoint(FVector(600, 600, 0));
		Sub->AddDrawPoint(FVector(0, 600, 0));
		FGuid PolyId;
		TestTrue(TEXT("提交多边形面应成功"), Sub->CommitCurrentDrawing(PolyId));
		TestTrue(TEXT("返回的多边形 ID 应有效"), PolyId.IsValid());
		TestEqual(TEXT("图元总数应为 4"), Sub->GetDrawnItemCount(), 4);

		// 5) 单个删除 + 全量清空 + 退出绘制模式恢复零 Tick
		TestTrue(TEXT("移除单条条带线应成功"), Sub->RemoveDrawnItem(RibbonId));
		TestEqual(TEXT("移除后图元总数应为 3"), Sub->GetDrawnItemCount(), 3);
		Sub->ClearAllDrawnItems();
		TestEqual(TEXT("清空后图元总数应为 0"), Sub->GetDrawnItemCount(), 0);

		Sub->SetDrawToolMode(ERVDDrawToolMode::None);
		TestFalse(TEXT("退出绘制模式后 IsTickable() 必须恢复 false"), Sub->IsTickable());
	}

	TestWorld->DestroyWorld(false);
	GEngine->DestroyWorldContext(TestWorld);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDRibbonFilletAndPatternTest,
	"RuntimeVectorDrawing.Geometry.RibbonFilletAndPatternModes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDRibbonFilletAndPatternTest::RunTest(const FString& Parameters)
{
	using namespace RVDTestHelpers;

	const TArray<FVector> CornerPts = {
		FVector(0.0, 0.0, 0.0),
		FVector(900.0, 0.0, 0.0),
		FVector(900.0, 900.0, 0.0)
	};

	FRVDRibbonStyle Style;
	Style.WidthCm = 300.0f;
	Style.CornerFilletRadiusCm = 200.0f;
	Style.CornerArcSegments = 8;
	Style.PatternMode = ERVDRibbonPatternMode::Dashed;
	Style.DashRatio = 0.45f;
	Style.bEnableEndArrowHead = true;

	FRVDMeshData Mesh;
	TestTrue(TEXT("带中心线倒圆角的 300cm 宽虚线条带应构建成功"), FRVDGeometryBuilder::BuildRibbonMesh(CornerPts, Style, Mesh));
	TestTrue(TEXT("中心线倒圆角应平滑增加控制点数"), Mesh.ProcessedPointCount > CornerPts.Num());
	VerifyTopSurface2DFoldFree(*this, Mesh, TEXT("RVD中心圆角宽虚线条带"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDPolygonExtrudedWallAndTopCapTest,
	"RuntimeVectorDrawing.Geometry.PolygonExtrudedWallAndTopCap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDPolygonExtrudedWallAndTopCapTest::RunTest(const FString& Parameters)
{
	using namespace RVDTestHelpers;

	auto CountInwardWallTris = [](const FRVDMeshData& WallMesh) -> int32
	{
		int32 InwardCount = 0;
		const int32 NumTris = WallMesh.GetTriangleCount();
		for (int32 t = 0; t < NumTris; ++t)
		{
			const int32 I0 = WallMesh.Triangles[t * 3 + 0];
			const int32 I1 = WallMesh.Triangles[t * 3 + 1];
			const int32 I2 = WallMesh.Triangles[t * 3 + 2];
			const FVector FrontN = FVector::CrossProduct(WallMesh.Vertices[I2] - WallMesh.Vertices[I0], WallMesh.Vertices[I1] - WallMesh.Vertices[I0]);
			const FVector AvgN = (WallMesh.Normals[I0] + WallMesh.Normals[I1] + WallMesh.Normals[I2]).GetSafeNormal();
			if (FVector::DotProduct(FrontN, AvgN) <= 0.0)
			{
				++InwardCount;
			}
		}
		return InwardCount;
	};

	// 1. 凹 L 形 3D 带围墙 + 顶盖 + 地面 + 边框完整体
	{
		const TArray<FVector> ConcaveL = {
			FVector(0, 0, 0),
			FVector(1000, 0, 0),
			FVector(1000, 500, 0),
			FVector(500, 500, 0),
			FVector(500, 1000, 0),
			FVector(0, 1000, 0)
		};

		FRVDPolygonStyle Style;
		Style.bGenerateGroundFill = true;
		Style.WallHeightCm = 240.0f;
		Style.bGenerateTopCap = true;
		Style.bDrawOutline = true;
		Style.HeightOffsetCm = 6.0f;

		FRVDMeshData FillMesh, OutlineMesh, WallMesh, TopCapMesh;
		TestTrue(
			TEXT("凹 L 形带围墙与顶盖应构建成功"),
			FRVDGeometryBuilder::BuildPolygonMesh(ConcaveL, Style, FillMesh, &OutlineMesh, &WallMesh, &TopCapMesh));

		VerifyTopSurface2DFoldFree(*this, FillMesh, TEXT("3D多边形底面"));
		VerifyTopSurface2DFoldFree(*this, TopCapMesh, TEXT("3D多边形顶盖"));
		TestTrue(TEXT("3D围墙网格必须有效"), WallMesh.IsValidMesh());
		TestEqual(TEXT("3D围墙所有三角面必须严格正面朝外(0内翻)"), CountInwardWallTris(WallMesh), 0);

		const double ExpectedWallArea = FillMesh.PerimeterOrLengthCm * 240.0;
		const double WallAreaErr = FMath::Abs(WallMesh.TriangulatedAreaCm2 - ExpectedWallArea) / FMath::Max(1.0, ExpectedWallArea);
		TestTrue(FString::Printf(TEXT("围墙总侧面积(%.1f)应等于周长*高(%.1f, 误差=%.3f%%)"), WallMesh.TriangulatedAreaCm2, ExpectedWallArea, WallAreaErr * 100.0), WallAreaErr < 0.01);

		// 验证顶盖 Z 精确抬升 +240cm（6 + 240 = 246cm）
		double MinTopZ = TNumericLimits<double>::Max();
		for (const FVector& V : TopCapMesh.Vertices)
		{
			MinTopZ = FMath::Min(MinTopZ, V.Z);
		}
		TestTrue(FString::Printf(TEXT("顶盖 Z(%.1f) 应精准抬升至 ~246cm"), MinTopZ), FMath::Abs(MinTopZ - 246.0) < 1.0);
		TestTrue(TEXT("带顶盖时闭合边框应有效且抬升至顶盖上方"), OutlineMesh.IsValidMesh() && OutlineMesh.Vertices[0].Z > 246.0);
	}

	// 2. 自交蝴蝶结纯光幕围栏模式（无底面、无顶盖，仅围墙）
	{
		const TArray<FVector> Bowtie = {
			FVector(0, 0, 0),
			FVector(1000, 0, 0),
			FVector(0, 1000, 0),
			FVector(1000, 1000, 0)
		};

		FRVDPolygonStyle Style;
		Style.bGenerateGroundFill = false;
		Style.WallHeightCm = 180.0f;
		Style.bGenerateTopCap = false;
		Style.bDrawOutline = false;

		FRVDMeshData FillMesh, WallMesh;
		TestTrue(
			TEXT("自交蝴蝶结纯围墙光幕模式应构建成功"),
			FRVDGeometryBuilder::BuildPolygonMesh(Bowtie, Style, FillMesh, nullptr, &WallMesh, nullptr));
		TestEqual(TEXT("关闭底面填充时 FillMesh 顶点数应为 0"), FillMesh.Vertices.Num(), 0);
		TestTrue(TEXT("关闭底面填充时仍应保留净面积量测值"), FillMesh.ExpectedNetAreaCm2 > 1000.0);
		TestTrue(TEXT("纯围墙网格必须有效"), WallMesh.IsValidMesh());
		TestEqual(TEXT("自交净化后的围墙所有三角面必须严格朝外(0内翻)"), CountInwardWallTris(WallMesh), 0);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDBuiltInMaterialsCheckTest,
	"RuntimeVectorDrawing.Assets.BuiltInPathTracerStyleMaterialsValid",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDBuiltInMaterialsCheckTest::RunTest(const FString& Parameters)
{
	const TCHAR* ExpectedPaths[32] = {
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_ThroughWall.M_RVD_RibbonFlow_ThroughWall"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_LaserPulse.M_RVD_RibbonFlow_LaserPulse"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_WarningChevron.M_RVD_RibbonFlow_WarningChevron"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_NeonGlow.M_RVD_Ribbon_NeonGlow"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CometPulse.M_RVD_Ribbon_CometPulse"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CornerNodes.M_RVD_Ribbon_CornerNodes"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_DashDot.M_RVD_Ribbon_DashDot"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_SymbolArray.M_RVD_Ribbon_SymbolArray"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_SlimArrow.M_RVD_Ribbon_SlimArrow"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_HollowOutline.M_RVD_Ribbon_HollowOutline"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_OccludedXRay.M_RVD_Ribbon_OccludedXRay"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_TransverseTicks.M_RVD_Ribbon_TransverseTicks"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CyberHexStream.M_RVD_Ribbon_CyberHexStream"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_HoloDataStream.M_RVD_Ribbon_HoloDataStream"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy.M_RVD_PipeEnergy"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy_Helix.M_RVD_PipeEnergy_Helix"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone.M_RVD_PolygonZone"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone_RadarSweep.M_RVD_PolygonZone_RadarSweep"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall.M_RVD_PolygonWall"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HexShield.M_RVD_PolygonWall_HexShield"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HazardStripe.M_RVD_PolygonWall_HazardStripe"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CrossGrid.M_RVD_PolygonWall_CrossGrid"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_FogDotMatrix.M_RVD_PolygonWall_FogDotMatrix"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_EnergyCurtain.M_RVD_PolygonWall_EnergyCurtain"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CityBoundary.M_RVD_PolygonWall_CityBoundary"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CubeMatrix.M_RVD_PolygonWall_CubeMatrix"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_DualHexArmor.M_RVD_PolygonWall_DualHexArmor"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_FrostedDataBus.M_RVD_PolygonWall_FrostedDataBus"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_VoronoiFracture.M_RVD_PolygonWall_VoronoiFracture"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CyberPCB.M_RVD_PolygonWall_CyberPCB"),
		TEXT("/RuntimeVectorDrawing/Materials/M_RVD_POIPulseRing.M_RVD_POIPulseRing")
	};

	for (const TCHAR* Path : ExpectedPaths)
	{
		UMaterial* Mat = LoadObject<UMaterial>(nullptr, Path);
		if (TestNotNull(FString::Printf(TEXT("内置插件材质应存在且可加载: %s"), Path), Mat))
		{
			TestEqual(FString::Printf(TEXT("材质 %s 应为 BLEND_Translucent"), Path), static_cast<int32>(Mat->BlendMode), static_cast<int32>(BLEND_Translucent));
			TestEqual(FString::Printf(TEXT("材质 %s 应为 MTP_AfterDOF 隔离Lumen反馈且经TAA抗锯齿"), Path), static_cast<int32>(Mat->TranslucencyPass.GetValue()), static_cast<int32>(MTP_AfterDOF));
			if (FCString::Strstr(Path, TEXT("M_RVD_RibbonFlow.M_RVD_RibbonFlow")) != nullptr
				|| FCString::Strstr(Path, TEXT("M_RVD_RibbonFlow_ThroughWall")) != nullptr)
			{
				TestTrue(TEXT("条带材质应启用原生 TwoSided 替代双层共面几何体"), static_cast<bool>(Mat->TwoSided));
				float DefaultPatternMode = -1.0f;
				float DefaultDashRatio = -1.0f;
				TestTrue(TEXT("条带材质必须暴露 PatternMode 参数以支持虚线/圆点/实线切换"), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("PatternMode")), DefaultPatternMode));
				TestTrue(TEXT("条带材质必须暴露 DashRatio 参数"), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("DashRatio")), DefaultDashRatio));
			}
			if (FCString::Strstr(Path, TEXT("M_RVD_Ribbon_")) != nullptr)
			{
				TestTrue(TEXT("PathTracer 风格条带材质应启用 TwoSided"), static_cast<bool>(Mat->TwoSided));
				float DefaultEndFade = -1.0f;
				float DefaultNodeR = -1.0f;
				TestTrue(FString::Printf(TEXT("条带材质 %s 必须暴露 EndFadeRatio 参数以支持起止渐隐"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("EndFadeRatio")), DefaultEndFade));
				TestTrue(FString::Printf(TEXT("条带材质 %s 必须暴露 NodeRadiusCm 参数"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("NodeRadiusCm")), DefaultNodeR));
			}
			if (FCString::Strstr(Path, TEXT("PolygonWall")) != nullptr)
			{
				TestTrue(TEXT("围墙光幕材质应启用 TwoSided 确保内外两侧可见"), static_cast<bool>(Mat->TwoSided));
				float DefaultGradPow = -1.0f;
				float DefaultScaleUV = -1.0f;
				float DefaultBgFill = -1.0f;
				float DefaultBeamStr = -1.0f;
				float DefaultBeamW = -1.0f;
				TestTrue(FString::Printf(TEXT("围墙材质 %s 必须暴露 GradientPower 参数"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("GradientPower")), DefaultGradPow));
				TestTrue(FString::Printf(TEXT("围墙材质 %s 必须暴露 ScaleUV 参数"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("ScaleUV")), DefaultScaleUV));
				TestTrue(FString::Printf(TEXT("围墙材质 %s 必须暴露 BackgroundFill 参数"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("BackgroundFill")), DefaultBgFill));
				TestTrue(FString::Printf(TEXT("围墙材质 %s 必须暴露 CornerBeamStrength 参数以在墙角呈现纯材质光柱"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("CornerBeamStrength")), DefaultBeamStr));
				TestTrue(FString::Printf(TEXT("围墙材质 %s 必须暴露 CornerBeamWidthCm 参数"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("CornerBeamWidthCm")), DefaultBeamW));
				if (FCString::Strstr(Path, TEXT("CityBoundary")) != nullptr)
				{
					float DefaultSpecStr = -1.0f;
					float DefaultSpecRows = -1.0f;
					TestTrue(TEXT("智慧城市边界墙材质必须暴露 SpectrumStrength 参数以呈现动态频谱像素块"), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("SpectrumStrength")), DefaultSpecStr));
					TestTrue(TEXT("智慧城市边界墙材质必须暴露 SpectrumRows 参数"), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("SpectrumRows")), DefaultSpecRows));
				}
			}
			if (FCString::Strstr(Path, TEXT("RadarSweep")) != nullptr)
			{
				float Val = -1.0f;
				TestTrue(TEXT("雷达扫描面材质应暴露 AnimSpeed 参数"), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("AnimSpeed")), Val));
				TestTrue(TEXT("雷达扫描面材质应暴露 GridDensity 参数"), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("GridDensity")), Val));
			}
			if (FCString::Strstr(Path, TEXT("ThroughWall")) != nullptr || FCString::Strstr(Path, TEXT("OccludedXRay")) != nullptr)
			{
				TestTrue(FString::Printf(TEXT("透视/遮挡变色材质 %s 必须启用 bDisableDepthTest"), Path), static_cast<bool>(Mat->bDisableDepthTest));
			}
			if (FCString::Strstr(Path, TEXT("OccludedXRay")) != nullptr)
			{
				FLinearColor OccCol;
				TestTrue(TEXT("OccludedXRay 材质必须暴露 OccludedColor 向量参数"), Mat->GetVectorParameterValue(FMaterialParameterInfo(TEXT("OccludedColor")), OccCol));
			}
			if (FCString::Strstr(Path, TEXT("TransverseTicks")) != nullptr || FCString::Strstr(Path, TEXT("HollowOutline")) != nullptr)
			{
				float CapVal = -1.0f;
				TestTrue(FString::Printf(TEXT("材质 %s 必须暴露 CapMarks 参数以支持纯着色器端标"), Path), Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("CapMarks")), CapVal));
			}
		}
	}

	// 验证关键字材质预设 DataTable 与模糊检索 API
	UDataTable* PresetTable = URVDMaterialPresetLibrary::GetDefaultMaterialPresetTable();
	if (TestNotNull(TEXT("内置材质预设表 DT_RVD_MaterialPresets 必须存在且可加载"), PresetTable))
	{
		TestTrue(FString::Printf(TEXT("DT_RVD_MaterialPresets 应至少包含 43 条预设(实际=%d)"), PresetTable->GetRowMap().Num()),
			PresetTable->GetRowMap().Num() >= 43);

		const TCHAR* SearchTerms[22] = { TEXT("雷达"), TEXT("蜂窝"), TEXT("激光"), TEXT("光针"), TEXT("智慧城市"), TEXT("频谱"), TEXT("霓虹"), TEXT("彗星"), TEXT("拐点"), TEXT("点划线"), TEXT("圆环"), TEXT("小箭头"), TEXT("空心"), TEXT("遮挡"), TEXT("枕木"), TEXT("赛博"), TEXT("全息数据"), TEXT("立方体"), TEXT("双色温"), TEXT("磨砂"), TEXT("碎裂"), TEXT("电路板") };
		for (const TCHAR* Term : SearchTerms)
		{
			TArray<FRVDMaterialPresetRow> Matches;
			URVDMaterialPresetLibrary::SearchMaterialPresetsByKeyword(Term, false, ERVDMaterialCategory::Ribbon, Matches, PresetTable);
			TestTrue(FString::Printf(TEXT("关键字 [%s] 应至少匹配到 1 条材质预设(实际=%d)"), Term, Matches.Num()), Matches.Num() >= 1);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDEditorPresetsAndWallStylesTest,
	"RuntimeVectorDrawing.Editor.PresetsWallStylesAndDiagnostics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDEditorPresetsAndWallStylesTest::RunTest(const FString& Parameters)
{
	UWorld* EditorWorld = UWorld::CreateWorld(EWorldType::Editor, false, FName(TEXT("RVDEditorPreviewTestWorld")));
	if (!TestNotNull(TEXT("应成功创建独立 Editor World 用于编辑器预览自检"), EditorWorld))
	{
		return false;
	}

	ARVDVectorShapeActor* ShapeActor = EditorWorld->SpawnActor<ARVDVectorShapeActor>();
	if (TestNotNull(TEXT("应成功生成 ARVDVectorShapeActor"), ShapeActor))
	{
		const ERVDEditorShapePreset AllPresets[8] = {
			ERVDEditorShapePreset::RightAngle90,
			ERVDEditorShapePreset::Hairpin30,
			ERVDEditorShapePreset::SCurveSmooth,
			ERVDEditorShapePreset::ClosedLoopTrack,
			ERVDEditorShapePreset::SelfIntersectingFigure8,
			ERVDEditorShapePreset::HologramWallWithCap,
			ERVDEditorShapePreset::CircleRadarZone,
			ERVDEditorShapePreset::EllipseEnergyFence
		};

		for (const ERVDEditorShapePreset Preset : AllPresets)
		{
			TestTrue(FString::Printf(TEXT("编辑器预设 %d 应构建成功"), static_cast<int32>(Preset)), ShapeActor->ApplyEditorPreset(Preset));
			TestTrue(FString::Printf(TEXT("编辑器预设 %d 应产出三角面并同步诊断字段"), static_cast<int32>(Preset)),
				ShapeActor->LastTriangleCount > 0 && ShapeActor->LastVertexCount > 0 && ShapeActor->LastLengthOrPerimeterMeters > 0.1f);
		}

		// 验证 12 套多边形围墙示例材质风格均可无报错切换并产出有效围墙+顶盖段
		const ERVDPolygonWallStyle AllWallStyles[12] = {
			ERVDPolygonWallStyle::HologramScan,
			ERVDPolygonWallStyle::HexEnergyShield,
			ERVDPolygonWallStyle::HazardStripe,
			ERVDPolygonWallStyle::DualLayerCrossGrid,
			ERVDPolygonWallStyle::FogDotMatrix,
			ERVDPolygonWallStyle::EnergyCurtain,
			ERVDPolygonWallStyle::SmartCityBoundary,
			ERVDPolygonWallStyle::KineticCubeMatrix,
			ERVDPolygonWallStyle::DualToneHexArmor,
			ERVDPolygonWallStyle::FrostedDataBus,
			ERVDPolygonWallStyle::VoronoiFracture,
			ERVDPolygonWallStyle::CyberPCBTrace
		};
		ShapeActor->ApplyEditorPreset(ERVDEditorShapePreset::HologramWallWithCap);
		for (const ERVDPolygonWallStyle WallStyle : AllWallStyles)
		{
			ShapeActor->PolygonStyle.WallStyle = WallStyle;
			ShapeActor->PolygonStyle.bEnableCornerBeams = true;
			TestTrue(FString::Printf(TEXT("围墙示例材质风格 %d 重建应成功"), static_cast<int32>(WallStyle)), ShapeActor->RebuildShape());
			TestEqual(FString::Printf(TEXT("带底面+边框+围墙(纯材质光柱)+顶盖时活跃段数应严格为 4 (绝不生成额外光束圆柱段, 风格 %d)"), static_cast<int32>(WallStyle)),
				ShapeActor->LastActiveSectionCount, 4);
		}

		// 验证全部 15 套条带内置材质风格（含新增 5 套 Simple Path Tracer 与科幻概念图风格）与 45° 斜切角均可正常重建且严格保持 1 个活跃段
		const ERVDRibbonMaterialStyle AllRibbonStyles[15] = {
			ERVDRibbonMaterialStyle::FlowStandard,
			ERVDRibbonMaterialStyle::ThroughWallXRay,
			ERVDRibbonMaterialStyle::LaserDualRail,
			ERVDRibbonMaterialStyle::WarningChevron,
			ERVDRibbonMaterialStyle::NeonGlowCore,
			ERVDRibbonMaterialStyle::CometEnergyPulse,
			ERVDRibbonMaterialStyle::CornerNodesConnector,
			ERVDRibbonMaterialStyle::DashDotTactical,
			ERVDRibbonMaterialStyle::HollowSymbolTrail,
			ERVDRibbonMaterialStyle::SlimArrowTrail,
			ERVDRibbonMaterialStyle::HollowDoubleOutline,
			ERVDRibbonMaterialStyle::ShadedOccludedXRay,
			ERVDRibbonMaterialStyle::TransverseTicks,
			ERVDRibbonMaterialStyle::CyberHexStream,
			ERVDRibbonMaterialStyle::HoloDataStream
		};
		ShapeActor->ApplyEditorPreset(ERVDEditorShapePreset::RightAngle90);
		for (const ERVDRibbonMaterialStyle RibStyle : AllRibbonStyles)
		{
			ShapeActor->RibbonStyle.CustomMaterial.Reset();
			ShapeActor->RibbonStyle.MaterialStyle = RibStyle;
			ShapeActor->RibbonStyle.EndFadeRatio = (RibStyle == ERVDRibbonMaterialStyle::FlowStandard) ? 0.18f : 0.0f;
			ShapeActor->RibbonStyle.CornerFilletRadiusCm = (RibStyle == ERVDRibbonMaterialStyle::NeonGlowCore) ? 120.0f : 0.0f;
			ShapeActor->RibbonStyle.CornerArcSegments = (RibStyle == ERVDRibbonMaterialStyle::NeonGlowCore) ? 1 : 6;
			TestTrue(FString::Printf(TEXT("条带材质风格 %d 重建应成功"), static_cast<int32>(RibStyle)), ShapeActor->RebuildShape());
			TestEqual(FString::Printf(TEXT("条带风格 %d 活跃段数必须严格为 1（绝不在条带顶点实例化实体光柱）"), static_cast<int32>(RibStyle)),
				ShapeActor->LastActiveSectionCount, 1);
		}

		// 验证条带 UV1（X=归一化进度 [0,1], Y=到真实拐角物理距离 cm）与 45° 斜切倒角（CornerArcSegments=1）
		{
			const TArray<FVector> LPath = { FVector(0, 0, 0), FVector(600, 0, 0), FVector(600, 600, 0) };
			FRVDRibbonStyle ChamferStyle;
			ChamferStyle.WidthCm = 120.0f;
			ChamferStyle.CornerFilletRadiusCm = 100.0f;
			ChamferStyle.CornerArcSegments = 1;
			ChamferStyle.bEnableEndArrowHead = false;
			FRVDMeshData ChamferMesh;
			TestTrue(TEXT("45°斜切倒角条带构建应成功"), FRVDGeometryBuilder::BuildRibbonMesh(LPath, ChamferStyle, ChamferMesh));
			TestEqual(TEXT("条带 UV1 数量必须与顶点数量严格一致"), ChamferMesh.UV1.Num(), ChamferMesh.Vertices.Num());
			float MinProg = 1.0f, MaxProg = 0.0f, MinCornerDist = 99999.0f;
			for (const FVector2D& Uv1 : ChamferMesh.UV1)
			{
				MinProg = FMath::Min(MinProg, static_cast<float>(Uv1.X));
				MaxProg = FMath::Max(MaxProg, static_cast<float>(Uv1.X));
				MinCornerDist = FMath::Min(MinCornerDist, static_cast<float>(Uv1.Y));
			}
			TestTrue(FString::Printf(TEXT("条带 UV1.x 归一化进度应完整覆盖 [0,1] (min=%.2f, max=%.2f)"), MinProg, MaxProg), MinProg <= 0.05f && MaxProg >= 0.95f);
			TestTrue(FString::Printf(TEXT("条带 UV1.y 在拐点/起止处应逼近 0cm (min=%.2f)"), MinCornerDist), MinCornerDist < 75.0f);
		}

		// 按关键字从 DataTable 换肤验证（含新增 PathTracer 关键字）
		TestTrue(TEXT("按关键字 '蜂窝' 换肤应成功"), URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(ShapeActor, TEXT("蜂窝")));
		TestTrue(TEXT("按关键字 '彗星' 换肤应成功"), URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(ShapeActor, TEXT("彗星")));
		TestTrue(TEXT("按关键字 '拐点' 换肤应成功"), URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(ShapeActor, TEXT("拐点")));
	}

	ARVDPOIActor* POIActor = EditorWorld->SpawnActor<ARVDPOIActor>();
	if (TestNotNull(TEXT("应成功生成 ARVDPOIActor"), POIActor))
	{
		POIActor->POIStyle.Title = FText::FromString(TEXT("编辑器测试POI"));
		POIActor->POIStyle.Subtitle = FText::FromString(TEXT("实时预览验证"));
		POIActor->bShowBadgePreviewInEditor = true;
		POIActor->RefreshVisuals();
		TestTrue(TEXT("ARVDPOIActor 编辑器态刷新视觉应正常完成"), IsValid(POIActor));
	}

	EditorWorld->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDRibbonCornerUVUniformFlowTest,
	"RuntimeVectorDrawing.Geometry.RibbonCornerUVContinuityAndUniformFlow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDRibbonCornerUVUniformFlowTest::RunTest(const FString& Parameters)
{
	using namespace RVDTestHelpers;

	// 1. 90° L 形宽条带（精确复现 240cm 宽直角弯道：P0=(0,0) -> P1=(750,0) -> P2=(750,750)）
	const TArray<FVector> RightAngle = {
		FVector(0.0, 0.0, 0.0),
		FVector(750.0, 0.0, 0.0),
		FVector(750.0, 750.0, 0.0)
	};

	const ERVDRibbonJoinType JoinTypes[3] = {
		ERVDRibbonJoinType::Round,
		ERVDRibbonJoinType::Square,
		ERVDRibbonJoinType::Miter
	};

	for (const ERVDRibbonJoinType Join : JoinTypes)
	{
		FRVDRibbonStyle Style;
		Style.WidthCm = 240.0f;
		Style.JoinType = Join;
		Style.EndType = ERVDRibbonEndType::Butt;
		Style.bEnableEndArrowHead = false;
		Style.UVMode = ERVDUVMode::AlongPathTiled;
		Style.UVTileLengthCm = 400.0f;

		FRVDMeshData Mesh;
		TestTrue(FString::Printf(TEXT("90° 宽条带 (Join=%d) 应构建成功"), static_cast<int32>(Join)),
			FRVDGeometryBuilder::BuildRibbonMesh(RightAngle, Style, Mesh));
		VerifyTopSurface2DFoldFree(*this, Mesh, TEXT("90°宽条带拐角UV"));

		// 检查外角区所有位于外轮廓上的顶点：
		// 对 P0=(0,0)->P1=(750,0)->P2=(750,750)，内侧在 +Y/-X (V=1)，外侧圆弧在 +X/-Y (V=0)
		// 1) 外圆弧上所有顶点 V 必须锁定在 0.0 附近（绝不得错误掉到 0.5！）
		// 2) 外圆弧上 U 必须随角度推进（跨度显著大于 0，绝不得塌缩为常数！）
		int32 OuterCornerVertCount = 0;
		float MinOuterU = TNumericLimits<float>::Max();
		float MaxOuterU = TNumericLimits<float>::Lowest();
		float MaxOuterVErr = 0.0f;

		for (int32 i = 0; i < Mesh.Vertices.Num(); ++i)
		{
			const FVector& P = Mesh.Vertices[i];
			const FVector2D& UV = Mesh.UVs[i];
			// 落在外圆弧/外拐角包络区（X > 755 且 Y < -5）
			if (P.X > 755.0 && P.Y < -5.0)
			{
				const double DistFromCorner = FVector2d::Distance(FVector2d(P.X, P.Y), FVector2d(750.0, 0.0));
				if (DistFromCorner >= 115.0)
				{
					++OuterCornerVertCount;
					MinOuterU = FMath::Min(MinOuterU, UV.X);
					MaxOuterU = FMath::Max(MaxOuterU, UV.X);
					MaxOuterVErr = FMath::Max(MaxOuterVErr, FMath::Abs(UV.Y - 0.0f));
				}
			}
		}

		if (Join == ERVDRibbonJoinType::Round)
		{
			TestTrue(FString::Printf(TEXT("Round 外圆弧应包含多个边界顶点(实际=%d)"), OuterCornerVertCount), OuterCornerVertCount >= 3);
			TestTrue(FString::Printf(TEXT("Round 外圆弧所有边界顶点 V 必须精准锁定 0.0 (最大误差=%.4f < 0.03)"), MaxOuterVErr), MaxOuterVErr < 0.03f);
			TestTrue(FString::Printf(TEXT("Round 外圆弧 U 必须随角度连续推进而非塌缩为常数 (U范围=%.3f..%.3f, 跨度=%.3f)"),
				MinOuterU, MaxOuterU, MaxOuterU - MinOuterU), (MaxOuterU - MinOuterU) > 0.15f);
		}

		// 检查两段直道上的每个顶点（避开拐角扇区）：
		// 直道 1 (X < 620): U 必须精确等于 X / 400.0
		// 直道 2 (Y > 130): U 必须精确等于 (750 + Y) / 400.0
		float MaxStraightUErr = 0.0f;
		int32 CheckedStraightVerts = 0;
		for (int32 i = 0; i < Mesh.Vertices.Num(); ++i)
		{
			const FVector& P = Mesh.Vertices[i];
			const FVector2D& UV = Mesh.UVs[i];
			if (P.X < 620.0)
			{
				const float ExpectedU = static_cast<float>(P.X / 400.0);
				MaxStraightUErr = FMath::Max(MaxStraightUErr, FMath::Abs(UV.X - ExpectedU));
				++CheckedStraightVerts;
			}
			else if (P.Y > 130.0)
			{
				const float ExpectedU = static_cast<float>((750.0 + P.Y) / 400.0);
				MaxStraightUErr = FMath::Max(MaxStraightUErr, FMath::Abs(UV.X - ExpectedU));
				++CheckedStraightVerts;
			}
		}
		TestTrue(FString::Printf(TEXT("直道校验顶点数应 >= 10 (实际=%d)"), CheckedStraightVerts), CheckedStraightVerts >= 10);
		TestTrue(FString::Printf(TEXT("两段直道 U 误差必须 < 0.015 确保绝无斜向拉扯 (Join=%d, MaxErr=%.4f)"),
			static_cast<int32>(Join), MaxStraightUErr), MaxStraightUErr < 0.015f);
	}

	// 2. 30° 极限超宽发卡弯外圆弧径向 V 校验（即使退化为径向兜底，外圆弧边缘 V 也绝不掉到 0.5）
	{
		const TArray<FVector> Hairpin = { FVector(0, 0, 0), FVector(800, 0, 0), FVector(140, 380, 0) };
		FRVDRibbonStyle Style;
		Style.WidthCm = 480.0f;
		Style.JoinType = ERVDRibbonJoinType::Round;
		Style.bEnableEndArrowHead = false;

		FRVDMeshData Mesh;
		TestTrue(TEXT("480cm 超宽发卡弯构建应成功"), FRVDGeometryBuilder::BuildRibbonMesh(Hairpin, Style, Mesh));
		VerifyTopSurface2DFoldFree(*this, Mesh, TEXT("480cm发卡弯UV检验"));

		float MaxArcVErr = 0.0f;
		int32 ArcOuterPts = 0;
		for (int32 i = 0; i < Mesh.Vertices.Num(); ++i)
		{
			const FVector& P = Mesh.Vertices[i];
			if (P.X > 850.0)
			{
				const double Dist = FVector2d::Distance(FVector2d(P.X, P.Y), FVector2d(800.0, 0.0));
				if (Dist > 235.0)
				{
					++ArcOuterPts;
					MaxArcVErr = FMath::Max(MaxArcVErr, FMath::Abs(Mesh.UVs[i].Y - 0.0f));
				}
			}
		}
		TestTrue(FString::Printf(TEXT("发卡弯外圆弧边界顶点 V 必须锁定外侧 0.0 (Pts=%d, MaxErr=%.4f < 0.05)"), ArcOuterPts, MaxArcVErr),
			ArcOuterPts >= 3 && MaxArcVErr < 0.05f);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDCircleEllipseAndWallCornerBeamUV1Test,
	"RuntimeVectorDrawing.Geometry.CircleEllipseRingAndPolygonWallCornerBeamUV1",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDCircleEllipseAndWallCornerBeamUV1Test::RunTest(const FString& Parameters)
{
	using namespace RVDTestHelpers;

	auto CountInwardTris = [](const FRVDMeshData& Mesh) -> int32
	{
		int32 InwardCount = 0;
		const int32 NumTris = Mesh.GetTriangleCount();
		for (int32 t = 0; t < NumTris; ++t)
		{
			const int32 I0 = Mesh.Triangles[t * 3 + 0];
			const int32 I1 = Mesh.Triangles[t * 3 + 1];
			const int32 I2 = Mesh.Triangles[t * 3 + 2];
			const FVector FrontN = FVector::CrossProduct(Mesh.Vertices[I2] - Mesh.Vertices[I0], Mesh.Vertices[I1] - Mesh.Vertices[I0]);
			const FVector AvgN = (Mesh.Normals[I0] + Mesh.Normals[I1] + Mesh.Normals[I2]).GetSafeNormal();
			if (FVector::DotProduct(FrontN, AvgN) <= 0.0)
			{
				++InwardCount;
			}
		}
		return InwardCount;
	};

	// 1. 实心正圆雷达扫描区（R=400cm）
	{
		FRVDCircleStyle Style;
		Style.bUniformCircle = true;
		Style.RadiusXCm = 400.0f;
		Style.CircleSegments = 64;
		Style.InnerHoleRadiusRatio = 0.0f;
		Style.FillStyle = ERVDZoneFillStyle::RadarSweep;
		Style.WallHeightCm = 220.0f;
		Style.bGenerateTopCap = false;
		Style.bDrawOutline = true;

		FRVDMeshData FillMesh, OutlineMesh, WallMesh;
		TestTrue(TEXT("实心正圆雷达区应构建成功"),
			FRVDGeometryBuilder::BuildCircleEllipseMesh(FVector(100.0, 200.0, 0.0), Style, FillMesh, &OutlineMesh, &WallMesh, nullptr));

		VerifyTopSurface2DFoldFree(*this, FillMesh, TEXT("实心正圆底面"));
		TestEqual(TEXT("正圆围墙全部三角面必须朝外(0内翻)"), CountInwardTris(WallMesh), 0);

		const double ExpectedArea = PI * 400.0 * 400.0;
		const double AreaErr = FMath::Abs(FillMesh.ExpectedNetAreaCm2 - ExpectedArea) / ExpectedArea;
		TestTrue(FString::Printf(TEXT("正圆面积精度误差(%.3f%%)应 < 1.5%%"), AreaErr * 100.0), AreaErr < 0.015);

		// 验证雷达极坐标 UV：中心顶点 UV=(0.5, 0.5)，所有外缘顶点距 (0.5, 0.5) 距离为 0.5
		TestTrue(TEXT("实心正圆中心顶点 UV 必须位于 (0.5, 0.5)"),
			FVector2D::Distance(FillMesh.UVs[0], FVector2D(0.5f, 0.5f)) < 0.001f);
		float MaxRimErr = 0.0f;
		for (int32 i = 1; i < FillMesh.UVs.Num(); ++i)
		{
			MaxRimErr = FMath::Max(MaxRimErr, FMath::Abs(FVector2D::Distance(FillMesh.UVs[i], FVector2D(0.5f, 0.5f)) - 0.5f));
		}
		TestTrue(FString::Printf(TEXT("雷达扫描外圈 UV 半径必须精确等于 0.5 (MaxErr=%.4f)"), MaxRimErr), MaxRimErr < 0.01f);
	}

	// 2. 带内孔的旋转椭圆形 3D 围栏+顶盖
	{
		FRVDCircleStyle Style;
		Style.bUniformCircle = false;
		Style.RadiusXCm = 500.0f;
		Style.RadiusYCm = 300.0f;
		Style.EllipseYawDeg = 30.0f;
		Style.CircleSegments = 64;
		Style.InnerHoleRadiusRatio = 0.4f;
		Style.WallHeightCm = 200.0f;
		Style.bGenerateTopCap = true;
		Style.HeightOffsetCm = 6.0f;

		FRVDMeshData FillMesh, OutlineMesh, WallMesh, TopCapMesh;
		TestTrue(TEXT("带内孔旋转椭圆 3D 围墙+顶盖应构建成功"),
			FRVDGeometryBuilder::BuildCircleEllipseMesh(FVector::ZeroVector, Style, FillMesh, &OutlineMesh, &WallMesh, &TopCapMesh));

		VerifyTopSurface2DFoldFree(*this, FillMesh, TEXT("环形椭圆底面"));
		VerifyTopSurface2DFoldFree(*this, TopCapMesh, TEXT("环形椭圆顶盖"));
		TestEqual(TEXT("环形椭圆内外双墙全部三角面必须朝外(0内翻)"), CountInwardTris(WallMesh), 0);

		const double ExpectedRingArea = PI * 500.0 * 300.0 * (1.0 - 0.4 * 0.4);
		const double RingAreaErr = FMath::Abs(FillMesh.ExpectedNetAreaCm2 - ExpectedRingArea) / ExpectedRingArea;
		TestTrue(FString::Printf(TEXT("环形椭圆净面积误差(%.3f%%)应 < 1.5%%"), RingAreaErr * 100.0), RingAreaErr < 0.015);
		TestTrue(TEXT("环形椭圆顶盖 Z 应抬升至 ~206cm"), FMath::Abs(TopCapMesh.Vertices[0].Z - 206.0) < 1.0);
	}

	// 3. 验证多边形墙体 UV1 精确编码真实拐角距离（共线点不归零，且圆形墙体 UV1 为大值不触发拐角光柱）
	{
		// 在矩形底边 (0,0)->(1000,0) 中间故意插入共线点 (500,0)
		const TArray<FVector> RectWithCollinearMid = {
			FVector(0, 0, 0),
			FVector(500, 0, 0),
			FVector(1000, 0, 0),
			FVector(1000, 600, 0),
			FVector(0, 600, 0)
		};
		FRVDPolygonStyle PolyStyle;
		PolyStyle.WallHeightCm = 240.0f;
		PolyStyle.bEnableCornerBeams = true;

		FRVDMeshData FillMesh, WallMesh;
		TestTrue(TEXT("含共线中点的矩形围墙构建应成功"),
			FRVDGeometryBuilder::BuildPolygonMesh(RectWithCollinearMid, PolyStyle, FillMesh, nullptr, &WallMesh, nullptr));
		TestEqual(TEXT("多边形围墙 UV1 顶点数必须与顶点总数一致"), WallMesh.UV1.Num(), WallMesh.Vertices.Num());

		int32 CornerZeroVerts = 0;
		bool bCollinearMidClean = true;
		for (int32 i = 0; i < WallMesh.Vertices.Num(); ++i)
		{
			const FVector& V = WallMesh.Vertices[i];
			const float MinCornerDist = FMath::Min(WallMesh.UV1[i].X, WallMesh.UV1[i].Y);
			if (MinCornerDist < 0.5f)
			{
				++CornerZeroVerts;
			}
			// 共线中点 (500, 0, *) 距两端真实拐角均为 500cm，绝不得归零误出光柱！
			if (FMath::Abs(V.X - 500.0) < 2.0 && FMath::Abs(V.Y) < 2.0)
			{
				if (MinCornerDist < 450.0f)
				{
					bCollinearMidClean = false;
				}
			}
		}
		TestTrue(FString::Printf(TEXT("矩形 4 个真实拐角处应出现精准归零的 UV1 顶点 (实际=%d)"), CornerZeroVerts), CornerZeroVerts >= 16);
		TestTrue(TEXT("直边中间的共线点 UV1 拐角距离必须保持 ~500cm（绝不误出假光柱）"), bCollinearMidClean);

		// 验证圆形围墙 UV1 全部写入屏蔽大值，绝不触发多边形拐角光柱
		FRVDCircleStyle CircleStyle;
		CircleStyle.RadiusXCm = 350.0f;
		CircleStyle.WallHeightCm = 200.0f;
		FRVDMeshData CFill, CWall;
		TestTrue(TEXT("圆形围墙构建应成功"), FRVDGeometryBuilder::BuildCircleEllipseMesh(FVector::ZeroVector, CircleStyle, CFill, nullptr, &CWall, nullptr));
		TestEqual(TEXT("圆形围墙 UV1 数量必须与顶点一致"), CWall.UV1.Num(), CWall.Vertices.Num());
		bool bAllCircleNoCorner = true;
		for (const FVector2D& U : CWall.UV1)
		{
			if (FMath::Min(U.X, U.Y) < 10000.0f)
			{
				bAllCircleNoCorner = false;
				break;
			}
		}
		TestTrue(TEXT("圆形平滑曲面围墙 UV1 必须全为大值屏蔽多边形拐角光柱"), bAllCircleNoCorner);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDNativeJsonGenerationTest,
	"RuntimeVectorDrawing.JSON.NativeJsonSpawnBatchUpdateAndExport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDNativeJsonGenerationTest::RunTest(const FString& Parameters)
{
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false, FName(TEXT("RVDJsonTestWorld")));
	if (!TestNotNull(TEXT("应成功创建 JSON 独立测试 World"), TestWorld))
	{
		return false;
	}

	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	WorldContext.SetCurrentWorld(TestWorld);

	URVDDrawingSubsystem* Sub = TestWorld->GetSubsystem<URVDDrawingSubsystem>();
	if (TestNotNull(TEXT("应获取到 URVDDrawingSubsystem"), Sub))
	{
		FRVDDrawInteractionConfig Cfg = Sub->GetInteractionConfig();
		Cfg.bEnableBuiltInMouseInput = false;
		Sub->SetInteractionConfig(Cfg);

		// 1) 预校验 API：合法与非法 JSON 分别验证
		FString ValErr;
		TestTrue(TEXT("批量标准示例 JSON 预校验必须通过"),
			URVDJsonBlueprintLibrary::ValidateJsonString(URVDJsonBlueprintLibrary::GetBatchExampleJsonString(), ValErr));
		TestFalse(TEXT("缺少 type 的 JSON 预校验必须拒绝"),
			URVDJsonBlueprintLibrary::ValidateJsonString(TEXT("{\"points\":[[0,0,0],[100,0,0]]}"), ValErr));
		TestFalse(TEXT("点数不足的 polygon 预校验必须拒绝"),
			URVDJsonBlueprintLibrary::ValidateJsonString(TEXT("{\"type\":\"polygon\",\"points\":[[0,0,0],[100,0,0]]}"), ValErr));

		// 2) 使用 GetExampleJsonString + SpawnFromJsonString 逐一生成 5 类图元
		const ERVDPrimitiveType AllTypes[5] = {
			ERVDPrimitiveType::POI,
			ERVDPrimitiveType::Ribbon,
			ERVDPrimitiveType::Pipe,
			ERVDPrimitiveType::Polygon,
			ERVDPrimitiveType::CircleEllipse
		};

		FGuid FirstRibbonId;
		for (const ERVDPrimitiveType Type : AllTypes)
		{
			const FString ExampleStr = URVDJsonBlueprintLibrary::GetExampleJsonString(Type);
			TestTrue(FString::Printf(TEXT("类型 %d 示例 JSON 预校验应通过"), static_cast<int32>(Type)),
				URVDJsonBlueprintLibrary::ValidateJsonString(ExampleStr, ValErr));

			FGuid SpawnedId;
			FString ErrMsg;
			const bool bSpawned = URVDJsonBlueprintLibrary::SpawnFromJsonString(TestWorld, ExampleStr, SpawnedId, ErrMsg);
			TestTrue(FString::Printf(TEXT("类型 %d 通过 SpawnFromJsonString 生成应成功 (Err=%s)"), static_cast<int32>(Type), *ErrMsg),
				bSpawned && SpawnedId.IsValid());
			if (Type == ERVDPrimitiveType::Ribbon)
			{
				FirstRibbonId = SpawnedId;
			}
		}
		TestEqual(TEXT("5 类示例图元逐一生成后总数应为 5"), Sub->GetDrawnItemCount(), 5);

		// 3) 原地热更新条带控制点、宽度与颜色
		const FString UpdateJson = TEXT("{"
			"\"points\": [[0,0,0],[1500,0,0],[1500,1500,0]],"
			"\"style\": {\"widthCm\": 320, \"color\": \"#FF6B35FF\"}"
			"}");
		FString UpdateErr;
		TestTrue(FString::Printf(TEXT("原地热更新条带应成功 (Err=%s)"), *UpdateErr),
			URVDJsonBlueprintLibrary::UpdateItemFromJsonString(TestWorld, FirstRibbonId, UpdateJson, UpdateErr));
		FRVDDrawnItemRecord UpdatedRec;
		TestTrue(TEXT("应能查回更新后的条带记录"), Sub->GetDrawnItemRecord(FirstRibbonId, UpdatedRec));
		TestTrue(FString::Printf(TEXT("更新后的条带长度(%.1fcm)应接近 3000cm"), UpdatedRec.LengthOrPerimeterCm),
			UpdatedRec.LengthOrPerimeterCm > 2800.0f);

		// 4) 批量生成 3 个图元（覆盖 {"items":[...]} 包装对象格式 + 关键字换肤 + 多边形墙角光柱 + 雷达围墙）
		const FString BatchWrappedJson = TEXT("{\"items\":["
			"{\"type\":\"circle\",\"center\":[2000,0,0],\"style\":{\"radiusCm\":450,\"fillStyle\":\"RadarSweep\",\"wallHeightCm\":200,\"wallStyle\":\"EnergyCurtain\"}},"
			"{\"type\":\"polygon\",\"points\":[[0,2000,0],[800,2000,0],[800,2800,0],[0,2800,0]],\"materialPreset\":\"蜂窝\",\"style\":{\"wallHeightCm\":240,\"topCap\":true,\"cornerBeams\":true,\"cornerBeamStrength\":1.8}},"
			"{\"type\":\"ribbon\",\"points\":[[-500,0,0],[-500,900,0]],\"style\":{\"widthCm\":180,\"patternMode\":\"Dashed\"}}"
			"]}");
		TArray<FGuid> BatchIds;
		FString BatchErr;
		const int32 BatchCount = URVDJsonBlueprintLibrary::SpawnBatchFromJsonString(TestWorld, BatchWrappedJson, BatchIds, BatchErr);
		TestEqual(FString::Printf(TEXT("批量应成功生成 3 个图元 (Err=%s)"), *BatchErr), BatchCount, 3);

		// 5) C++ 零拷贝原生 TSharedPtr<FJsonObject> 重载校验
		{
			TSharedRef<FJsonObject> NativeObj = MakeShared<FJsonObject>();
			NativeObj->SetStringField(TEXT("type"), TEXT("circle"));
			TArray<TSharedPtr<FJsonValue>> CenterArr;
			CenterArr.Add(MakeShared<FJsonValueNumber>(-1000.0));
			CenterArr.Add(MakeShared<FJsonValueNumber>(500.0));
			CenterArr.Add(MakeShared<FJsonValueNumber>(0.0));
			NativeObj->SetArrayField(TEXT("center"), CenterArr);
			NativeObj->SetNumberField(TEXT("radiusCm"), 360.0);

			FGuid NativeId;
			FString NativeErr;
			TestTrue(FString::Printf(TEXT("C++ 原生 FJsonObject 零拷贝生成应成功 (Err=%s)"), *NativeErr),
				URVDJsonBlueprintLibrary::SpawnFromJsonObject(TestWorld, NativeObj, NativeId, NativeErr) && NativeId.IsValid());

			TSharedRef<FJsonObject> PatchObj = MakeShared<FJsonObject>();
			PatchObj->SetNumberField(TEXT("radiusCm"), 520.0);
			TestTrue(TEXT("C++ 原生 FJsonObject 零拷贝热更新应成功"),
				URVDJsonBlueprintLibrary::UpdateItemFromJsonObject(TestWorld, NativeId, PatchObj, NativeErr));
		}

		// 5.5) 可选结构体自动桥接：验证 UE 原生 FJsonObjectWrapper（零拷贝快路径）
		{
			FJsonObjectWrapper Wrapper;
			TestTrue(TEXT("FJsonObjectWrapper 解析示例 JSON 应成功"),
				Wrapper.JsonObjectFromString(TEXT("{\"type\":\"circle\",\"center\":[800,-800,0],\"radiusCm\":300,\"fillStyle\":\"RadarSweep\"}")));
			FGuid WrapperId;
			FString WrapperErr;
			TestTrue(FString::Printf(TEXT("通过 SpawnFromStruct(FJsonObjectWrapper) 生成应成功 (Err=%s)"), *WrapperErr),
				URVDJsonBlueprintLibrary::SpawnFromStruct(TestWorld, Wrapper, WrapperId, WrapperErr) && WrapperId.IsValid());

			FJsonObjectWrapper PatchWrapper;
			PatchWrapper.JsonObjectFromString(TEXT("{\"radiusCm\":440,\"wallHeightCm\":180}"));
			TestTrue(FString::Printf(TEXT("通过 UpdateItemFromStruct(FJsonObjectWrapper) 热更新应成功 (Err=%s)"), *WrapperErr),
				URVDJsonBlueprintLibrary::UpdateItemFromStruct(TestWorld, WrapperId, PatchWrapper, WrapperErr));
		}

		int32 ExpectedTotalItems = 10;

		// 5.6) 若当前宿主项目存在第三方 JsonLibrary，实弹验证零依赖反射可选桥接（FJsonLibraryObject & FJsonLibraryList）
		if (UClass* JsonLibHelpers = FindObject<UClass>(nullptr, TEXT("/Script/JsonLibrary.JsonLibraryHelpers")))
		{
			auto InvokeJsonLibParseAndRun = [&](const TCHAR* ParseFnName, const FString& RawText, const bool bBatchMode)
			{
				UFunction* ParseFn = JsonLibHelpers->FindFunctionByName(ParseFnName);
				if (!TestNotNull(FString::Printf(TEXT("应找到 JsonLibraryHelpers::%s"), ParseFnName), ParseFn))
				{
					return;
				}
				FStrProperty* TextProp = nullptr;
				FStructProperty* RetStructProp = CastField<FStructProperty>(ParseFn->GetReturnProperty());
				for (TFieldIterator<FProperty> It(ParseFn); It; ++It)
				{
					if (!It->HasAnyPropertyFlags(CPF_ReturnParm))
					{
						if (FStrProperty* SP = CastField<FStrProperty>(*It))
						{
							TextProp = SP;
							break;
						}
					}
				}
				if (!TestNotNull(TEXT("Parse 文本参数与返回结构体应有效"), TextProp) || !TestNotNull(TEXT("返回结构体属性应有效"), RetStructProp))
				{
					return;
				}

				TArray<uint8> ParmsBuf;
				ParmsBuf.AddZeroed(ParseFn->ParmsSize);
				for (TFieldIterator<FProperty> It(ParseFn); It; ++It)
				{
					(*It)->InitializeValue_InContainer(ParmsBuf.GetData());
				}
				TextProp->SetPropertyValue_InContainer(ParmsBuf.GetData(), RawText);
				JsonLibHelpers->GetDefaultObject()->ProcessEvent(ParseFn, ParmsBuf.GetData());

				const void* ReturnedStructPtr = RetStructProp->ContainerPtrToValuePtr<void>(ParmsBuf.GetData());
				if (!bBatchMode)
				{
					FGuid BridgeId;
					FString BridgeErr;
					TestTrue(FString::Printf(TEXT("JsonLibraryObject 反射可选桥接生成应成功 (Err=%s)"), *BridgeErr),
						URVDJsonBlueprintLibrary::SpawnFromUStruct(TestWorld, RetStructProp->Struct, ReturnedStructPtr, BridgeId, BridgeErr)
						&& BridgeId.IsValid());
					++ExpectedTotalItems;
				}
				else
				{
					TArray<FGuid> BridgeIds;
					FString BridgeErr;
					const int32 SpawnedN = URVDJsonBlueprintLibrary::SpawnBatchFromUStruct(
						TestWorld, RetStructProp->Struct, ReturnedStructPtr, BridgeIds, BridgeErr);
					TestEqual(FString::Printf(TEXT("JsonLibraryList 反射可选桥接批量应生成 2 个图元 (Err=%s)"), *BridgeErr), SpawnedN, 2);
					ExpectedTotalItems += SpawnedN;
				}

				for (TFieldIterator<FProperty> It(ParseFn); It; ++It)
				{
					(*It)->DestroyValue_InContainer(ParmsBuf.GetData());
				}
			};

			InvokeJsonLibParseAndRun(
				TEXT("ParseObject"),
				TEXT("{\"type\":\"ellipse\",\"center\":[-600,-600,0],\"radiusXCm\":420,\"radiusYCm\":240,\"wallHeightCm\":180}"),
				false);
			InvokeJsonLibParseAndRun(
				TEXT("ParseList"),
				TEXT("[{\"type\":\"poi\",\"location\":[100,100,0],\"title\":\"桥接POI\"},{\"type\":\"ribbon\",\"points\":[[0,0,0],[400,0,0]],\"widthCm\":120}]"),
				true);
		}

		TestEqual(TEXT("全部图元总数应严格匹配"), Sub->GetDrawnItemCount(), ExpectedTotalItems);

		// 6) 导出为标准 JSON 数组字符串并反向解析核验条数
		const FString ExportedJson = URVDJsonBlueprintLibrary::ExportDrawnItemsToJsonString(TestWorld, false);
		TArray<TSharedPtr<FJsonValue>> ParsedArr;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ExportedJson);
		TestTrue(TEXT("导出的 JSON 字符串必须能被原生 FJsonSerializer 解析为有效数组"),
			FJsonSerializer::Deserialize(Reader, ParsedArr));
		TestEqual(TEXT("导出的 JSON 数组元素数应与场景总数一致"), ParsedArr.Num(), ExpectedTotalItems);

		Sub->ClearAllDrawnItems();
	}

	TestWorld->DestroyWorld(false);
	GEngine->DestroyWorldContext(TestWorld);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDAdvancedPathFeaturesTest,
	"RuntimeVectorDrawing.Geometry.AdvancedPathUtilsSwallowtailMultiSegAnd3DOrientation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDAdvancedPathFeaturesTest::RunTest(const FString& Parameters)
{
	using namespace RVDTestHelpers;

	// 1) 路径工具库：长度计算、裁剪、限长、去碎段、沿线点采样、3D 拱形路径
	{
		const TArray<FVector> Path = {
			FVector(0, 0, 0),
			FVector(1000, 0, 0),
			FVector(1000, 1000, 0)
		};
		const float TotalLen = URVDPathUtilityLibrary::ComputePathLength(Path, false);
		TestTrue(FString::Printf(TEXT("L形路径总长应精确为 2000cm (实际=%.2f)"), TotalLen), FMath::Abs(TotalLen - 2000.0f) < 1.0f);

		const TArray<FVector> Trimmed = URVDPathUtilityLibrary::TrimPathByPercent(Path, 0.25f, 0.75f);
		const float TrimLen = URVDPathUtilityLibrary::ComputePathLength(Trimmed, false);
		TestTrue(FString::Printf(TEXT("Trim[0.25..0.75] 后长度应精确为 1000cm (实际=%.2f)"), TrimLen), FMath::Abs(TrimLen - 1000.0f) < 2.0f);

		const TArray<FVector> Limited = URVDPathUtilityLibrary::LimitPathByDistance(Path, 600.0f);
		const float LimLen = URVDPathUtilityLibrary::ComputePathLength(Limited, false);
		TestTrue(FString::Printf(TEXT("LimitByDistance(600) 后长度应为 600cm (实际=%.2f)"), LimLen), FMath::Abs(LimLen - 600.0f) < 2.0f);

		const TArray<FVector> WithShortEnds = {
			FVector(0, 0, 0), FVector(5, 0, 0), FVector(500, 0, 0), FVector(508, 0, 0)
		};
		const TArray<FVector> Cleaned = URVDPathUtilityLibrary::RemoveSmallEndSegments(WithShortEnds, 20.0f, true);
		TestEqual(TEXT("清除首尾 <20cm 碎段后应剩余 2 个干净端点"), Cleaned.Num(), 2);

		FVector MidLoc, MidTan;
		TestTrue(TEXT("按 50% 采样路径应成功"), URVDPathUtilityLibrary::GetPointAlongPathByPercent(Path, 0.5f, MidLoc, MidTan));
		TestTrue(TEXT("50% 处应精准命中拐点 (1000, 0, 0)"), FVector::Distance(MidLoc, FVector(1000, 0, 0)) < 2.0);

		const TArray<FVector> ArcPts = URVDPathUtilityLibrary::BuildArcPathPoints(FVector(0, 0, 0), FVector(1000, 0, 0), 250.0f, 16);
		TestEqual(TEXT("拱形路径分段 16 应产出 17 个点"), ArcPts.Num(), 17);
		TestTrue(TEXT("拱形中点 Z 应达到 250cm 拱高"), FMath::Abs(ArcPts[8].Z - 250.0) < 2.0);
	}

	// 2) 燕尾凹口箭头 + 多停点彩虹渐变（零翻转、零重叠）
	{
		const TArray<FVector> StraightL = { FVector(0, 0, 0), FVector(900, 0, 0), FVector(900, 700, 0) };
		FRVDRibbonStyle Style;
		Style.WidthCm = 160.0f;
		Style.bEnableEndArrowHead = true;
		Style.bSwallowtailArrowBase = true;
		Style.ColorGradientStops = {
			FLinearColor(1.0f, 0.1f, 0.4f, 1.0f),
			FLinearColor(1.0f, 0.8f, 0.1f, 1.0f),
			FLinearColor(0.1f, 0.9f, 1.0f, 1.0f)
		};

		FRVDMeshData Mesh;
		TestTrue(TEXT("燕尾凹口箭头 + 多停点彩虹渐变条带应构建成功"), FRVDGeometryBuilder::BuildRibbonMesh(StraightL, Style, Mesh));
		VerifyTopSurface2DFoldFree(*this, Mesh, TEXT("燕尾箭头彩虹条带"));
		TestEqual(TEXT("燕尾箭头主干与双翼必须融合为单个连通多边形（零颈部断裂）"), Mesh.OutputPolygonCount, 1);
		TestEqual(TEXT("燕尾箭头内部不得存在任何三角孔洞"), Mesh.OutputHoleCount, 0);
		TestTrue(TEXT("顶点色应存在明显多色变化"), Mesh.VertexColors.Num() == Mesh.Vertices.Num() && Mesh.VertexColors[0] != Mesh.VertexColors.Last());
		bool bAllUV1HalfSafe = true;
		for (const FVector2D& U1 : Mesh.UV1)
		{
			if (!FMath::IsFinite(U1.X) || !FMath::IsFinite(U1.Y) || U1.Y > 25001.0f || U1.Y < -0.01f)
			{
				bAllUV1HalfSafe = false;
				break;
			}
		}
		TestTrue(TEXT("燕尾箭头条带全部 UV1.y 必须有限且 <= 25000cm (FP16安全)"), bAllUV1HalfSafe);

		// 校验 UV2 真实外轮廓欧氏距离场与箭头区域标记
		TestEqual(TEXT("燕尾箭头条带 UV2 数量必须与顶点数量一致"), Mesh.UV2.Num(), Mesh.Vertices.Num());
		bool bAllUV2Enabled = true;
		bool bHasOuterRim = false;
		bool bHasArrowOuter = false;
		bool bHasArrowInterior = false;
		for (const FVector2D& U2 : Mesh.UV2)
		{
			if (U2.Y < 1.0f) { bAllUV2Enabled = false; }
			if (U2.X <= 0.01f) { bHasOuterRim = true; }
			if (U2.Y > 1.35f)
			{
				if (U2.X <= 0.02f) { bHasArrowOuter = true; }
				if (U2.X >= 0.40f) { bHasArrowInterior = true; }
			}
		}
		TestTrue(TEXT("燕尾箭头条带全部顶点 UV2.y 必须 >= 1.0（已启用真实边界 SDF）"), bAllUV2Enabled);
		TestTrue(TEXT("必须存在外轮廓顶点满足 UV2.x <= 0.01"), bHasOuterRim);
		TestTrue(TEXT("箭头区域(UV2.y>1.35)必须同时包含外沿边界顶点与饱满腹心内点"), bHasArrowOuter && bHasArrowInterior);
	}

	// 3) 立式垂直悬浮丝带（VerticalUpright）与 3D 贴面爬墙丝带（Surface3DFollow）
	{
		const TArray<FVector> CurvePts = { FVector(0, 0, 0), FVector(500, 0, 0), FVector(1000, 400, 0) };
		FRVDRibbonStyle VertStyle;
		VertStyle.OrientationMode = ERVDRibbonOrientationMode::VerticalUpright;
		VertStyle.WidthCm = 200.0f;
		VertStyle.HeightOffsetCm = 20.0f;

		FRVDMeshData VertMesh;
		TestTrue(TEXT("立式垂直悬浮丝带应构建成功"), FRVDGeometryBuilder::BuildRibbonMesh(CurvePts, VertStyle, VertMesh));
		double MinZ = TNumericLimits<double>::Max(), MaxZ = TNumericLimits<double>::Lowest();
		for (const FVector& V : VertMesh.Vertices)
		{
			MinZ = FMath::Min(MinZ, V.Z);
			MaxZ = FMath::Max(MaxZ, V.Z);
		}
		TestTrue(FString::Printf(TEXT("立式丝带垂直高度跨度应精确等于 WidthCm=200cm (实际=%.1f)"), MaxZ - MinZ),
			FMath::Abs((MaxZ - MinZ) - 200.0) < 2.0);

		// 3D 贴面爬墙折线：水平地面 -> 90° 垂直墙面爬升 -> 平台水平延伸
		const TArray<FVector> WallClimbPts = {
			FVector(0, 0, 0),
			FVector(500, 0, 0),
			FVector(500, 0, 400),
			FVector(1000, 0, 400)
		};
		FRVDRibbonStyle Surf3DStyle;
		Surf3DStyle.OrientationMode = ERVDRibbonOrientationMode::Surface3DFollow;
		Surf3DStyle.WidthCm = 120.0f;
		FRVDMeshData SurfMesh;
		TestTrue(TEXT("3D 水平-垂直墙面连续爬升丝带应构建成功"), FRVDGeometryBuilder::BuildRibbonMesh(WallClimbPts, Surf3DStyle, SurfMesh));
		TestTrue(TEXT("3D 爬墙丝带顶点数与三角面应有效"), SurfMesh.IsValidMesh() && SurfMesh.GetTriangleCount() >= 6);
		bool bAllNormalsValid = true;
		for (const FVector& N : SurfMesh.Normals)
		{
			if (!N.IsNormalized())
			{
				bAllNormalsValid = false;
				break;
			}
		}
		TestTrue(TEXT("3D 爬墙丝带全部顶点法线必须归一化无 NaN"), bAllNormalsValid);
	}

	// 4) 分段独立配色/材质多 Section 渲染（SegmentOverrides）+ JSON 解析验证
	{
		UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false, FName(TEXT("RVDMultiSegTestWorld")));
		if (TestNotNull(TEXT("应成功创建多段测试 World"), TestWorld))
		{
			FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
			WorldContext.SetCurrentWorld(TestWorld);

			const FString MultiSegJson = TEXT("{"
				"\"type\":\"ribbon\","
				"\"points\":[[0,0,0],[800,0,0],[1600,0,0],[2400,0,0]],"
				"\"style\":{"
					"\"widthCm\":140,"
					"\"ribbonStyle\":\"HollowOutline\","
					"\"swallowtail\":true,"
					"\"endArrow\":true,"
					"\"segments\":["
						"{\"startPercent\":0.0,\"endPercent\":0.33,\"color\":\"#FF3344FF\",\"ribbonStyle\":\"NeonGlow\"},"
						"{\"startPercent\":0.33,\"endPercent\":0.66,\"color\":\"#FFBB22FF\",\"ribbonStyle\":\"TransverseTicks\",\"patternMode\":\"Dashed\"},"
						"{\"startPercent\":0.66,\"endPercent\":1.0,\"color\":\"#22EE88FF\",\"ribbonStyle\":\"HollowOutline\"}"
					"]"
				"}"
			"}");
			FGuid SegItemId;
			FString SegErr;
			TestTrue(FString::Printf(TEXT("JSON 3分段独立配色/材质条带应生成成功 (Err=%s)"), *SegErr),
				URVDJsonBlueprintLibrary::SpawnFromJsonString(TestWorld, MultiSegJson, SegItemId, SegErr) && SegItemId.IsValid());

			URVDDrawingSubsystem* Sub = TestWorld->GetSubsystem<URVDDrawingSubsystem>();
			FRVDDrawnItemRecord Rec;
			if (TestNotNull(TEXT("应获取 Sub"), Sub) && TestTrue(TEXT("应查回分段条带记录"), Sub->GetDrawnItemRecord(SegItemId, Rec)))
			{
				if (ARVDVectorShapeActor* ShapeActor = Cast<ARVDVectorShapeActor>(Rec.SpawnedActor.Get()))
				{
					TestEqual(TEXT("3分段条带的活跃渲染段数(ActiveSectionCount)应严格为 3"), ShapeActor->LastActiveSectionCount, 3);
					TestTrue(TEXT("应保留 Swallowtail 开关"), ShapeActor->RibbonStyle.bSwallowtailArrowBase);
				}
			}

			Sub->ClearAllDrawnItems();
			TestWorld->DestroyWorld(false);
			GEngine->DestroyWorldContext(TestWorld);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRVDKilometerScaleWallFP16SafeTest,
	"RuntimeVectorDrawing.Geometry.KilometerScaleWallFP16SafeCornerBeams",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRVDKilometerScaleWallFP16SafeTest::RunTest(const FString& Parameters)
{
	// 1) 4 km × 3 km (400,000 cm × 300,000 cm) 城市级电子围栏，覆盖默认 42cm 与城市级 1200cm 两种光柱宽度
	const TArray<FVector> CityFencePts = {
		FVector(0.0, 0.0, 0.0),
		FVector(400000.0, 0.0, 0.0),
		FVector(400000.0, 300000.0, 0.0),
		FVector(0.0, 300000.0, 0.0)
	};
	const float TestBeamWidths[2] = { 42.0f, 1200.0f };
	for (const float BeamW : TestBeamWidths)
	{
		FRVDPolygonStyle WallStyle;
		WallStyle.bGenerateGroundFill = false;
		WallStyle.bDrawOutline = false;
		WallStyle.WallHeightCm = 15000.0f;
		WallStyle.WallStyle = ERVDPolygonWallStyle::SmartCityBoundary;
		WallStyle.bEnableCornerBeams = true;
		WallStyle.CornerBeamWidthCm = BeamW;
		WallStyle.UVTileSizeCm = 10000.0f;

		FRVDMeshData FillMesh, WallMesh;
		TestTrue(FString::Printf(TEXT("4km×3km 城市围栏构建应成功 (BeamW=%.0f)"), BeamW),
			FRVDGeometryBuilder::BuildPolygonMesh(CityFencePts, WallStyle, FillMesh, nullptr, &WallMesh, nullptr));
		TestTrue(TEXT("4km×3km 围墙网格必须有效"), WallMesh.IsValidMesh());
		// 4 条超长边各自拆分为 3 个子 Quad（12 Quads = 24 Tris）
		TestEqual(FString::Printf(TEXT("4km×3km 围墙每条长边应拆分出拐角保真带+平坦中段 (共24三角, BeamW=%.0f)"), BeamW),
			WallMesh.GetTriangleCount(), 24);

		bool bAllUV1Safe = true;
		bool bAllUV0Safe = true;
		bool bHasCornerZero = false;
		bool bHasFlatMiddle = false;
		for (int32 i = 0; i < WallMesh.Vertices.Num(); ++i)
		{
			const FVector2D& U0 = WallMesh.UVs[i];
			const FVector2D& U1 = WallMesh.UV1[i];
			if (!FMath::IsFinite(U0.X) || !FMath::IsFinite(U0.Y) || FMath::Abs(U0.X) > 65000.0f || FMath::Abs(U0.Y) > 65000.0f)
			{
				bAllUV0Safe = false;
			}
			if (!FMath::IsFinite(U1.X) || !FMath::IsFinite(U1.Y) || U1.X < -0.01f || U1.Y < -0.01f || U1.X > 25001.0f || U1.Y > 25001.0f)
			{
				bAllUV1Safe = false;
			}
			if (FMath::Min(U1.X, U1.Y) <= 1.0f)
			{
				bHasCornerZero = true;
			}
			if (U1.X >= 2499.0f && U1.Y >= 2499.0f)
			{
				bHasFlatMiddle = true;
			}
		}

		// 检查围墙中段所有三角面严格无光柱弥散（重心 X/Y 距四条角点 > 20000cm 时顶点 UV1 均 >= 2499cm）
		bool bMiddleClean = true;
		const int32 NumTris = WallMesh.GetTriangleCount();
		for (int32 t = 0; t < NumTris; ++t)
		{
			const int32 I0 = WallMesh.Triangles[t * 3 + 0];
			const int32 I1 = WallMesh.Triangles[t * 3 + 1];
			const int32 I2 = WallMesh.Triangles[t * 3 + 2];
			const FVector Centroid = (WallMesh.Vertices[I0] + WallMesh.Vertices[I1] + WallMesh.Vertices[I2]) / 3.0;
			double MinCornerDist2D = TNumericLimits<double>::Max();
			for (const FVector& CP : CityFencePts)
			{
				MinCornerDist2D = FMath::Min(MinCornerDist2D, FVector2d::Distance(FVector2d(Centroid.X, Centroid.Y), FVector2d(CP.X, CP.Y)));
			}
			if (MinCornerDist2D > 50000.0)
			{
				const int32 TriVerts[3] = { I0, I1, I2 };
				for (const int32 VI : TriVerts)
				{
					if (WallMesh.UV1[VI].X < 2499.0f || WallMesh.UV1[VI].Y < 2499.0f)
					{
						bMiddleClean = false;
					}
				}
			}
		}

		TestTrue(FString::Printf(TEXT("围墙全部 UV0 必须有限且低于 FP16 上限 (BeamW=%.0f)"), BeamW), bAllUV0Safe);
		TestTrue(FString::Printf(TEXT("围墙全部 UV1 必须有限且严格 <= 25000cm (BeamW=%.0f)"), BeamW), bAllUV1Safe);
		TestTrue(TEXT("真实拐角顶点必须保留 min(UV1.x, UV1.y) <= 1cm"), bHasCornerZero);
		TestTrue(TEXT("长边中段必须存在平坦无光柱顶点 (UV1 >= 2499cm)"), bHasFlatMiddle);
		TestTrue(TEXT("远离角点 500m 以上的中段三角形所有顶点 UV1 均须 >= 2499cm（零光柱弥散）"), bMiddleClean);

		const double ExpectedArea = (400000.0 + 300000.0) * 2.0 * 15000.0;
		const double AreaErr = FMath::Abs(WallMesh.TriangulatedAreaCm2 - ExpectedArea) / ExpectedArea;
		TestTrue(FString::Printf(TEXT("拆分后 4km×3km 围墙表面积守恒误差 < 0.1%% (实际=%.5f%%)"), AreaErr * 100.0), AreaErr < 0.001);
	}

	// 2) 直径 4 km 圆形围墙：验证所有 UV1 不再使用 99999.0f（必须 <= 25000cm）
	{
		FRVDCircleStyle CircleStyle;
		CircleStyle.bUniformCircle = true;
		CircleStyle.RadiusXCm = 200000.0f;
		CircleStyle.WallHeightCm = 12000.0f;
		CircleStyle.bGenerateGroundFill = false;
		CircleStyle.bDrawOutline = false;
		CircleStyle.UVTileSizeCm = 10000.0f;

		FRVDMeshData FillMesh, CircleWall;
		TestTrue(TEXT("直径 4km 圆形围墙构建应成功"),
			FRVDGeometryBuilder::BuildCircleEllipseMesh(FVector::ZeroVector, CircleStyle, FillMesh, nullptr, &CircleWall, nullptr));
		bool bCircleUV1Safe = true;
		for (const FVector2D& U1 : CircleWall.UV1)
		{
			if (!FMath::IsFinite(U1.X) || !FMath::IsFinite(U1.Y) || U1.X > 25001.0f || U1.Y > 25001.0f)
			{
				bCircleUV1Safe = false;
				break;
			}
		}
		TestTrue(TEXT("圆形围墙全部 UV1 必须有限且 <= 25000cm（杜绝 99999.0f FP16 溢出成 +Inf）"), bCircleUV1Safe);
	}

	// 3) 验证 5 款新增围墙风格的 JSON wallStyle 别名解析（确认 DualHexArmor 不误命中 HexEnergyShield）
	{
		UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false, FName(TEXT("RVDNewWallsJsonWorld")));
		if (TestNotNull(TEXT("应成功创建围墙 JSON 测试 World"), TestWorld))
		{
			FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
			WorldContext.SetCurrentWorld(TestWorld);

			struct FWallCase { const TCHAR* Alias; ERVDPolygonWallStyle Expected; };
			const FWallCase Cases[5] = {
				{ TEXT("CubeMatrix"), ERVDPolygonWallStyle::KineticCubeMatrix },
				{ TEXT("DualHexArmor"), ERVDPolygonWallStyle::DualToneHexArmor },
				{ TEXT("FrostedDataBus"), ERVDPolygonWallStyle::FrostedDataBus },
				{ TEXT("VoronoiFracture"), ERVDPolygonWallStyle::VoronoiFracture },
				{ TEXT("CyberPCB"), ERVDPolygonWallStyle::CyberPCBTrace }
			};

			URVDDrawingSubsystem* Sub = TestWorld->GetSubsystem<URVDDrawingSubsystem>();
			for (const FWallCase& C : Cases)
			{
				const FString Json = FString::Printf(
					TEXT("{\"type\":\"polygon\",\"points\":[[0,0,0],[800,0,0],[800,600,0],[0,600,0]],\"style\":{\"wallHeightCm\":240,\"wallStyle\":\"%s\"}}"),
					C.Alias);
				FGuid ItemId;
				FString Err;
				TestTrue(FString::Printf(TEXT("JSON 围墙别名 [%s] 应生成成功 (Err=%s)"), C.Alias, *Err),
					URVDJsonBlueprintLibrary::SpawnFromJsonString(TestWorld, Json, ItemId, Err) && ItemId.IsValid());
				FRVDDrawnItemRecord Rec;
				if (Sub && Sub->GetDrawnItemRecord(ItemId, Rec))
				{
					if (ARVDVectorShapeActor* Actor = Cast<ARVDVectorShapeActor>(Rec.SpawnedActor.Get()))
					{
						TestEqual(FString::Printf(TEXT("JSON 别名 [%s] 应精准映射枚举"), C.Alias),
							static_cast<int32>(Actor->PolygonStyle.WallStyle), static_cast<int32>(C.Expected));
					}
				}
			}

			if (Sub) { Sub->ClearAllDrawnItems(); }
			TestWorld->DestroyWorld(false);
			GEngine->DestroyWorldContext(TestWorld);
		}
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
