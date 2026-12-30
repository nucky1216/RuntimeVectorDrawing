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

	/** 反射挂载引擎内置 EyeAdaptationInverse 节点（复刻 PathTracer 日夜景曝光恒定亮度机制，Alpha=0.65 平滑抑制曝光微抖） */
	static UMaterialExpression* WrapWithEyeAdaptationInverse(UMaterial* Material, UMaterialExpression* RawEmissiveExpr, const int32 PosX, const int32 PosY)
	{
		if (UClass* EyeClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionEyeAdaptationInverse")))
		{
			if (UMaterialExpression* EyeNode = NewObject<UMaterialExpression>(Material, EyeClass))
			{
				EyeNode->MaterialExpressionEditorX = PosX;
				EyeNode->MaterialExpressionEditorY = PosY;
				Material->GetExpressionCollection().AddExpression(EyeNode);
				if (FExpressionInput* LightInput = EyeNode->GetInput(0))
				{
					LightInput->Connect(0, RawEmissiveExpr);
					if (FExpressionInput* AlphaInput = EyeNode->GetInput(1))
					{
						UMaterialExpressionConstant* AlphaConst = AddExpr<UMaterialExpressionConstant>(Material, PosX - 120, PosY + 80);
						AlphaConst->R = 0.65f;
						AlphaInput->Connect(0, AlphaConst);
					}
					return EyeNode;
				}
			}
		}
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
		// 在主景深与 TSR 之后渲染半透明发光条带，彻底消除 UE5.3 TSR 对流动半透明材质的时域重投影闪烁！
		Mat->TranslucencyPass = MTP_AfterDOF;
		// 使用 GPU 原生单层双面渲染，替代双层共面几何体，从根源消除共面叠层闪烁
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
		UMaterialExpressionScalarParameter* EmissiveStrengthParam = AddScalarParam(Mat, TEXT("EmissiveStrength"), 1.65f, -700, 20);
		UMaterialExpressionScalarParameter* OpacityParam = AddScalarParam(Mat, TEXT("Opacity"), bThroughWall ? 0.72f : 0.88f, -700, 110);
		UMaterialExpressionScalarParameter* AnimSpeedParam = AddScalarParam(Mat, TEXT("AnimSpeed"), 1.2f, -700, 200);
		UMaterialExpressionScalarParameter* ScaleUVParam = AddScalarParam(Mat, TEXT("ScaleUV"), 1.0f, -700, 290);
		UMaterialExpressionScalarParameter* BaseFillParam = AddScalarParam(Mat, TEXT("BaseFillRatio"), 0.30f, -700, 380);
		UMaterialExpressionScalarParameter* EdgeSoftnessParam = AddScalarParam(Mat, TEXT("EdgeSoftness"), 0.14f, -700, 470);

		// Custom 节点输出 float2(LuminanceBoost, AlphaMask)：
		// 1) 正向 V 形箭头：frac(u + vCenter * 0.38) 保证中轴尖端严格朝向 +U（目标出口方向），并随 Time*AnimSpeed 沿 +U 正向推进；
		// 2) 屏幕空间导数抗锯齿（fwidth Analytical AA）：近处锋利清晰，远处细条带平滑融合无 Nyquist 走样闪烁！
		UMaterialExpressionCustom* PatternCustom = AddExpr<UMaterialExpressionCustom>(Mat, -360, 120);
		PatternCustom->Description = TEXT("RVD_ProceduralFlowChevronAA");
		PatternCustom->OutputType = CMOT_Float2;
		PatternCustom->Inputs.Empty();
		AddCustomInput(PatternCustom, TEXT("UV"), TexCoord);
		AddCustomInput(PatternCustom, TEXT("Time"), TimeNode);
		AddCustomInput(PatternCustom, TEXT("AnimSpeed"), AnimSpeedParam);
		AddCustomInput(PatternCustom, TEXT("ScaleUV"), ScaleUVParam);
		AddCustomInput(PatternCustom, TEXT("BaseFill"), BaseFillParam);
		AddCustomInput(PatternCustom, TEXT("EdgeSoft"), EdgeSoftnessParam);
		PatternCustom->Code = TEXT(
			"float uScaled = UV.x * max(ScaleUV, 0.05);\n"
			"float u = uScaled - Time * AnimSpeed;\n"
			"float vCenter = abs(UV.y - 0.5) * 2.0;\n"
			"float du = max(fwidth(uScaled), 0.001);\n"
			"float dv = max(fwidth(vCenter), 0.001);\n"
			"float edgeAA = clamp(max(EdgeSoft, dv * 1.5), 0.08, 0.45);\n"
			"float edgeFeather = 1.0 - smoothstep(1.0 - edgeAA, 1.0, vCenter);\n"
			"float rimHighlight = smoothstep(max(0.55, 0.86 - edgeAA), 0.94, vCenter) * edgeFeather * (1.0 - smoothstep(0.25, 0.65, dv));\n"
			"float chevronPhase = frac(u + vCenter * 0.38);\n"
			"float headAA = clamp(du * 1.5, 0.05, 0.22);\n"
			"float chevronBand = smoothstep(0.06, 0.56, chevronPhase) * (1.0 - smoothstep(0.60, 0.60 + headAA, chevronPhase));\n"
			"float detailFade = 1.0 - smoothstep(0.18, 0.55, du);\n"
			"float chevronFiltered = lerp(0.45, chevronBand, detailFade);\n"
			"float chevronMask = chevronFiltered * (1.0 - smoothstep(0.74, 0.94, vCenter));\n"
			"float alphaMask = saturate(max(BaseFill * edgeFeather, max(chevronMask * 0.92, rimHighlight * 0.78)) * edgeFeather);\n"
			"float lumBoost = 0.75 + chevronMask * 0.70 + rimHighlight * 0.38;\n"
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
	bAllOk &= BuildPOIPulseRingMaterial(TEXT("M_RVD_POIPulseRing"));

	if (!bAllOk)
	{
		UE_LOG(LogRVDMaterialBuilder, Error, TEXT("[RVDMatBuilder] 部分内置材质构建失败！"));
		return 1;
	}

	UE_LOG(LogRVDMaterialBuilder, Log, TEXT("[RVDMatBuilder] 全部 5 套内置材质资产已成功生成到 /RuntimeVectorDrawing/Materials/"));
	return 0;
}
