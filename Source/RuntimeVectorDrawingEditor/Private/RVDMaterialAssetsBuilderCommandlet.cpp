// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDMaterialAssetsBuilderCommandlet.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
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
		const FString& HlslCode,
		const float DefaultEmissiveStrength = 1.02f,
		const float DefaultOpacity = 0.80f,
		const float DefaultGradientPower = 1.65f,
		const float DefaultScanSpeed = 0.55f,
		const float DefaultScaleUV = 1.0f,
		const float DefaultBackgroundFill = 0.22f)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -940, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), DefaultEmissiveStrength, -700, -20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), DefaultOpacity, -700, 70);
		UMaterialExpressionScalarParameter* GradientPowerParam = AddScalarParam(Mat, TEXT("GradientPower"), DefaultGradientPower, -700, 160);
		UMaterialExpressionScalarParameter* ScanSpeedParam = AddScalarParam(Mat, TEXT("ScanSpeed"), DefaultScanSpeed, -700, 250);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), DefaultScaleUV, -700, 340);
		UMaterialExpressionScalarParameter* BackgroundFillParam = AddScalarParam(Mat, TEXT("BackgroundFill"), DefaultBackgroundFill, -700, 430);

		UMaterialExpressionCustom* WallCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 140);
		WallCustom->Description = CustomDesc;
		WallCustom->OutputType = CMOT_Float2;
		WallCustom->Inputs.Empty();
		AddCustomInput(WallCustom, TEXT("UV"), TexCoord);
		AddCustomInput(WallCustom, TEXT("Time"), TimeNode);
		AddCustomInput(WallCustom, TEXT("GradientPower"), GradientPowerParam);
		AddCustomInput(WallCustom, TEXT("ScanSpeed"), ScanSpeedParam);
		AddCustomInput(WallCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(WallCustom, TEXT("BackgroundFill"), BackgroundFillParam);
		WallCustom->Code = HlslCode;

		UMaterialExpressionComponentMask* LumMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 60);
		LumMask->R = 1; LumMask->G = 0; LumMask->B = 0; LumMask->A = 0;
		LumMask->Input.Connect(0, WallCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 1; AlphaMask->B = 0; AlphaMask->A = 0;
		AlphaMask->Input.Connect(0, WallCustom);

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
	 * 6) 多边形 3D 围墙示例 1 — 全息渐变扫描幕（M_RVD_PolygonWall）：
	 * 底部高亮接地线 + 自下而上渐变消散 + 可调上升扫描光带 + 细竖向科技标尺线（带 fwidth 抗闪烁）。
	 */
	static bool BuildPolygonWallMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float gradFade = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.2, 6.0));\n"
			"float baseLine = 1.0 - smoothstep(0.0, 0.070, h);\n"
			"float topRim = smoothstep(0.91, 1.0, h) * 0.24;\n"
			"float scanActive = step(0.001, abs(ScanSpeed));\n"
			"float scanPhase = frac(h - Time * ScanSpeed);\n"
			"float scanBand = smoothstep(0.0, 0.09, scanPhase) * (1.0 - smoothstep(0.09, 0.28, scanPhase)) * (1.0 - h * 0.42) * scanActive;\n"
			"float uScaled = UV.x * 2.0 * sc;\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailFade = 1.0 - smoothstep(0.14, 0.45, uDeriv);\n"
			"float tickLine = (1.0 - smoothstep(0.02, 0.08, abs(frac(uScaled) - 0.5))) * detailFade;\n"
			"float alpha = saturate(gradFade * (0.48 + bg * 0.42) + baseLine * 0.55 + scanBand * 0.26 + tickLine * gradFade * 0.22 + topRim * 0.36);\n"
			"float lum = 0.78 + baseLine * 0.65 + scanBand * 0.42 + tickLine * 0.20 + topRim * 0.28;\n"
			"return float2(lum, alpha);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_HologramScan"), Code, 1.02f, 0.80f, 1.65f, 0.55f, 1.0f, 0.24f);
	}

	/**
	 * 7) 多边形 3D 围墙示例 2 — 蜂窝六边形能量护盾墙（M_RVD_PolygonWall_HexShield，参考 MapBorderCollection M_Border_Anim）：
	 * 纯解析六边形 SDF 蜂窝晶格 + 沿水平/垂直推进的能量波纹 + 底部接地亮边 + 顶部渐变消散 + fwidth 远景低通滤波。
	 */
	static bool BuildPolygonWallHexShieldMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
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
			"float topFade = 1.0 - smoothstep(0.84, 1.0, h);\n"
			"float pattern = saturate(bg * 0.55 + hexWire * (0.62 + energyPulse * 0.35));\n"
			"float alpha = saturate((pattern * gradFade * topFade) + baseLine * 0.68);\n"
			"float lum = 0.80 + hexWire * 0.32 + energyPulse * hexWire * 0.36 + baseLine * 0.55;\n"
			"return float2(lum, alpha);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_HexShield"), Code, 1.04f, 0.84f, 1.35f, 0.55f, 1.0f, 0.20f);
	}

	/**
	 * 8) 多边形 3D 围墙示例 3 — 45° 斜向警示光幕（M_RVD_PolygonWall_HazardStripe，参考 MapBorderCollection 警戒斜纹围栏）：
	 * 45° 滚动斜向警示条纹 + 上下高光封边条 + 半透底幕 + 顶部柔化 + fwidth 抗锯齿。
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
			"return float2(lum, alpha);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_HazardStripe"), Code, 1.02f, 0.84f, 1.15f, 0.55f, 1.0f, 0.22f);
	}

	/**
	 * 9) 多边形 3D 围墙示例 4 — 双层视差科技网格墙（M_RVD_PolygonWall_CrossGrid，参考 MapBorderCollection M_Border_Anim_B / C）：
	 * 第一层细正交科技网格 + 第二层反向慢速移动宽光带与十字交叉节点亮点 + 接地亮边 + fwidth 低通。
	 */
	static bool BuildPolygonWallCrossGridMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.2, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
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
			"float topFade = 1.0 - smoothstep(0.86, 1.0, h);\n"
			"float alpha = saturate((bg * 0.42 + fineGrid * 0.50 + crossDot * 0.35 + (sweepH + sweepV) * 0.28) * gradFade * topFade + baseLine * 0.68);\n"
			"float lum = 0.78 + fineGrid * 0.26 + crossDot * 0.45 + (sweepH + sweepV) * 0.36 + baseLine * 0.56;\n"
			"return float2(lum, alpha);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_CrossGrid"), Code, 1.04f, 0.82f, 1.45f, 0.55f, 1.0f, 0.20f);
	}

	/**
	 * 10) 多边形 3D 围墙示例 5 — 柔雾波点矩阵边界幕（M_RVD_PolygonWall_FogDotMatrix，参考 MapBorderCollection M_Border_Fog + Fog_Pattern_B_Dots）：
	 * 洁净近未来柔雾大气渐变底幕 + 规整柔和科技波点矩阵 + 轻微呼吸波纹 + 柔和底部接地晕染。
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
			"return float2(lum, alpha);\n"
		);
		return BuildProceduralPolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_FogDotMatrix"), Code, 0.96f, 0.78f, 1.80f, 0.45f, 1.0f, 0.35f);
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

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 开始构建 RuntimeVectorDrawing 插件内置 10 套材质资产..."));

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
	bAllOk &= RunStep(BuildPipeEnergyMaterial(TEXT("M_RVD_PipeEnergy")));
	bAllOk &= RunStep(BuildPolygonZoneMaterial(TEXT("M_RVD_PolygonZone")));
	bAllOk &= RunStep(BuildPolygonWallMaterial(TEXT("M_RVD_PolygonWall")));
	bAllOk &= RunStep(BuildPolygonWallHexShieldMaterial(TEXT("M_RVD_PolygonWall_HexShield")));
	bAllOk &= RunStep(BuildPolygonWallHazardStripeMaterial(TEXT("M_RVD_PolygonWall_HazardStripe")));
	bAllOk &= RunStep(BuildPolygonWallCrossGridMaterial(TEXT("M_RVD_PolygonWall_CrossGrid")));
	bAllOk &= RunStep(BuildPolygonWallFogDotMatrixMaterial(TEXT("M_RVD_PolygonWall_FogDotMatrix")));
	bAllOk &= RunStep(BuildPOIPulseRingMaterial(TEXT("M_RVD_POIPulseRing")));

	if (OutSavedCount)
	{
		*OutSavedCount = SavedCount;
	}

	if (!bAllOk)
	{
		UE_LOG(LogRVDMaterialBuilder, Error, TEXT("[RVDMatBuilder] 部分内置材质构建失败（成功 %d/10）！"), SavedCount);
		return false;
	}

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 全部 %d 套内置材质资产已成功生成到 /RuntimeVectorDrawing/Materials/"), SavedCount);
	return true;
}

int32 URVDMaterialAssetsBuilderCommandlet::Main(const FString& Params)
{
	return RebuildAllBuiltInMaterials() ? 0 : 1;
}
