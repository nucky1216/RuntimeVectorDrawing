// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDMaterialPresetLibrary.h"

#include "Engine/DataTable.h"
#include "RVDVectorShapeActor.h"

UDataTable* URVDMaterialPresetLibrary::GetDefaultMaterialPresetTable()
{
	return LoadObject<UDataTable>(nullptr, DefaultPresetTablePath);
}

bool URVDMaterialPresetLibrary::FindMaterialPresetByKey(
	const FName PresetKey,
	FRVDMaterialPresetRow& OutPreset,
	UDataTable* OptionalPresetTable)
{
	UDataTable* Table = IsValid(OptionalPresetTable) ? OptionalPresetTable : GetDefaultMaterialPresetTable();
	if (!IsValid(Table) || PresetKey.IsNone())
	{
		return false;
	}

	if (const FRVDMaterialPresetRow* DirectRow = Table->FindRow<FRVDMaterialPresetRow>(PresetKey, TEXT("RVD_FindMaterialPresetByKey"), false))
	{
		OutPreset = *DirectRow;
		if (OutPreset.PresetKey.IsNone())
		{
			OutPreset.PresetKey = PresetKey;
		}
		return true;
	}

	TArray<FRVDMaterialPresetRow*> AllRows;
	Table->GetAllRows<FRVDMaterialPresetRow>(TEXT("RVD_FindMaterialPresetByKeyFallback"), AllRows);
	for (const FRVDMaterialPresetRow* Row : AllRows)
	{
		if (Row && Row->PresetKey == PresetKey)
		{
			OutPreset = *Row;
			return true;
		}
	}
	return false;
}

void URVDMaterialPresetLibrary::SearchMaterialPresetsByKeyword(
	const FString& KeywordQuery,
	const bool bFilterByCategory,
	const ERVDMaterialCategory CategoryFilter,
	TArray<FRVDMaterialPresetRow>& OutMatches,
	UDataTable* OptionalPresetTable)
{
	OutMatches.Reset();
	UDataTable* Table = IsValid(OptionalPresetTable) ? OptionalPresetTable : GetDefaultMaterialPresetTable();
	if (!IsValid(Table))
	{
		return;
	}

	const FString TrimmedQuery = KeywordQuery.TrimStartAndEnd();
	TArray<FString> QueryTokens;
	if (!TrimmedQuery.IsEmpty())
	{
		TrimmedQuery.ParseIntoArrayWS(QueryTokens);
	}

	const TMap<FName, uint8*>& RowMap = Table->GetRowMap();
	for (const TPair<FName, uint8*>& Pair : RowMap)
	{
		const FRVDMaterialPresetRow* Row = reinterpret_cast<const FRVDMaterialPresetRow*>(Pair.Value);
		if (!Row)
		{
			continue;
		}
		if (bFilterByCategory && Row->Category != CategoryFilter)
		{
			continue;
		}

		bool bMatched = true;
		if (!QueryTokens.IsEmpty())
		{
			const FString SearchBlob = FString::Printf(
				TEXT("%s %s %s %s %s"),
				*Pair.Key.ToString(),
				*Row->PresetKey.ToString(),
				*Row->DisplayName.ToString(),
				*Row->Keywords,
				*Row->Description);

			for (const FString& Token : QueryTokens)
			{
				if (!SearchBlob.Contains(Token, ESearchCase::IgnoreCase))
				{
					bMatched = false;
					break;
				}
			}
		}

		if (bMatched)
		{
			FRVDMaterialPresetRow Copy = *Row;
			if (Copy.PresetKey.IsNone())
			{
				Copy.PresetKey = Pair.Key;
			}
			OutMatches.Add(MoveTemp(Copy));
		}
	}
}

