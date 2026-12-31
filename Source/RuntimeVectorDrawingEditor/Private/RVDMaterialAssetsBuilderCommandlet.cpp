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
#include "Materials/MaterialExpressionPixelDepth.h"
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
		TexCoord->CoordinateIndex = 0;
		UMaterialExpressionTextureCoordinate* TexCoord1 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -900, -20);
		TexCoord1->CoordinateIndex = 1;
		UMaterialExpressionTextureCoordinate* TexCoord2 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -900, 30);
		TexCoord2->CoordinateIndex = 2;
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -900, 80);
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
		UMaterialExpressionScalarParameter* EndFadeRatioParam = AddScalarParam(Mat, TEXT("EndFadeRatio"), 0.0f, -700, 740);

		UMaterialExpressionMultiply* BaseTintMul = AddExpr<UMaterialExpressionMultiply>(Mat, -500, -240);
		BaseTintMul->A.Connect(0, VertColor);
		BaseTintMul->B.Connect(0, TintColorParam);

		// Custom 节点输出 float4(EmissiveRGB, AlphaMask)：
		// 1) 能量守恒流光：箭头方向靠色相向洁净青白提亮 + ±8% 极克制亮度波动呈现，避免在 BloomThreshold=-1 场景中泵浦泛光呼吸闪烁；
		// 2) 静态导数 fwidth(uScaled) 解析低通滤波：中远景平滑收敛至精确直流均值，彻底消灭远段拍频/摩尔纹闪烁；
		// 3) 支持 PatternMode 0=流光箭头 / 1=矩形虚线 / 2=圆点线 / 3=纯实线 + UV1.x 起止端柔滑渐隐（EndFadeRatio）。
		UMaterialExpressionCustom* PatternCustom = AddExpr<UMaterialExpressionCustom>(Mat, -280, 80);
		PatternCustom->Description = TEXT("RVD_EnergyConservingMultiPatternRibbon");
		PatternCustom->OutputType = CMOT_Float4;
		PatternCustom->Inputs.Empty();
		AddCustomInput(PatternCustom, TEXT("UV"), TexCoord);
		AddCustomInput(PatternCustom, TEXT("UV1"), TexCoord1);
		AddCustomInput(PatternCustom, TEXT("UV2"), TexCoord2);
		AddCustomInput(PatternCustom, TEXT("Time"), TimeNode);
		AddCustomInput(PatternCustom, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(PatternCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(PatternCustom, TEXT("BaseFill"), BaseFillParam);
		AddCustomInput(PatternCustom, TEXT("EdgeSoft"), EdgeSoftnessParam);
		AddCustomInput(PatternCustom, TEXT("PatternMode"), PatternModeParam);
		AddCustomInput(PatternCustom, TEXT("DashRatio"), DashRatioParam);
		AddCustomInput(PatternCustom, TEXT("EndFadeRatio"), EndFadeRatioParam);
		AddCustomInput(PatternCustom, TEXT("BaseRGB"), BaseTintMul);
		PatternCustom->Code = TEXT(
			"float hasUV2 = step(0.5, UV2.y);\n"
			"float edgeDist = (hasUV2 > 0.5) ? max(UV2.x, 0.0) : (1.0 - abs(UV.y - 0.5) * 2.0);\n"
			"float arrowProg = (hasUV2 > 0.5) ? saturate(UV2.y - 1.0) : 0.0;\n"
			"float inArrow = smoothstep(0.02, 0.16, arrowProg);\n"
			"float uScaled = UV.x * max(ScaleUV, 0.05);\n"
			"float u = uScaled - Time * AnimSpeed;\n"
			"float vCenter = abs(UV.y - 0.5) * 2.0;\n"
			"float edgeFeather = 1.0 - smoothstep(1.0 - clamp(EdgeSoft, 0.14, 0.45), 1.0, vCenter);\n"
			"float rimSoft = smoothstep(0.76, 0.92, vCenter) * edgeFeather * 0.28;\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailWeight = 1.0 - smoothstep(0.12, 0.42, uDeriv);\n"
			"float pMode = floor(PatternMode + 0.5);\n"
			"float dRatio = clamp(DashRatio, 0.15, 0.88);\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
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
			"if (inArrow > 0.001)\n"
			"{\n"
			"    float arrowOuterFeather = smoothstep(0.0, max(0.08, fwidth(edgeDist) * 1.5), edgeDist);\n"
			"    float arrowRim = (1.0 - smoothstep(0.05, 0.20, edgeDist)) * arrowOuterFeather;\n"
			"    float arrowSweep = 0.5 + 0.5 * sin(arrowProg * 3.8 - Time * AnimSpeed * 4.2);\n"
			"    float arrowBodyAlpha = saturate((0.52 + 0.22 * arrowSweep + arrowRim * 0.44) * arrowOuterFeather);\n"
			"    float3 arrowBodyRGB = lerp(baseCol, brightCol, saturate(arrowRim * 0.85 + arrowSweep * 0.28 + arrowProg * 0.18)) * (0.98 + arrowRim * 0.28);\n"
			"    outRGB = lerp(outRGB, arrowBodyRGB, inArrow);\n"
			"    alphaMask = lerp(alphaMask, arrowBodyAlpha, inArrow);\n"
			"}\n"
			"return float4(outRGB, saturate(alphaMask * endFade));\n"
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
		// - UV1.x / UV1.y 存储像素沿墙面距前后真实拐角的物理距离(cm)，圆形平滑墙体与长边中段已钳位至 <=25000cm（严格 FP16 安全）；
		// - 增加 isfinite 保护、物理半宽上限钳位与远景能量守恒衰减，彻底杜绝千米级城市俯视时 fwidth 膨胀导致整墙泛白。
		const FString CornerBeamTailCode = TEXT(
			"float u1x = isfinite(UV1.x) ? max(UV1.x, 0.0) : 25000.0;\n"
			"float u1y = isfinite(UV1.y) ? max(UV1.y, 0.0) : 25000.0;\n"
			"float dCorner = min(u1x, u1y);\n"
			"float beamW = clamp(CornerBeamWidthCm, 4.0, 5000.0);\n"
			"float beamStr = max(CornerBeamStrength, 0.0);\n"
			"float rawPxCm = fwidth(dCorner);\n"
			"rawPxCm = isfinite(rawPxCm) ? rawPxCm : 0.35;\n"
			"float pxCm = clamp(rawPxCm, 0.35, beamW * 0.90);\n"
			"float coreHalfW = min(max(beamW * 0.068, pxCm * 0.95), beamW * 0.55);\n"
			"float farAtten = lerp(0.38, 1.0, saturate((beamW * 2.2) / max(rawPxCm, beamW * 0.40)));\n"
			"float cornerCore = (1.0 - smoothstep(coreHalfW * 0.28, coreHalfW * 1.45, dCorner)) * farAtten;\n"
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
			"// 4) 刺破上沿直插天际的拐角光针 + 柔光柱晕 (仅在多边形真实拐角 UV1 归零处，含 FP16 Inf/NaN 保护与远景防弥散)\n"
			"float u1x = isfinite(UV1.x) ? max(UV1.x, 0.0) : 25000.0;\n"
			"float u1y = isfinite(UV1.y) ? max(UV1.y, 0.0) : 25000.0;\n"
			"float dCorner = min(u1x, u1y);\n"
			"float beamW = clamp(CornerBeamWidthCm, 6.0, 5000.0);\n"
			"float beamStr = max(CornerBeamStrength, 0.0);\n"
			"float rawPxCm = fwidth(dCorner);\n"
			"rawPxCm = isfinite(rawPxCm) ? rawPxCm : 0.30;\n"
			"float pxCm = clamp(rawPxCm, 0.30, beamW * 0.90);\n"
			"float needleHalfW = min(max(beamW * 0.048, pxCm * 0.95), beamW * 0.55);\n"
			"float farAtten = lerp(0.38, 1.0, saturate((beamW * 2.2) / max(rawPxCm, beamW * 0.40)));\n"
			"float cornerNeedle = (1.0 - smoothstep(needleHalfW * 0.25, needleHalfW * 1.45, dCorner)) * farAtten;\n"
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
	 * 通用富色彩/多色温程序化 3D 围墙构建器（方案 A：熏黑半透电子围栏 + 顶部渐隐 + KM 级 FP16 安全 UV1 拐角光柱）：
	 * - 暴露与 BuildProceduralPolygonWallMaterial 完全一致的 9 个标准参数，零 C++ 组件接口改动；
	 * - CorePatternHlsl 需输出 float3 surfaceRGB, float alpha, float3 beamAccentCol。
	 */
	static bool BuildRichMultiTonePolygonWallMaterial(
		const FString& AssetName,
		const FString& CustomDesc,
		const FString& CorePatternHlsl,
		const float DefaultEmissiveStrength = 1.25f,
		const float DefaultOpacity = 0.90f,
		const float DefaultGradientPower = 1.15f,
		const float DefaultScanSpeed = 0.85f,
		const float DefaultScaleUV = 1.0f,
		const float DefaultBackgroundFill = 0.44f,
		const float DefaultCornerBeamStrength = 1.55f,
		const float DefaultCornerBeamWidthCm = 38.0f)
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

		const FString RichCornerBeamTailCode = TEXT(
			"float u1x = isfinite(UV1.x) ? max(UV1.x, 0.0) : 25000.0;\n"
			"float u1y = isfinite(UV1.y) ? max(UV1.y, 0.0) : 25000.0;\n"
			"float dCorner = min(u1x, u1y);\n"
			"float beamW = clamp(CornerBeamWidthCm, 4.0, 5000.0);\n"
			"float beamStr = max(CornerBeamStrength, 0.0);\n"
			"float rawPxCm = fwidth(dCorner);\n"
			"rawPxCm = isfinite(rawPxCm) ? rawPxCm : 0.35;\n"
			"float pxCm = clamp(rawPxCm, 0.35, beamW * 0.90);\n"
			"float coreHalfW = min(max(beamW * 0.062, pxCm * 0.95), beamW * 0.55);\n"
			"float farAtten = lerp(0.38, 1.0, saturate((beamW * 2.2) / max(rawPxCm, beamW * 0.40)));\n"
			"float cornerCore = (1.0 - smoothstep(coreHalfW * 0.28, coreHalfW * 1.45, dCorner)) * farAtten;\n"
			"float cornerHalo = exp(-dCorner / (beamW * 0.85)) * (1.0 - smoothstep(beamW * 2.1, beamW * 3.7, dCorner));\n"
			"float beamVCore = lerp(0.45, 1.0, pow(max(1.0 - h, 0.001), 0.58));\n"
			"float beamVHalo = pow(max(1.0 - h, 0.001), 1.05);\n"
			"float beamCoreAdd = cornerCore * beamVCore * beamStr;\n"
			"float beamHaloAdd = cornerHalo * beamVHalo * beamStr;\n"
			"float3 beamHotCol = lerp(beamAccentCol, float3(0.96, 0.99, 1.0), 0.78);\n"
			"float3 outRGB = surfaceRGB + beamHotCol * beamCoreAdd * 0.92 + beamAccentCol * beamHaloAdd * 0.42;\n"
			"float finalAlpha = saturate(alpha + beamCoreAdd * 0.82 + beamHaloAdd * 0.40);\n"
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
		WallCustom->Code = CorePatternHlsl + RichCornerBeamTailCode;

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
	 * 11.6) 围墙示例 8 — 动态立方体电路矩阵墙（M_RVD_PolygonWall_CubeMatrix，复刻 Pin 845550898803364377）：
	 * - 多帧实测动态：深炭灰倒角 2.5D 方砖矩阵随独立相位轻柔 Z 起伏与微倾明暗变化；
	 * - 多象限 0°/90° 缝隙游走蛇形光脉（竖缝与横缝各自带头尾衰减拖尾，交点衔接形成 L/U 折角与阶梯光轨）；
	 * - 方案 A 默认熏黑半透（bg=0.46）+ 顶部柔和消散 + 锐利接地亮边与绯红/珊瑚白热芯溢色。
	 */
	static bool BuildPolygonWallCubeMatrixMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.25, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float spd = ScanSpeed;\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float vertFade = lerp(1.0, pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.25, 4.0) * 0.55), 0.72) * (1.0 - smoothstep(0.92, 1.0, h) * 0.35);\n"
			"float2 p = float2(UV.x * 4.5, h * 3.0) * sc;\n"
			"float pd = max(fwidth(p.x), fwidth(p.y));\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.48, pd);\n"
			"float2 id = floor(p);\n"
			"float2 f = frac(p);\n"
			"float2 q = abs(f - 0.5);\n"
			"float edgeDist = 0.5 - max(q.x, q.y);\n"
			"float ph = frac(sin(dot(id, float2(127.1, 311.7))) * 43758.5453);\n"
			"float ph2 = frac(sin(dot(id, float2(269.5, 183.3))) * 43758.5453);\n"
			"// 砖块轻柔 Z 起伏与倒角伪 3D 微倾高光\n"
			"float zWave = 0.5 + 0.5 * sin(Time * spd * 1.15 + ph * 6.28318);\n"
			"float bevel = smoothstep(0.03, 0.14, edgeDist);\n"
			"float innerChamfer = smoothstep(0.025, 0.075, edgeDist) * (1.0 - smoothstep(0.075, 0.15, edgeDist));\n"
			"float tiltLight = 0.65 + 0.35 * ((f.x - 0.5) * (ph - 0.5) + (f.y - 0.5) * (ph2 - 0.5)) * 2.2;\n"
			"float mortar = 1.0 - smoothstep(0.015, 0.065, edgeDist);\n"
			"// 0°/90° 缝隙游走蛇形光脉（竖缝与横缝独立多相位追逐，形成 L/U 折角与阶梯光轨）\n"
			"float vIdx = floor(p.x + 0.5);\n"
			"float vDist = abs(p.x - vIdx);\n"
			"float vRnd = frac(sin(vIdx * 91.7 + 13.1) * 43758.5453);\n"
			"float vDir = (vRnd > 0.5) ? 1.0 : -1.0;\n"
			"float vGate = step(0.28, frac(sin(vIdx * 37.3 + floor(Time * spd * 0.24 + vRnd * 7.0) * 19.7) * 43758.5453));\n"
			"float vPhase = frac((p.y * 0.24) - Time * spd * (0.42 + vRnd * 0.28) * vDir + vRnd * 5.0);\n"
			"float vPulse = smoothstep(0.0, 0.09, vPhase) * (1.0 - smoothstep(0.09, 0.50, vPhase)) * vGate;\n"
			"float vCellActive = step(0.32, frac(sin(vIdx * 17.3 + floor(p.y) * 53.7) * 43758.5453));\n"
			"float vLine = (1.0 - smoothstep(0.012, 0.052, vDist)) * vPulse * lerp(0.45, 1.0, vCellActive);\n"
			"float vSpill = exp(-vDist * 10.5) * vPulse * lerp(0.35, 0.85, vCellActive);\n"
			"float hIdx = floor(p.y + 0.5);\n"
			"float hDist = abs(p.y - hIdx);\n"
			"float hRnd = frac(sin(hIdx * 71.3 + 29.7) * 43758.5453);\n"
			"float hDir = (hRnd > 0.5) ? 1.0 : -1.0;\n"
			"float hGate = step(0.30, frac(sin(hIdx * 43.9 + floor(Time * spd * 0.22 + hRnd * 9.0) * 23.1) * 43758.5453));\n"
			"float hPhase = frac((p.x * 0.20) - Time * spd * (0.46 + hRnd * 0.26) * hDir + hRnd * 3.7);\n"
			"float hPulse = smoothstep(0.0, 0.09, hPhase) * (1.0 - smoothstep(0.09, 0.48, hPhase)) * hGate;\n"
			"float hCellActive = step(0.34, frac(sin(hIdx * 31.7 + floor(p.x) * 47.3) * 43758.5453));\n"
			"float hLine = (1.0 - smoothstep(0.012, 0.052, hDist)) * hPulse * lerp(0.45, 1.0, hCellActive);\n"
			"float hSpill = exp(-hDist * 10.5) * hPulse * lerp(0.35, 0.85, hCellActive);\n"
			"float seamCore = saturate(max(vLine, hLine)) * detailW;\n"
			"float seamGlow = saturate(vSpill + hSpill) * detailW;\n"
			"float seamFarAvg = 0.24 * (1.0 - detailW);\n"
			"// 色彩合成：暗炭灰 2.5D 砖体 + 冷灰蓝倒角 + 主色(默认绯红)与白热芯缝隙\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.04, 0.04, 0.04));\n"
			"float3 hotCoreCol = lerp(baseCol, float3(1.0, 0.88, 0.82), 0.78);\n"
			"float3 tileFaceCol = lerp(float3(0.06, 0.075, 0.11), float3(0.18, 0.22, 0.30), saturate(zWave * 0.60 * tiltLight + innerChamfer * 0.75));\n"
			"float3 tileCol = lerp(float3(0.015, 0.018, 0.024), tileFaceCol, bevel);\n"
			"float baseLine = 1.0 - smoothstep(0.0, max(0.042, hDeriv * 2.0), h);\n"
			"float topLine = (1.0 - smoothstep(max(0.004, hDeriv * 0.6), max(0.018, hDeriv * 2.0), abs(h - 0.985))) * 0.72;\n"
			"float3 seamRGB = baseCol * (seamGlow * 1.15 + seamFarAvg) + hotCoreCol * seamCore * 1.85;\n"
			"float3 surfaceRGB = (tileCol * (0.65 + bg * 0.65) + seamRGB * (0.95 + innerChamfer * 0.45)) * vertFade;\n"
			"surfaceRGB += lerp(baseCol, hotCoreCol, 0.65) * (baseLine * 1.25 + topLine * 0.68);\n"
			"float tileAlpha = lerp(0.18, 0.90, bg) * lerp(0.86, 1.0, mortar) * vertFade;\n"
			"float alpha = saturate(tileAlpha + (seamCore * 0.88 + seamGlow * 0.42 + seamFarAvg * 0.35) * vertFade + baseLine * 0.78 + topLine * 0.52);\n"
			"float3 beamAccentCol = baseCol;\n"
		);
		return BuildRichMultiTonePolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_CubeMatrix"), Code, 1.22f, 0.90f, 1.15f, 0.88f, 1.0f, 0.46f, 1.60f, 40.0f);
	}

	/**
	 * 11.7) 围墙示例 9 — 双色温蜂窝装甲电弧墙（M_RVD_PolygonWall_DualHexArmor，复刻 Pin 822399581976229340）：
	 * - 多帧实测动态：六边形装甲网格及暖金/冷钢蓝面光簇保持静态锚定，多条局部 2~4 边折线电弧沿 120° 蜂窝晶轴平滑匀速滑行；
	 * - 上部暖琥珀金（#FF8C2B -> #FFE4B8），下部电光青/钴蓝（#18EEFF -> #C4FFFF），中部过渡暗带；
	 * - 方案 A 默认熏黑半透（bg=0.44）+ 顶部柔和消散 + 拐角光柱自动对齐主色。
	 */
	static bool BuildPolygonWallDualHexArmorMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.25, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float spd = ScanSpeed;\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float vertFade = lerp(1.0, pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.25, 4.0) * 0.52), 0.68) * (1.0 - smoothstep(0.92, 1.0, h) * 0.35);\n"
			"float2 p = float2(UV.x * 4.2, h * 3.0) * sc;\n"
			"float pd = max(fwidth(p.x), fwidth(p.y));\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.48, pd);\n"
			"float2 r = float2(1.0, 1.7320508);\n"
			"float2 halfR = r * 0.5;\n"
			"float2 a = fmod(abs(p), r) - halfR;\n"
			"float2 b = fmod(abs(p - halfR), r) - halfR;\n"
			"float2 gv = (dot(a, a) < dot(b, b)) ? a : b;\n"
			"float2 hexId = floor((p - gv) * 2.0 + 0.5);\n"
			"float2 ag = abs(gv);\n"
			"float hexEdgeDist = 0.5 - max(dot(ag, normalize(r)), ag.x);\n"
			"float hexRim = (1.0 - smoothstep(0.015, 0.068, hexEdgeDist)) * detailW;\n"
			"float hexGroove = 1.0 - smoothstep(0.008, 0.038, hexEdgeDist);\n"
			"float hexBevel = smoothstep(0.035, 0.14, hexEdgeDist);\n"
			"// 固定锚定的暖金(上右)/冷钢蓝(下左)六边形面光集群\n"
			"float warmZone = smoothstep(0.46, 0.72, h);\n"
			"float coolZone = 1.0 - smoothstep(0.32, 0.58, h);\n"
			"float clusterU = sin(UV.x * 2.2 + 0.6) * 0.5 + 0.5;\n"
			"float warmCluster = smoothstep(0.38, 0.85, clusterU) * warmZone;\n"
			"float coolCluster = smoothstep(0.35, 0.85, 1.0 - clusterU) * coolZone;\n"
			"float hexTone = frac(sin(dot(hexId, float2(127.1, 311.7))) * 43758.5453);\n"
			"// 沿 120° 蜂窝晶轴平滑匀速滑行的局部电弧折线\n"
			"float ang = atan2(gv.y, gv.x) + 3.1415926;\n"
			"float edgeIdx = floor(ang / 1.0471975);\n"
			"float edgeSeed = frac(sin(dot(hexId + float2(edgeIdx * 3.1, edgeIdx * 7.3), float2(41.7, 97.3))) * 43758.5453);\n"
			"float arcWave1 = sin(p.x * 1.15 - p.y * 0.68 - Time * spd * 1.05 + edgeSeed * 2.2);\n"
			"float arcWave2 = sin(p.x * 0.78 + p.y * 1.32 + Time * spd * 0.88 - edgeSeed * 1.8);\n"
			"float arcSelect = step(0.48, edgeSeed) * saturate(smoothstep(0.55, 0.96, arcWave1) + smoothstep(0.62, 0.98, arcWave2));\n"
			"float arcCore = hexRim * arcSelect;\n"
			"float arcGlow = exp(-hexEdgeDist * 13.0) * arcSelect * detailW;\n"
			"float3 warmArc = float3(1.0, 0.56, 0.16);\n"
			"float3 warmHot = float3(1.0, 0.91, 0.74);\n"
			"float3 coolArc = lerp(float3(0.05, 0.88, 1.0), float3(0.14, 0.48, 1.0), hexTone);\n"
			"float3 coolHot = float3(0.76, 0.98, 1.0);\n"
			"float tintMix = saturate(max(BaseColor.r, max(BaseColor.g, BaseColor.b)));\n"
			"float warmRatio = saturate(warmZone / max(warmZone + coolZone, 0.001));\n"
			"float3 arcColor = lerp(coolArc, warmArc, warmRatio) * lerp(0.55, 1.05, tintMix);\n"
			"float3 arcHot = lerp(coolHot, warmHot, warmRatio);\n"
			"float3 darkPlate = float3(0.035, 0.044, 0.062) * lerp(0.75, 1.25, hexTone * hexBevel);\n"
			"float3 litCluster = float3(0.86, 0.66, 0.50) * warmCluster * (0.28 + hexTone * 0.25) + float3(0.24, 0.36, 0.52) * coolCluster * (0.34 + hexTone * 0.24);\n"
			"float baseLine = 1.0 - smoothstep(0.0, max(0.042, hDeriv * 2.0), h);\n"
			"float topLine = (1.0 - smoothstep(max(0.004, hDeriv * 0.6), max(0.018, hDeriv * 2.0), abs(h - 0.985))) * 0.70;\n"
			"float3 surfaceRGB = (darkPlate * (0.68 + bg * 0.62) + litCluster + arcColor * (arcGlow * 1.15 + hexRim * 0.14) + arcHot * arcCore * 1.65) * vertFade;\n"
			"float farAvg = (1.0 - detailW) * 0.26 * vertFade;\n"
			"surfaceRGB += arcColor * farAvg + lerp(coolArc, warmArc, 0.35) * (baseLine * 1.15 + topLine * 0.65);\n"
			"float plateAlpha = lerp(0.18, 0.88, bg) * lerp(0.85, 1.0, hexGroove) * vertFade;\n"
			"float alpha = saturate(plateAlpha + (arcCore * 0.86 + arcGlow * 0.44 + warmCluster * 0.16 + coolCluster * 0.16) * vertFade + farAvg * 0.38 + baseLine * 0.78 + topLine * 0.50);\n"
			"float3 beamAccentCol = lerp(coolArc, warmArc, smoothstep(0.35, 0.75, h));\n"
		);
		return BuildRichMultiTonePolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_DualHexArmor"), Code, 1.24f, 0.90f, 1.15f, 0.82f, 1.0f, 0.44f, 1.55f, 40.0f);
	}

	/**
	 * 11.8) 围墙示例 10 — 多层磨砂黑玻数据总线墙（M_RVD_PolygonWall_FrostedDataBus，复刻 Pin 581879214384157399）：
	 * - 3 层景深合成：① 底层宽柔虚焦光轨；② 100% 静态的阶梯磨砂暗黑玻璃块（带极细冷光描边并柔化遮挡底层）；
	 *   ③ 表层高速驰骋的 0°/90° 细数据总线彗星流 + 亮白圆形领航/终端节点；
	 * - 上部偏暖琥珀橙（#FF8F38），中下部偏锐利冰蓝（#78C8FF -> #F2FAFF）。
	 */
	static bool BuildPolygonWallFrostedDataBusMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.25, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float spd = ScanSpeed;\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float vertFade = lerp(1.0, pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.25, 4.0) * 0.52), 0.68) * (1.0 - smoothstep(0.92, 1.0, h) * 0.35);\n"
			"float2 p = float2(UV.x * 3.8, h * 2.6) * sc;\n"
			"float pd = max(fwidth(p.x), fwidth(p.y));\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.46, pd);\n"
			"// Layer 1: 背景宽柔虚焦正交光轨\n"
			"float bgU = abs(frac(p.x * 0.85) - 0.5);\n"
			"float bgV = abs(frac(p.y * 0.85) - 0.5);\n"
			"float bgSoftLine = max(exp(-bgU * 8.0), exp(-bgV * 8.0)) * (0.45 + 0.55 * sin(p.y * 2.0 - Time * spd * 1.1 + p.x));\n"
			"float warmZone = smoothstep(0.45, 0.72, h + 0.14 * sin(UV.x * 2.6));\n"
			"float3 amberCol = float3(1.0, 0.56, 0.20);\n"
			"float3 amberHot = float3(1.0, 0.93, 0.80);\n"
			"float3 iceCol = float3(0.42, 0.78, 1.0);\n"
			"float3 iceHot = float3(0.92, 0.98, 1.0);\n"
			"float3 layer1RGB = lerp(iceCol, amberCol, warmZone) * bgSoftLine * 0.45;\n"
			"// Layer 2: 静态阶梯磨砂暗黑玻璃块\n"
			"float2 bCell = floor(p * 0.68 + float2(0.3, 0.15));\n"
			"float2 bLocal = frac(p * 0.68 + float2(0.3, 0.15));\n"
			"float bRnd = frac(sin(dot(bCell, float2(127.1, 311.7))) * 43758.5453);\n"
			"float2 bSize = float2(0.36 + 0.12 * bRnd, 0.34 + 0.14 * frac(bRnd * 3.7));\n"
			"float2 bd = abs(bLocal - 0.5) - bSize;\n"
			"float panelMask = step(0.38, bRnd) * (1.0 - smoothstep(-0.02, 0.02, max(bd.x, bd.y)));\n"
			"float panelRim = step(0.38, bRnd) * (1.0 - smoothstep(0.0, 0.032, abs(max(bd.x, bd.y)))) * detailW;\n"
			"float3 glassCol = float3(0.065, 0.088, 0.122);\n"
			"float3 baseAfterGlass = lerp(layer1RGB, glassCol * 0.78 + layer1RGB * 0.22 + float3(0.32, 0.48, 0.68) * panelRim * 0.42, panelMask * 0.85);\n"
			"// Layer 3: 高速细数据总线彗星流 + 圆形领航/终端节点\n"
			"float laneX = floor(p.x * 2.0 + 0.5);\n"
			"float laneDX = abs(p.x * 2.0 - laneX);\n"
			"float laneRndX = frac(sin(laneX * 83.1 + 9.4) * 43758.5453);\n"
			"float laneActiveX = step(0.34, laneRndX);\n"
			"float laneCoordX = p.y * 0.46 + Time * spd * (0.95 + laneRndX * 0.85) * ((laneRndX > 0.5) ? 1.0 : -1.0) + laneRndX * 5.0;\n"
			"float busHeadX = frac(laneCoordX);\n"
			"float cometX = pow(max(busHeadX, 0.001), 7.5) * laneActiveX;\n"
			"float traceX = (1.0 - smoothstep(0.014, 0.046, laneDX)) * (0.14 * laneActiveX + cometX * 1.45) * detailW;\n"
			"float dHeadX = (frac(laneCoordX + 0.04) - 0.04) * 3.8;\n"
			"float dotX = (1.0 - smoothstep(0.045, 0.095, length(float2(laneDX, dHeadX)))) * laneActiveX * detailW;\n"
			"float laneY = floor(p.y * 1.6 + 0.5);\n"
			"float laneDY = abs(p.y * 1.6 - laneY);\n"
			"float laneRndY = frac(sin(laneY * 59.7 + 21.3) * 43758.5453);\n"
			"float laneActiveY = step(0.45, laneRndY);\n"
			"float laneCoordY = p.x * 0.40 - Time * spd * (1.05 + laneRndY * 0.80) * ((laneRndY > 0.5) ? 1.0 : -1.0) + laneRndY * 7.0;\n"
			"float busHeadY = frac(laneCoordY);\n"
			"float cometY = pow(max(busHeadY, 0.001), 8.0) * laneActiveY;\n"
			"float traceY = (1.0 - smoothstep(0.014, 0.046, laneDY)) * (0.10 * laneActiveY + cometY * 1.35) * detailW;\n"
			"float dHeadY = (frac(laneCoordY + 0.04) - 0.04) * 4.2;\n"
			"float dotY = (1.0 - smoothstep(0.045, 0.095, length(float2(dHeadY, laneDY)))) * laneActiveY * detailW;\n"
			"float fgAmberMask = smoothstep(0.42, 0.72, h + 0.12 * sin(laneX * 0.7));\n"
			"float3 fgCol = lerp(iceCol, amberCol, fgAmberMask);\n"
			"float3 fgHot = lerp(iceHot, amberHot, fgAmberMask);\n"
			"float traceSum = saturate(traceX + traceY);\n"
			"float nodeSum = saturate(dotX + dotY);\n"
			"float baseLine = 1.0 - smoothstep(0.0, max(0.042, hDeriv * 2.0), h);\n"
			"float topLine = (1.0 - smoothstep(max(0.004, hDeriv * 0.6), max(0.018, hDeriv * 2.0), abs(h - 0.985))) * 0.70;\n"
			"float3 darkSub = float3(0.032, 0.040, 0.054) * (0.65 + bg * 0.55);\n"
			"float3 surfaceRGB = (darkSub + baseAfterGlass + fgCol * traceSum * 0.95 + fgHot * (traceSum * 0.45 + nodeSum * 1.85)) * vertFade;\n"
			"surfaceRGB += lerp(iceCol, amberCol, 0.25) * (baseLine * 1.15 + topLine * 0.65);\n"
			"float alpha = saturate((lerp(0.18, 0.88, bg) + panelMask * 0.18 + traceSum * 0.72 + nodeSum * 0.88 + bgSoftLine * 0.16) * vertFade + baseLine * 0.76 + topLine * 0.50);\n"
			"float3 beamAccentCol = lerp(iceCol, amberCol, smoothstep(0.40, 0.72, h));\n"
		);
		return BuildRichMultiTonePolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_FrostedDataBus"), Code, 1.24f, 0.90f, 1.15f, 0.90f, 1.0f, 0.42f, 1.55f, 40.0f);
	}

	/**
	 * 11.9) 围墙示例 11 — 碎裂多边形裂隙脉冲墙（M_RVD_PolygonWall_VoronoiFracture，复刻 Pin 455004368624590563）：
	 * - 100% 静态精确 Voronoi 不规则玄武岩碎块 + 周期爆发的径向裂隙冲击波；
	 * - 忠实还原循环周期变色：电光钴蓝(#1488FF) -> 炽烈绯红(#FF220A) -> 熔岩琥珀橙(#FF7014)。
	 */
	static bool BuildPolygonWallVoronoiFractureMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.25, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float spd = ScanSpeed;\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float vertFade = lerp(1.0, pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.25, 4.0) * 0.50), 0.66) * (1.0 - smoothstep(0.92, 1.0, h) * 0.35);\n"
			"float2 p = float2(UV.x * 3.8, h * 2.8) * sc;\n"
			"float pd = max(fwidth(p.x), fwidth(p.y));\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.46, pd);\n"
			"float2 n = floor(p);\n"
			"float2 f = frac(p);\n"
			"float2 mg = float2(0.0, 0.0);\n"
			"float2 mr = float2(0.0, 0.0);\n"
			"float md = 8.0;\n"
			"float bestRnd = 0.0;\n"
			"for (int j = -1; j <= 1; ++j)\n"
			"{\n"
			"    for (int i = -1; i <= 1; ++i)\n"
			"    {\n"
			"        float2 g = float2(float(i), float(j));\n"
			"        float2 cid = n + g;\n"
			"        float2 o = float2(frac(sin(dot(cid, float2(127.1, 311.7))) * 43758.5453), frac(sin(dot(cid, float2(269.5, 183.3))) * 43758.5453));\n"
			"        o = 0.14 + 0.72 * o;\n"
			"        float2 r = g + o - f;\n"
			"        float d = dot(r, r);\n"
			"        if (d < md) { md = d; mr = r; mg = g; bestRnd = o.x; }\n"
			"    }\n"
			"}\n"
			"float edgeDist = 8.0;\n"
			"for (int j2 = -1; j2 <= 1; ++j2)\n"
			"{\n"
			"    for (int i2 = -1; i2 <= 1; ++i2)\n"
			"    {\n"
			"        float2 g = mg + float2(float(i2), float(j2));\n"
			"        float2 cid = n + g;\n"
			"        float2 o = float2(frac(sin(dot(cid, float2(127.1, 311.7))) * 43758.5453), frac(sin(dot(cid, float2(269.5, 183.3))) * 43758.5453));\n"
			"        o = 0.14 + 0.72 * o;\n"
			"        float2 r = g + o - f;\n"
			"        if (dot(mr - r, mr - r) > 0.0001)\n"
			"        {\n"
			"            edgeDist = min(edgeDist, dot(0.5 * (mr + r), normalize(r - mr)));\n"
			"        }\n"
			"    }\n"
			"}\n"
			"float crackCore = (1.0 - smoothstep(0.010, 0.052, edgeDist)) * detailW;\n"
			"float crackGlow = exp(-edgeDist * 10.5) * detailW;\n"
			"float crackGroove = 1.0 - smoothstep(0.008, 0.036, edgeDist);\n"
			"float2 epicUV = frac(float2(UV.x * 0.52, h * 0.92)) - float2(0.50, 0.52);\n"
			"float distEpic = length(epicUV * float2(1.45, 1.0));\n"
			"float waveCycle = frac(Time * spd * 0.24);\n"
			"float waveRadius = waveCycle * 1.15;\n"
			"float shockRing = exp(-abs(distEpic - waveRadius) * 6.5) * (1.0 - smoothstep(0.75, 1.0, waveCycle));\n"
			"float centerSpark = exp(-distEpic * 4.8) * (1.0 - smoothstep(0.05, 0.45, waveCycle));\n"
			"float branchBias = 0.35 + 0.65 * smoothstep(0.25, 0.78, bestRnd + 0.28 * sin(atan2(epicUV.y, epicUV.x) * 3.0));\n"
			"float activeEnergy = saturate(shockRing * 1.35 * branchBias + centerSpark * 1.25 + 0.16 * (1.0 - smoothstep(0.0, 0.55, distEpic)));\n"
			"float cPhase = frac(Time * spd * 0.085);\n"
			"float3 blueC = float3(0.08, 0.54, 1.0);\n"
			"float3 redC = float3(1.0, 0.14, 0.05);\n"
			"float3 orangeC = float3(1.0, 0.44, 0.08);\n"
			"float3 crackCol = (cPhase < 0.333) ? lerp(blueC, redC, smoothstep(0.18, 0.333, cPhase)) : ((cPhase < 0.667) ? lerp(redC, orangeC, smoothstep(0.50, 0.667, cPhase)) : lerp(orangeC, blueC, smoothstep(0.84, 1.0, cPhase)));\n"
			"float3 crackHot = lerp(crackCol, float3(1.0, 0.94, 0.86), 0.72);\n"
			"float facetTone = 0.62 + 0.52 * bestRnd + 0.18 * dot(mr, float2(0.7, 0.7));\n"
			"float3 shardCol = float3(0.075, 0.078, 0.095) * facetTone * lerp(0.70, 1.25, smoothstep(0.02, 0.12, edgeDist));\n"
			"float3 shardBody = lerp(float3(0.015, 0.016, 0.020), shardCol, smoothstep(0.015, 0.05, edgeDist));\n"
			"float baseLine = 1.0 - smoothstep(0.0, max(0.042, hDeriv * 2.0), h);\n"
			"float topLine = (1.0 - smoothstep(max(0.004, hDeriv * 0.6), max(0.018, hDeriv * 2.0), abs(h - 0.985))) * 0.68;\n"
			"float3 surfaceRGB = (shardBody * (0.68 + bg * 0.62) + crackCol * crackGlow * activeEnergy * 1.15 + crackHot * crackCore * activeEnergy * 2.05) * vertFade;\n"
			"float farAvg = (1.0 - detailW) * activeEnergy * 0.30 * vertFade;\n"
			"surfaceRGB += crackCol * farAvg + lerp(crackCol, crackHot, 0.62) * (baseLine * 1.20 + topLine * 0.65);\n"
			"float plateAlpha = lerp(0.20, 0.90, bg) * lerp(0.84, 1.0, crackGroove) * vertFade;\n"
			"float alpha = saturate(plateAlpha + (crackCore * activeEnergy * 0.92 + crackGlow * activeEnergy * 0.45) * vertFade + farAvg * 0.42 + baseLine * 0.78 + topLine * 0.50);\n"
			"float3 beamAccentCol = crackCol;\n"
		);
		return BuildRichMultiTonePolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_VoronoiFracture"), Code, 1.26f, 0.90f, 1.10f, 0.90f, 1.0f, 0.46f, 1.60f, 40.0f);
	}

	/**
	 * 11.10) 围墙示例 12 — 赛博 PCB 集成电路走线墙（M_RVD_PolygonWall_CyberPCB）：
	 * - 完全移除 CPU/IC 芯片方片与金针脚，纯以双层严格端口对齐的 3 股 45° 倒角 Truchet 集成电路网络铺满；
	 * - 端口严格锁死在单元格四边对称坐标 {-0.16, 0.0, +0.16}，单位梯度八边形度量保证直线与 45° 斜切严格等宽且 100% 零接缝不断线；
	 * - 所有 fwidth 均在连续坐标 qA / qB 上计算（严禁对 frac 后局部坐标求导），流动能量波完全基于连续世界坐标与对称轨道值，跨格零跳变；
	 * - 方案 A 默认熏黑半透电子围栏 + 顶部渐隐 + 千米级 FP16 安全 UV1 拐角光柱。
	 */
	static bool BuildPolygonWallCyberPCBMaterial(const FString& AssetName)
	{
		const FString Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float sc = clamp(ScaleUV, 0.25, 8.0);\n"
			"float bg = saturate(BackgroundFill);\n"
			"float spd = ScanSpeed;\n"
			"float hDeriv = max(fwidth(h), 0.004);\n"
			"float vertFade = lerp(1.0, pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.25, 4.0) * 0.52), 0.68) * (1.0 - smoothstep(0.92, 1.0, h) * 0.35);\n"
			"// ===== Layer A: 前景主干 3 股 45° 倒角无缝 Truchet 集成电路网 =====\n"
			"float2 qA = float2(UV.x * 2.0, h * 1.45) * sc;\n"
			"float pdA = max(fwidth(qA.x), fwidth(qA.y));\n"
			"float detailA = 1.0 - smoothstep(0.11, 0.38, pdA);\n"
			"float aaA = clamp(pdA * 0.65, 0.008, 0.032);\n"
			"float2 cidA = floor(qA);\n"
			"float2 fA = frac(qA) - 0.5;\n"
			"float rndA = frac(sin(dot(cidA, float2(127.1, 311.7))) * 43758.5453);\n"
			"float dA = 1.0;\n"
			"float laneSymA = 0.0;\n"
			"float viaA = 0.0;\n"
			"if (rndA < 0.72)\n"
			"{\n"
			"    float2 fRot = (rndA < 0.36) ? fA : float2(-fA.x, fA.y);\n"
			"    float2 u1 = abs(fRot - float2(0.5, 0.5));\n"
			"    float2 u2 = abs(fRot + float2(0.5, 0.5));\n"
			"    float m1 = max(max(u1.x, u1.y), (u1.x + u1.y) * 0.70710678);\n"
			"    float m2 = max(max(u2.x, u2.y), (u2.x + u2.y) * 0.70710678);\n"
			"    float m = min(m1, m2);\n"
			"    dA = abs(abs(m - 0.50) - 0.16);\n"
			"    dA = min(dA, abs(m - 0.50));\n"
			"    laneSymA = (abs(m - 0.50) < 0.08) ? 0.0 : 0.16;\n"
			"    float dv1 = length(fRot - float2(0.14645, 0.14645));\n"
			"    float dv2 = length(fRot + float2(0.14645, 0.14645));\n"
			"    float dv = min(dv1, dv2);\n"
			"    viaA = (1.0 - smoothstep(0.012, 0.012 + aaA, abs(dv - 0.056))) * step(0.18, rndA);\n"
			"}\n"
			"else\n"
			"{\n"
			"    float ay = abs(fA.y);\n"
			"    float ax = abs(fA.x);\n"
			"    float dH = min(ay, abs(ay - 0.16));\n"
			"    float dV = min(ax, abs(ax - 0.16));\n"
			"    float hOver = step(0.50, frac(rndA * 7.3));\n"
			"    float gapH = smoothstep(0.19, 0.28, ay);\n"
			"    float gapV = smoothstep(0.19, 0.28, ax);\n"
			"    float dTop = (hOver > 0.5) ? dH : dV;\n"
			"    float dBot = (hOver > 0.5) ? lerp(1.0, dV, gapH) : lerp(1.0, dH, gapV);\n"
			"    dA = min(dTop, dBot);\n"
			"    laneSymA = (dTop <= dBot) ? ((hOver > 0.5) ? ((ay < 0.08) ? 0.0 : 0.16) : ((ax < 0.08) ? 0.0 : 0.16)) : ((hOver > 0.5) ? ((ax < 0.08) ? 0.0 : 0.16) : ((ay < 0.08) ? 0.0 : 0.16));\n"
			"    float dvC = length(fA);\n"
			"    viaA = (1.0 - smoothstep(0.012, 0.012 + aaA, abs(dvC - 0.062))) * step(0.84, rndA);\n"
			"}\n"
			"float traceA = (1.0 - smoothstep(0.020, 0.020 + aaA, dA)) * detailA;\n"
			"float glowA = exp(-dA * 18.0) * detailA;\n"
			"viaA *= detailA;\n"
			"// ===== Layer B: 底层细密子网层（同构 100% 无缝端口对齐） =====\n"
			"float2 qB = qA * 2.0 + float2(0.5, 0.5);\n"
			"float pdB = pdA * 2.0;\n"
			"float detailB = 1.0 - smoothstep(0.12, 0.42, pdB);\n"
			"float aaB = clamp(pdB * 0.70, 0.012, 0.045);\n"
			"float2 cidB = floor(qB);\n"
			"float2 fB = frac(qB) - 0.5;\n"
			"float rndB = frac(sin(dot(cidB, float2(269.5, 183.3))) * 43758.5453);\n"
			"float dB = 1.0;\n"
			"if (rndB < 0.76)\n"
			"{\n"
			"    float2 fRotB = (rndB < 0.38) ? fB : float2(-fB.x, fB.y);\n"
			"    float2 ub1 = abs(fRotB - float2(0.5, 0.5));\n"
			"    float2 ub2 = abs(fRotB + float2(0.5, 0.5));\n"
			"    float mb = min(max(max(ub1.x, ub1.y), (ub1.x + ub1.y) * 0.70710678), max(max(ub2.x, ub2.y), (ub2.x + ub2.y) * 0.70710678));\n"
			"    dB = min(abs(mb - 0.50), abs(abs(mb - 0.50) - 0.16));\n"
			"}\n"
			"else\n"
			"{\n"
			"    dB = min(min(abs(fB.y), abs(abs(fB.y) - 0.16)), min(abs(fB.x), abs(abs(fB.x) - 0.16)));\n"
			"}\n"
			"float traceB = (1.0 - smoothstep(0.018, 0.018 + aaB, dB)) * detailB;\n"
			"// ===== 100% 跨格连续流动信号脉冲波（绝不混入离散 floor 随机数） =====\n"
			"float t = Time * spd;\n"
			"float flowX = pow(0.5 + 0.5 * sin((qA.x * 1.45 - t * 1.85) + laneSymA * 6.5), 5.0);\n"
			"float flowY = pow(0.5 + 0.5 * sin((qA.y * 1.75 - qA.x * 0.65 - t * 1.45) - laneSymA * 4.8), 6.0);\n"
			"float flowDiag = pow(0.5 + 0.5 * sin(((qA.x + qA.y) * 1.15 - t * 1.20) + laneSymA * 3.5), 4.5);\n"
			"float signalPulse = saturate(flowX * 0.75 + flowY * 0.85 + flowDiag * 0.65);\n"
			"float w1 = 0.5 + 0.5 * sin(qA.x * 0.85 + qA.y * 0.95 - t * 0.42);\n"
			"float w2 = 0.5 + 0.5 * sin(qA.x * 0.55 - qA.y * 1.25 + t * 0.33 + 2.1);\n"
			"float energySwell = saturate(0.16 + pow(max(w1 * 0.55 + w2 * 0.45, 0.001), 1.9) * 0.95);\n"
			"// ===== 色彩合成：深午夜蓝基板 + 底层微网 + 高对比宝蓝/冰青白芯脉冲总线 =====\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.05, 0.16, 0.40));\n"
			"float3 deepNavy = float3(0.012, 0.028, 0.075);\n"
			"float3 subBlue = lerp(float3(0.04, 0.24, 0.62), baseCol, 0.30);\n"
			"float3 royalBlue = lerp(float3(0.05, 0.48, 1.0), baseCol, 0.45);\n"
			"float3 iceHot = float3(0.76, 0.97, 1.0);\n"
			"float baseLine = 1.0 - smoothstep(0.0, max(0.042, hDeriv * 2.0), h);\n"
			"float topLine = (1.0 - smoothstep(max(0.004, hDeriv * 0.6), max(0.018, hDeriv * 2.0), abs(h - 0.985))) * 0.68;\n"
			"float3 subRGB = subBlue * traceB * (0.28 + energySwell * 0.42);\n"
			"float3 mainRGB = royalBlue * (traceA * (0.38 + energySwell * 0.85) + glowA * (0.14 + signalPulse * 0.55) + viaA * (0.65 + energySwell * 0.75)) + iceHot * (traceA * signalPulse * 1.45 + viaA * signalPulse * 0.85);\n"
			"float farAvg = (1.0 - detailA) * (0.16 + energySwell * 0.22) * vertFade;\n"
			"float3 surfaceRGB = (deepNavy * (0.72 + bg * 0.62) + subRGB + mainRGB) * vertFade + royalBlue * farAvg;\n"
			"surfaceRGB += lerp(royalBlue, iceHot, 0.58) * (baseLine * 1.12 + topLine * 0.65);\n"
			"float alpha = saturate((lerp(0.18, 0.88, bg) + traceB * 0.22 + traceA * (0.42 + signalPulse * 0.48) + glowA * (0.10 + signalPulse * 0.26) + viaA * 0.55) * vertFade + farAvg * 0.36 + baseLine * 0.76 + topLine * 0.48);\n"
			"float3 beamAccentCol = lerp(royalBlue, iceHot, 0.28);\n"
		);
		return BuildRichMultiTonePolygonWallMaterial(AssetName, TEXT("RVD_PolygonWall_CyberPCB"), Code, 1.26f, 0.90f, 1.15f, 0.88f, 1.0f, 0.44f, 1.58f, 40.0f);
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
		TexCoord->CoordinateIndex = 0;
		UMaterialExpressionTextureCoordinate* TexCoord2 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 60);
		TexCoord2->CoordinateIndex = 2;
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
		AddCustomInput(CustomNode, TEXT("UV2"), TexCoord2);
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(CustomNode, TEXT("BaseColor"), VertColor);
		AddCustomInput(CustomNode, TEXT("TintColor"), ColorParam);
		CustomNode->Code = TEXT(
			"float hasUV2 = step(0.5, UV2.y);\n"
			"float edgeDist = (hasUV2 > 0.5) ? max(UV2.x, 0.0) : (1.0 - abs(saturate(UV.y) - 0.5) * 2.0);\n"
			"float arrowProg = (hasUV2 > 0.5) ? saturate(UV2.y - 1.0) : 0.0;\n"
			"float inArrow = smoothstep(0.02, 0.16, arrowProg);\n"
			"float v = saturate(UV.y);\n"
			"float centerDist = abs(v - 0.5) * 2.0;\n"
			"float edgeSoft = (hasUV2 > 0.5) ? smoothstep(0.0, 0.08, edgeDist) : (1.0 - smoothstep(0.84, 1.0, centerDist));\n"
			"float coreLaser = 1.0 - smoothstep(0.08, 0.24, centerDist);\n"
			"float sideRails = (hasUV2 > 0.5)\n"
			"    ? ((1.0 - smoothstep(0.035, 0.10, abs(edgeDist - 0.14))) * 0.88)\n"
			"    : ((1.0 - smoothstep(0.04, 0.11, abs(centerDist - 0.78))) * 0.82);\n"
			"float arrowCore = smoothstep(0.24, 0.72, edgeDist) * (0.75 + 0.45 * arrowProg);\n"
			"float effCore = lerp(coreLaser, saturate(max(coreLaser * 0.45, arrowCore)), inArrow);\n"
			"float uScaled = UV.x * max(ScaleUV, 0.1);\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.45, uDeriv);\n"
			"float pulsePhase = frac(uScaled - Time * AnimSpeed);\n"
			"float pulseNode = smoothstep(0.0, 0.14, pulsePhase) * (1.0 - smoothstep(0.14, 0.42, pulsePhase)) * detailW;\n"
			"float arrowWave = 0.5 + 0.5 * sin(arrowProg * 4.5 - Time * AnimSpeed * 4.8);\n"
			"float effPulse = lerp(pulseNode, arrowWave * 0.65, inArrow);\n"
			"float3 baseCol = BaseColor.rgb * TintColor.rgb;\n"
			"float3 hotCore = lerp(baseCol, float3(0.88, 0.98, 1.0), 0.76);\n"
			"float hiMask = saturate(effCore * (0.65 + effPulse * 0.35) + sideRails * 0.68);\n"
			"float3 outRGB = lerp(baseCol * 0.82, hotCore, hiMask) * (1.0 + inArrow * sideRails * 0.22);\n"
			"float alpha = saturate((0.24 + effCore * 0.72 + sideRails * 0.68 + effPulse * effCore * 0.25) * edgeSoft);\n"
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
		TexCoord->CoordinateIndex = 0;
		UMaterialExpressionTextureCoordinate* TexCoord2 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -940, 60);
		TexCoord2->CoordinateIndex = 2;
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
		AddCustomInput(CustomNode, TEXT("UV2"), TexCoord2);
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(CustomNode, TEXT("BaseColor"), VertColor);
		AddCustomInput(CustomNode, TEXT("TintColor"), ColorParam);
		CustomNode->Code = TEXT(
			"float hasUV2 = step(0.5, UV2.y);\n"
			"float edgeDist = (hasUV2 > 0.5) ? max(UV2.x, 0.0) : (1.0 - abs(saturate(UV.y) - 0.5) * 2.0);\n"
			"float arrowProg = (hasUV2 > 0.5) ? saturate(UV2.y - 1.0) : 0.0;\n"
			"float inArrow = smoothstep(0.02, 0.16, arrowProg);\n"
			"float v = saturate(UV.y);\n"
			"float centerDist = abs(v - 0.5) * 2.0;\n"
			"float edgeClip = (hasUV2 > 0.5) ? smoothstep(0.0, 0.06, edgeDist) : (1.0 - smoothstep(0.90, 1.0, centerDist));\n"
			"float borderRim = (hasUV2 > 0.5)\n"
			"    ? ((1.0 - smoothstep(0.03, 0.11, abs(edgeDist - 0.11))) * 0.92)\n"
			"    : ((1.0 - smoothstep(0.03, 0.09, abs(centerDist - 0.86))) * 0.9);\n"
			"float uScaled = UV.x * 1.45 * max(ScaleUV, 0.1);\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.44, uDeriv);\n"
			"float chevPhase = frac(uScaled + centerDist * 0.36 - Time * AnimSpeed);\n"
			"float bar1 = smoothstep(0.06, 0.13, chevPhase) * (1.0 - smoothstep(0.28, 0.35, chevPhase));\n"
			"float bar2 = smoothstep(0.46, 0.53, chevPhase) * (1.0 - smoothstep(0.68, 0.75, chevPhase));\n"
			"float chev = lerp(0.45, saturate(bar1 + bar2), detailW);\n"
			"float arrowPulseFill = 0.58 + 0.34 * (0.5 + 0.5 * sin(arrowProg * 4.0 - Time * AnimSpeed * 4.2));\n"
			"float effChev = lerp(chev, arrowPulseFill, inArrow);\n"
			"float3 baseCol = BaseColor.rgb * TintColor.rgb;\n"
			"float3 darkCol = baseCol * 0.35;\n"
			"float3 hiCol = lerp(baseCol, float3(1.0, 0.94, 0.76), 0.48);\n"
			"float3 outRGB = lerp(darkCol, hiCol, saturate(effChev + borderRim * 0.88));\n"
			"float alpha = saturate((0.46 + effChev * 0.46 + borderRim * 0.52) * edgeClip);\n"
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
	 * 13.1) 通用 PathTracer 风格条带材质构建工厂：
	 * 统一接入 UV0（弧长平铺）、UV1（X=路径归一化进度[0,1] 支持起止渐隐与彗星巡航；Y=距最近真实拐角物理距离 cm）、
	 * Time、PatternMode、DashRatio、EndFadeRatio、NodeRadiusCm，并包裹 EyeAdaptationInverse 稳曝光。
	 */
	static bool BuildProceduralPathTracerRibbonMaterial(
		const FString& AssetName,
		const FString& CustomDesc,
		const TCHAR* HlslCode,
		const float DefaultEmissive = 1.15f,
		const float DefaultOpacity = 0.92f,
		const float DefaultAnimSpeed = 0.75f,
		const float DefaultScaleUV = 1.0f,
		const float DefaultPatternMode = 0.0f,
		const float DefaultDashRatio = 0.52f,
		const float DefaultEndFadeRatio = 0.0f,
		const float DefaultNodeRadiusCm = 36.0f,
		const bool bBindCapMarks = false,
		const bool bBindUV2 = false)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord0 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -960, -60);
		TexCoord0->CoordinateIndex = 0;
		UMaterialExpressionTextureCoordinate* TexCoord1 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -960, 30);
		TexCoord1->CoordinateIndex = 1;
		UMaterialExpressionTextureCoordinate* TexCoord2 = bBindUV2
			? AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -960, 75)
			: nullptr;
		if (TexCoord2)
		{
			TexCoord2->CoordinateIndex = 2;
		}
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -960, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -340);

		UMaterialExpressionVectorParameter* TintColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -200);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), DefaultEmissive, -700, -40);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), DefaultOpacity, -700, 50);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), DefaultAnimSpeed, -700, 140);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), DefaultScaleUV, -700, 230);
		UMaterialExpressionScalarParameter* PatternModeParam = AddScalarParam(Mat, TEXT("PatternMode"), DefaultPatternMode, -700, 320);
		UMaterialExpressionScalarParameter* DashRatioParam = AddScalarParam(Mat, TEXT("DashRatio"), DefaultDashRatio, -700, 410);
		UMaterialExpressionScalarParameter* EndFadeRatioParam = AddScalarParam(Mat, TEXT("EndFadeRatio"), DefaultEndFadeRatio, -700, 500);
		UMaterialExpressionScalarParameter* NodeRadiusParam = AddScalarParam(Mat, TEXT("NodeRadiusCm"), DefaultNodeRadiusCm, -700, 590);
		UMaterialExpressionScalarParameter* CapMarksParam = bBindCapMarks
			? AddScalarParam(Mat, TEXT("CapMarks"), 0.0f, -700, 680)
			: nullptr;

		UMaterialExpressionCustom* CustomNode = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		CustomNode->Description = CustomDesc;
		CustomNode->OutputType = CMOT_Float4;
		CustomNode->Inputs.Empty();
		AddCustomInput(CustomNode, TEXT("UV"), TexCoord0);
		AddCustomInput(CustomNode, TEXT("UV1"), TexCoord1);
		if (TexCoord2)
		{
			AddCustomInput(CustomNode, TEXT("UV2"), TexCoord2);
		}
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(CustomNode, TEXT("PatternMode"), PatternModeParam);
		AddCustomInput(CustomNode, TEXT("DashRatio"), DashRatioParam);
		AddCustomInput(CustomNode, TEXT("EndFadeRatio"), EndFadeRatioParam);
		AddCustomInput(CustomNode, TEXT("NodeRadiusCm"), NodeRadiusParam);
		if (CapMarksParam)
		{
			AddCustomInput(CustomNode, TEXT("CapMarks"), CapMarksParam);
		}
		AddCustomInput(CustomNode, TEXT("BaseColor"), VertColor);
		AddCustomInput(CustomNode, TEXT("TintColor"), TintColorParam);
		CustomNode->Code = HlslCode;

		UMaterialExpressionComponentMask* RGBMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 40);
		RGBMask->R = 1; RGBMask->G = 1; RGBMask->B = 1; RGBMask->A = 0;
		RGBMask->Input.Connect(0, CustomNode);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 0; AlphaMask->B = 0; AlphaMask->A = 1;
		AlphaMask->Input.Connect(0, CustomNode);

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
	 * 13.2) PathTracer 条带 4 — 霓虹高能白芯发光管（M_RVD_Ribbon_NeonGlow）：
	 * 高能过曝纯白细芯 + 指数平滑彩色霓虹外光晕 + 可选柔呼吸脉冲与起止渐隐（适配尖折/斜切/圆角/洋红高能带）。
	 */
	static bool BuildRibbonNeonGlowMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float hasUV2 = step(0.5, UV2.y);\n"
			"float edgeDist = (hasUV2 > 0.5) ? max(UV2.x, 0.0) : (1.0 - abs(saturate(UV.y) - 0.5) * 2.0);\n"
			"float centerDist = (hasUV2 > 0.5) ? saturate(1.0 - edgeDist) : (abs(saturate(UV.y) - 0.5) * 2.0);\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float core = 1.0 - smoothstep(0.08, 0.30, centerDist);\n"
			"float innerGlow = exp(-centerDist * 2.55) * (1.0 - smoothstep(0.76, 1.0, centerDist));\n"
			"float outerAura = exp(-centerDist * 1.45) * (1.0 - smoothstep(0.55, 1.0, centerDist)) * 0.42;\n"
			"float uScaled = UV.x * max(ScaleUV, 0.1);\n"
			"float pulseAct = step(0.01, abs(AnimSpeed));\n"
			"float breath = 1.0 + 0.14 * sin(uScaled * 2.6 - Time * AnimSpeed * 2.4) * pulseAct;\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotCore = lerp(baseCol, float3(1.0, 0.99, 0.98), 0.90);\n"
			"float3 outRGB = lerp(baseCol * 1.15, hotCore, saturate(core * 0.92 + innerGlow * 0.15)) * (0.95 + core * 1.45) * breath;\n"
			"float alpha = saturate((core * 0.96 + innerGlow * 0.72 + outerAura) * endFade);\n"
			"return float4(outRGB, alpha);\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_NeonGlowCore"), Code, 1.32f, 0.94f, 0.65f, 1.0f, 0.0f, 0.52f, 0.0f, 36.0f, false, true);
	}

	/**
	 * 13.3) PathTracer 条带 5 — 彗星能量脉冲巡航线（M_RVD_Ribbon_CometPulse）：
	 * 精致纤细高能导航底丝 + 基于 UV1.x 全路径进度高速单向掠过的耀眼白青彗星光团与长衰减尾焰。
	 */
	static bool BuildRibbonCometPulseMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float centerDist = abs(saturate(UV.y) - 0.5) * 2.0;\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float wireCore = 1.0 - smoothstep(0.04, 0.16, centerDist);\n"
			"float wireHalo = exp(-centerDist * 4.2) * (1.0 - smoothstep(0.60, 0.98, centerDist)) * 0.42;\n"
			"float uTicks = UV.x * 5.0 * max(ScaleUV, 0.2);\n"
			"float tickFilter = 1.0 - smoothstep(0.18, 0.50, fwidth(uTicks));\n"
			"float microBead = (0.78 + 0.22 * cos(uTicks * 6.28318)) * tickFilter + (1.0 - tickFilter);\n"
			"float speed = (abs(AnimSpeed) > 0.01) ? AnimSpeed : 0.65;\n"
			"float head1 = frac(Time * speed * 0.42);\n"
			"float behind1 = frac(head1 - prog);\n"
			"float headBurst1 = exp(-behind1 * 24.0) * smoothstep(0.0, 0.012, behind1) * (1.0 - smoothstep(0.12, 0.88, centerDist));\n"
			"float tail1 = exp(-behind1 * 5.8) * (1.0 - smoothstep(0.55, 0.95, behind1)) * (1.0 - smoothstep(0.08, 0.46, centerDist));\n"
			"float head2 = frac(head1 + 0.5);\n"
			"float behind2 = frac(head2 - prog);\n"
			"float headBurst2 = exp(-behind2 * 28.0) * smoothstep(0.0, 0.012, behind2) * (1.0 - smoothstep(0.10, 0.68, centerDist)) * 0.72;\n"
			"float tail2 = exp(-behind2 * 7.5) * (1.0 - smoothstep(0.45, 0.90, behind2)) * (1.0 - smoothstep(0.06, 0.36, centerDist)) * 0.55;\n"
			"float cometCore = saturate(headBurst1 + headBurst2);\n"
			"float cometTail = saturate(tail1 + tail2);\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotWhite = lerp(baseCol, float3(0.96, 0.995, 1.0), 0.92);\n"
			"float lum = 0.82 * microBead + wireCore * 0.55 + cometTail * 1.10 + cometCore * 2.15;\n"
			"float whiteMix = saturate(wireCore * 0.42 + cometTail * 0.55 + cometCore * 0.95);\n"
			"float3 outRGB = lerp(baseCol, hotWhite, whiteMix) * lum;\n"
			"float alpha = saturate((wireCore * 0.85 * microBead + wireHalo + cometTail * 0.78 + cometCore * 0.96) * endFade);\n"
			"return float4(outRGB, alpha);\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_CometEnergyPulse"), Code, 1.25f, 0.94f, 0.85f, 1.0f, 0.0f, 0.52f, 0.0f, 36.0f);
	}

	/**
	 * 13.4) PathTracer 条带 6 — 拐点信标串联折线（M_RVD_Ribbon_CornerNodes）：
	 * 参考 PathTracer CornerPointsWithLine：纯单层 UV1.y 物理距离在真实拐角与起止点绘出高亮空心圆环+发光圆心，节点间细亮电子线串联。
	 */
	static bool BuildRibbonCornerNodesMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float centerDist = abs(saturate(UV.y) - 0.5) * 2.0;\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float dNode = max(UV1.y, 0.0);\n"
			"float nodeR = max(NodeRadiusCm, 8.0);\n"
			"float r = dNode / nodeR;\n"
			"float rAA = max(fwidth(r) * 1.15, 0.035);\n"
			"float nodeCore = 1.0 - smoothstep(0.32 - rAA, 0.32 + rAA, r);\n"
			"float nodeRing = 1.0 - smoothstep(0.11, 0.11 + rAA * 1.6, abs(r - 0.78));\n"
			"float nodeAura = exp(-r * 1.75) * (1.0 - smoothstep(0.85, 1.55, r)) * 0.48;\n"
			"float nodeBreath = 0.88 + 0.12 * sin(Time * max(abs(AnimSpeed), 0.5) * 3.2);\n"
			"float outsideRing = smoothstep(0.76, 0.96, r);\n"
			"float wireLine = (1.0 - smoothstep(0.045, 0.16, centerDist)) * outsideRing;\n"
			"float wireHalo = exp(-centerDist * 4.5) * outsideRing * 0.32;\n"
			"float uFlow = UV.x * 2.0 * max(ScaleUV, 0.2) - Time * AnimSpeed;\n"
			"float wireDetail = 1.0 - smoothstep(0.16, 0.48, fwidth(uFlow));\n"
			"float pulsePhase = frac(uFlow);\n"
			"float wirePulse = smoothstep(0.0, 0.16, pulsePhase) * (1.0 - smoothstep(0.16, 0.46, pulsePhase)) * wireDetail;\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotWhite = lerp(baseCol, float3(0.95, 0.995, 1.0), 0.88);\n"
			"float nodeHit = saturate(nodeCore + nodeRing * 0.95);\n"
			"float lum = 0.82 + wirePulse * wireLine * 0.75 + nodeHit * 1.35 * nodeBreath;\n"
			"float whiteMix = saturate(wireLine * 0.38 + wirePulse * wireLine * 0.45 + nodeCore * 0.92 + nodeRing * 0.76);\n"
			"float3 outRGB = lerp(baseCol, hotWhite, whiteMix) * lum;\n"
			"float alpha = saturate((wireLine * 0.86 + wireHalo + nodeCore * 0.96 + nodeRing * 0.92 + nodeAura) * endFade);\n"
			"return float4(outRGB, alpha);\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_CornerNodesConnector"), Code, 1.22f, 0.94f, 0.75f, 1.0f, 0.0f, 0.52f, 0.0f, 36.0f);
	}

	/**
	 * 13.5) PathTracer 条带 7 — 战术长短点划线（M_RVD_Ribbon_DashDot）：
	 * 经典工程/战术长胶囊划线 + 饱满发光圆点交替流动（— · — ·），抗锯齿且自带 fwidth 远景滤波。
	 */
	static bool BuildRibbonDashDotMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float uScaled = UV.x * 1.55 * max(ScaleUV, 0.15);\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.44, uDeriv);\n"
			"float u = frac(uScaled - Time * AnimSpeed);\n"
			"float v = (saturate(UV.y) - 0.5) * 2.0;\n"
			"float aa = max(max(uDeriv, fwidth(v)) * 0.9, 0.025);\n"
			"float dashHalf = lerp(0.15, 0.26, clamp(DashRatio, 0.15, 0.88));\n"
			"float2 pDash = float2(max(abs(u - 0.32) - dashHalf, 0.0) * 2.2, v * 0.95);\n"
			"float dDash = length(pDash) - 0.24;\n"
			"float dashMask = 1.0 - smoothstep(-aa, aa, dDash);\n"
			"float2 pDot = float2((u - 0.80) * 2.2, v * 0.95);\n"
			"float dDot = length(pDot) - 0.24;\n"
			"float dotMask = 1.0 - smoothstep(-aa, aa, dDot);\n"
			"float shapeMask = saturate(dashMask + dotMask);\n"
			"float halo = (exp(-max(dDash, 0.0) * 4.5) + exp(-max(dDot, 0.0) * 4.5)) * 0.36 * (1.0 - smoothstep(0.75, 1.0, abs(v)));\n"
			"float hasUV2 = step(0.5, UV2.y);\n"
			"float edgeDist = (hasUV2 > 0.5) ? max(UV2.x, 0.0) : (1.0 - abs(saturate(UV.y) - 0.5) * 2.0);\n"
			"float arrowProg = (hasUV2 > 0.5) ? saturate(UV2.y - 1.0) : 0.0;\n"
			"float inArrow = smoothstep(0.02, 0.16, arrowProg);\n"
			"float farBand = (1.0 - smoothstep(0.18, 0.45, abs(v))) * 0.58;\n"
			"float finalMask = lerp(farBand, saturate(shapeMask + halo), detailW);\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotCore = lerp(baseCol, float3(1.0, 0.98, 0.94), 0.78);\n"
			"float3 outRGB = lerp(baseCol, hotCore, saturate(shapeMask * 0.65 * detailW + 0.15)) * (0.95 + shapeMask * 0.55 * detailW);\n"
			"if (inArrow > 0.01)\n"
			"{\n"
			"    float fwE = max(fwidth(edgeDist), 0.006);\n"
			"    float aFeather = smoothstep(0.0, max(0.06, fwE * 1.4), edgeDist);\n"
			"    float aRim = (1.0 - smoothstep(0.10, 0.24 + fwE, edgeDist)) * aFeather;\n"
			"    float aFill = smoothstep(0.12, 0.34, edgeDist) * (0.48 + 0.22 * (0.5 + 0.5 * sin(arrowProg * 4.0 - Time * AnimSpeed * 4.2)));\n"
			"    float aMask = saturate(max(aRim, aFill));\n"
			"    float3 aRGB = lerp(baseCol, hotCore, saturate(aRim * 0.86 + aFill * 0.22)) * (0.98 + aRim * 0.42);\n"
			"    outRGB = lerp(outRGB, aRGB, inArrow);\n"
			"    finalMask = lerp(finalMask, aMask, inArrow);\n"
			"}\n"
			"return float4(outRGB, saturate(finalMask * endFade));\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_DashDotTactical"), Code, 1.20f, 0.94f, 0.55f, 1.0f, 0.0f, 0.55f, 0.0f, 36.0f, false, true);
	}

	/**
	 * 13.6) PathTracer 条带 8 — 空心几何符号阵列线（M_RVD_Ribbon_SymbolArray）：
	 * PatternMode 0=空心圆环○ / 1=空心菱形◇ / 2=空心方框□ / 3=发光圆珠链●（DotWay），100% 复刻 PathTracer 右侧符号轨迹阵列。
	 */
	static bool BuildRibbonSymbolArrayMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float uScaled = UV.x * 2.6 * max(ScaleUV, 0.15);\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailW = 1.0 - smoothstep(0.16, 0.48, uDeriv);\n"
			"float2 p = float2(frac(uScaled - Time * AnimSpeed) - 0.5, saturate(UV.y) - 0.5) * 2.0;\n"
			"float aa = max(max(uDeriv, fwidth(p.y)) * 0.95, 0.032);\n"
			"float pMode = floor(PatternMode + 0.5);\n"
			"float sizeR = lerp(0.42, 0.62, clamp(DashRatio, 0.15, 0.88));\n"
			"float stroke = 0.11;\n"
			"float d = 1.0;\n"
			"if (pMode < 0.5)\n"
			"{\n"
			"    d = abs(length(p) - sizeR * 0.86) - stroke;\n"
			"}\n"
			"else if (pMode < 1.5)\n"
			"{\n"
			"    d = abs((abs(p.x) + abs(p.y)) - sizeR * 1.12) - stroke * 1.15;\n"
			"}\n"
			"else if (pMode < 2.5)\n"
			"{\n"
			"    d = abs(max(abs(p.x), abs(p.y)) - sizeR * 0.82) - stroke;\n"
			"}\n"
			"else\n"
			"{\n"
			"    d = length(p) - sizeR * 0.72;\n"
			"}\n"
			"float symMask = 1.0 - smoothstep(-aa, aa, d);\n"
			"float symHalo = exp(-max(d, 0.0) * 4.8) * 0.36 * (1.0 - smoothstep(0.76, 1.0, abs(p.y)));\n"
			"float farBand = (1.0 - smoothstep(0.30, 0.75, abs(p.y))) * 0.45;\n"
			"float finalMask = lerp(farBand, saturate(symMask + symHalo), detailW);\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotCore = lerp(baseCol, float3(1.0, 0.98, 0.92), 0.80);\n"
			"float3 outRGB = lerp(baseCol, hotCore, saturate(symMask * 0.68 * detailW + 0.14)) * (0.95 + symMask * 0.62 * detailW);\n"
			"return float4(outRGB, saturate(finalMask * endFade));\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_HollowSymbolArray"), Code, 1.24f, 0.95f, 0.50f, 1.0f, 0.0f, 0.55f, 0.0f, 36.0f);
	}

	/**
	 * 13.7) PathTracer 条带 9 — 纤细战术小箭头阵列（M_RVD_Ribbon_SlimArrow）：
	 * PatternMode 0=带箭杆纤细矢量箭头 → → →；PatternMode >=1=紧凑密集迷你双 V 箭头 » » »。
	 */
	static bool BuildRibbonSlimArrowMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float uScaled = UV.x * 2.4 * max(ScaleUV, 0.15);\n"
			"float uDeriv = fwidth(uScaled);\n"
			"float detailW = 1.0 - smoothstep(0.16, 0.48, uDeriv);\n"
			"float2 p = float2(frac(uScaled - Time * AnimSpeed) - 0.5, saturate(UV.y) - 0.5) * 2.0;\n"
			"float aa = max(max(uDeriv, fwidth(p.y)) * 0.95, 0.030);\n"
			"float pMode = floor(PatternMode + 0.5);\n"
			"float d = 1.0;\n"
			"if (pMode < 0.5)\n"
			"{\n"
			"    float dShaft = length(float2(max(abs(p.x + 0.08) - 0.44, 0.0), p.y)) - 0.085;\n"
			"    float2 q = float2(p.x, abs(p.y));\n"
			"    float2 a = float2(0.44, 0.0);\n"
			"    float2 b = float2(0.02, 0.42);\n"
			"    float2 ab = b - a;\n"
			"    float hProj = saturate(dot(q - a, ab) / dot(ab, ab));\n"
			"    float dHead = length(q - (a + ab * hProj)) - 0.088;\n"
			"    d = min(dShaft, dHead);\n"
			"}\n"
			"else\n"
			"{\n"
			"    float2 q1 = float2(p.x, abs(p.y));\n"
			"    float2 a1 = float2(0.46, 0.0); float2 b1 = float2(-0.02, 0.48);\n"
			"    float2 ab1 = b1 - a1;\n"
			"    float d1 = length(q1 - (a1 + ab1 * saturate(dot(q1 - a1, ab1) / dot(ab1, ab1)))) - 0.095;\n"
			"    float2 a2 = float2(-0.02, 0.0); float2 b2 = float2(-0.50, 0.48);\n"
			"    float2 ab2 = b2 - a2;\n"
			"    float d2 = length(q1 - (a2 + ab2 * saturate(dot(q1 - a2, ab2) / dot(ab2, ab2)))) - 0.095;\n"
			"    d = min(d1, d2);\n"
			"}\n"
			"float arrowMask = 1.0 - smoothstep(-aa, aa, d);\n"
			"float arrowHalo = exp(-max(d, 0.0) * 5.0) * 0.36 * (1.0 - smoothstep(0.75, 1.0, abs(p.y)));\n"
			"float farBand = (1.0 - smoothstep(0.24, 0.66, abs(p.y))) * 0.48;\n"
			"float finalMask = lerp(farBand, saturate(arrowMask + arrowHalo), detailW);\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotCore = lerp(baseCol, float3(1.0, 0.99, 0.95), 0.82);\n"
			"float3 outRGB = lerp(baseCol, hotCore, saturate(arrowMask * 0.72 * detailW + 0.14)) * (0.95 + arrowMask * 0.65 * detailW);\n"
			"return float4(outRGB, saturate(finalMask * endFade));\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_SlimArrowTrail"), Code, 1.24f, 0.95f, 0.62f, 1.0f, 0.0f, 0.55f, 0.0f, 36.0f);
	}

	/**
	 * 13.8) Simple Path Tracer 条带 10 — 空心双边轮廓线（M_RVD_Ribbon_HollowOutline）：
	 * 复刻空心双轨线体：左右精准高亮边轨 + 极清透中空玻璃内腔 + 起止端封口横条 + 可选中心虚线流光（PatternMode >= 1）。
	 * 完美继承顶点多停点彩虹/语义渐变色，适配燕尾端箭头与任意拐角无折叠重构。
	 */
	static bool BuildRibbonHollowOutlineMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float hasUV2 = step(0.5, UV2.y);\n"
			"float edgeDist = max(UV2.x, 0.0);\n"
			"float arrowProg = (hasUV2 > 0.5) ? saturate(UV2.y - 1.0) : 0.0;\n"
			"float v = saturate(UV.y);\n"
			"float dEdge = abs(v - 0.5);\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float fwV = max(fwidth(v), 0.004);\n"
			"float fwU = max(fwidth(UV.x), 0.004);\n"
			"float detailW = 1.0 - smoothstep(0.14, 0.45, fwV);\n"
			"float uScaled = UV.x * max(ScaleUV, 0.1);\n"
			"float pulseWave = 0.85 + 0.32 * pow(0.5 + 0.5 * sin(uScaled * 4.2 - Time * AnimSpeed * 4.5), 3.0);\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotCore = lerp(baseCol, float3(1.0, 0.99, 0.97), 0.80);\n"
			"float outlineFinal = 0.0;\n"
			"float hollowFill = 0.0;\n"
			"float coreHit = 0.0;\n"
			"float dashHit = 0.0;\n"
			"if (hasUV2 > 0.5)\n"
			"{\n"
			"    // 真实外轮廓 SDF 一笔闭环：起点封口 / 两侧轨 / 圆角与尖折 / 燕尾凹槽 / 双翼斜边与箭尖全部等宽锐利发光！\n"
			"    float fwE = max(fwidth(edgeDist), 0.006);\n"
			"    float outlineCore = 1.0 - smoothstep(0.095, 0.095 + fwE * 1.55, edgeDist);\n"
			"    float outlineGlow = exp(-max(edgeDist - 0.075, 0.0) * 7.8) * 0.40;\n"
			"    float inArrow = smoothstep(0.02, 0.16, arrowProg);\n"
			"    float innerGlass = smoothstep(0.09, 0.20, edgeDist) * (0.14 + inArrow * 0.12);\n"
			"    if (PatternMode >= 0.5)\n"
			"    {\n"
			"        float uDash = frac(uScaled * 1.4 - Time * AnimSpeed * 0.7);\n"
			"        float dc = clamp(DashRatio, 0.15, 0.85);\n"
			"        float seg = smoothstep(0.0, 0.06, uDash) * (1.0 - smoothstep(dc - 0.06, dc, uDash));\n"
			"        float cLine = 1.0 - smoothstep(0.045, 0.045 + fwV * 1.5, dEdge);\n"
			"        float arrowFade = 1.0 - smoothstep(0.0, 0.22, arrowProg);\n"
			"        dashHit = seg * cLine * 0.82 * arrowFade;\n"
			"    }\n"
			"    coreHit = outlineCore;\n"
			"    hollowFill = innerGlass;\n"
			"    outlineFinal = saturate(outlineCore + outlineGlow + dashHit);\n"
			"}\n"
			"else\n"
			"{\n"
			"    // 兼容未写入 UV2 的老网格或立式丝带\n"
			"    float railDist = abs(dEdge - 0.435);\n"
			"    float railCore = 1.0 - smoothstep(0.052, 0.052 + fwV * 1.4, railDist);\n"
			"    float railGlow = exp(-railDist * 13.0) * 0.52;\n"
			"    float innerMask = 1.0 - smoothstep(0.38, 0.44, dEdge);\n"
			"    float totalTiles = (prog > 0.002) ? (UV.x / prog) : max(UV.x, 1.0);\n"
			"    float uFromStart = UV.x;\n"
			"    float uFromEnd = max(0.0, (1.0 - prog) * totalTiles);\n"
			"    float endCapStart = (1.0 - smoothstep(0.028, 0.028 + fwU * 1.5, uFromStart)) * (1.0 - smoothstep(0.46, 0.50, dEdge));\n"
			"    float endCapEnd = (1.0 - smoothstep(0.028, 0.028 + fwU * 1.5, uFromEnd)) * (1.0 - smoothstep(0.46, 0.50, dEdge));\n"
			"    coreHit = max(railCore, max(endCapStart, endCapEnd));\n"
			"    if (PatternMode >= 0.5)\n"
			"    {\n"
			"        float uDash = frac(uScaled * 1.4 - Time * AnimSpeed * 0.7);\n"
			"        float dc = clamp(DashRatio, 0.15, 0.85);\n"
			"        float seg = smoothstep(0.0, 0.06, uDash) * (1.0 - smoothstep(dc - 0.06, dc, uDash));\n"
			"        float cLine = 1.0 - smoothstep(0.045, 0.045 + fwV * 1.5, dEdge);\n"
			"        dashHit = seg * cLine * 0.82;\n"
			"    }\n"
			"    hollowFill = innerMask * 0.13;\n"
			"    outlineFinal = saturate(coreHit + railGlow + dashHit);\n"
			"}\n"
			"float farBand = (1.0 - smoothstep(0.32, 0.48, dEdge)) * 0.55;\n"
			"float alpha = saturate(lerp(farBand, saturate(outlineFinal + hollowFill), detailW) * endFade);\n"
			"float3 outRGB = lerp(baseCol, hotCore, saturate(coreHit * 0.78 + dashHit * 0.35)) * (0.92 + coreHit * 0.62) * pulseWave;\n"
			"return float4(outRGB, alpha);\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_HollowOutline"), Code, 1.28f, 0.95f, 0.55f, 1.0f, 0.0f, 0.52f, 0.0f, 36.0f, true, true);
	}

	/**
	 * 13.9) Simple Path Tracer 条带 11 — 单 Pass 深度遮挡自动变色/变虚线（M_RVD_Ribbon_OccludedXRay）：
	 * 开启 bDisableDepthTest + 实时对比 SceneDepth 与 PixelDepth：
	 * - 前景无遮挡部分：呈现高能白芯实线带（BaseColor * TintColor）；
	 * - 被建筑/柱体/地形遮挡部分：在单次 DrawCall 内自动切换为高辨识度流动圆头虚线（OccludedColor），绝不额外多画第二层几何！
	 */
	static bool BuildRibbonOccludedXRayMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;
		Mat->bDisableDepthTest = true;

		UMaterialExpressionTextureCoordinate* TexCoord0 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -980, -100);
		TexCoord0->CoordinateIndex = 0;
		UMaterialExpressionTextureCoordinate* TexCoord1 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -980, -10);
		TexCoord1->CoordinateIndex = 1;
		UMaterialExpressionTextureCoordinate* TexCoord2 = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -980, 35);
		TexCoord2->CoordinateIndex = 2;
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -980, 80);
		// UE 5.3 中 UMaterialExpressionSceneDepth 未标 ENGINE_API/MinimalAPI，通过 UClass 反射安全创建原生节点避免 LNK2019
		UClass* SceneDepthClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionSceneDepth"));
		UMaterialExpression* SceneDepthNode = SceneDepthClass ? NewObject<UMaterialExpression>(Mat, SceneDepthClass) : nullptr;
		if (!SceneDepthNode)
		{
			UE_LOG(LogRVDMaterialBuilder, Error, TEXT("[RVDMatBuilder] 无法通过反射创建 MaterialExpressionSceneDepth 节点！"));
			return false;
		}
		SceneDepthNode->MaterialExpressionEditorX = -980;
		SceneDepthNode->MaterialExpressionEditorY = 180;
		Mat->GetExpressionCollection().AddExpression(SceneDepthNode);
		UMaterialExpressionPixelDepth* PixelDepthNode = AddExpr<UMaterialExpressionPixelDepth>(Mat, -980, 270);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -340);

		UMaterialExpressionVectorParameter* TintColorParam = AddVectorParam(Mat, TEXT("TintColor"), FLinearColor::White, -700, -200);
		UMaterialExpressionVectorParameter* OccludedColorParam = AddVectorParam(Mat, TEXT("OccludedColor"), FLinearColor(0.14f, 0.96f, 0.42f, 1.0f), -700, -80);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.28f, -700, 40);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.95f, -700, 130);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 0.65f, -700, 220);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 310);
		UMaterialExpressionScalarParameter* PatternModeParam = AddScalarParam(Mat, TEXT("PatternMode"), 0.0f, -700, 400);
		UMaterialExpressionScalarParameter* DashRatioParam = AddScalarParam(Mat, TEXT("DashRatio"), 0.50f, -700, 490);
		UMaterialExpressionScalarParameter* EndFadeRatioParam = AddScalarParam(Mat, TEXT("EndFadeRatio"), 0.0f, -700, 580);
		UMaterialExpressionScalarParameter* NodeRadiusParam = AddScalarParam(Mat, TEXT("NodeRadiusCm"), 36.0f, -700, 670);
		UMaterialExpressionScalarParameter* CapMarksParam = AddScalarParam(Mat, TEXT("CapMarks"), 0.0f, -700, 760);

		UMaterialExpressionCustom* CustomNode = AddExpr<UMaterialExpressionCustom>(Mat, -360, 140);
		CustomNode->Description = TEXT("RVD_Ribbon_OccludedXRayDepthSwitch");
		CustomNode->OutputType = CMOT_Float4;
		CustomNode->Inputs.Empty();
		AddCustomInput(CustomNode, TEXT("UV"), TexCoord0);
		AddCustomInput(CustomNode, TEXT("UV1"), TexCoord1);
		AddCustomInput(CustomNode, TEXT("UV2"), TexCoord2);
		AddCustomInput(CustomNode, TEXT("Time"), TimeNode);
		AddCustomInput(CustomNode, TEXT("SceneD"), SceneDepthNode);
		AddCustomInput(CustomNode, TEXT("PixelD"), PixelDepthNode);
		AddCustomInput(CustomNode, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(CustomNode, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(CustomNode, TEXT("PatternMode"), PatternModeParam);
		AddCustomInput(CustomNode, TEXT("DashRatio"), DashRatioParam);
		AddCustomInput(CustomNode, TEXT("EndFadeRatio"), EndFadeRatioParam);
		AddCustomInput(CustomNode, TEXT("NodeRadiusCm"), NodeRadiusParam);
		AddCustomInput(CustomNode, TEXT("CapMarks"), CapMarksParam);
		AddCustomInput(CustomNode, TEXT("BaseColor"), VertColor);
		AddCustomInput(CustomNode, TEXT("TintColor"), TintColorParam);
		AddCustomInput(CustomNode, TEXT("OccludedColor"), OccludedColorParam);
		CustomNode->Code = TEXT(
			"float hasUV2 = step(0.5, UV2.y);\n"
			"float edgeDist = (hasUV2 > 0.5) ? max(UV2.x, 0.0) : (1.0 - abs(saturate(UV.y) - 0.5) * 2.0);\n"
			"float arrowProg = (hasUV2 > 0.5) ? saturate(UV2.y - 1.0) : 0.0;\n"
			"float inArrow = smoothstep(0.02, 0.16, arrowProg);\n"
			"float v = saturate(UV.y);\n"
			"float centerDist = (hasUV2 > 0.5) ? saturate(1.0 - edgeDist) : (abs(v - 0.5) * 2.0);\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float depthDiff = PixelD - SceneD;\n"
			"float isOccluded = smoothstep(8.0, 26.0, depthDiff);\n"
			"float uScaled = UV.x * max(ScaleUV, 0.1);\n"
			"float fwU = max(fwidth(uScaled), 0.004);\n"
			"float fwV = max(fwidth(v), 0.004);\n"
			"float detailW = 1.0 - smoothstep(0.18, 0.55, fwU);\n"
			"float visCore = 1.0 - smoothstep(0.24, 0.58, centerDist);\n"
			"float visEdge = (hasUV2 > 0.5)\n"
			"    ? ((1.0 - smoothstep(0.04, 0.14, abs(edgeDist - 0.14))) * 0.68)\n"
			"    : ((1.0 - smoothstep(0.05, 0.14, abs(centerDist - 0.72))) * 0.55);\n"
			"float visHalo = exp(-centerDist * 2.4) * (1.0 - smoothstep(0.75, 1.0, centerDist)) * 0.58;\n"
			"float visPulse = 0.90 + 0.24 * sin(uScaled * 4.5 - Time * AnimSpeed * 4.2);\n"
			"float visAlpha = saturate(visCore * 0.96 + visEdge + visHalo);\n"
			"float3 visBase = max(BaseColor.rgb * TintColor.rgb, float3(0.04, 0.04, 0.04));\n"
			"float3 visHot = lerp(visBase, float3(1.0, 0.98, 0.94), 0.78);\n"
			"float3 visRGB = lerp(visBase, visHot, saturate(visCore * 0.68 + visEdge * 0.48)) * (0.95 + visCore * 0.45 + inArrow * visEdge * 0.28) * visPulse;\n"
			"float uDash = frac(uScaled * 2.2 - Time * AnimSpeed * 0.95);\n"
			"float dc = clamp(DashRatio, 0.22, 0.78);\n"
			"float dashAA = max(0.035, fwU * 2.2);\n"
			"float dashSeg = smoothstep(0.0, dashAA, uDash) * (1.0 - smoothstep(dc - dashAA, dc, uDash));\n"
			"float occBand = 1.0 - smoothstep(0.32, 0.58 + fwV, centerDist);\n"
			"float occArrowRim = (1.0 - smoothstep(0.06, 0.20, edgeDist)) * smoothstep(0.0, 0.06, edgeDist);\n"
			"float occMask = lerp(lerp(occBand * 0.52, dashSeg * occBand, detailW), saturate(max(occArrowRim * 0.95, occBand * 0.52)), inArrow);\n"
			"float occGlow = exp(-centerDist * 2.6) * (1.0 - smoothstep(0.72, 1.0, centerDist)) * lerp(0.28, dashSeg * 0.42, detailW);\n"
			"float occAlpha = saturate((occMask * 0.90 + occGlow) * 0.88);\n"
			"float3 occBase = max(OccludedColor.rgb, float3(0.04, 0.04, 0.04));\n"
			"float3 occHot = lerp(occBase, float3(0.95, 1.0, 0.98), 0.68);\n"
			"float3 occRGB = lerp(occBase, occHot, saturate(occMask * 0.65)) * 1.15;\n"
			"float3 outRGB = lerp(visRGB, occRGB, isOccluded);\n"
			"float outAlpha = lerp(visAlpha, occAlpha, isOccluded) * endFade;\n"
			"return float4(outRGB, saturate(outAlpha));\n"
		);

		UMaterialExpressionComponentMask* RGBMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 40);
		RGBMask->R = 1; RGBMask->G = 1; RGBMask->B = 1; RGBMask->A = 0;
		RGBMask->Input.Connect(0, CustomNode);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 0; AlphaMask->B = 0; AlphaMask->A = 1;
		AlphaMask->Input.Connect(0, CustomNode);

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
	 * 13.10) Simple Path Tracer 条带 12 — 横向刻度/叉号/十字/双轨铁道枕木 + 纯着色器起止端标（M_RVD_Ribbon_TransverseTicks）：
	 * - PatternMode=0: 横向短竖杠刻度阵列 | | | |
	 * - PatternMode=1: 45° 旋转交叉 × × × 符号阵列
	 * - PatternMode=2: 十字准星 + + + 符号阵列
	 * - PatternMode=3: 双轨铁道枕木 |=|=|=
	 * - 同时解析 CapMarks = StartCap + EndCap * 8（1=TBar, 2=OpenRing, 3=CrossX, 4=SolidDot），零额外网格绘制精致起止端标！
	 */
	static bool BuildRibbonTransverseTicksMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float v = saturate(UV.y);\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float uScaled = UV.x * 3.0 * max(ScaleUV, 0.1) - Time * AnimSpeed * 1.15;\n"
			"float fwU = max(fwidth(uScaled), 0.004);\n"
			"float fwV = max(fwidth(v), 0.004);\n"
			"float detailW = 1.0 - smoothstep(0.18, 0.56, fwU);\n"
			"float aa = max(0.035, max(fwU, fwV) * 1.4);\n"
			"float2 p = float2((frac(uScaled) - 0.5) * 2.0, (v - 0.5) * 2.0);\n"
			"int mode = int(floor(PatternMode + 0.5));\n"
			"float d = 1.0;\n"
			"if (mode == 0)\n"
			"{\n"
			"    // 横向刻度短杠 | | | |\n"
			"    float2 q = abs(p) - float2(0.14, 0.66);\n"
			"    d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - 0.06;\n"
			"}\n"
			"else if (mode == 1)\n"
			"{\n"
			"    // 45° 旋转 × 交叉符号阵列\n"
			"    float2 rp = float2(p.x + p.y, p.x - p.y) * 0.7071068;\n"
			"    float2 q1 = abs(rp) - float2(0.56, 0.11);\n"
			"    float2 q2 = abs(rp) - float2(0.11, 0.56);\n"
			"    float d1 = length(max(q1, 0.0)) + min(max(q1.x, q1.y), 0.0) - 0.04;\n"
			"    float d2 = length(max(q2, 0.0)) + min(max(q2.x, q2.y), 0.0) - 0.04;\n"
			"    d = min(d1, d2);\n"
			"}\n"
			"else if (mode == 2)\n"
			"{\n"
			"    // 十字准星 + + + 阵列\n"
			"    float2 q1 = abs(p) - float2(0.52, 0.11);\n"
			"    float2 q2 = abs(p) - float2(0.11, 0.52);\n"
			"    float d1 = length(max(q1, 0.0)) + min(max(q1.x, q1.y), 0.0) - 0.04;\n"
			"    float d2 = length(max(q2, 0.0)) + min(max(q2.x, q2.y), 0.0) - 0.04;\n"
			"    d = min(d1, d2);\n"
			"}\n"
			"else\n"
			"{\n"
			"    // 双轨铁道枕木 |=|=|=\n"
			"    float dRails = abs(abs(p.y) - 0.68) - 0.09;\n"
			"    float2 qRung = abs(p) - float2(0.15, 0.68);\n"
			"    float dRung = length(max(qRung, 0.0)) + min(max(qRung.x, qRung.y), 0.0) - 0.04;\n"
			"    d = min(dRails, dRung);\n"
			"}\n"
			"float bodyMask = 1.0 - smoothstep(-aa, aa, d);\n"
			"float bodyHalo = exp(-max(d, 0.0) * 5.2) * 0.38 * (1.0 - smoothstep(0.84, 1.0, abs(p.y)));\n"
			"float capMask = 0.0;\n"
			"float capSuppress = 0.0;\n"
			"int startCap = int(floor(fmod(max(CapMarks, 0.0) + 0.25, 8.0)));\n"
			"int endCap = int(floor(max(CapMarks, 0.0) / 8.0 + 0.25));\n"
			"float totalTiles = (prog > 0.002) ? (UV.x / prog) : max(UV.x, 1.0);\n"
			"float uFromStart = UV.x;\n"
			"float uFromEnd = max(0.0, (1.0 - prog) * totalTiles);\n"
			"if (startCap > 0 && uFromStart < 0.52)\n"
			"{\n"
			"    float2 cp = float2(uFromStart * 4.8 - 0.95, p.y);\n"
			"    float cd = 1.0;\n"
			"    if (startCap == 1) { float2 b = abs(cp - float2(-0.55, 0.0)) - float2(0.14, 0.78); cd = length(max(b, 0.0)) + min(max(b.x, b.y), 0.0) - 0.04; }\n"
			"    else if (startCap == 2) { cd = abs(length(cp) - 0.56) - 0.13; }\n"
			"    else if (startCap == 3) { float2 rp = float2(cp.x + cp.y, cp.x - cp.y) * 0.7071068; float2 b1 = abs(rp) - float2(0.62, 0.13); float2 b2 = abs(rp) - float2(0.13, 0.62); cd = min(length(max(b1, 0.0)) + min(max(b1.x, b1.y), 0.0), length(max(b2, 0.0)) + min(max(b2.x, b2.y), 0.0)) - 0.04; }\n"
			"    else { cd = length(cp) - 0.60; }\n"
			"    capMask = max(capMask, 1.0 - smoothstep(-aa, aa, cd));\n"
			"    capSuppress = max(capSuppress, 1.0 - smoothstep(0.38, 0.50, uFromStart));\n"
			"}\n"
			"if (endCap > 0 && uFromEnd < 0.52)\n"
			"{\n"
			"    float2 cp = float2(0.95 - uFromEnd * 4.8, p.y);\n"
			"    float cd = 1.0;\n"
			"    if (endCap == 1) { float2 b = abs(cp - float2(0.55, 0.0)) - float2(0.14, 0.78); cd = length(max(b, 0.0)) + min(max(b.x, b.y), 0.0) - 0.04; }\n"
			"    else if (endCap == 2) { cd = abs(length(cp) - 0.56) - 0.13; }\n"
			"    else if (endCap == 3) { float2 rp = float2(cp.x + cp.y, cp.x - cp.y) * 0.7071068; float2 b1 = abs(rp) - float2(0.62, 0.13); float2 b2 = abs(rp) - float2(0.13, 0.62); cd = min(length(max(b1, 0.0)) + min(max(b1.x, b1.y), 0.0), length(max(b2, 0.0)) + min(max(b2.x, b2.y), 0.0)) - 0.04; }\n"
			"    else { cd = length(cp) - 0.60; }\n"
			"    capMask = max(capMask, 1.0 - smoothstep(-aa, aa, cd));\n"
			"    capSuppress = max(capSuppress, 1.0 - smoothstep(0.38, 0.50, uFromEnd));\n"
			"}\n"
			"float farBand = (1.0 - smoothstep(0.28, 0.72, abs(p.y))) * 0.52;\n"
			"float finalBody = lerp(farBand, saturate(bodyMask + bodyHalo), detailW) * (1.0 - capSuppress);\n"
			"float finalMask = saturate(max(finalBody, capMask));\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.03, 0.03, 0.03));\n"
			"float3 hotCore = lerp(baseCol, float3(1.0, 0.99, 0.96), 0.80);\n"
			"float3 outRGB = lerp(baseCol, hotCore, saturate(max(bodyMask * detailW, capMask) * 0.72 + 0.12)) * (0.94 + max(bodyMask * detailW, capMask) * 0.65);\n"
			"return float4(outRGB, saturate(finalMask * endFade));\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_TransverseTicks"), Code, 1.26f, 0.95f, 0.48f, 1.0f, 0.0f, 0.52f, 0.0f, 36.0f, true);
	}

	/**
	 * 13.11) 概念图 1 复刻 — 赛博绯红蜂窝裂变数据流带（M_RVD_Ribbon_CyberHexStream）：
	 * 1:1 还原概念图视觉要素（零外部贴图纯解析 HLSL）：
	 * - 宽度方向 ~4.5 层精锐双框六边形蜂窝晶格；
	 * - 边缘按每颗六边形独立哈希产生不规则碎裂/脱落空心浮片（绝不生硬直切）；
	 * - 蜂窝内部填充高频闪烁微 LED 点阵与行进过曝炽白爆闪核心；
	 * - 两侧外沿叠加高速飞驰的绯红-纯白锐利激光彗星流丝。
	 */
	static bool BuildRibbonCyberHexStreamMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float v = saturate(UV.y);\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float scale = max(ScaleUV, 0.15);\n"
			"float uBase = UV.x * 4.85 * scale;\n"
			"float uFlow = uBase - Time * AnimSpeed * 1.10;\n"
			"float2 hexUV = float2(uFlow, (v - 0.5) * 4.85);\n"
			"float2 r = float2(1.0, 1.7320508);\n"
			"float2 h = r * 0.5;\n"
			"float2 a = (hexUV - r * floor(hexUV / r)) - h;\n"
			"float2 b = ((hexUV - h) - r * floor((hexUV - h) / r)) - h;\n"
			"float2 gv = (dot(a, a) < dot(b, b)) ? a : b;\n"
			"float2 cellCenter = hexUV - gv;\n"
			"float2 cellID = floor(cellCenter * 2.0 + 0.5);\n"
			"float cellHash1 = frac(sin(dot(cellID, float2(127.1, 311.7))) * 43758.5453);\n"
			"float cellHash2 = frac(sin(dot(cellID, float2(269.5, 183.3))) * 28461.7123);\n"
			"float cellHash3 = frac(sin(dot(cellID, float2(419.2, 371.9))) * 19384.2317);\n"
			"float cellAbsV = abs(cellCenter.y / 4.85);\n"
			"float edgeDropThresh = smoothstep(0.14, 0.44, cellAbsV);\n"
			"float cellKeep = step(edgeDropThresh * 0.94, cellHash1) * (1.0 - step(0.45, cellAbsV));\n"
			"float cellOuterGhost = step(edgeDropThresh * 0.62, cellHash1) * (1.0 - cellKeep) * (1.0 - step(0.475, cellAbsV));\n"
			"float2 gvAbs = abs(gv);\n"
			"float hexDist = max(dot(gvAbs, float2(0.5, 0.8660254)), gvAbs.x);\n"
			"float shrink = lerp(0.035, 0.125, cellOuterGhost * 0.75 + edgeDropThresh * 0.25);\n"
			"float edgeDist = (0.48 - shrink) - hexDist;\n"
			"float fw = max(max(fwidth(hexUV.x), fwidth(hexUV.y)), 0.008);\n"
			"float detailW = 1.0 - smoothstep(0.08, 0.34, fw);\n"
			"float insideHex = smoothstep(-fw, fw, edgeDist);\n"
			"float outerRim = (1.0 - smoothstep(0.0, 0.036 + fw * 1.4, abs(edgeDist - 0.018))) * insideHex;\n"
			"float innerBevel = (1.0 - smoothstep(0.0, 0.026 + fw * 1.4, abs(edgeDist - 0.095))) * insideHex * 0.48;\n"
			"float pulseWave = pow(0.5 + 0.5 * sin(cellCenter.x * 0.48 - Time * max(AnimSpeed, 0.15) * 3.1 + cellHash2 * 6.283), 3.0);\n"
			"float hotCell = step(0.85, frac(cellHash3 + pulseWave * 0.32)) * pulseWave * cellKeep;\n"
			"float2 dotLocal = frac(gv * 13.0) - 0.5;\n"
			"float2 dotID = floor(gv * 13.0) + cellID * 17.0;\n"
			"float dotHash = frac(sin(dot(dotID, float2(91.7, 213.4))) * 41293.17);\n"
			"float dotBlink = 0.30 + 0.70 * (0.5 + 0.5 * sin(Time * (2.5 + dotHash * 5.0) + dotHash * 19.0));\n"
			"float dotShape = (1.0 - smoothstep(0.14, 0.30, length(dotLocal))) * smoothstep(0.05, 0.12, edgeDist) * detailW;\n"
			"float microLEDs = dotShape * step(0.32, dotHash) * dotBlink * (0.65 + pulseWave * 1.05);\n"
			"float hexBody = cellKeep * (outerRim * 1.25 + innerBevel + microLEDs * 1.05 + insideHex * (0.10 + pulseWave * 0.24 + hotCell * 0.68));\n"
			"float ghostBody = cellOuterGhost * (outerRim * 0.62 + insideHex * 0.05);\n"
			"float cometBand = 0.0;\n"
			"float cometHot = 0.0;\n"
			"float railDist1 = abs(abs(v - 0.5) - 0.415);\n"
			"float railDist2 = abs(abs(v - 0.5) - 0.455);\n"
			"float sideSign = (v >= 0.5) ? 1.0 : -1.0;\n"
			"float cPhase1 = frac(UV.x * 0.38 * scale - Time * max(AnimSpeed, 0.2) * 0.92 + sideSign * 0.37);\n"
			"float cStreak1 = pow(saturate(cPhase1), 7.5) * (1.0 - smoothstep(0.955, 1.0, cPhase1));\n"
			"float cPhase2 = frac(UV.x * 0.52 * scale - Time * max(AnimSpeed, 0.2) * 1.28 - sideSign * 0.19);\n"
			"float cStreak2 = pow(saturate(cPhase2), 9.5) * (1.0 - smoothstep(0.96, 1.0, cPhase2));\n"
			"float fineGuide = (1.0 - smoothstep(0.004, 0.016, railDist2)) * 0.30;\n"
			"float laser1 = (1.0 - smoothstep(0.006, 0.026, railDist1)) * cStreak1 * 1.85;\n"
			"float laser2 = (1.0 - smoothstep(0.005, 0.022, railDist2)) * cStreak2 * 1.55;\n"
			"float laserHalo = exp(-railDist1 * 48.0) * cStreak1 * 0.72 + exp(-railDist2 * 52.0) * cStreak2 * 0.55;\n"
			"cometBand = saturate(fineGuide + laser1 + laser2 + laserHalo);\n"
			"cometHot = saturate(laser1 * 0.9 + laser2 * 0.85);\n"
			"float3 baseCol = max(BaseColor.rgb * TintColor.rgb, float3(0.05, 0.01, 0.02));\n"
			"float3 deepCore = baseCol * float3(0.65, 0.18, 0.22);\n"
			"float3 hotWhite = lerp(baseCol, float3(1.0, 0.95, 0.94), 0.88);\n"
			"float farBand = (1.0 - smoothstep(0.28, 0.48, abs(v - 0.5))) * 0.65;\n"
			"float alpha = saturate(lerp(farBand, saturate(hexBody * 0.88 + ghostBody + cometBand), detailW) * endFade);\n"
			"float whiteMix = saturate(outerRim * (0.42 + pulseWave * 0.38) * cellKeep + hotCell * 0.82 + microLEDs * 0.48 * cellKeep + cometHot * 0.92);\n"
			"float3 hexRGB = lerp(deepCore, baseCol * 1.35, saturate(pulseWave * 0.7 + insideHex * 0.4));\n"
			"float3 outRGB = lerp(hexRGB, hotWhite, whiteMix) * (0.92 + outerRim * 0.65 * cellKeep + hotCell * 1.25 + cometHot * 1.45);\n"
			"return float4(outRGB, alpha);\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_CyberHexStream"), Code, 1.45f, 0.96f, 0.75f, 1.0f, 0.0f, 0.52f, 0.0f, 36.0f);
	}

	/**
	 * 13.12) 概念图 2 复刻 — 轨道全息数据流光幕带（M_RVD_Ribbon_HoloDataStream）：
	 * 1:1 还原概念图视觉要素（绝配 VerticalUpright 立式环形/弧形数据带，亦完美支持水平地面带）：
	 * - 3 层视差错落半透暗玻璃 HUD 数据模块卡（精细银白框 + 鲜艳红橙色警示条 + 动态微缩波形柱 + 多行微遥测数据线）；
	 * - 3 股高速环绕的炽热熔金 & 冰银流光轨（带耀眼彗星光爆头与长拉丝尾焰）；
	 * - 飘浮暖金/白金散景星尘微光点（Bokeh Sparkles）。
	 */
	static bool BuildRibbonHoloDataStreamMaterial(const FString& AssetName)
	{
		const TCHAR* Code = TEXT(
			"float v = saturate(UV.y);\n"
			"float prog = saturate(UV1.x);\n"
			"float fadeSpan = clamp(EndFadeRatio, 0.0, 0.45);\n"
			"float endFade = (fadeSpan > 0.002) ? (smoothstep(0.0, fadeSpan, prog) * smoothstep(0.0, fadeSpan, 1.0 - prog)) : 1.0;\n"
			"float scale = max(ScaleUV, 0.15);\n"
			"float fwU = max(fwidth(UV.x * scale), 0.004);\n"
			"float fwV = max(fwidth(v), 0.004);\n"
			"float detailW = 1.0 - smoothstep(0.16, 0.52, fwU);\n"
			"float3 baseTint = max(BaseColor.rgb * TintColor.rgb, float3(0.08, 0.08, 0.08));\n"
			"// 1) 3 层视差错落全息 HUD 数据模块卡片\n"
			"float rowF = v * 3.0;\n"
			"float rowIdx = floor(clamp(rowF, 0.0, 2.999));\n"
			"float rowV = frac(rowF);\n"
			"float rowSpeed = (rowIdx == 1.0) ? 0.42 : ((rowIdx == 0.0) ? 0.28 : 0.35);\n"
			"float rowScaleU = (rowIdx == 1.0) ? 1.15 : ((rowIdx == 0.0) ? 0.92 : 1.32);\n"
			"float uCard = UV.x * 1.45 * scale * rowScaleU - Time * AnimSpeed * rowSpeed + rowIdx * 2.71;\n"
			"float cardID = floor(uCard);\n"
			"float cardU = frac(uCard);\n"
			"float cHash1 = frac(sin(dot(float2(cardID, rowIdx + 1.0), float2(127.1, 311.7))) * 43758.5453);\n"
			"float cHash2 = frac(sin(dot(float2(cardID, rowIdx + 5.0), float2(269.5, 183.3))) * 28461.7123);\n"
			"float cHash3 = frac(sin(dot(float2(cardID, rowIdx + 9.0), float2(419.2, 371.9))) * 19384.2317);\n"
			"float cardVisible = step(0.20, cHash1);\n"
			"float padU = 0.045;\n"
			"float padV = 0.095;\n"
			"float inCard = step(padU, cardU) * step(cardU, 1.0 - padU) * step(padV, rowV) * step(rowV, 1.0 - padV) * cardVisible;\n"
			"float lu = saturate((cardU - padU) / (1.0 - 2.0 * padU));\n"
			"float lv = saturate((rowV - padV) / (1.0 - 2.0 * padV));\n"
			"float edgeU = min(lu, 1.0 - lu);\n"
			"float edgeV = min(lv, 1.0 - lv);\n"
			"float bThU = max(0.018, fwU * 1.6);\n"
			"float bThV = max(0.042, fwV * 3.8);\n"
			"float cardBorder = inCard * max(1.0 - smoothstep(0.0, bThU, edgeU), 1.0 - smoothstep(0.0, bThV, edgeV));\n"
			"// 卡片顶部/中下红橙色警示进度条（概念图核心视觉点睛）\n"
			"float hasAlert = step(0.38, cHash2);\n"
			"float barY = (cHash3 > 0.5) ? 0.80 : 0.20;\n"
			"float barLen = 0.28 + 0.56 * frac(cHash2 * 3.7 + 0.12 * sin(Time * 1.4 + cardID));\n"
			"float alertBar = inCard * hasAlert * step(0.06, lu) * step(lu, 0.06 + barLen) * (1.0 - smoothstep(0.055, 0.09, abs(lv - barY)));\n"
			"// 左侧微缩数据视窗与动态柱状波\n"
			"float inThumb = inCard * step(0.06, lu) * step(lu, 0.34) * step(0.30, lv) * step(lv, 0.72);\n"
			"float colIdx = floor(lu * 24.0);\n"
			"float colH = 0.25 + 0.65 * frac(sin(dot(float2(colIdx + cardID * 7.0, rowIdx), float2(73.1, 197.3))) * 9137.4 + Time * 0.45);\n"
			"float waveBars = inThumb * step(frac(lu * 24.0), 0.70) * step((lv - 0.30) / 0.42, colH);\n"
			"// 右侧多行微缩遥测文本横线\n"
			"float inTextZone = inCard * step(0.40, lu) * step(lu, 0.92) * step(0.28, lv) * step(lv, 0.74);\n"
			"float lineRow = floor((lv - 0.28) * 12.0);\n"
			"float lineFrac = frac((lv - 0.28) * 12.0);\n"
			"float lineHash = frac(sin(dot(float2(lineRow + cardID * 5.0, rowIdx), float2(121.3, 277.9))) * 15823.7);\n"
			"float textLines = inTextZone * step(0.28, lineFrac) * step(lineFrac, 0.68) * step(lu, 0.46 + lineHash * 0.45);\n"
			"float cardGlass = inCard * 0.24;\n"
			"// 2) 3 股炽热熔金 & 冰银高速流光轨 + 彗星光爆\n"
			"float waveOff = 0.025 * sin(UV.x * 2.4 * scale - Time * 0.8);\n"
			"float dRail1 = abs(v - (0.31 + waveOff));\n"
			"float dRail2 = abs(v - (0.62 - waveOff * 0.8));\n"
			"float dRail3 = abs(v - (0.86 + waveOff * 0.5));\n"
			"float r1Core = (1.0 - smoothstep(0.004, 0.018, dRail1)) + exp(-dRail1 * 28.0) * 0.55;\n"
			"float r2Core = (1.0 - smoothstep(0.003, 0.015, dRail2)) + exp(-dRail2 * 34.0) * 0.48;\n"
			"float r3Core = (1.0 - smoothstep(0.003, 0.014, dRail3)) + exp(-dRail3 * 38.0) * 0.40;\n"
			"float cHead1 = frac(UV.x * 0.28 * scale - Time * max(AnimSpeed, 0.25) * 0.82);\n"
			"float cTrail1 = pow(cHead1, 6.5) * (1.0 - smoothstep(0.96, 1.0, cHead1));\n"
			"float cHead2 = frac(UV.x * 0.36 * scale - Time * max(AnimSpeed, 0.25) * 1.08 + 0.42);\n"
			"float cTrail2 = pow(cHead2, 7.5) * (1.0 - smoothstep(0.965, 1.0, cHead2));\n"
			"float cHead3 = frac(UV.x * 0.44 * scale - Time * max(AnimSpeed, 0.25) * 1.32 + 0.77);\n"
			"float cTrail3 = pow(cHead3, 8.5) * (1.0 - smoothstep(0.97, 1.0, cHead3));\n"
			"float flare1 = exp(-dRail1 * 18.0) * pow(cHead1, 18.0) * (1.0 - smoothstep(0.965, 1.0, cHead1)) * 2.4;\n"
			"float flare2 = exp(-dRail2 * 22.0) * pow(cHead2, 20.0) * (1.0 - smoothstep(0.97, 1.0, cHead2)) * 2.0;\n"
			"float goldRail = (r1Core * (0.38 + cTrail1 * 1.35) + flare1) + (r3Core * (0.28 + cTrail3 * 1.10));\n"
			"float silverRail = r2Core * (0.35 + cTrail2 * 1.30) + flare2;\n"
			"// 3) 散落暖金星尘散景光斑（Bokeh Sparkles，精致小巧亮芯星点）\n"
			"float2 spUV = float2(UV.x * 6.5 * scale - Time * AnimSpeed * 0.60, v * 7.5);\n"
			"float2 spID = floor(spUV);\n"
			"float2 spF = frac(spUV) - 0.5;\n"
			"float spH1 = frac(sin(dot(spID, float2(93.7, 251.3))) * 31947.2);\n"
			"float spH2 = frac(sin(dot(spID, float2(187.1, 79.4))) * 19471.8);\n"
			"float2 spOff = float2(spH1 - 0.5, spH2 - 0.5) * 0.62;\n"
			"float spR = length(spF - spOff);\n"
			"float spTwinkle = 0.45 + 0.55 * (0.5 + 0.5 * sin(Time * (2.2 + spH1 * 4.2) + spH2 * 15.0));\n"
			"float bokeh = step(0.66, spH1) * ((1.0 - smoothstep(0.025, 0.095, spR)) * 1.35 + exp(-spR * 18.0) * 0.45) * spTwinkle;\n"
			"// 合成颜色与透明度\n"
			"float3 glassRGB = float3(0.03, 0.05, 0.09) * baseTint;\n"
			"float3 silverUI = float3(0.76, 0.88, 1.0) * lerp(float3(1.0, 1.0, 1.0), baseTint, 0.35);\n"
			"float3 alertRGB = float3(1.0, 0.14, 0.04);\n"
			"float3 goldRGB = float3(1.0, 0.66, 0.24) * lerp(float3(1.0, 1.0, 1.0), baseTint, 0.42);\n"
			"float3 pureHot = float3(1.0, 0.98, 0.94);\n"
			"float3 cardRGB = glassRGB + silverUI * (cardBorder * 1.10 + waveBars * 0.82 + textLines * 0.65) + alertRGB * alertBar * 1.95;\n"
			"float3 railRGB = goldRGB * goldRail * 1.45 + silverUI * silverRail * 1.25 + pureHot * saturate((flare1 + flare2) * 0.62 + goldRail * 0.28 + bokeh * 0.45) + goldRGB * bokeh * 1.45;\n"
			"float3 outRGB = cardRGB * detailW + railRGB + glassRGB * (1.0 - detailW) * 0.5;\n"
			"float edgeSoft = smoothstep(0.0, 0.04, v) * smoothstep(0.0, 0.04, 1.0 - v);\n"
			"float uiAlpha = saturate(cardGlass + cardBorder * 0.85 + alertBar * 0.90 + waveBars * 0.65 + textLines * 0.55) * detailW;\n"
			"float railAlpha = saturate(goldRail * 0.78 + silverRail * 0.72 + bokeh * 0.65);\n"
			"float farAlpha = 0.42;\n"
			"float finalAlpha = saturate(max(lerp(farAlpha, uiAlpha, detailW), railAlpha) * edgeSoft * endFade);\n"
			"return float4(outRGB, finalAlpha);\n"
		);
		return BuildProceduralPathTracerRibbonMaterial(AssetName, TEXT("RVD_Ribbon_HoloDataStream"), Code, 1.40f, 0.95f, 0.70f, 1.0f, 0.0f, 0.52f, 0.0f, 36.0f);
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

		AddPreset(TEXT("Ribbon_NeonAmber"), TEXT("琥珀霓虹电弧折线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,霓虹,电弧,折线,发光,琥珀,黄,pathtracer,neon,glow,amber"),
			TEXT("参考 PathTracer 霓虹折线：过曝纯白电弧细芯 + 饱满琥珀发光光晕，兼容尖角/斜切/圆角"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_NeonGlow.M_RVD_Ribbon_NeonGlow"),
			FLinearColor(1.0f, 0.66f, 0.12f, 1.0f), 1.35f, 0.94f, 0.65f, 1.0f, ERVDRibbonPatternMode::Solid);

		AddPreset(TEXT("Ribbon_NeonElectricBlue"), TEXT("电光蓝锐角霓虹线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,霓虹,电光,电流,蓝,锐角,折线,pathtracer,neon,electric,blue"),
			TEXT("参考 PathTracer 电光折线：极亮白青核心 + 锐利电光蓝光晕，科技轨迹感十足"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_NeonGlow.M_RVD_Ribbon_NeonGlow"),
			FLinearColor(0.14f, 0.72f, 1.0f, 1.0f), 1.38f, 0.94f, 0.80f, 1.0f, ERVDRibbonPatternMode::Solid);

		AddPreset(TEXT("Ribbon_NeonMagenta"), TEXT("洋红超亮霓虹流光带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,霓虹,洋红,粉紫,高亮,炫彩,pathtracer,neon,magenta,pink"),
			TEXT("参考 PathTracer 高能洋红宽霓虹带：超亮纯白芯 + 炫彩品红光晕，自交零穿模"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_NeonGlow.M_RVD_Ribbon_NeonGlow"),
			FLinearColor(1.0f, 0.16f, 0.78f, 1.0f), 1.42f, 0.95f, 0.70f, 1.0f, ERVDRibbonPatternMode::Solid);

		AddPreset(TEXT("Ribbon_StartEndFade"), TEXT("起止渐隐丝滑导航带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,渐隐,淡入淡出,丝带,柔和,青绿,pathtracer,fade,translucent,soft"),
			TEXT("参考 PathTracer StartAndEndTranslucent：起止端按 UV1.x 平滑渐隐透明，柔和引导丝带"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow.M_RVD_RibbonFlow"),
			FLinearColor(0.16f, 0.88f, 0.76f, 1.0f), 1.05f, 0.86f, 0.45f, 1.0f, ERVDRibbonPatternMode::Solid);

		AddPreset(TEXT("Ribbon_CometPulse"), TEXT("彗星能量脉冲巡航线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,彗星,脉冲,光团,巡航,拖尾,能量,pathtracer,comet,pulse,tracer"),
			TEXT("参考 PathTracer 脉冲巡航线：精致纤细底丝 + 高亮白青彗星光团带长尾焰沿全线高速掠过"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CometPulse.M_RVD_Ribbon_CometPulse"),
			FLinearColor(0.16f, 0.82f, 1.0f, 1.0f), 1.28f, 0.94f, 0.85f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_CornerNodes"), TEXT("拐点信标串联折线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,拐点,节点,信标,折线,连线,pathtracer,corner,node,beacon"),
			TEXT("参考 PathTracer CornerPointsWithLine：纯 UV1.y 距离着色，每个真实拐角亮起圆环信标，中间细脉冲线串联"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CornerNodes.M_RVD_Ribbon_CornerNodes"),
			FLinearColor(0.28f, 0.92f, 1.0f, 1.0f), 1.25f, 0.94f, 0.75f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_DashDotTactical"), TEXT("战术长短点划线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,点划线,战术,长短线,虚点,工程,pathtracer,dashdot,morse,tactical"),
			TEXT("参考 PathTracer 战术虚点线：圆头长胶囊短划线与饱满发光圆点交替流动（— · — ·）"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_DashDot.M_RVD_Ribbon_DashDot"),
			FLinearColor(1.0f, 0.74f, 0.18f, 1.0f), 1.22f, 0.94f, 0.55f, 1.0f, ERVDRibbonPatternMode::Dashed);

		AddPreset(TEXT("Ribbon_HollowRings"), TEXT("空心圆环符号阵列线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,圆环,空心圆,符号,阵列,pathtracer,ring,circle,symbol,trail"),
			TEXT("参考 PathTracer 右侧符号阵列：规整发光空心圆环 ○ ○ ○ 沿路径等距流动"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_SymbolArray.M_RVD_Ribbon_SymbolArray"),
			FLinearColor(1.0f, 0.76f, 0.22f, 1.0f), 1.24f, 0.95f, 0.50f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_HollowDiamonds"), TEXT("空心菱形符号阵列线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,菱形,方块,空心,符号,阵列,pathtracer,diamond,square,symbol,trail"),
			TEXT("参考 PathTracer 右侧符号阵列：锐利发光空心菱形 ◇ ◇ ◇ 沿路径等距流动"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_SymbolArray.M_RVD_Ribbon_SymbolArray"),
			FLinearColor(1.0f, 0.62f, 0.18f, 1.0f), 1.24f, 0.95f, 0.50f, 1.0f, ERVDRibbonPatternMode::Dashed);

		AddPreset(TEXT("Ribbon_SlimArrows"), TEXT("纤细战术小箭头阵列"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,小箭头,纤细,箭头,方向,战术,pathtracer,slim,arrow,tactical"),
			TEXT("参考 PathTracer 细箭头阵列：精致带杆矢量小箭头 → → → 沿路径指示流向"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_SlimArrow.M_RVD_Ribbon_SlimArrow"),
			FLinearColor(1.0f, 0.80f, 0.28f, 1.0f), 1.24f, 0.95f, 0.62f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_HollowOutline"), TEXT("空心双边轮廓线(燕尾)"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,空心,双边,轮廓,描边,燕尾,管套,hollow,outline,double,swallowtail,pathtracer"),
			TEXT("复刻 Simple Path Tracer 空心双边轮廓线：锐利双边高光轨 + 极清透中空内腔 + 自动起止封口，绝配燕尾箭头与多停点渐变色"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_HollowOutline.M_RVD_Ribbon_HollowOutline"),
			FLinearColor(0.24f, 0.86f, 1.0f, 1.0f), 1.28f, 0.95f, 0.55f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_OccludedXRay"), TEXT("深度遮挡变色虚线(单Pass)"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,遮挡,穿墙,透视,变色,虚线,深度,occluded,xray,shaded,behind,wall,pathtracer"),
			TEXT("复刻 Simple Path Tracer 遮挡变色线：前景高亮实线，被柱体/建筑/地形遮挡处单 DrawCall 自动切换为异色透视虚线"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_OccludedXRay.M_RVD_Ribbon_OccludedXRay"),
			FLinearColor(1.0f, 0.56f, 0.14f, 1.0f), 1.28f, 0.95f, 0.65f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_TransverseTicks"), TEXT("横向刻度短杠线(带端标)"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,刻度,短杠,竖杠,横向,标尺,端标,ticks,transverse,ruler,cap,pathtracer"),
			TEXT("复刻 Simple Path Tracer 横向刻度短杠 | | | |，原生支持纯着色器 TBar/圆环/叉号/圆点起止端标"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_TransverseTicks.M_RVD_Ribbon_TransverseTicks"),
			FLinearColor(0.98f, 0.78f, 0.24f, 1.0f), 1.26f, 0.95f, 0.45f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_CrossXTrail"), TEXT("战术×交叉符号阵列线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,叉号,交叉,符号,警示,禁行,cross,x,mark,trail,pathtracer"),
			TEXT("复刻 Simple Path Tracer × × × 交叉符号阵列，高辨识度标记禁行、爆破或危险折线路径"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_TransverseTicks.M_RVD_Ribbon_TransverseTicks"),
			FLinearColor(1.0f, 0.36f, 0.24f, 1.0f), 1.28f, 0.95f, 0.48f, 1.0f, ERVDRibbonPatternMode::Dashed);

		AddPreset(TEXT("Ribbon_RailroadLadder"), TEXT("双轨铁道枕木测绘线"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,铁道,枕木,轨道,双轨,测绘,梯子,railroad,ladder,railway,track,pathtracer"),
			TEXT("复刻双轨铁道枕木 |=|=|=，两侧细导轨加等距横向枕木横梁，适合轨道交通与工程测绘线路"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_TransverseTicks.M_RVD_Ribbon_TransverseTicks"),
			FLinearColor(0.32f, 0.94f, 0.76f, 1.0f), 1.24f, 0.95f, 0.40f, 1.0f, ERVDRibbonPatternMode::Dotted);

		AddPreset(TEXT("Ribbon_CyberHexStream"), TEXT("赛博绯红蜂窝数据流带(复刻)"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,赛博,蜂窝,六边形,红光,数据流,碎裂,激光,彗星,cyber,hex,stream,crimson,matrix"),
			TEXT("1:1 复刻概念图 1：绯红双框六边形蜂窝阵列 + 边缘不规则裂变浮片 + 内部闪烁微LED点阵 + 两侧锐利红白激光彗星丝"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_CyberHexStream.M_RVD_Ribbon_CyberHexStream"),
			FLinearColor(1.0f, 0.14f, 0.22f, 1.0f), 1.45f, 0.96f, 0.75f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_HoloDataStream"), TEXT("轨道全息数据流光幕带(复刻)"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,全息,数据流,轨道,光幕,卡片,UI,流金,竖立,立式,holo,data,stream,orbital,hud,gold"),
			TEXT("1:1 复刻概念图 2：3 层视差半透玻璃 HUD 数据卡（银白细框+红橙警示条+微波形）+ 炽热流金/银白高速光轨与散景星尘"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_HoloDataStream.M_RVD_Ribbon_HoloDataStream"),
			FLinearColor(1.0f, 0.92f, 0.82f, 1.0f), 1.40f, 0.95f, 0.70f, 1.0f, ERVDRibbonPatternMode::FlowChevron);

		AddPreset(TEXT("Ribbon_RainbowGradient"), TEXT("多停点全彩渐变霓虹带"), ERVDMaterialCategory::Ribbon,
			TEXT("条带,彩虹,渐变,多色,热力,速度,梯度,rainbow,gradient,multi,color,spectrum"),
			TEXT("搭配 ColorGradientStops 多停点顶点色渐变：从洋红→暖橙→柠檬黄→翡翠青→冰蓝丝滑过渡"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_Ribbon_NeonGlow.M_RVD_Ribbon_NeonGlow"),
			FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), 1.32f, 0.95f, 0.65f, 1.0f, ERVDRibbonPatternMode::Solid);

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

		AddPreset(TEXT("Wall_KineticCubeMatrix"), TEXT("动态立方体电路矩阵墙(复刻)"), ERVDMaterialCategory::Wall,
			TEXT("围墙,立方体,方砖,矩阵,绯红,电路缝,折角,立体,cube,matrix,kinetic,crimson"),
			TEXT("熏黑半透 2.5D 起伏方砖矩阵 + 0°/90° 游走绯红 L/U 折角蛇形光脉，支持 BackgroundFill 切为暗黑实体装甲墙"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CubeMatrix.M_RVD_PolygonWall_CubeMatrix"),
			FLinearColor(1.0f, 0.14f, 0.18f, 0.90f), 1.22f, 0.90f, 0.88f, 1.0f);

		AddPreset(TEXT("Wall_DualToneHexArmor"), TEXT("双色温蜂窝装甲电弧墙(复刻)"), ERVDMaterialCategory::Wall,
			TEXT("围墙,双色温,蜂窝装甲,电弧,暖金,冷青,六边形,装甲,dualhex,armor,arc,gold,cyan"),
			TEXT("静态尖顶六边形装甲 + 暖香槟金/冷钢蓝固定面光簇 + 沿 120° 缝隙平滑滑行的局部电弧折线"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_DualHexArmor.M_RVD_PolygonWall_DualHexArmor"),
			FLinearColor(0.18f, 0.84f, 1.0f, 0.90f), 1.24f, 0.90f, 0.82f, 1.0f);

		AddPreset(TEXT("Wall_FrostedDataBus"), TEXT("多层磨砂黑玻数据总线墙(复刻)"), ERVDMaterialCategory::Wall,
			TEXT("围墙,磨砂,黑玻,玻璃,数据总线,景深,彗星,节点,frosted,databus,glass,parallax"),
			TEXT("3 层景深合成：背景虚焦光轨 + 静态阶梯磨砂暗玻璃块 + 表层高速琥珀/冰蓝正交彗星总线与白亮端节点"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_FrostedDataBus.M_RVD_PolygonWall_FrostedDataBus"),
			FLinearColor(0.45f, 0.80f, 1.0f, 0.90f), 1.24f, 0.90f, 0.90f, 1.0f);

		AddPreset(TEXT("Wall_VoronoiFracture"), TEXT("碎裂多边形裂隙脉冲墙(复刻)"), ERVDMaterialCategory::Wall,
			TEXT("围墙,碎裂,裂隙,熔岩,冲击波,多边形碎块,变色,voronoi,fracture,crack,lava,shockwave"),
			TEXT("精确 Voronoi 不规则玄武岩碎块 + 径向裂隙冲击波 + 电光钴蓝/炽烈绯红/熔岩琥珀橙周期变色"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_VoronoiFracture.M_RVD_PolygonWall_VoronoiFracture"),
			FLinearColor(1.0f, 0.24f, 0.08f, 0.90f), 1.26f, 0.90f, 0.90f, 1.0f);

		AddPreset(TEXT("Wall_CyberPCBTrace"), TEXT("赛博PCB集成电路走线墙(无缝)"), ERVDMaterialCategory::Wall,
			TEXT("围墙,PCB,主板,电路板,集成电路,走线,过孔,无缝,联通,流动,pcb,circuit,motherboard,via,seamless"),
			TEXT("无 CPU 方块干扰，双层严格端口对齐 45° 多股 Truchet 无缝集成电路网络 + 零裁切过孔 + 跨格连续高速信号脉冲波"),
			TEXT("/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CyberPCB.M_RVD_PolygonWall_CyberPCB"),
			FLinearColor(0.14f, 0.62f, 1.0f, 0.90f), 1.26f, 0.90f, 0.88f, 1.0f);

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

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 开始构建 RuntimeVectorDrawing 插件内置 32 套材质资产与 43 行关键字预设 DataTable..."));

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
	bAllOk &= RunStep(BuildRibbonNeonGlowMaterial(TEXT("M_RVD_Ribbon_NeonGlow")));
	bAllOk &= RunStep(BuildRibbonCometPulseMaterial(TEXT("M_RVD_Ribbon_CometPulse")));
	bAllOk &= RunStep(BuildRibbonCornerNodesMaterial(TEXT("M_RVD_Ribbon_CornerNodes")));
	bAllOk &= RunStep(BuildRibbonDashDotMaterial(TEXT("M_RVD_Ribbon_DashDot")));
	bAllOk &= RunStep(BuildRibbonSymbolArrayMaterial(TEXT("M_RVD_Ribbon_SymbolArray")));
	bAllOk &= RunStep(BuildRibbonSlimArrowMaterial(TEXT("M_RVD_Ribbon_SlimArrow")));
	bAllOk &= RunStep(BuildRibbonHollowOutlineMaterial(TEXT("M_RVD_Ribbon_HollowOutline")));
	bAllOk &= RunStep(BuildRibbonOccludedXRayMaterial(TEXT("M_RVD_Ribbon_OccludedXRay")));
	bAllOk &= RunStep(BuildRibbonTransverseTicksMaterial(TEXT("M_RVD_Ribbon_TransverseTicks")));
	bAllOk &= RunStep(BuildRibbonCyberHexStreamMaterial(TEXT("M_RVD_Ribbon_CyberHexStream")));
	bAllOk &= RunStep(BuildRibbonHoloDataStreamMaterial(TEXT("M_RVD_Ribbon_HoloDataStream")));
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
	bAllOk &= RunStep(BuildPolygonWallCubeMatrixMaterial(TEXT("M_RVD_PolygonWall_CubeMatrix")));
	bAllOk &= RunStep(BuildPolygonWallDualHexArmorMaterial(TEXT("M_RVD_PolygonWall_DualHexArmor")));
	bAllOk &= RunStep(BuildPolygonWallFrostedDataBusMaterial(TEXT("M_RVD_PolygonWall_FrostedDataBus")));
	bAllOk &= RunStep(BuildPolygonWallVoronoiFractureMaterial(TEXT("M_RVD_PolygonWall_VoronoiFracture")));
	bAllOk &= RunStep(BuildPolygonWallCyberPCBMaterial(TEXT("M_RVD_PolygonWall_CyberPCB")));
	bAllOk &= RunStep(BuildPOIPulseRingMaterial(TEXT("M_RVD_POIPulseRing")));
	bAllOk &= BuildMaterialPresetsDataTable();

	if (OutSavedCount)
	{
		*OutSavedCount = SavedCount;
	}

	if (!bAllOk)
	{
		UE_LOG(LogRVDMaterialBuilder, Error, TEXT("[RVDMatBuilder] 部分内置材质或预设表构建失败（材质成功 %d/32）！"), SavedCount);
		return false;
	}

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 全部 %d 套内置材质资产与 DT_RVD_MaterialPresets 已成功生成！"), SavedCount);
	return true;
}

int32 URVDMaterialAssetsBuilderCommandlet::Main(const FString& Params)
{
	return RebuildAllBuiltInMaterials() ? 0 : 1;
}
