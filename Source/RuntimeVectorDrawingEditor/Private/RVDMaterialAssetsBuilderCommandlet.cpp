// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDMaterialAssetsBuilderCommandlet.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/DataTable.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "RVDTypes.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionFresnel.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogRVDMaterialBuilder, Log, All);

namespace RVDMatBuilderInternal
{
	static constexpr const TCHAR* PluginMatFolder = TEXT("/RuntimeVectorDrawing/Materials");

	template <typename TExpr>
	static TExpr* AddExpr(UMaterial* Material, const int32 PosX, const int32 PosY)
	{
		TExpr* Expr = NewObject<TExpr>(Material);
		Expr->MaterialExpressionEditorX = PosX;
		Expr->MaterialExpressionEditorY = PosY;
		Material->GetExpressionCollection().AddExpression(Expr);
		return Expr;
	}

	static UMaterialExpressionScalarParameter* AddScalarParam(
		UMaterial* Material,
		const FName ParamName,
		const float DefaultVal,
		const int32 PosX,
		const int32 PosY,
		const FName Group = TEXT("RVD"))
	{
		UMaterialExpressionScalarParameter* Param = AddExpr<UMaterialExpressionScalarParameter>(Material, PosX, PosY);
		Param->ParameterName = ParamName;
		Param->DefaultValue = DefaultVal;
		Param->Group = Group;
		return Param;
	}

	static UMaterialExpressionVectorParameter* AddVectorParam(
		UMaterial* Material,
		const FName ParamName,
		const FLinearColor& DefaultVal,
		const int32 PosX,
		const int32 PosY,
		const FName Group = TEXT("RVD"))
	{
		UMaterialExpressionVectorParameter* Param = AddExpr<UMaterialExpressionVectorParameter>(Material, PosX, PosY);
		Param->ParameterName = ParamName;
		Param->DefaultValue = DefaultVal;
		Param->Group = Group;
		return Param;
	}

	static void AddCustomInput(UMaterialExpressionCustom* CustomNode, const FName InputName, UMaterialExpression* SrcExpr, const int32 OutputIndex = 0)
	{
		FCustomInput NewInput;
		NewInput.InputName = InputName;
		NewInput.Input.Connect(OutputIndex, SrcExpr);
		CustomNode->Inputs.Add(NewInput);
	}

	/**
	 * 稳定自发光出口：
	 * 在开启 ExtendDefaultLuminanceRange + Lumen + TAA 的项目中，半透明发光带不强行经由 EyeAdaptationInverse
	 * 引入逐帧曝光直方图反馈抖动，直接采用柔和稳定的线性 Emissive 输出，避免呼吸/忽明忽暗闪烁。
	 */
	static UMaterialExpression* WrapWithEyeAdaptationInverse(UMaterial* Material, UMaterialExpression* RawEmissiveExpr, const int32 PosX, const int32 PosY)
	{
		return RawEmissiveExpr;
	}

	static UMaterial* CreateFreshMaterialAsset(const FString& AssetName, UPackage*& OutPackage)
	{
		const FString PackagePath = FString::Printf(TEXT("%s/%s"), PluginMatFolder, *AssetName);
		OutPackage = CreatePackage(*PackagePath);
		OutPackage->FullyLoad();

		UMaterial* Mat = FindObject<UMaterial>(OutPackage, *AssetName);
		if (!Mat)
		{
			Mat = NewObject<UMaterial>(OutPackage, FName(*AssetName), RF_Public | RF_Standalone);
		}
		else
		{
			Mat->GetExpressionCollection().Empty();
		}

		Mat->BlendMode = BLEND_Translucent;
		Mat->SetShadingModel(MSM_Unlit);
		// 经 UE 5.3 PostProcessing.cpp(L692-L770) 源码核实：在 r.AntiAliasingMethod=2 (TAA) 下，
		// MTP_AfterDOF (Separate Translucency) 既完全隔离 Lumen ScreenTraces（避免动态自发光条带经下一帧 Lumen GI
		// 间接反弹造成亮度呼吸闪烁）与 DOF，又会在 TAA 之前合成进 SceneColor 完整享受 TAA 抗锯齿且保留精确深度遮挡。
		Mat->TranslucencyPass = MTP_AfterDOF;
		Mat->bEnableResponsiveAA = false;
		Mat->bOutputTranslucentVelocity = false;
		// 使用 GPU 原生单层双面渲染，彻底消除双层共面几何体叠层闪烁
		Mat->TwoSided = true;
		Mat->bDisableDepthTest = false;
		Mat->bUseEmissiveForDynamicAreaLighting = false;
		return Mat;
	}

	static bool FinalizeAndSaveMaterial(UMaterial* Material, UPackage* Package)
	{
		if (!Material || !Package)
		{
			return false;
		}

		Material->PreEditChange(nullptr);
		Material->PostEditChange();
		Material->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Material);

		FString PackageFilename;
		if (!FPackageName::TryConvertLongPackageNameToFilename(
			Package->GetName(),
			PackageFilename,
			FPackageName::GetAssetPackageExtension()))
		{
			UE_LOG(LogRVDMaterialBuilder, Error, TEXT("[RVDMatBuilder] 无法映射包路径: %s"), *Package->GetName());
			return false;
		}

		IFileManager::Get().MakeDirectory(*FPaths::GetPath(PackageFilename), true);

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		SaveArgs.bWarnOfLongFilename = false;
		SaveArgs.bSlowTask = false;