bool URVDMaterialPresetLibrary::ApplyMaterialPresetToShapeActor(
	ARVDVectorShapeActor* TargetActor,
	const FRVDMaterialPresetRow& Preset,
	const bool bApplyRecommendedParams)
{
	if (!IsValid(TargetActor))
	{
		return false;
	}

	switch (Preset.Category)
	{
	case ERVDMaterialCategory::Ribbon:
	{
		TargetActor->ShapeType = ERVDPrimitiveType::Ribbon;
		TargetActor->RibbonStyle.CustomMaterial = Preset.Material;
		const FString MatStr = Preset.Material.ToSoftObjectPath().ToString();
		if (MatStr.Contains(TEXT("ThroughWall"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::ThroughWallXRay; }
		else if (MatStr.Contains(TEXT("LaserPulse"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::LaserDualRail; }
		else if (MatStr.Contains(TEXT("WarningChevron"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::WarningChevron; }
		else if (MatStr.Contains(TEXT("NeonGlow"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::NeonGlowCore; }
		else if (MatStr.Contains(TEXT("CometPulse"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::CometEnergyPulse; }
		else if (MatStr.Contains(TEXT("CornerNodes"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::CornerNodesConnector; }
		else if (MatStr.Contains(TEXT("DashDot"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::DashDotTactical; }
		else if (MatStr.Contains(TEXT("SymbolArray"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::HollowSymbolTrail; }
		else if (MatStr.Contains(TEXT("SlimArrow"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::SlimArrowTrail; }
		else if (MatStr.Contains(TEXT("HollowOutline"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::HollowDoubleOutline; }
		else if (MatStr.Contains(TEXT("OccludedXRay"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::ShadedOccludedXRay; }
		else if (MatStr.Contains(TEXT("TransverseTicks"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::TransverseTicks; }
		else if (MatStr.Contains(TEXT("CyberHexStream"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::CyberHexStream; }
		else if (MatStr.Contains(TEXT("HoloDataStream"))) { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::HoloDataStream; }
		else { TargetActor->RibbonStyle.MaterialStyle = ERVDRibbonMaterialStyle::FlowStandard; }
		if (bApplyRecommendedParams)
		{
			TargetActor->RibbonStyle.StartColor = Preset.RecommendedColor;
			TargetActor->RibbonStyle.EndColor = Preset.RecommendedColor;
			TargetActor->RibbonStyle.EmissiveStrength = Preset.RecommendedEmissiveStrength;
			TargetActor->RibbonStyle.Opacity = Preset.RecommendedOpacity;
			TargetActor->RibbonStyle.AnimSpeed = Preset.RecommendedAnimSpeed;
			TargetActor->RibbonStyle.PatternMode = Preset.RecommendedRibbonPattern;
			TargetActor->RibbonStyle.EndFadeRatio = Preset.PresetKey.ToString().Contains(TEXT("StartEndFade")) ? 0.22f : 0.0f;
			TargetActor->RibbonStyle.ColorGradientStops.Reset();
			if (Preset.PresetKey == FName(TEXT("Ribbon_RainbowGradient")))
			{
				TargetActor->RibbonStyle.ColorGradientStops = {
					FLinearColor(1.0f, 0.18f, 0.62f, 1.0f),
					FLinearColor(1.0f, 0.54f, 0.14f, 1.0f),
					FLinearColor(0.96f, 0.90f, 0.20f, 1.0f),
					FLinearColor(0.14f, 0.92f, 0.64f, 1.0f),
					FLinearColor(0.20f, 0.72f, 1.0f, 1.0f)
				};
			}
			if (TargetActor->RibbonStyle.MaterialStyle == ERVDRibbonMaterialStyle::HollowDoubleOutline)
			{
				TargetActor->RibbonStyle.bSwallowtailArrowBase = true;
			}
			else if (TargetActor->RibbonStyle.MaterialStyle == ERVDRibbonMaterialStyle::ShadedOccludedXRay)
			{
				TargetActor->RibbonStyle.OccludedColor = FLinearColor(0.14f, 0.96f, 0.42f, 0.90f);
			}
		}
		break;
	}

	case ERVDMaterialCategory::Pipe:
		TargetActor->ShapeType = ERVDPrimitiveType::Pipe;
		TargetActor->PipeStyle.CustomMaterial = Preset.Material;
		if (bApplyRecommendedParams)
		{
			TargetActor->PipeStyle.StartColor = Preset.RecommendedColor;
			TargetActor->PipeStyle.EndColor = Preset.RecommendedColor;
			TargetActor->PipeStyle.EmissiveStrength = Preset.RecommendedEmissiveStrength;
			TargetActor->PipeStyle.Opacity = Preset.RecommendedOpacity;
			TargetActor->PipeStyle.AnimSpeed = Preset.RecommendedAnimSpeed;
		}
		break;

	case ERVDMaterialCategory::ZoneFill:
		if (TargetActor->ShapeType == ERVDPrimitiveType::CircleEllipse)
		{
			TargetActor->CircleStyle.bGenerateGroundFill = true;
			TargetActor->CircleStyle.FillMaterial = Preset.Material;
			if (bApplyRecommendedParams)
			{
				TargetActor->CircleStyle.FillColor = Preset.RecommendedColor;
				TargetActor->CircleStyle.EmissiveStrength = Preset.RecommendedEmissiveStrength;
				TargetActor->CircleStyle.FillAnimSpeed = Preset.RecommendedAnimSpeed;
				TargetActor->CircleStyle.GridDensity = FMath::Clamp(Preset.RecommendedPatternScale * 3.0f, 0.5f, 20.0f);
			}
		}
		else
		{
			TargetActor->ShapeType = ERVDPrimitiveType::Polygon;
			TargetActor->PolygonStyle.bGenerateGroundFill = true;
			TargetActor->PolygonStyle.FillMaterial = Preset.Material;
			if (bApplyRecommendedParams)
			{
				TargetActor->PolygonStyle.FillColor = Preset.RecommendedColor;
				TargetActor->PolygonStyle.EmissiveStrength = Preset.RecommendedEmissiveStrength;
				TargetActor->PolygonStyle.GridDensity = FMath::Clamp(Preset.RecommendedPatternScale * 3.0f, 0.5f, 20.0f);
			}
		}
		break;

	case ERVDMaterialCategory::Wall:
	{
		const FString WallMatStr = Preset.Material.ToSoftObjectPath().ToString();
		ERVDPolygonWallStyle ResolvedWallStyle = ERVDPolygonWallStyle::HologramScan;
		if (WallMatStr.Contains(TEXT("CubeMatrix"))) { ResolvedWallStyle = ERVDPolygonWallStyle::KineticCubeMatrix; }
		else if (WallMatStr.Contains(TEXT("DualHexArmor"))) { ResolvedWallStyle = ERVDPolygonWallStyle::DualToneHexArmor; }
		else if (WallMatStr.Contains(TEXT("FrostedDataBus"))) { ResolvedWallStyle = ERVDPolygonWallStyle::FrostedDataBus; }
		else if (WallMatStr.Contains(TEXT("VoronoiFracture"))) { ResolvedWallStyle = ERVDPolygonWallStyle::VoronoiFracture; }
		else if (WallMatStr.Contains(TEXT("CyberPCB"))) { ResolvedWallStyle = ERVDPolygonWallStyle::CyberPCBTrace; }
		else if (WallMatStr.Contains(TEXT("CityBoundary"))) { ResolvedWallStyle = ERVDPolygonWallStyle::SmartCityBoundary; }
		else if (WallMatStr.Contains(TEXT("HexShield"))) { ResolvedWallStyle = ERVDPolygonWallStyle::HexEnergyShield; }
		else if (WallMatStr.Contains(TEXT("HazardStripe"))) { ResolvedWallStyle = ERVDPolygonWallStyle::HazardStripe; }
		else if (WallMatStr.Contains(TEXT("CrossGrid"))) { ResolvedWallStyle = ERVDPolygonWallStyle::DualLayerCrossGrid; }
		else if (WallMatStr.Contains(TEXT("FogDotMatrix"))) { ResolvedWallStyle = ERVDPolygonWallStyle::FogDotMatrix; }
		else if (WallMatStr.Contains(TEXT("EnergyCurtain"))) { ResolvedWallStyle = ERVDPolygonWallStyle::EnergyCurtain; }

		if (TargetActor->ShapeType == ERVDPrimitiveType::CircleEllipse)
		{
			if (TargetActor->CircleStyle.WallHeightCm < 20.0f)
			{
				TargetActor->CircleStyle.WallHeightCm = 240.0f;
			}
			TargetActor->CircleStyle.WallStyle = ResolvedWallStyle;
			TargetActor->CircleStyle.WallMaterial = Preset.Material;
			if (bApplyRecommendedParams)
			{
				TargetActor->CircleStyle.WallColor = Preset.RecommendedColor;
				TargetActor->CircleStyle.WallScanSpeed = Preset.RecommendedAnimSpeed;
				TargetActor->CircleStyle.WallPatternScale = Preset.RecommendedPatternScale;
			}
		}
		else
		{
			TargetActor->ShapeType = ERVDPrimitiveType::Polygon;
			if (TargetActor->PolygonStyle.WallHeightCm < 20.0f)
			{
				TargetActor->PolygonStyle.WallHeightCm = 240.0f;
			}
			TargetActor->PolygonStyle.WallStyle = ResolvedWallStyle;
			TargetActor->PolygonStyle.WallMaterial = Preset.Material;
			if (bApplyRecommendedParams)
			{
				TargetActor->PolygonStyle.WallColor = Preset.RecommendedColor;
				TargetActor->PolygonStyle.WallScanSpeed = Preset.RecommendedAnimSpeed;
				TargetActor->PolygonStyle.WallPatternScale = Preset.RecommendedPatternScale;
			}
		}
		break;
	}

	case ERVDMaterialCategory::POI:
	default:
		return false;
	}

	return TargetActor->RebuildShape();
}

bool URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(
	ARVDVectorShapeActor* TargetActor,
	const FString& KeywordOrKey,
	UDataTable* OptionalPresetTable,
	const bool bApplyRecommendedParams)
{
	if (!IsValid(TargetActor))
	{
		return false;
	}
	const FString Trimmed = KeywordOrKey.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		return false;
	}

	FRVDMaterialPresetRow ExactMatch;
	if (FindMaterialPresetByKey(FName(*Trimmed), ExactMatch, OptionalPresetTable))
	{
		return ApplyMaterialPresetToShapeActor(TargetActor, ExactMatch, bApplyRecommendedParams);
	}

	TArray<FRVDMaterialPresetRow> Matches;
	SearchMaterialPresetsByKeyword(Trimmed, false, ERVDMaterialCategory::Ribbon, Matches, OptionalPresetTable);
	if (Matches.IsEmpty())
	{
		return false;
	}

	// 若命中多条，优先挑选与当前 TargetActor->ShapeType 最匹配的分类
	for (const FRVDMaterialPresetRow& Row : Matches)
	{
		if ((TargetActor->ShapeType == ERVDPrimitiveType::Ribbon && Row.Category == ERVDMaterialCategory::Ribbon)
			|| (TargetActor->ShapeType == ERVDPrimitiveType::Pipe && Row.Category == ERVDMaterialCategory::Pipe)
			|| ((TargetActor->ShapeType == ERVDPrimitiveType::Polygon || TargetActor->ShapeType == ERVDPrimitiveType::CircleEllipse)
				&& (Row.Category == ERVDMaterialCategory::Wall || Row.Category == ERVDMaterialCategory::ZoneFill)))
		{
			return ApplyMaterialPresetToShapeActor(TargetActor, Row, bApplyRecommendedParams);
		}
	}

	return ApplyMaterialPresetToShapeActor(TargetActor, Matches[0], bApplyRecommendedParams);
}
