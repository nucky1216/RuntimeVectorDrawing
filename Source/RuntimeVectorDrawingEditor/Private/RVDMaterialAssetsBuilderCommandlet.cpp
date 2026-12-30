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
		// 在 r.AntiAliasingMethod=2 (TAA) 下，MTP_BeforeDOF 使半透明条带完整经过主 TAA 亚像素去抖与平滑抗锯齿，
		// 彻底消灭 MTP_AfterDOF(Separate Translucency) 绕过 TAA 导致的 60Hz 颤动闪烁！
		Mat->TranslucencyPass = MTP_BeforeDOF;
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

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("Color"), FLinearColor(0.12f, 0.56f, 0.96f, 1.0f), -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.25f, -700, 20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), bThroughWall ? 0.68f : 0.78f, -700, 110);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 1.05f, -700, 200);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 290);
		UMaterialExpressionScalarParameter* BaseFillParam = AddScalarParam(Mat, TEXT("BaseFillRatio"), 0.34f, -700, 380);
		UMaterialExpressionScalarParameter* EdgeSoftnessParam = AddScalarParam(Mat, TEXT("EdgeSoftness"), 0.16f, -700, 470);
		UMaterialExpressionScalarParameter* PatternModeParam = AddScalarParam(Mat, TEXT("PatternMode"), 0.0f, -700, 560);
		UMaterialExpressionScalarParameter* DashRatioParam = AddScalarParam(Mat, TEXT("DashRatio"), 0.52f, -700, 650);

		// Custom 节点输出 float2(LuminanceBoost, AlphaMask)：
		// 1) 支持 4 种程序化线型 PatternMode：0=正向 >>> 流光箭头、1=矩形虚线段、2=圆点虚线、3=柔和实线带；
		// 2) 全程采用柔和过渡波形（无硬阶跃断崖，无依赖抖动阈值的 fwidth 开关跳变），经主 TAA 抗锯齿后彻底零闪烁！
		UMaterialExpressionCustom* PatternCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		PatternCustom->Description = TEXT("RVD_ProceduralRibbonMultiPatternSmooth");
		PatternCustom->OutputType = CMOT_Float2;
		PatternCustom->Inputs.Empty();
		AddCustomInput(PatternCustom, TEXT("UV"), TexCoord);
		AddCustomInput(PatternCustom, TEXT("Time"), TimeNode);
		AddCustomInput(PatternCustom, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(PatternCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(PatternCustom, TEXT("BaseFill"), BaseFillParam);
		AddCustomInput(PatternCustom, TEXT("EdgeSoft"), EdgeSoftnessParam);
		AddCustomInput(PatternCustom, TEXT("PatternMode"), PatternModeParam);
		AddCustomInput(PatternCustom, TEXT("DashRatio"), DashRatioParam);
		PatternCustom->Code = TEXT(
			"float uScaled = UV.x * max(ScaleUV, 0.05);\n"
			"float u = uScaled - Time * AnimSpeed;\n"
			"float vCenter = abs(UV.y - 0.5) * 2.0;\n"
			"float edgeFeather = 1.0 - smoothstep(1.0 - clamp(EdgeSoft, 0.12, 0.45), 1.0, vCenter);\n"
			"float rimSoft = smoothstep(0.70, 0.90, vCenter) * edgeFeather * 0.55;\n"
			"float pMode = floor(PatternMode + 0.5);\n"
			"float dRatio = clamp(DashRatio, 0.15, 0.88);\n"
			"float alphaMask = 0.0;\n"
			"float lumBoost = 0.85;\n"
			"if (pMode < 0.5)\n"
			"{\n"
			"    float chevronPhase = frac(u + vCenter * 0.36);\n"
			"    float chevronBand = smoothstep(0.06, 0.54, chevronPhase) * (1.0 - smoothstep(0.62, 0.86, chevronPhase));\n"
			"    float chevronMask = chevronBand * (1.0 - smoothstep(0.70, 0.95, vCenter));\n"
			"    alphaMask = saturate(max(BaseFill, max(chevronMask * 0.88, rimSoft)) * edgeFeather);\n"
			"    lumBoost = 0.78 + chevronMask * 0.52 + rimSoft * 0.32;\n"
			"}\n"
			"else if (pMode < 1.5)\n"
			"{\n"
			"    float uFrac = frac(u * 2.0);\n"
			"    float dashMask = smoothstep(0.03, 0.11, uFrac) * (1.0 - smoothstep(max(0.14, dRatio - 0.06), min(0.98, dRatio + 0.05), uFrac));\n"
			"    float bodyBand = 1.0 - smoothstep(0.78, 0.96, vCenter);\n"
			"    float dashFinal = dashMask * bodyBand;\n"
			"    alphaMask = saturate(dashFinal * 0.94 * edgeFeather);\n"
			"    lumBoost = 0.90 + dashFinal * 0.40;\n"
			"}\n"
			"else if (pMode < 2.5)\n"
			"{\n"
			"    float cellU = frac(u * 3.0) - 0.5;\n"
			"    float dotRadius = lerp(0.18, 0.40, dRatio);\n"
			"    float distToDot = length(float2(cellU / max(dotRadius, 0.10), (UV.y - 0.5) / 0.34));\n"
			"    float dotMask = 1.0 - smoothstep(0.68, 1.0, distToDot);\n"
			"    alphaMask = saturate(dotMask * 0.96 * edgeFeather);\n"
			"    lumBoost = 0.92 + dotMask * 0.45;\n"
			"}\n"
			"else\n"
			"{\n"
			"    float coreSoft = 1.0 - smoothstep(0.72, 0.96, vCenter);\n"
			"    alphaMask = saturate((0.76 * coreSoft + rimSoft * 0.45) * edgeFeather);\n"
			"    lumBoost = 0.86 + rimSoft * 0.38;\n"
			"}\n"
			"return float2(lumBoost, alphaMask);\n"
		);

		UMaterialExpressionComponentMask* LumMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 60);
		LumMask->R = 1; LumMask->G = 0; LumMask->B = 0; LumMask->A = 0;
		LumMask->Input.Connect(0, PatternCustom);

		UMaterialExpressionComponentMask* AlphaMask = AddExpr<UMaterialExpressionComponentMask>(Mat, -120, 180);
		AlphaMask->R = 0; AlphaMask->G = 1; AlphaMask->B = 0; AlphaMask->A = 0;
		AlphaMask->Input.Connect(0, PatternCustom);

		// FinalColor = Color * VertexColor * EmissiveStrength * LumBoost -> EyeAdaptationInverse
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

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("Color"), FLinearColor(0.08f, 0.76f, 0.58f, 1.0f), -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.6f, -700, 0);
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

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("Color"), FLinearColor(0.16f, 0.52f, 0.96f, 0.45f), -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.25f, -700, 0);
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
	 * 6) 构建多边形 3D 围墙 / 全息电子光幕材质（M_RVD_PolygonWall）：
	 * - 参考 PathTracer M_PT_Gradient：底部高亮贴地底座线 + 自下而上柔和透明消散 + 可调垂直扫描光带；
	 * - 走 MTP_BeforeDOF + TwoSided，确保围墙内外双侧清晰可见且在 TAA 下零闪烁。
	 */
	static bool BuildPolygonWallMaterial(const FString& AssetName)
	{
		UPackage* Pkg = nullptr;
		UMaterial* Mat = CreateFreshMaterialAsset(AssetName, Pkg);
		Mat->TwoSided = true;

		UMaterialExpressionTextureCoordinate* TexCoord = AddExpr<UMaterialExpressionTextureCoordinate>(Mat, -900, 0);
		UMaterialExpressionTime* TimeNode = AddExpr<UMaterialExpressionTime>(Mat, -900, 120);
		UMaterialExpressionVertexColor* VertColor = AddExpr<UMaterialExpressionVertexColor>(Mat, -700, -320);

		UMaterialExpressionVectorParameter* ColorParam = AddVectorParam(Mat, TEXT("Color"), FLinearColor(0.18f, 0.72f, 1.0f, 0.80f), -700, -180);
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.45f, -700, 0);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), 0.78f, -700, 100);
		UMaterialExpressionScalarParameter* GradientPowerParam = AddScalarParam(Mat, TEXT("GradientPower"), 1.65f, -700, 200);
		UMaterialExpressionScalarParameter* ScanSpeedParam = AddScalarParam(Mat, TEXT("ScanSpeed"), 0.55f, -700, 300);

		UMaterialExpressionCustom* WallCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		WallCustom->Description = TEXT("RVD_PolygonGradientHoloWall");
		WallCustom->OutputType = CMOT_Float2;
		WallCustom->Inputs.Empty();
		AddCustomInput(WallCustom, TEXT("UV"), TexCoord);
		AddCustomInput(WallCustom, TEXT("Time"), TimeNode);
		AddCustomInput(WallCustom, TEXT("GradientPower"), GradientPowerParam);
		AddCustomInput(WallCustom, TEXT("ScanSpeed"), ScanSpeedParam);
		WallCustom->Code = TEXT(
			"float h = saturate(UV.y);\n"
			"float gradFade = pow(max(1.0 - h, 0.001), clamp(GradientPower, 0.2, 6.0));\n"
			"float baseLine = 1.0 - smoothstep(0.0, 0.075, h);\n"
			"float topRim = smoothstep(0.90, 1.0, h) * 0.26;\n"
			"float scanActive = step(0.001, abs(ScanSpeed));\n"
			"float scanPhase = frac(h - Time * ScanSpeed);\n"
			"float scanBand = smoothstep(0.0, 0.10, scanPhase) * (1.0 - smoothstep(0.10, 0.30, scanPhase)) * (1.0 - h * 0.45) * scanActive;\n"
			"float vertRibbon = (0.5 + 0.5 * sin(UV.x * 6.2831853 * 2.0)) * 0.06;\n"
			"float alpha = saturate(gradFade * 0.72 + baseLine * 0.55 + scanBand * 0.26 + topRim * 0.40);\n"
			"float lum = 0.72 + baseLine * 0.85 + scanBand * 0.50 + topRim * 0.35 + vertRibbon;\n"
			"return float2(lum, alpha);\n"
		);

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
}