		const bool bSaved = UPackage::SavePackage(Package, Material, *PackageFilename, SaveArgs);
		UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] %s -> %s (%s)"),
			*Package->GetName(),
			*PackageFilename,
			bSaved ? TEXT("SAVED") : TEXT("FAILED"));
		return bSaved;
	}

	/**
	 * 1 & 2) 构建 PathTracer 风格流光箭头条带材质（M_RVD_RibbonFlow / M_RVD_RibbonFlow_ThroughWall）：
	 * - 参考 M_PT_DottedLine_Anim + MF_DottedLine + M_PT_Translucent_ThroughWall；
	 * - 纯数学程序化 SDF 流动 V 形箭头 + 柔和边缘羽化 + 半透发光底带，零纹理依赖、任意宽度无锯齿；
	 * - 兼容 VertexColor 渐变 + Color / EmissiveStrength / Opacity / AnimSpeed / ScaleUV 参数驱动。
	 */
	static bool BuildRibbonFlowMaterial(const FString& AssetName, const bool bThroughWall)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->bDisableDepthTest = bThroughWall;
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -900, -100);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -900, 60);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);

		// TintColor 默认纯白 (1,1,1)，主色直接由网格 VertexColor 承载（支持双色渐变，避免与 Color 二次平方造成单通道过曝）
		UMaterialExpressionVectorParameter* TintColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 0.92f, -700, 20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), bThroughWall ? 0.66f : 0.76f, -700, 110);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 0.65f, -700, 200);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 290);
		UMaterialExpressionScalarParameter* BaseFillParam = AddScalarParam(Mat, TEXT("BaseFillRatio"), 0.56f, -700, 380);
		UMaterialExpressionScalarParameter* EdgeSoftnessParam = AddScalarParam(Mat, TEXT("EdgeSoftness"), 0.16f, -700, 470);
		UMaterialExpressionScalarParameter* PatternModeParam = AddScalarParam(Mat, TEXT("PatternMode"), 0.0f, -700, 560);
		UMaterialExpressionScalarParameter* DashRatioParam = AddScalarParam(Mat, TEXT("DashRatio"), 0.52f, -700, 650);

		UMaterialExpressionMultiply* BaseTintMul = AddExpr<UMaterialExpressionMultiply>(Mat, -500, -240);
		BaseTintMul->A.Connect(0, VertColor);
		BaseTintMul->B.Connect(0, TintColorParam);

		// Custom 节点输出 float4(EmissiveRGB, AlphaMask)：
		// 1) 能量守恒流光：箭头方向靠色相向洁净青白提亮 + ±8% 极克制亮度波动呈现，避免在 BloomThreshold=-1 场景中泵浦泛光呼吸闪烁；
		// 2) 静态导数 fwidth(uScaled) 解析低通滤波：中远景平滑收敛至精确直流均值，彻底消灭远段拍频/摩尔纹闪烁；
		// 3) 支持 PatternMode 0=流光箭头 / 1=矩形虚线 / 2=圆点线 / 3=纯实线 零开销切换。
		UMaterialExpressionCustom* PatternCustom = AddExpr<UMaterialExpressionCustom>(Mat, -280, 80);
		PatternCustom->Description = TEXT("RVD_EnergyConservingMultiPatternRibbon");
		PatternCustom->OutputType = CMOT_Float4;
		PatternCustom->Inputs.Empty();
		AddCustomInput(PatternCustom, TEXT("UV"), TexCoord);
		AddCustomInput(PatternCustom, TEXT("Time"), TimeNode);
		AddCustomInput(PatternCustom, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(PatternCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(PatternCustom, TEXT("BaseFill"), BaseFillParam);
		AddCustomInput(PatternCustom, TEXT("EdgeSoft"), EdgeSoftnessParam);
		AddCustomInput(PatternCustom, TEXT("PatternMode"), PatternModeParam);
		AddCustomInput(PatternCustom, TEXT("DashRatio"), DashRatioParam);
		AddCustomInput(PatternCustom, TEXT("BaseRGB"), BaseTintMul);
		PatternCustom->Code = TEXT(
			"float uScaled = UV.x * max(ScaleUV, 0.05);\n"
			"float u = uScaled - Time * AnimSpeed;\n"
			"float vCenter = abs(UV.y - 0.5) * 2.0;\n"
			"float edgeFeather = 1.0 - smoothstep(1.0 - clamp(EdgeSoft, 0.14, 0.45), 1.0, vCenter);\n"
			"float rimSoft = smoothstep(0.76, 0.92, vCenter) * edgeFeather * 0.28;\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailWeight = 1.0 - smoothstep(0.12, 0.42, uDeriv);\n"
			"float pMode = floor(PatternMode + 0.5);\n"
			"float dRatio = clamp(DashRatio, 0.15, 0.88);\n"
			"float3 baseCol = max(BaseRGB.rgb, float3(0.02, 0.02, 0.02));\n"
			"float3 brightCol = lerp(baseCol, float3(0.92, 0.97, 1.0), 0.52);\n"
			"float3 outRGB = baseCol;\n"
			"float alphaMask = 0.0;\n"
			"if (pMode < 0.5)\n"
			"{\n"
			"    float chevronPhase = frac(u + vCenter * 0.36);\n"
			"    float chevronWave = smoothstep(0.10, 0.52, chevronPhase) * (1.0 - smoothstep(0.60, 0.88, chevronPhase));\n"
			"    float chevronArea = 1.0 - smoothstep(0.72, 0.94, vCenter);\n"
			"    float chevronMask = lerp(0.42, chevronWave, detailWeight) * chevronArea;\n"
			"    float baseFill = clamp(BaseFill, 0.42, 0.85);\n"
			"    alphaMask = saturate(lerp(baseFill, 0.86, chevronMask) * edgeFeather + rimSoft * 0.35);\n"
			"    float lumFactor = lerp(0.92, 1.08, chevronMask) + rimSoft * 0.12;\n"
			"    outRGB = lerp(baseCol, brightCol, chevronMask * 0.85 + rimSoft * 0.45) * lumFactor;\n"
			"}\n"
			"else if (pMode < 1.5)\n"
			"{\n"
			"    float uFrac = frac(u * 2.0);\n"
			"    float dashWave = smoothstep(0.04, 0.12, uFrac) * (1.0 - smoothstep(max(0.15, dRatio - 0.06), min(0.97, dRatio + 0.05), uFrac));\n"
			"    float dashFiltered = lerp(dRatio, dashWave, detailWeight);\n"
			"    float bodyBand = 1.0 - smoothstep(0.78, 0.96, vCenter);\n"
			"    alphaMask = saturate(dashFiltered * bodyBand * 0.90 * edgeFeather);\n"
			"    outRGB = lerp(baseCol, brightCol, 0.25);\n"
			"}\n"
			"else if (pMode < 2.5)\n"
			"{\n"
			"    float cellU = frac(u * 3.0) - 0.5;\n"
			"    float dotRadius = lerp(0.18, 0.40, dRatio);\n"
			"    float distToDot = length(float2(cellU / max(dotRadius, 0.10), (UV.y - 0.5) / 0.34));\n"
			"    float dotWave = 1.0 - smoothstep(0.68, 1.0, distToDot);\n"
			"    float dotFiltered = lerp(dRatio * 0.55, dotWave, detailWeight);\n"
			"    alphaMask = saturate(dotFiltered * 0.92 * edgeFeather);\n"
			"    outRGB = lerp(baseCol, brightCol, 0.30) * 1.02;\n"
			"}\n"
			"else\n"
			"{\n"
			"    float coreSoft = 1.0 - smoothstep(0.74, 0.96, vCenter);\n"
			"    alphaMask = saturate((0.74 * coreSoft + rimSoft * 0.35) * edgeFeather);\n"
			"    outRGB = lerp(baseCol, brightCol, rimSoft * 0.55) * 0.96;\n"
			"}\n"
			"return float4(outRGB, alphaMask);\n"
		);

		UMaterialExpressionComponentMask* ColorRGBMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -40, 20);
		ColorRGBMask->R = 1; ColorRGBMask->G = 1; ColorRGBMask->B = 1; ColorRGBMask->A = 0;
		ColorRGBMask->Input.Connect(0, PatternCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -40, 180);
		AlphaMask->R = 0; AlphaMask->G = 0; AlphaMask->B = 0; AlphaMask->A = 1;
		AlphaMask->Input.Connect(0, PatternCustom);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 140, -40);
		RawEmissive->A.Connect(0, ColorRGBMask);
		RawEmissive->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpression* AdaptedEmissive = WrapWithEyeAdaptationInverse(Mat, RawEmissive, 300, -40);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 140, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, AdaptedEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 3) 构建 3D 全息能量管道材质（M_RVD_PipeEnergy）：
	 * - 参考 PathTracer 半透自发光美学 + Fresnel 3D 立体管壁轮廓光 + 沿管轴向流动脉冲能量环。
	 */
	static bool BuildPipeEnergyMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		// 封闭 3D 管道保持单面外法线，避免内壁透过外壁叠加
		Mat->TwoSided = false;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -900, -80);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -900, 60);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);
		UMaterialExpressionFresnel* FresnelNode = AddExpr<UMaterialExpressionFresnel>(Mat, -700, 420);
		FresnelNode->Exponent = 2.6f;
		FresnelNode->BaseReflectFraction = 0.12f;

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.05f, -700, 0);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.88f, -700, 100);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 1.0f, -700, 200);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 300);

		UMaterialExpressionCustom* PipeCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		PipeCustom->Description = TEXT("RVD_PipeFresnelEnergy");
		PipeCustom->OutputType = CMOT_Float2;
		PipeCustom->Inputs.Empty();
		AddCustomInput(PipeCustom, TEXT("UV"), TexCoord);
		AddCustomInput(PipeCustom, TEXT("Time"), TimeNode);
		AddCustomInput(PipeCustom, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(PipeCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(PipeCustom, TEXT("FresnelVal"), FresnelNode);
		PipeCustom->Code = TEXT(
			"float phase = frac(UV.x * max(ScaleUV, 0.05) - Time * AnimSpeed);\n"
			"float ringPulse = pow(max(0.0, 1.0 - abs(phase - 0.5) * 3.8), 2.0);\n"
			"float axialStripe = 0.5 + 0.5 * sin(UV.y * 6.2831853 * 4.0);\n"
			"float lum = 0.55 + FresnelVal * 1.15 + ringPulse * 0.85 + axialStripe * 0.12;\n"
			"float alpha = saturate(0.45 + FresnelVal * 0.55 + ringPulse * 0.35);\n"
			"return float2(lum, alpha);\n"
		);

		UMaterialExpressionComponentMask* LumMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 60);
		LumMask->R = 1; LumMask->G = 0; LumMask->B = 0; LumMask->A = 0;
		LumMask->Input.Connect(0, PipeCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 1; AlphaMask->B = 0; AlphaMask->A = 0;
		AlphaMask->Input.Connect(0, PipeCustom);

		UMaterialExpressionMultiply* MulVertCol = AddExpr<UMaterialExpressionMultiply>(Mat, -360, -240);
		MulVertCol->A.Connect(0, ColorParam);
		MulVertCol->B.Connect(0, VertColor);

		UMaterialExpressionMultiply* MulStrength = AddExpr<UMaterialExpressionMultiply>(Mat, -140, -180);
		MulStrength->A.Connect(0, MulVertCol);
		MulStrength->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 80, -80);
		RawEmissive->A.Connect(0, MulStrength);
		RawEmissive->B.Connect(0, LumMask);

		UMaterialExpression* AdaptedEmissive = WrapWithEyeAdaptationInverse(Mat, RawEmissive, 280, -80);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, AdaptedEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 4) 构建半透明科技细网格多边形区域材质（M_RVD_PolygonZone）：
	 * - 参考 PathTracer M_PT_Gradient / M_PT_Translucent，柔和通透不遮挡下方路面与标线。
	 */
	static bool BuildPolygonZoneMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -900, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -900, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 0.95f, -700, 0);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.45f, -700, 100);
		UMaterialExpressionScalarParameter* GridDensityParam = AddScalarParam(Mat, TEXT("GridDensity"), 3.0f, -700, 200);

		UMaterialExpressionCustom* ZoneCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		ZoneCustom->Description = TEXT("RVD_PolygonTechGrid");
		ZoneCustom->OutputType = CMOT_Float2;
		ZoneCustom->Inputs.Empty();
		AddCustomInput(ZoneCustom, TEXT("UV"), TexCoord);
		AddCustomInput(ZoneCustom, TEXT("Time"), TimeNode);
		AddCustomInput(ZoneCustom, TEXT("GridDensity"), GridDensityParam);
		ZoneCustom->Code = TEXT(
			"float2 uvScaled = UV * max(GridDensity, 0.25);\n"
			"float2 g = frac(uvScaled);\n"
			"float2 d = min(g, 1.0 - g);\n"
			"float2 fw = max(fwidth(uvScaled), 0.002);\n"
			"float lineX = 1.0 - smoothstep(0.015, max(0.045, fw.x * 1.5), d.x);\n"
			"float lineY = 1.0 - smoothstep(0.015, max(0.045, fw.y * 1.5), d.y);\n"
			"float gridFade = 1.0 - smoothstep(0.20, 0.55, max(fw.x, fw.y));\n"
			"float gridLine = max(lineX, lineY) * gridFade;\n"
			"float diagWave = 0.5 + 0.5 * sin((UV.x + UV.y) * 3.14159 - Time * 1.4);\n"
			"float lum = 0.80 + gridLine * 0.60 + diagWave * 0.10;\n"
			"float alpha = saturate(0.66 + gridLine * 0.34);\n"
			"return float2(lum, alpha);\n"
		);

		UMaterialExpressionComponentMask* LumMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 60);
		LumMask->R = 1; LumMask->G = 0; LumMask->B = 0; LumMask->A = 0;
		LumMask->Input.Connect(0, ZoneCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 1; AlphaMask->B = 0; AlphaMask->A = 0;
		AlphaMask->Input.Connect(0, ZoneCustom);

		UMaterialExpressionMultiply* MulVertCol = AddExpr<UMaterialExpressionMultiply>(Mat, -360, -240);
		MulVertCol->A.Connect(0, ColorParam);
		MulVertCol->B.Connect(0, VertColor);

		UMaterialExpressionMultiply* MulStrength = AddExpr<UMaterialExpressionMultiply>(Mat, -140, -180);
		MulStrength->A.Connect(0, MulVertCol);
		MulStrength->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 80, -80);
		RawEmissive->A.Connect(0, MulStrength);
		RawEmissive->B.Connect(0, LumMask);

		UMaterialExpression* AdaptedEmissive = WrapWithEyeAdaptationInverse(Mat, RawEmissive, 280, -80);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, AdaptedEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 5) 构建 POI 地面全息脉冲波纹圆环材质（M_RVD_POIPulseRing）：
	 * - 参考 PathTracer M_PT_Mark_Wave + M_PT_Circle，纯 SDF 极坐标生成中心实点 + 固定内圈 + 双波周期扩散雷达环。
	 */
	static bool BuildPOIPulseRingMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -900, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -900, 120);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("Color"), FLinearColor(0.96f, 0.58f, 0.14f, 1.0f), -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.8f, -700, 0);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.95f, -700, 100);
		UMaterialExpressionScalarParameter* WaveSpeedParam = AddScalarParam(Mat, TEXT("WaveSpeed"), 0.65f, -700, 200);

		UMaterialExpressionCustom* WaveCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		WaveCustom->Description = TEXT("RVD_POIPulseWaveSDF");
		WaveCustom->OutputType = CMOT_Float2;
		WaveCustom->Inputs.Empty();
		AddCustomInput(WaveCustom, TEXT("UV"), TexCoord);
		AddCustomInput(WaveCustom, TEXT("Time"), TimeNode);
		AddCustomInput(WaveCustom, TEXT("WaveSpeed"), WaveSpeedParam);
		WaveCustom->Code = TEXT(
			"float2 centered = (UV - 0.5) * 2.0;\n"
			"float r = length(centered);\n"
			"float outerClip = 1.0 - smoothstep(0.94, 1.0, r);\n"
			"float coreDot = 1.0 - smoothstep(0.14, 0.19, r);\n"
			"float innerRing = (1.0 - smoothstep(0.025, 0.055, abs(r - 0.30))) * 0.92;\n"
			"float w1 = frac(Time * max(WaveSpeed, 0.0));\n"
			"float w2 = frac(Time * max(WaveSpeed, 0.0) + 0.5);\n"
			"float r1 = lerp(0.24, 0.95, w1);\n"
			"float r2 = lerp(0.24, 0.95, w2);\n"
			"float ring1 = (1.0 - smoothstep(0.018, 0.052, abs(r - r1))) * (1.0 - w1);\n"
			"float ring2 = (1.0 - smoothstep(0.018, 0.052, abs(r - r2))) * (1.0 - w2);\n"
			"float softGlow = (1.0 - smoothstep(0.0, 0.34, r)) * 0.28;\n"
			"float alpha = saturate((coreDot + innerRing + ring1 * 0.85 + ring2 * 0.85 + softGlow) * outerClip);\n"
			"float lum = 0.85 + coreDot * 0.8 + (ring1 + ring2) * 0.5;\n"
			"return float2(lum, alpha);\n"
		);

		UMaterialExpressionComponentMask* LumMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 60);
		LumMask->R = 1; LumMask->G = 0; LumMask->B = 0; LumMask->A = 0;
		LumMask->Input.Connect(0, WaveCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 1; AlphaMask->B = 0; AlphaMask->A = 0;
		AlphaMask->Input.Connect(0, WaveCustom);

		UMaterialExpressionMultiply* MulStrength = AddExpr<UMaterialExpressionMultiply>(Mat, -140, -140);
		MulStrength->A.Connect(0, ColorParam);
		MulStrength->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 80, -80);
		RawEmissive->A.Connect(0, MulStrength);
		RawEmissive->B.Connect(0, LumMask);

		UMaterialExpression* AdaptedEmissive = WrapWithEyeAdaptationInverse(Mat, RawEmissive, 280, -80);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, AdaptedEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 通用多边形围墙材质构建器（统一 MTP_AfterDOF + TwoSided + TintColor * VertexColor + 标量参数接口）：
	 * 所有 5 套围墙示例材质均共享相同的外部参数契约（EmissiveStrength / Opacity / GradientPower / ScanSpeed / ScaleUV / BackgroundFill），
	 * 切换样式或调节参数时无需修改任何蓝图或 C++ 接线，全部内置 fwidth 抗锯齿低通滤波防止远景闪烁。
	 */
	static bool BuildProceduralPolygonWallMaterial(
		const FString& AssetName,
		const FString& CustomDesc,
		const FString& CorePatternHlsl,
		const float DefaultEmissiveStrength = 1.04f,
		const float DefaultOpacity = 0.84f,
		const float DefaultGradientPower = 1.55f,
		const float DefaultScanSpeed = 0.55f,
		const float DefaultScaleUV = 1.0f,
		const float DefaultBackgroundFill = 0.22f,
		const float DefaultCornerBeamStrength = 1.45f,
		const float DefaultCornerBeamWidthCm = 32.0f)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord0 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, -20);
		TexCoord0->CoordinateIndex = 0;
		UMaterialExpressionTextureCoordinate* TexCoord1 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 70);
		TexCoord1->CoordinateIndex = 1;
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -940, 160);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -340);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -200);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), DefaultEmissiveStrength, -700, -40);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), DefaultOpacity, -700, 50);
		UMaterialExpressionScalarParameter* GradientPowerParam = AddScalarParam(Mat, TEXT("GradientPower"), DefaultGradientPower, -700, 140);
		UMaterialExpressionScalarParameter* ScanSpeedParam = AddScalarParam(Mat, TEXT("ScanSpeed"), DefaultScanSpeed, -700, 230);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), DefaultScaleUV, -700, 320);
		UMaterialExpressionScalarParameter* BackgroundFillParam = AddScalarParam(Mat, TEXT("BackgroundFill"), DefaultBackgroundFill, -700, 410);
		UMaterialExpressionScalarParameter* CornerBeamStrengthParam = AddScalarParam(Mat, TEXT("CornerBeamStrength"), DefaultCornerBeamStrength, -700, 500);
		UMaterialExpressionScalarParameter* CornerBeamWidthParam = AddScalarParam(Mat, TEXT("CornerBeamWidthCm"), DefaultCornerBeamWidthCm, -700, 590);

		// 公共多边形拐角垂直光柱尾段：
		// - UV1.x / UV1.y 存储像素沿墙面距前后真实拐角的物理距离(cm)，圆形平滑墙体自动写为 99999cm 屏蔽；
		// - 在每个真实拐角折点拉出锐利白青核心光丝 + 柔和垂直辉光晕，自底边直通顶边并柔和渐隐。
		const FString CornerBeamTailCode = TEXT(
			"float dCorner = min(max(UV1.x, 0.0), max(UV1.y, 0.0));\n"
			"float beamW = max(CornerBeamWidthCm, 4.0);\n"
			"float beamStr = max(CornerBeamStrength, 0.0);\n"
			"float pxCm = max(fwidth(dCorner), 0.35);\n"
			"float coreHalfW = max(beamW * 0.068, pxCm * 1.12);\n"
			"float cornerCore = 1.0 - smoothstep(coreHalfW * 0.28, coreHalfW * 1.55, dCorner);\n"
			"float cornerHalo = exp(-dCorner / (beamW * 0.88)) * (1.0 - smoothstep(beamW * 2.2, beamW * 3.8, dCorner));\n"
			"float beamVCore = lerp(0.46, 1.0, pow(max(1.0 - h, 0.001), 0.58));\n"
			"float beamVHalo = pow(max(1.0 - h, 0.001), 1.05);\n"
			"float beamCoreAdd = cornerCore * beamVCore * beamStr;\n"
			"float beamHaloAdd = cornerHalo * beamVHalo * beamStr;\n"
			"float finalAlpha = saturate(alpha + beamCoreAdd * 0.82 + beamHaloAdd * 0.42);\n"
			"float finalLum = lum + beamCoreAdd * 0.92 + beamHaloAdd * 0.40;\n"
			"float3 baseCol = BaseColor.rgb * TintColor.rgb;\n"
			"float3 whiteCyan = lerp(baseCol, float3(0.92, 0.99, 1.0), 0.82);\n"
			"float whiteMix = saturate(hotMix + beamCoreAdd * 0.72 + beamHaloAdd * 0.25);\n"
			"float3 outRGB = lerp(baseCol, whiteCyan, whiteMix) * finalLum;\n"
			"return float4(outRGB, finalAlpha);\n"
		);

		UMaterialExpressionCustom* WallCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 140);
		WallCustom->Description = CustomDesc;
		WallCustom->OutputType = CMOT_Float4;
		WallCustom->Inputs.Empty();
		AddCustomInput(WallCustom, TEXT("UV"), TexCoord0);
		AddCustomInput(WallCustom, TEXT("UV1"), TexCoord1);
		AddCustomInput(WallCustom, TEXT("Time"), TimeNode);
		AddCustomInput(WallCustom, TEXT("GradientPower"), GradientPowerParam);
		AddCustomInput(WallCustom, TEXT("ScanSpeed"), ScanSpeedParam);
		AddCustomInput(WallCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(WallCustom, TEXT("BackgroundFill"), BackgroundFillParam);
		AddCustomInput(WallCustom, TEXT("CornerBeamStrength"), CornerBeamStrengthParam);
		AddCustomInput(WallCustom, TEXT("CornerBeamWidthCm"), CornerBeamWidthParam);
		AddCustomInput(WallCustom, TEXT("BaseColor"), VertColor);
		AddCustomInput(WallCustom, TEXT("TintColor"), ColorParam);
		WallCustom->Code = CorePatternHlsl + CornerBeamTailCode;

		UMaterialExpressionComponentMask* RGBMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 40);
		RGBMask->R = 1; RGBMask->G = 1; RGBMask->B = 1; RGBMask->A = 0;
		RGBMask->Input.Connect(0, WallCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 0; AlphaMask->B = 0; AlphaMask->A = 1;
		AlphaMask->Input.Connect(0, WallCustom);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 80, -40);
		RawEmissive->A.Connect(0, RGBMask);
		RawEmissive->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpression* AdaptedEmissive = WrapWithEyeAdaptationInverse(Mat, RawEmissive, 280, -40);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, AdaptedEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 6) 多边形 3D 围墙示例 1 — 智慧城市全息光幕围墙（M_RVD_PolygonWall）：
	 * 高度还原智慧城市大屏围栏：锐利白青接地强光底边 + 柔和通透向上渐隐青蓝玻璃幕 + 精致中线与封顶细线 + UV1 拐角垂直光柱。
	 */
	static bool BuildPolygonWallMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float gradFade = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.2, 6.0));\n"
			"float baseLine = 1.0 - smoothstep(0.0, max(0.068, hDeriv * 2.2), h);\n"
			"float baseGlow = (1.0 - smoothstep(0.0, 0.24, h)) * 0.45;\n"
			"float topLine = smoothstep(1.0 - max(0.032, hDeriv * 2.4), 1.0 - max(0.004, hDeriv * 0.4), h);\n"
			"float midLine = (1.0 - smoothstep(max(0.006, hDeriv * 0.6), max(0.022, hDeriv * 2.0), abs(h - 0.34))) * 0.48;\n"
			"float scanActive = step(0.001, abs(ScanSpeed));\n"
			"float scanPhase = frac(h - Time * ScanSpeed);\n"
			"float scanBand = smoothstep(0.0, 0.08, scanPhase) * (1.0 - smoothstep(0.08, 0.26, scanPhase)) * (1.0 - h * 0.45) * scanActive;\n"
			"float alpha = saturate(gradFade * (0.44 + bg * 0.42) + baseLine * 0.72 + baseGlow * 0.35 + midLine * 0.42 + topLine * 0.68 + scanBand * 0.22);\n"
			"float lum = 0.80 + baseLine * 0.85 + baseGlow * 0.26 + midLine * 0.35 + topLine * 0.62 + scanBand * 0.36;\n"
			"float hotMix = saturate(baseLine * 0.85 + topLine * 0.72 + midLine * 0.35 + scanBand * 0.20);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_HologramScan"), Code, 1.05f, 0.84f, 1.55f, 0.50f, 1.0f, 0.24f, 1.55f, 34.0f);
	}

	/**
	 * 7) 多边形 3D 围墙示例 2 — 蜂窝六边形能量护盾墙（M_RVD_PolygonWall_HexShield）：
	 * 纯解析六边形 SDF 蜂窝晶格 + 推进能量波纹 + 接地亮边 + 封顶细线 + UV1 拐角垂直光柱。
	 */
	static bool BuildPolygonWallHexShieldMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float gradFade = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.2, 6.0));\n"
			"float2 p = float2(UV.x * 4.5, h * 3.0) * sc;\n"
			"float pDeriv = max(fwidth(p.x), fwidth(p.y));\n"
			"float detailWeight = 1.0 - smoothstep(0.16, 0.48, pDeriv);\n"
			"float2 r = float2(1.0, 1.7320508);\n"
			"float2 halfR = r * 0.5;\n"
			"float2 a = fmod(abs(p), r) - halfR;\n"
			"float2 b = fmod(abs(p - halfR), r) - halfR;\n"
			"float2 gv = (dot(a, a) < dot(b, b)) ? a : b;\n"
			"float2 ag = abs(gv);\n"
			"float hexEdgeDist = 0.5 - max(dot(ag, normalize(r)), ag.x);\n"
			"float hexBorder = 1.0 - smoothstep(0.025, 0.095, hexEdgeDist);\n"
			"float hexWire = lerp(0.32, hexBorder, detailWeight);\n"
			"float wave = 0.5 + 0.5 * sin((UV.x * 2.5 - h * 3.2 - Time * ScanSpeed * 2.2) * 3.1415926);\n"
			"float energyPulse = smoothstep(0.55, 0.98, wave) * step(0.001, abs(ScanSpeed));\n"
			"float baseLine = 1.0 - smoothstep(0.0, 0.065, h);\n"
			"float topLine = smoothstep(1.0 - max(0.026, hDeriv * 2.2), 1.0, h) * 0.52;\n"
			"float topFade = 1.0 - smoothstep(0.86, 1.0, h);\n"
			"float pattern = saturate(bg * 0.55 + hexWire * (0.62 + energyPulse * 0.35));\n"
			"float alpha = saturate((pattern * gradFade * topFade) + baseLine * 0.68 + topLine * 0.55);\n"
			"float lum = 0.80 + hexWire * 0.32 + energyPulse * hexWire * 0.36 + baseLine * 0.58 + topLine * 0.45;\n"
			"float hotMix = saturate(baseLine * 0.72 + energyPulse * hexWire * 0.38 + topLine * 0.55);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_HexShield"), Code, 1.04f, 0.84f, 1.35f, 0.55f, 1.0f, 0.20f, 1.45f, 32.0f);
	}

	/**
	 * 8) 多边形 3D 围墙示例 3 — 45° 斜向警示光幕（M_RVD_PolygonWall_HazardStripe）：
	 * 45° 滚动斜向警示条纹 + 上下高光封边条 + UV1 拐角垂直光柱。
	 */
	static bool BuildPolygonWallHazardStripeMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float gradFade = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.2, 6.0));\n"
			"float diagCoord = (UV.x * 3.0 + h * 1.8) * sc;\n"
			"float diagDeriv = fwidth(diagCoord);\n"
			"float detailWeight = 1.0 - smoothstep(0.14, 0.44, diagDeriv);\n"
			"float phase = frac(diagCoord - Time * ScanSpeed * 0.85);\n"
			"float stripeRaw = smoothstep(0.06, 0.14, phase) * (1.0 - smoothstep(0.50, 0.58, phase));\n"
			"float stripe = lerp(0.44, stripeRaw, detailWeight);\n"
			"float baseBorder = 1.0 - smoothstep(0.0, 0.085, h);\n"
			"float topBorder = smoothstep(0.88, 0.96, h) * (1.0 - smoothstep(0.96, 1.0, h)) * 0.85;\n"
			"float bodyFade = lerp(gradFade, 1.0, 0.28) * (1.0 - smoothstep(0.94, 1.0, h));\n"
			"float alpha = saturate((bg * 0.45 + stripe * 0.68) * bodyFade + baseBorder * 0.72 + topBorder * 0.55);\n"
			"float lum = 0.76 + stripe * 0.34 + baseBorder * 0.58 + topBorder * 0.42;\n"
			"float hotMix = saturate(baseBorder * 0.55 + topBorder * 0.45);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_HazardStripe"), Code, 1.02f, 0.84f, 1.15f, 0.55f, 1.0f, 0.22f, 1.35f, 30.0f);
	}

	/**
	 * 9) 多边形 3D 围墙示例 4 — 双层视差科技网格墙（M_RVD_PolygonWall_CrossGrid）：
	 * 第一层细正交科技网格 + 第二层反向慢速移动宽光带与十字节点 + UV1 拐角垂直光柱。
	 */
	static bool BuildPolygonWallCrossGridMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float gradFade = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.2, 6.0));\n"
			"float2 g1 = float2(UV.x * 4.0, h * 3.0) * sc;\n"
			"float d1 = max(fwidth(g1.x), fwidth(g1.y));\n"
			"float w1 = 1.0 - smoothstep(0.14, 0.45, d1);\n"
			"float2 f1 = abs(frac(g1 + float2(Time * ScanSpeed * 0.12, 0.0)) - 0.5);\n"
			"float lineX1 = 1.0 - smoothstep(0.42, 0.48, f1.x);\n"
			"float lineY1 = 1.0 - smoothstep(0.42, 0.48, f1.y);\n"
			"float fineGrid = lerp(0.24, saturate(max(lineX1, lineY1)), w1);\n"
			"float crossDot = (1.0 - smoothstep(0.36, 0.46, f1.x)) * (1.0 - smoothstep(0.36, 0.46, f1.y)) * w1;\n"
			"float2 g2 = float2(UV.x * 1.5, h * 1.2) * sc;\n"
			"float p2u = frac(g2.x - Time * ScanSpeed * 0.26);\n"
			"float p2v = frac(g2.y - Time * ScanSpeed * 0.38);\n"
			"float sweepH = smoothstep(0.0, 0.08, p2v) * (1.0 - smoothstep(0.08, 0.26, p2v));\n"
			"float sweepV = smoothstep(0.0, 0.05, p2u) * (1.0 - smoothstep(0.05, 0.18, p2u)) * 0.65;\n"
			"float baseLine = 1.0 - smoothstep(0.0, 0.065, h);\n"
			"float topLine = smoothstep(1.0 - max(0.026, hDeriv * 2.2), 1.0, h) * 0.50;\n"
			"float topFade = 1.0 - smoothstep(0.86, 1.0, h);\n"
			"float alpha = saturate((bg * 0.42 + fineGrid * 0.50 + crossDot * 0.35 + (sweepH + sweepV) * 0.28) * gradFade * topFade + baseLine * 0.68 + topLine * 0.52);\n"
			"float lum = 0.78 + fineGrid * 0.26 + crossDot * 0.45 + (sweepH + sweepV) * 0.36 + baseLine * 0.56 + topLine * 0.42;\n"
			"float hotMix = saturate(baseLine * 0.70 + crossDot * 0.45 + topLine * 0.55);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_CrossGrid"), Code, 1.04f, 0.82f, 1.45f, 0.55f, 1.0f, 0.20f, 1.45f, 32.0f);
	}

	/**
	 * 10) 多边形 3D 围墙示例 5 — 柔雾波点矩阵边界幕（M_RVD_PolygonWall_FogDotMatrix）：
	 * 洁净近未来柔雾大气渐变底幕 + 规整柔和科技波点矩阵 + UV1 拐角垂直光柱。
	 */
	static bool BuildPolygonWallFogDotMatrixMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float fogGrad = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.35, 6.0));\n"
			"float fogSoft = smoothstep(0.0, 0.05, h) * fogGrad;\n"
			"float2 dp = float2(UV.x * 6.0, h * 4.5) * sc;\n"
			"float dDeriv = max(fwidth(dp.x), fwidth(dp.y));\n"
			"float dotWeight = 1.0 - smoothstep(0.14, 0.44, dDeriv);\n"
			"float2 cell = frac(dp - float2(0.0, Time * ScanSpeed * 0.18)) - 0.5;\n"
			"float dotMask = (1.0 - smoothstep(0.14, 0.26, length(cell))) * dotWeight;\n"
			"float shimmer = 0.85 + 0.15 * sin(UV.x * 3.1415926 * 1.5 - Time * ScanSpeed * 1.6);\n"
			"float baseGlow = 1.0 - smoothstep(0.0, 0.10, h);\n"
			"float alpha = saturate((fogSoft * (0.45 + bg * 0.50) + dotMask * fogGrad * 0.48) * shimmer + baseGlow * 0.46);\n"
			"float lum = 0.82 + dotMask * 0.34 + baseGlow * 0.36;\n"
			"float hotMix = saturate(baseGlow * 0.50 + dotMask * 0.32);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_FogDotMatrix"), Code, 0.96f, 0.78f, 1.80f, 0.45f, 1.0f, 0.35f, 1.35f, 32.0f);
	}

	/**
	 * 11) 多边形 3D 围墙示例 6 — 垂直能量光柱幕帘（M_RVD_PolygonWall_EnergyCurtain）：
	 * 高密度竖向交错上升能量流光柱 + 底部接地强光带 + 顶边细线 + UV1 拐角垂直光柱。
	 */
	static bool BuildPolygonWallEnergyCurtainMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float gradFade = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.25, 6.0));\n"
			"float colCoord = UV.x * 10.0 * sc;\n"
			"float colDeriv = fwidth(colCoord);\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.44, colDeriv);\n"
			"float colId = floor(colCoord);\n"
			"float colFrac = abs(frac(colCoord) - 0.5);\n"
			"float colMask = (1.0 - smoothstep(0.10, 0.32, colFrac)) * detailW;\n"
			"float colRand = frac(sin(colId * 12.9898) * 43758.5453);\n"
			"float streamPhase = frac(h * 1.6 - Time * ScanSpeed * (0.65 + colRand * 0.75) + colRand);\n"
			"float streak = smoothstep(0.0, 0.14, streamPhase) * (1.0 - smoothstep(0.14, 0.55, streamPhase));\n"
			"float curtain = lerp(0.32, colMask * (0.35 + streak * 0.65), detailW);\n"
			"float baseLine = 1.0 - smoothstep(0.0, 0.075, h);\n"
			"float topLine = smoothstep(1.0 - max(0.026, hDeriv * 2.2), 1.0, h) * 0.52;\n"
			"float alpha = saturate((bg * 0.36 + curtain * 0.74) * gradFade + baseLine * 0.70 + topLine * 0.52);\n"
			"float lum = 0.78 + curtain * 0.44 + baseLine * 0.58 + topLine * 0.42;\n"
			"float hotMix = saturate(baseLine * 0.72 + streak * colMask * 0.38 + topLine * 0.55);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_EnergyCurtain"), Code, 1.06f, 0.84f, 1.35f, 0.65f, 1.0f, 0.18f, 1.45f, 32.0f);
	}

	/**
	 * 11.5) 多边形 3D 围墙示例 7 — 智慧城市光针边界（M_RVD_PolygonWall_CityBoundary，1:1 复刻大屏参考图）：
	 * - 双层高度结构：主玻璃光幕占 0.00 ~ 0.56（粗亮过曝白青底灯带 -> 半透渐隐青蓝玻璃幕 + 动态音乐频谱像素方块矩阵 -> 清晰纤细白青上沿框线）；
	 * - 频谱像素块：在底灯带与腰部上沿线之间生成一列列横向扁矩形 LED 像素块，每列拥有独立伪随机节拍，随时间随机增长、回落跳动（ScanSpeed=0 静止，ScaleUV 控制列密度，SpectrumRows 控制层数，带 fwidth 远景抗闪烁滤波）；
	 * - 上沿之上 0.56 ~ 1.00 大面积通透隐形薄雾，唯独在多边形真实拐角（UV1 归零处）由极细高能白光针 + 垂直柔光柱晕刺破上沿框线继续向上延伸至顶端并尖锐消散；
	 * - 完全在单层多边形墙面材质实现，零额外几何体，支持与全部现有参数（WallColor / GradientPower / WallScanSpeed / WallPatternScale / CornerBeamStrength / CornerBeamWidthCm）联动。
	 */
	static bool BuildPolygonWallCityBoundaryMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord0 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, -20);
		TexCoord0->CoordinateIndex = 0;
		UMaterialExpressionTextureCoordinate* TexCoord1 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 70);
		TexCoord1->CoordinateIndex = 1;
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -940, 160);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -340);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -200);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.35f, -700, -40);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.90f, -700, 50);
		UMaterialExpressionScalarParameter* GradientPowerParam = AddScalarParam(Mat, TEXT("GradientPower"), 1.45f, -700, 140);
		UMaterialExpressionScalarParameter* ScanSpeedParam = AddScalarParam(Mat, TEXT("ScanSpeed"), 1.15f, -700, 230);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 320);
		UMaterialExpressionScalarParameter* BackgroundFillParam = AddScalarParam(Mat, TEXT("BackgroundFill"), 0.30f, -700, 410);
		UMaterialExpressionScalarParameter* CornerBeamStrengthParam = AddScalarParam(Mat, TEXT("CornerBeamStrength"), 1.85f, -700, 500);
		UMaterialExpressionScalarParameter* CornerBeamWidthParam = AddScalarParam(Mat, TEXT("CornerBeamWidthCm"), 42.0f, -700, 590);
		UMaterialExpressionScalarParameter* MainWallHeightRatioParam = AddScalarParam(Mat, TEXT("MainWallHeightRatio"), 0.56f, -700, 680);
		UMaterialExpressionScalarParameter* SpectrumStrengthParam = AddScalarParam(Mat, TEXT("SpectrumStrength"), 1.0f, -700, 770);
		UMaterialExpressionScalarParameter* SpectrumRowsParam = AddScalarParam(Mat, TEXT("SpectrumRows"), 8.0f, -700, 860);

		UMaterialExpressionCustom* WallCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 140);
		WallCustom->Description = TEXT("RVD_PolygonWall_SmartCityBoundary");
		WallCustom->OutputType = CMOT_Float4;
		WallCustom->Inputs.Empty();
		AddCustomInput(WallCustom, TEXT("UV"), TexCoord0);
		AddCustomInput(WallCustom, TEXT("UV1"), TexCoord1);
		AddCustomInput(WallCustom, TEXT("Time"), TimeNode);
		AddCustomInput(WallCustom, TEXT("GradientPower"), GradientPowerParam);
		AddCustomInput(WallCustom, TEXT("ScanSpeed"), ScanSpeedParam);
		AddCustomInput(WallCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(WallCustom, TEXT("BackgroundFill"), BackgroundFillParam);
		AddCustomInput(WallCustom, TEXT("CornerBeamStrength"), CornerBeamStrengthParam);
		AddCustomInput(WallCustom, TEXT("CornerBeamWidthCm"), CornerBeamWidthParam);
		AddCustomInput(WallCustom, TEXT("MainWallHeightRatio"), MainWallHeightRatioParam);
		AddCustomInput(WallCustom, TEXT("SpectrumStrength"), SpectrumStrengthParam);
		AddCustomInput(WallCustom, TEXT("SpectrumRows"), SpectrumRowsParam);
		AddCustomInput(WallCustom, TEXT("BaseColor"), VertColor);
		AddCustomInput(WallCustom, TEXT("TintColor"), ColorParam);
		WallCustom->Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float midH = clamp(MainWallHeightRatio, 0.28, 0.85);\n"
			"float hDeriv = max(fwidth(h), 0.003);\n"
			"// 1) 底层高能白青霓虹底灯带 + 饱满青色柔光裙\n"
			"float baseCore = 1.0 - smoothstep(0.0, max(0.052, hDeriv * 2.2), h);\n"
			"float baseHalo = exp(-h / 0.13) * (1.0 - smoothstep(0.24, midH, h));\n"
			"// 2) 下层半透青蓝玻璃幕 (0 .. midH) + 纤细锐利白青上沿框线\n"
			"float hInWall = saturate(h / midH);\n"
			"float belowMid = 1.0 - smoothstep(midH - max(0.008, hDeriv * 1.2), midH + max(0.010, hDeriv * 1.4), h);\n"
			"float glassGrad = pow(max(1.0 - hInWall, 0.001), clamp(GradientPower, 0.3, 4.0) * 0.58) * belowMid;\n"
			"float midRimLine = 1.0 - smoothstep(max(0.0045, hDeriv * 0.65), max(0.018, hDeriv * 2.1), abs(h - midH));\n"
			"// 2.5) 围墙表面细腻音乐频谱像素方块矩阵（高密扁矩形 LED 块，每列独立随机增长/回落跳动）\n"
			"float eqBot = 0.045;\n"
			"float eqTop = max(midH - 0.016, eqBot + 0.10);\n"
			"float eqV = saturate((h - eqBot) / (eqTop - eqBot));\n"
			"float eqRegion = smoothstep(eqBot - 0.010, eqBot + 0.018, h) * belowMid;\n"
			"float uSpec = UV.x * 8.5 * max(ScaleUV, 0.25);\n"
			"float numRows = clamp(SpectrumRows, 4.0, 16.0);\n"
			"float rowCoord = eqV * numRows;\n"
			"float colIdx = floor(uSpec);\n"
			"float rowIdx = floor(rowCoord);\n"
			"float cellU = frac(uSpec);\n"
			"float cellV = frac(rowCoord);\n"
			"float seed1 = frac(sin(colIdx * 127.1 + 311.7) * 43758.5453);\n"
			"float seed2 = frac(sin(colIdx * 269.5 + 183.3) * 43758.5453);\n"
			"float seed3 = frac(sin(colIdx * 419.2 + 74.7) * 43758.5453);\n"
			"float eqSpeed = abs(ScanSpeed);\n"
			"float tMain = Time * (1.55 + seed1 * 2.25) * eqSpeed + seed2 * 41.3;\n"
			"float b0 = floor(tMain);\n"
			"float b1 = b0 + 1.0;\n"
			"float h0 = frac(sin(colIdx * 91.7 + b0 * 37.3 + 11.4) * 43758.5453);\n"
			"float h1 = frac(sin(colIdx * 91.7 + b1 * 37.3 + 11.4) * 43758.5453);\n"
			"float mainLevel = lerp(h0, h1, smoothstep(0.0, 0.72, frac(tMain)));\n"
			"float tFast = Time * (2.8 + seed3 * 3.0) * eqSpeed + seed1 * 19.7;\n"
			"float f0 = floor(tFast);\n"
			"float hf0 = frac(sin(colIdx * 47.3 + f0 * 61.9 + 5.1) * 43758.5453);\n"
			"float hf1 = frac(sin(colIdx * 47.3 + (f0 + 1.0) * 61.9 + 5.1) * 43758.5453);\n"
			"float fastLevel = lerp(hf0, hf1, smoothstep(0.0, 0.76, frac(tFast)));\n"
			"float waveEnv = 0.5 + 0.5 * sin(colIdx * 0.42 - Time * eqSpeed * 1.1 + seed2 * 6.28318);\n"
			"float rawLevel = mainLevel * 0.64 + fastLevel * 0.24 + waveEnv * 0.12;\n"
			"float colLevel = clamp(0.10 + pow(max(rawLevel, 0.001), 1.30) * 0.88, 0.10, 0.96);\n"
			"float duSpec = fwidth(uSpec);\n"
			"float dvSpec = fwidth(rowCoord);\n"
			"float specDetail = 1.0 - smoothstep(0.16, 0.48, max(duSpec, dvSpec));\n"
			"float aaU = clamp(duSpec * 0.80, 0.015, 0.075);\n"
			"float aaV = clamp(dvSpec * 0.80, 0.018, 0.085);\n"
			"float boxU = smoothstep(0.08 - aaU, 0.08 + aaU, cellU) * (1.0 - smoothstep(0.92 - aaU, 0.92 + aaU, cellU));\n"
			"float boxV = smoothstep(0.10 - aaV, 0.10 + aaV, cellV) * (1.0 - smoothstep(0.90 - aaV, 0.90 + aaV, cellV));\n"
			"float cellBox = boxU * boxV;\n"
			"float rowNorm = (rowIdx + 0.5) / numRows;\n"
			"float cellLit = 1.0 - smoothstep(colLevel - 0.05, colLevel + 0.05, rowNorm);\n"
			"float peakCell = (1.0 - smoothstep(0.0, 1.0 / numRows, abs(rowNorm - colLevel))) * step(0.16, colLevel);\n"
			"float rowDepthFade = pow(max(1.0 - rowNorm * 0.72, 0.05), 0.85);\n"
			"float specStr = saturate(SpectrumStrength);\n"
			"float specActive = cellBox * cellLit * rowDepthFade * eqRegion * specDetail * specStr;\n"
			"float specPeak = cellBox * peakCell * rowDepthFade * eqRegion * specDetail * specStr;\n"
			"float specDimSlot = cellBox * (1.0 - cellLit) * (1.0 - rowNorm * 0.75) * 0.07 * eqRegion * specDetail * specStr;\n"
			"float specFarAvg = (1.0 - smoothstep(0.22, 0.72, eqV)) * 0.22 * eqRegion * (1.0 - specDetail) * specStr;\n"
			"float specGapCarve = (1.0 - cellBox) * eqRegion * specDetail * specStr;\n"
			"// 3) 上沿之上大面积隐形薄雾 (midH .. 1.0)，让主体清晰在 midH 细白线收口\n"
			"float aboveMist = (1.0 - smoothstep(midH, min(1.0, midH + 0.24), h)) * (1.0 - belowMid) * (0.10 + bg * 0.14);\n"
			"// 4) 刺破上沿直插天际的拐角光针 + 柔光柱晕 (仅在多边形真实拐角 UV1 归零处)\n"
			"float dCorner = min(max(UV1.x, 0.0), max(UV1.y, 0.0));\n"
			"float beamW = max(CornerBeamWidthCm, 6.0);\n"
			"float beamStr = max(CornerBeamStrength, 0.0);\n"
			"float pxCm = max(fwidth(dCorner), 0.30);\n"
			"float needleHalfW = max(beamW * 0.048, pxCm * 1.15);\n"
			"float cornerNeedle = 1.0 - smoothstep(needleHalfW * 0.25, needleHalfW * 1.55, dCorner);\n"
			"float needleVFade = (1.0 - smoothstep(0.68, 0.995, h)) * lerp(1.0, 0.62, smoothstep(0.0, 0.85, h));\n"
			"float crossSpark = (1.0 - smoothstep(0.0, 0.045, abs(h - midH))) * cornerNeedle * 0.55;\n"
			"float cornerPlume = exp(-dCorner / (beamW * 0.88)) * (1.0 - smoothstep(beamW * 2.2, beamW * 3.8, dCorner));\n"
			"float plumeVFade = pow(max(1.0 - h, 0.001), 0.85) * (1.0 - smoothstep(0.84, 1.0, h));\n"
			"float needleAdd = (cornerNeedle * needleVFade + crossSpark) * beamStr;\n"
			"float plumeAdd = cornerPlume * plumeVFade * beamStr;\n"
			"// 5) 合成高对比白青霓虹 + 通透青蓝频谱方块输出\n"
			"float carvedGlass = glassGrad * lerp(1.0, 0.84, specGapCarve);\n"
			"float wallAlpha = carvedGlass * (0.30 + bg * 0.32) + specActive * 0.42 + specPeak * 0.20 + specDimSlot + specFarAvg + baseHalo * 0.48 + baseCore * 0.90 + midRimLine * 0.80 + aboveMist;\n"
			"float finalAlpha = saturate(wallAlpha + needleAdd * 0.88 + plumeAdd * 0.44);\n"
			"float wallLum = 0.70 + specActive * 0.55 + specPeak * 0.48 + specDimSlot * 0.22 + specFarAvg * 0.30 + baseHalo * 0.46 + baseCore * 1.68 + midRimLine * 0.96;\n"
			"float finalLum = wallLum + needleAdd * 1.25 + plumeAdd * 0.46;\n"
			"float3 baseCol = BaseColor.rgb * TintColor.rgb;\n"
			"float3 hotWhiteCyan = lerp(baseCol, float3(0.95, 0.995, 1.0), 0.88);\n"
			"float whiteMix = saturate(baseCore * 0.92 + midRimLine * 0.82 + needleAdd * 0.82 + plumeAdd * 0.22 + baseHalo * 0.16 + specActive * 0.09 + specPeak * 0.28);\n"
			"float3 outRGB = lerp(baseCol, hotWhiteCyan, whiteMix) * finalLum;\n"
			"return float4(outRGB, finalAlpha);\n"
		);

		UMaterialExpressionComponentMask* RGBMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 40);
		RGBMask->R = 1; RGBMask->G = 1; RGBMask->B = 1; RGBMask->A = 0;
		RGBMask->Input.Connect(0, WallCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 0; AlphaMask->B = 0; AlphaMask->A = 1;
		AlphaMask->Input.Connect(0, WallCustom);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 80, -40);
		RawEmissive->A.Connect(0, RGBMask);
		RawEmissive->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpression* AdaptedEmissive = WrapWithEyeAdaptationInverse(Mat, RawEmissive, 280, -40);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, AdaptedEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 12) 条带示例 2 — 激光双轨核心流光材质（M_RVD_RibbonFlow_LaserPulse）：
	 * 中央高亮能量核心激光束 + 双侧精密护轨线 + 沿线滑行能量脉冲节点 + fwidth 防远景闪烁。
	 */
	static bool BuildRibbonLaserPulseMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -940, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.02f, -700, -20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.88f, -700, 70);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 0.85f, -700, 160);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 250);

		UMaterialExpressionCustom* CustomNode = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		CustomNode->Description = TEXT("RVD_RibbonLaserDualRail");
		CustomNode->OutputType = CMOT_Float4;
		CustomNode->Inputs.Empty();
		AddCustomInput(CustomNode, TEXT("UV"), TexCoord);
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(CustomNode, TEXT("BaseColor"), VertColor);
		AddCustomInput(CustomNode, TEXT("TintColor"), ColorParam);
		CustomNode->Code = TEXT(
			"float v = saturate(UV.y);\n"
			"float centerDist = abs(v - 0.5) * 2.0;\n"
			"float edgeSoft = 1.0 - smoothstep(0.84, 1.0, centerDist);\n"
			"float coreLaser = 1.0 - smoothstep(0.08, 0.24, centerDist);\n"
			"float sideRails = (1.0 - smoothstep(0.04, 0.11, abs(centerDist - 0.78))) * 0.82;\n"
			"float uScaled = UV.x * max(ScaleUV, 0.1);\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.45, uDeriv);\n"
			"float pulsePhase = frac(uScaled - Time * AnimSpeed);\n"
			"float pulseNode = smoothstep(0.0, 0.14, pulsePhase) * (1.0 - smoothstep(0.14, 0.42, pulsePhase)) * detailW;\n"
			"float3 baseCol = BaseColor.rgb * TintColor.rgb;\n"
			"float3 hotCore = lerp(baseCol, float3(0.88, 0.98, 1.0), 0.72);\n"
			"float hiMask = saturate(coreLaser * (0.65 + pulseNode * 0.35) + sideRails * 0.55);\n"
			"float3 outRGB = lerp(baseCol * 0.82, hotCore, hiMask);\n"
			"float alpha = saturate((0.24 + coreLaser * 0.72 + sideRails * 0.62 + pulseNode * coreLaser * 0.25) * edgeSoft);\n"
			"return float4(outRGB, alpha);\n"
		);

		UMaterialExpressionComponentMask* RGBMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 40);
		RGBMask->R = 1; RGBMask->G = 1; RGBMask->B = 1; RGBMask->A = 0;
		RGBMask->Input.Connect(0, CustomNode);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 0; AlphaMask->B = 0; AlphaMask->A = 1;
		AlphaMask->Input.Connect(0, CustomNode);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 100, -40);
		RawEmissive->A.Connect(0, RGBMask);
		RawEmissive->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, RawEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 13) 条带示例 3 — 高警示双尖头警戒带（M_RVD_RibbonFlow_WarningChevron）：
	 * 高对比双层警示 V 字箭头 + 双侧醒目实边警戒框 + 能量守恒平滑流动。
	 */
	static bool BuildRibbonWarningChevronMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -940, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 0.96f, -700, -20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.88f, -700, 70);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 0.65f, -700, 160);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 250);

		UMaterialExpressionCustom* CustomNode = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		CustomNode->Description = TEXT("RVD_RibbonWarningDoubleChevron");
		CustomNode->OutputType = CMOT_Float4;
		CustomNode->Inputs.Empty();
		AddCustomInput(CustomNode, TEXT("UV"), TexCoord);
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(CustomNode, TEXT("BaseColor"), VertColor);
		AddCustomInput(CustomNode, TEXT("TintColor"), ColorParam);
		CustomNode->Code = TEXT(
			"float v = saturate(UV.y);\n"
			"float centerDist = abs(v - 0.5) * 2.0;\n"
			"float edgeClip = 1.0 - smoothstep(0.90, 1.0, centerDist);\n"
			"float borderRim = (1.0 - smoothstep(0.03, 0.09, abs(centerDist - 0.86))) * 0.9;\n"
			"float uScaled = UV.x * 1.45 * max(ScaleUV, 0.1);\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.44, uDeriv);\n"
			"float chevPhase = frac(uScaled + centerDist * 0.36 - Time * AnimSpeed);\n"
			"float bar1 = smoothstep(0.06, 0.13, chevPhase) * (1.0 - smoothstep(0.28, 0.35, chevPhase));\n"
			"float bar2 = smoothstep(0.46, 0.53, chevPhase) * (1.0 - smoothstep(0.68, 0.75, chevPhase));\n"
			"float chev = lerp(0.45, saturate(bar1 + bar2), detailW);\n"
			"float3 baseCol = BaseColor.rgb * TintColor.rgb;\n"
			"float3 darkCol = baseCol * 0.35;\n"
			"float3 hiCol = lerp(baseCol, float3(1.0, 0.94, 0.76), 0.42);\n"
			"float3 outRGB = lerp(darkCol, hiCol, saturate(chev + borderRim * 0.85));\n"
			"float alpha = saturate((0.46 + chev * 0.46 + borderRim * 0.50) * edgeClip);\n"
			"return float4(outRGB, alpha);\n"
		);

		UMaterialExpressionComponentMask* RGBMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 40);
		RGBMask->R = 1; RGBMask->G = 1; RGBMask->B = 1; RGBMask->A = 0;
		RGBMask->Input.Connect(0, CustomNode);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 0; AlphaMask->B = 0; AlphaMask->A = 1;
		AlphaMask->Input.Connect(0, CustomNode);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 100, -40);
		RawEmissive->A.Connect(0, RGBMask);
		RawEmissive->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, RawEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 14) 3D 管道示例 2 — 双螺旋 DNA 能量流光管道（M_RVD_PipeEnergy_Helix）：
	 * 结合管壁 Fresnel 立体高光与双股沿轴向旋转缠绕的高能流光螺旋带。
	 */
	static bool BuildPipeHelixMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = false;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -940, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);
		UMaterialExpressionFresnel* FresnelNode = AddExpr<UMaterialExpressionFresnel>(Mat, -700, 320);
		FresnelNode->Exponent = 2.6f;
		FresnelNode->BaseReflectFraction = 0.08f;

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.05f, -700, -20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.88f, -700, 70);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 0.80f, -700, 160);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 250);

		UMaterialExpressionCustom* CustomNode = AddExpr<UMaterialExpressionCustom>(Mat, -340, 120);
		CustomNode->Description = TEXT("RVD_PipeDoubleHelixFlow");
		CustomNode->OutputType = CMOT_Float2;
		CustomNode->Inputs.Empty();
		AddCustomInput(CustomNode, TEXT("UV"), TexCoord);
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(CustomNode, TEXT("Fresnel"), FresnelNode);
		CustomNode->Code = TEXT(
			"float u = UV.x * 1.2 * max(ScaleUV, 0.1);\n"
			"float v = UV.y;\n"
			"float d = fwidth(u);\n"
			"float w = 1.0 - smoothstep(0.16, 0.48, d);\n"
			"float h1 = abs(frac(u + v - Time * AnimSpeed) - 0.5);\n"
			"float h2 = abs(frac(u - v - Time * AnimSpeed * 0.85 + 0.5) - 0.5);\n"
			"float strand1 = 1.0 - smoothstep(0.08, 0.18, h1);\n"
			"float strand2 = (1.0 - smoothstep(0.08, 0.18, h2)) * 0.80;\n"
			"float helix = lerp(0.35, saturate(strand1 + strand2), w);\n"
			"float rim = saturate(Fresnel);\n"
			"float lum = 0.72 + helix * 0.55 + rim * 0.42;\n"
			"float alpha = saturate(0.30 + helix * 0.52 + rim * 0.48);\n"
			"return float2(lum, alpha);\n"
		);

		UMaterialExpressionComponentMask* LumMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -100, 60);
		LumMask->R = 1; LumMask->G = 0; LumMask->B = 0; LumMask->A = 0;
		LumMask->Input.Connect(0, CustomNode);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -100, 180);
		AlphaMask->R = 0; AlphaMask->G = 1; AlphaMask->B = 0; AlphaMask->A = 0;
		AlphaMask->Input.Connect(0, CustomNode);

		UMaterialExpressionMultiply* MulVertCol = AddExpr<UMaterialExpressionMultiply>(Mat, -360, -240);
		MulVertCol->A.Connect(0, ColorParam);
		MulVertCol->B.Connect(0, VertColor);

		UMaterialExpressionMultiply* MulStrength = AddExpr<UMaterialExpressionMultiply>(Mat, -140, -180);
		MulStrength->A.Connect(0, MulVertCol);
		MulStrength->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 80, -80);
		RawEmissive->A.Connect(0, MulStrength);
		RawEmissive->B.Connect(0, LumMask);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, RawEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 15) 区域填充示例 2 — 极坐标同心距圈 + 旋转雷达扫描面（M_RVD_PolygonZone_RadarSweep）：
	 * 配合圆形/椭圆区域的归一化中心 UV (0.5, 0.5)，呈现旋转雷达扫描扇面 + 同心距离刻度圈 + 十字方位准星。
	 */
	static bool BuildZoneRadarSweepMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -940, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.05f, -700, -20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.72f, -700, 70);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 0.45f, -700, 160);
		UMaterialExpressionScalarParameter* GridDensityParam = AddScalarParam(Mat, TEXT("GridDensity"), 4.0f, -700, 250);

		UMaterialExpressionCustom* CustomNode = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		CustomNode->Description = TEXT("RVD_ZoneRadarSweepPolar");
		CustomNode->OutputType = CMOT_Float2;
		CustomNode->Inputs.Empty();
		AddCustomInput(CustomNode, TEXT("UV"), TexCoord);
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("GridDensity"), GridDensityParam);
		CustomNode->Code = TEXT(
			"float2 p = (UV - 0.5) * 2.0;\n"
			"float r = length(p);\n"
			"float diskMask = 1.0 - smoothstep(0.985, 1.02, r);\n"
			"float ringCount = clamp(GridDensity, 1.0, 12.0);\n"
			"float rScaled = r * ringCount;\n"
			"float rDeriv = fwidth(rScaled);\n"
			"float ringDetail = 1.0 - smoothstep(0.14, 0.44, rDeriv);\n"
			"float rings = (1.0 - smoothstep(0.03, 0.09, abs(frac(rScaled) - 0.5))) * ringDetail;\n"
			"float outerRim = 1.0 - smoothstep(0.015, 0.055, abs(r - 0.96));\n"
			"float crossAxis = (1.0 - smoothstep(0.008, 0.025, min(abs(p.x), abs(p.y)))) * 0.45 * ringDetail;\n"
			"float angle = atan2(p.y, p.x);\n"
			"float sweepAngle = frac((angle / 6.2831853) - Time * AnimSpeed);\n"
			"float sweepTail = pow(saturate(1.0 - sweepAngle), 3.6) * step(0.001, abs(AnimSpeed));\n"
			"float sweepLead = (1.0 - smoothstep(0.0, 0.025, sweepAngle)) * step(0.001, abs(AnimSpeed));\n"
			"float alpha = saturate((0.18 + rings * 0.36 + crossAxis * 0.30 + sweepTail * 0.55 + sweepLead * 0.65 + outerRim * 0.72) * diskMask);\n"
			"float lum = 0.75 + rings * 0.35 + sweepTail * 0.40 + sweepLead * 0.65 + outerRim * 0.50;\n"
			"return float2(lum, alpha);\n"
		);

		UMaterialExpressionComponentMask* LumMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -100, 60);
		LumMask->R = 1; LumMask->G = 0; LumMask->B = 0; LumMask->A = 0;
		LumMask->Input.Connect(0, CustomNode);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -100, 180);
		AlphaMask->R = 0; AlphaMask->G = 1; AlphaMask->B = 0; AlphaMask->A = 0;
		AlphaMask->Input.Connect(0, CustomNode);

		UMaterialExpressionMultiply* MulVertCol = AddExpr<UMaterialExpressionMultiply>(Mat, -360, -240);
		MulVertCol->A.Connect(0, ColorParam);
		MulVertCol->B.Connect(0, VertColor);

		UMaterialExpressionMultiply* MulStrength = AddExpr<UMaterialExpressionMultiply>(Mat, -140, -180);
		MulStrength->A.Connect(0, MulVertCol);
		MulStrength->B.Connect(0, EmissiveStrengthParam);

		UMaterialExpressionMultiply* RawEmissive = AddExpr<UMaterialExpressionMultiply>(Mat, 80, -80);
		RawEmissive->A.Connect(0, MulStrength);
		RawEmissive->B.Connect(0, LumMask);

		UMaterialExpressionMultiply* FinalOpacity = AddExpr<UMaterialExpressionMultiply>(Mat, 120, 160);
		FinalOpacity->A.Connect(0, AlphaMask);
		FinalOpacity->B.Connect(0, OpacityParam);

		UMaterialEditorOnlyData* EditorData = Mat->GetEditorOnlyData();
		EditorData->EmissiveColor.Connect(0, RawEmissive);
		EditorData->Opacity.Connect(0, FinalOpacity);

		return FinalizeAndSaveMaterial(Mat, Pkg);
	}

	/**
	 * 自动生成并保存关键字索引材质预设 DataTable：/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets
	 * 涵盖全部 16 套内置材质与精选参数组合（共 20 行），支持中英文关键字检索一键换肤。
	 */
	static bool BuildMaterialPresetsDataTable()
	{
		const FString PackagePath = TEXT("/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets");
		UPackage* Pkg = CreatePackage(*PackagePath);
		if (!Pkg)
		{
			return false;
		}
		Pkg->FullyLoad();

		UDataTable* Table = FindObject<UDataTable>(Pkg, TEXT("DT_RVD_MaterialPresets"));
		if (!Table)
		{
			Table = NewObject<UDataTable>(Pkg, FName(TEXT("DT_RVD_MaterialPresets")), RF_Public | RF_Standalone);
		}
		Table->RowStruct = FRVDMaterialPresetRow::StaticStruct();
		Table->EmptyTable();

		auto AddPreset = [Table](
			const TCHAR* Key,
			const TCHAR* NameCN,
			const ERVDMaterialCategory Category,
			const TCHAR* Keywords,
			const TCHAR* Desc,
			const TCHAR* MatObjectPath,
			const FLinearColor& Color,
			const float Emissive,
			const float Opacity,
			const float AnimSpeed,
			const float PatternScale = 1.0f,
			const ERVDRibbonPatternMode RibbonPattern = ERVDRibbonPatternMode::FlowChevron)
		{
			FRVDMaterialPresetRow Row;
			Row.PresetKey = FName(Key);
			Row.DisplayName = FText::FromString(NameCN);
			Row.Category = Category;
			Row.Keywords = Keywords;
			Row.Description = Desc;
			Row.Material = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(MatObjectPath));
			Row.RecommendedColor = Color;
			Row.RecommendedEmissiveStrength = Emissive;
			Row.RecommendedOpacity = Opacity;
			Row.RecommendedAnimSpeed = AnimSpeed;
			Row.RecommendedPatternScale = PatternScale;
			Row.RecommendedRibbonPattern = RibbonPattern;
			Table->AddRow(FName(Key), Row);
		};

		// ---- 条带类 (6) ----
		AddPreset(TEXT("Ribbon_FlowChevron"), TEXT("科技蓝流光箭头带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,流光,箭头,导航,路径,OD,ribbon,flow,chevron,blue"),
			TEXT("能量守恒正向 >>> 流光箭头带，自带远景防频闪滤波，适合常规导航轨迹与 OD 流向"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow"),
			FLinearColor(0.12f, 0.62f, 0.98f, 1.0f), 0.92f, 0.80f, 0.65f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_DashedGuide"), TEXT("虚线导引路径带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,虚线,引导,规划,dashed,guide,route"),
			TEXT("清晰矩形虚线段，适合规划预览线、辅助引导线与临时轨迹"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow"),
			FLinearColor(0.12f, 0.82f, 0.60f, 1.0f), 0.92f, 0.82f, 0.50f, 1.0f, ERVDRibbonPatternMode::Dashed);

		AddPreset(TEXT("Ribbon_DottedPath"), TEXT("圆点轨迹点线带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,圆点,点线,虚点,dotted,dots,walk"),
			TEXT("圆点/胶囊式虚点轨迹带，适合步行/轻量化节点轨迹展示"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow"),
			FLinearColor(0.96f, 0.68f, 0.16f, 1.0f), 0.92f, 0.84f, 0.55f, 1.0f, ERVDRibbonPatternMode::Dotted);

		AddPreset(TEXT("Ribbon_ThroughWallXRay"), TEXT("透视穿墙流光路径"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,穿墙,透视,高亮,throughwall,xray,overlay"),
			TEXT("关闭深度测试的透视穿墙流光带，可穿透建筑/车辆持续可见"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_ThroughWall.M_RVD_RibbonFlow_ThroughWall"),
			FLinearColor(0.18f, 0.78f, 1.0f, 1.0f), 0.95f, 0.74f, 0.70f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_LaserPulse"), TEXT("激光双轨核心流光带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,激光,双轨,脉冲,科幻,光束,laser,pulse,rail,cyber"),
			TEXT("中央高能激光核心 + 双侧护轨线 + 脉冲粒子滑行，适合主干高速通道与重点路线"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_LaserPulse.M_RVD_RibbonFlow_LaserPulse"),
			FLinearColor(0.14f, 0.84f, 1.0f, 1.0f), 1.02f, 0.88f, 0.85f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_WarningChevron"), TEXT("高警示双尖头警戒带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,警示,警告,危险,管制,红橙,warning,alert,hazard,chevron"),
			TEXT("高对比度双层警戒 V 字箭头 + 双侧醒目实边，适合禁行预警、拥堵与应急路线"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_WarningChevron.M_RVD_RibbonFlow_WarningChevron"),
			FLinearColor(0.98f, 0.44f, 0.14f, 1.0f), 0.96f, 0.88f, 0.65f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		// ---- 3D 管道类 (2) ----
		AddPreset(TEXT("Pipe_EnergyPulse"), TEXT("立体能量脉冲3D管道"), ERVDMaterialCategory::Pipe,
			TEXT("管道,3D,能量,脉冲,管线,pipe,tube,energy,pulse"),
			TEXT("Fresnel 立体边缘光 + 沿管轴向流动脉冲环，适合空中飞线与立体管网"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy.M_RVD_PipeEnergy"),
			FLinearColor(0.08f, 0.78f, 0.62f, 1.0f), 1.05f, 0.88f, 0.85f, 1.0f);

		AddPreset(TEXT("Pipe_DoubleHelix"), TEXT("双螺旋DNA能量管道"), ERVDMaterialCategory::Pipe,
			TEXT("管道,螺旋,DNA,双螺旋,能量管,pipe,helix,spiral,cyber"),
			TEXT("双股反相缠绕旋转流光螺旋带，立体科技感更强"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy_Helix.M_RVD_PipeEnergy_Helix"),
			FLinearColor(0.24f, 0.72f, 1.0f, 1.0f), 1.05f, 0.88f, 0.80f, 1.0f);

		// ---- 区域填充类 (3) ----
		AddPreset(TEXT("Zone_TechGrid"), TEXT("洁净科技细网格区域"), ERVDMaterialCategory::ZoneFill,
			TEXT("区域,多边形,网格,底面,平面,zone,grid,tech,clean"),
			TEXT("半透抗锯齿科技细网格填充面，洁净通透不遮挡底层道路与标线"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone.M_RVD_PolygonZone"),
			FLinearColor(0.16f, 0.56f, 0.96f, 0.52f), 1.05f, 0.55f, 0.0f, 1.0f);

		AddPreset(TEXT("Zone_RadarSweep"), TEXT("极坐标旋转雷达扫描区"), ERVDMaterialCategory::ZoneFill,
			TEXT("区域,圆形,椭圆,雷达,扫描,警戒,侦测,radar,sweep,circle,scan"),
			TEXT("同心距离刻度圈 + 十字方位准星 + 旋转雷达扫描扇面，圆形/椭圆区域绝配"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone_RadarSweep.M_RVD_PolygonZone_RadarSweep"),
			FLinearColor(0.10f, 0.84f, 0.68f, 0.62f), 1.05f, 0.72f, 0.45f, 1.3f);

		AddPreset(TEXT("Zone_AlertRadar"), TEXT("红色警戒雷达覆盖区"), ERVDMaterialCategory::ZoneFill,
			TEXT("区域,圆形,雷达,红圈,危险,禁飞,alert,danger,red,radar"),
			TEXT("红橙色警戒雷达扫描区，适合事故波及范围、禁入圈与高危提示"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone_RadarSweep.M_RVD_PolygonZone_RadarSweep"),
			FLinearColor(0.96f, 0.28f, 0.22f, 0.64f), 1.05f, 0.74f, 0.60f, 1.3f);

		// ---- 3D 围墙 / 光幕类 (7，均内置多边形墙角垂直光柱着色) ----
		AddPreset(TEXT("Wall_HologramScan"), TEXT("全息光柱围栏幕墙"), ERVDMaterialCategory::Wall,
			TEXT("围墙,光幕,全息,光柱,扫描,渐变,边界,wall,hologram,beam,corner,scan,border"),
			TEXT("锐利白青接地亮边 + 封顶细线 + 拐角折点垂直高光柱与柔和辉光晕"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall.M_RVD_PolygonWall"),
			FLinearColor(0.16f, 0.76f, 1.0f, 0.84f), 1.05f, 0.84f, 0.50f, 1.0f);

		AddPreset(TEXT("Wall_HexShield"), TEXT("蜂窝六边形能量护盾墙"), ERVDMaterialCategory::Wall,
			TEXT("围墙,蜂窝,六边形,护盾,能量盾,电子围栏,wall,hex,shield,fence"),
			TEXT("纯解析六边形蜂窝晶格 + 行进能量脉冲波，参考 MapBorderCollection 科幻护盾边界"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HexShield.M_RVD_PolygonWall_HexShield"),
			FLinearColor(0.14f, 0.78f, 1.0f, 0.84f), 1.04f, 0.84f, 0.55f, 1.0f);

		AddPreset(TEXT("Wall_HazardStripe"), TEXT("45度斜向警示光幕墙"), ERVDMaterialCategory::Wall,
			TEXT("围墙,斜纹,警示,施工,警戒,封控,wall,hazard,stripe,warning,caution"),
			TEXT("45° 滚动斜向警戒条纹 + 上下高光封边条，适合施工封控区与交通管制边界"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HazardStripe.M_RVD_PolygonWall_HazardStripe"),
			FLinearColor(0.96f, 0.56f, 0.12f, 0.85f), 1.02f, 0.84f, 0.55f, 1.0f);

		AddPreset(TEXT("Wall_RedAlertHazard"), TEXT("红色禁入斜纹警戒墙"), ERVDMaterialCategory::Wall,
			TEXT("围墙,红线,禁入,危险,斜纹,报警,wall,red,danger,ban,hazard"),
			TEXT("红色高警示斜向滚动警戒光幕，强视觉隔离禁入区"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HazardStripe.M_RVD_PolygonWall_HazardStripe"),
			FLinearColor(0.96f, 0.22f, 0.20f, 0.86f), 1.04f, 0.85f, 0.72f, 1.2f);

		AddPreset(TEXT("Wall_CrossGrid"), TEXT("双层视差科技网格墙"), ERVDMaterialCategory::Wall,
			TEXT("围墙,网格,双层,视差,十字,科技,wall,grid,cross,matrix,cyber"),
			TEXT("参考 MapBorder M_Border_Anim_B/C：细正交微网格 + 反向交错宽光束与十字节点"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CrossGrid.M_RVD_PolygonWall_CrossGrid"),
			FLinearColor(0.12f, 0.88f, 0.68f, 0.82f), 1.04f, 0.82f, 0.55f, 1.0f);

		AddPreset(TEXT("Wall_FogDotMatrix"), TEXT("柔雾波点边界幕墙"), ERVDMaterialCategory::Wall,
			TEXT("围墙,柔雾,雾感,波点,点阵,洁净,都市,wall,fog,dots,clean,soft"),
			TEXT("参考 MapBorder M_Border_Fog + Dots：柔和大气渐变光雾幕 + 规整科技点阵微光"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_FogDotMatrix.M_RVD_PolygonWall_FogDotMatrix"),
			FLinearColor(0.45f, 0.78f, 1.0f, 0.80f), 0.96f, 0.78f, 0.45f, 1.0f);

		AddPreset(TEXT("Wall_EnergyCurtain"), TEXT("垂直能量光柱幕帘墙"), ERVDMaterialCategory::Wall,
			TEXT("围墙,光柱,幕帘,光雨,垂直,流光,wall,curtain,beam,rain,vertical"),
			TEXT("高密度纵向错频上升流光幕帘 + 接地强光带，强层次边界光幕"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_EnergyCurtain.M_RVD_PolygonWall_EnergyCurtain"),
			FLinearColor(0.16f, 0.84f, 0.96f, 0.84f), 1.06f, 0.84f, 0.65f, 1.0f);

		AddPreset(TEXT("Wall_SmartCityBoundary"), TEXT("智慧城市光针频谱边界墙(复刻)"), ERVDMaterialCategory::Wall,
			TEXT("围墙,智慧城市,城市,边界,光针,光柱,频谱,像素,方块,跳动,大屏,霓虹,蓝光,city,boundary,spire,spectrum,eq,pixel,neon,beam"),
			TEXT("1:1 复刻智慧城市边界：粗亮白青霓虹底带 + 随机跳动音乐频谱像素方块幕 + 清晰腰部上沿细线 + 刺破上沿的拐角垂直光针与柔光柱"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CityBoundary.M_RVD_PolygonWall_CityBoundary"),
			FLinearColor(0.10f, 0.78f, 1.0f, 0.92f), 1.35f, 0.90f, 1.15f, 1.0f);

		// ---- POI 类 (1) ----
		AddPreset(TEXT("POI_RadarPulse"), TEXT("POI地面脉冲雷达圆环"), ERVDMaterialCategory::POI,
			TEXT("POI,点位,锚点,脉冲,波纹,雷达,poi,pulse,ring,wave,marker"),
			TEXT("SDF 极坐标中心实点 + 固定内圈 + 双波周期扩散雷达圆环"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_POIPulseRing.M_RVD_POIPulseRing"),
			FLinearColor(0.96f, 0.58f, 0.14f, 1.0f), 1.45f, 0.92f, 0.65f, 1.0f);

		Table->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Table);

		const FString PackageFileName = FPackageName::LongPackageNameToFilename(PackagePath, FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(PackageFileName), true);

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		const bool bSaved = UPackage::SavePackage(Pkg, Table, *PackageFileName, SaveArgs);
		UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] %s -> %s (%s, %d rows)"),
			*PackagePath, *PackageFileName, bSaved ? TEXT("SAVED") : TEXT("FAILED"), Table->GetRowNames().Num());
		return bSaved;
	}
}

URVDMaterialAssetsBuilderCommandlet::URVDMaterialAssetsBuilderCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
}

bool URVDMaterialAssetsBuilderCommandlet::RebuildAllBuiltInMaterials(int32* OutSavedCount)
{
	using namespace RVDMatBuilderInternal;

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 开始构建 RuntimeVectorDrawing 插件内置 16 套材质资产与关键字预设 DataTable..."));

	int32 SavedCount = 0;
	auto RunStep = [&SavedCount](const bool bOk) -> bool
	{
		if (bOk)
		{
			++SavedCount;
		}
		return bOk;
	};

	bool bAllOk = true;
	bAllOk &= RunStep(BuildRibbonFlowMaterial(TEXT("M_RVD_RibbonFlow"), false));
	bAllOk &= RunStep(BuildRibbonFlowMaterial(TEXT("M_RVD_RibbonFlow_ThroughWall"), true));
	bAllOk &= RunStep(BuildRibbonLaserPulseMaterial(TEXT("M_RVD_RibbonFlow_LaserPulse")));
	bAllOk &= RunStep(BuildRibbonWarningChevronMaterial(TEXT("M_RVD_RibbonFlow_WarningChevron")));
	bAllOk &= RunStep(BuildPipeEnergyMaterial(TEXT("M_RVD_PipeEnergy")));
	bAllOk &= RunStep(BuildPipeHelixMaterial(TEXT("M_RVD_PipeEnergy_Helix")));
	bAllOk &= RunStep(BuildPolygonZoneMaterial(TEXT("M_RVD_PolygonZone")));
	bAllOk &= RunStep(BuildZoneRadarSweepMaterial(TEXT("M_RVD_PolygonZone_RadarSweep")));
	bAllOk &= RunStep(BuildPolygonWallMaterial(TEXT("M_RVD_PolygonWall")));
	bAllOk &= RunStep(BuildPolygonWallHexShieldMaterial(TEXT("M_RVD_PolygonWall_HexShield")));
	bAllOk &= RunStep(BuildPolygonWallHazardStripeMaterial(TEXT("M_RVD_PolygonWall_HazardStripe")));
	bAllOk &= RunStep(BuildPolygonWallCrossGridMaterial(TEXT("M_RVD_PolygonWall_CrossGrid")));
	bAllOk &= RunStep(BuildPolygonWallFogDotMatrixMaterial(TEXT("M_RVD_PolygonWall_FogDotMatrix")));
	bAllOk &= RunStep(BuildPolygonWallEnergyCurtainMaterial(TEXT("M_RVD_PolygonWall_EnergyCurtain")));
	bAllOk &= RunStep(BuildPolygonWallCityBoundaryMaterial(TEXT("M_RVD_PolygonWall_CityBoundary")));
	bAllOk &= RunStep(BuildPOIPulseRingMaterial(TEXT("M_RVD_POIPulseRing")));
	bAllOk &= BuildMaterialPresetsDataTable();

	if (OutSavedCount)
	{
		*OutSavedCount = SavedCount;
	}

	if (!bAllOk)
	{
		UE_LOG(LogRVDMaterialBuilder, Error, TEXT("[RVDMatBuilder] 部分内置材质或预设表构建失败（材质成功 %d/16）！"), SavedCount);
		return false;
	}

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 全部 %d 套内置材质资产与 DT_RVD_MaterialPresets 已成功生成！"), SavedCount);
	return true;
}

int32 URVDMaterialAssetsBuilderCommandlet::Main(const FString& Params)
{
	return RebuildAllBuiltInMaterials() ? 0 : 1;
}