URVDMaterialAssetsBuilderCommandlet::URVDMaterialAssetsBuilderCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
}

int32 URVDMaterialAssetsBuilderCommandlet::Main(const FString& Params)
{
	using namespace RVDMatBuilderInternal;

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 开始构建 RuntimeVectorDrawing 插件内置 PathTracer 风格材质资产..."));

	bool bAllOk = true;
	bAllOk &= BuildRibbonFlowMaterial(TEXT("M_RVD_RibbonFlow"), false);
	bAllOk &= BuildRibbonFlowMaterial(TEXT("M_RVD_RibbonFlow_ThroughWall"), true);
	bAllOk &= BuildPipeEnergyMaterial(TEXT("M_RVD_PipeEnergy"));
	bAllOk &= BuildPolygonZoneMaterial(TEXT("M_RVD_PolygonZone"));
	bAllOk &= BuildPolygonWallMaterial(TEXT("M_RVD_PolygonWall"));
	bAllOk &= BuildPOIPulseRingMaterial(TEXT("M_RVD_POIPulseRing"));

	if (!bAllOk)
	{
		UE_LOG(LogRVDMaterialBuilder, Error, TEXT("[RVDMatBuilder] 部分内置材质构建失败！"));
		return 1;
	}

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 全部 6 套内置材质资产已成功生成到 /RuntimeVectorDrawing/Materials/"));
	return 0;
}
