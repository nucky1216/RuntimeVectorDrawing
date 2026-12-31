// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDJsonBlueprintLibrary.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/DataTable.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInterface.h"
#include "RVDMaterialPresetLibrary.h"
#include "RVDPOIActor.h"
#include "RVDDrawingSubsystem.h"
#include "RVDVectorShapeActor.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace RVDJsonInternal
{
	static bool TryGetNumberCaseInsensitive(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key, double& OutVal)
	{
		if (!Obj.IsValid())
		{
			return false;
		}
		if (Obj->TryGetNumberField(Key, OutVal))
		{
			return true;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Obj->Values)
		{
			if (Pair.Key.Equals(Key, ESearchCase::IgnoreCase) && Pair.Value.IsValid() && Pair.Value->Type == EJson::Number)
			{
				OutVal = Pair.Value->AsNumber();
				return true;
			}
		}
		return false;
	}

	static bool TryGetBoolCaseInsensitive(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key, bool& OutVal)
	{
		if (!Obj.IsValid())
		{
			return false;
		}
		if (Obj->TryGetBoolField(Key, OutVal))
		{
			return true;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Obj->Values)
		{
			if (Pair.Key.Equals(Key, ESearchCase::IgnoreCase) && Pair.Value.IsValid() && Pair.Value->Type == EJson::Boolean)
			{
				OutVal = Pair.Value->AsBool();
				return true;
			}
		}
		return false;
	}

	static bool TryGetStringCaseInsensitive(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key, FString& OutVal)
	{
		if (!Obj.IsValid())
		{
			return false;
		}
		if (Obj->TryGetStringField(Key, OutVal))
		{
			return true;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Obj->Values)
		{
			if (Pair.Key.Equals(Key, ESearchCase::IgnoreCase) && Pair.Value.IsValid() && Pair.Value->Type == EJson::String)
			{
				OutVal = Pair.Value->AsString();
				return true;
			}
		}
		return false;
	}

	static TSharedPtr<FJsonValue> FindValueCaseInsensitive(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key)
	{
		if (!Obj.IsValid())
		{
			return nullptr;
		}
		if (const TSharedPtr<FJsonValue>* Exact = Obj->Values.Find(Key))
		{
			return *Exact;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Obj->Values)
		{
			if (Pair.Key.Equals(Key, ESearchCase::IgnoreCase))
			{
				return Pair.Value;
			}
		}
		return nullptr;
	}

	static bool ParseVectorFromValue(const TSharedPtr<FJsonValue>& Val, FVector& OutVec)
	{
		if (!Val.IsValid())
		{
			return false;
		}
		if (Val->Type == EJson::Array)
		{
			const TArray<TSharedPtr<FJsonValue>>& Arr = Val->AsArray();
			if (Arr.Num() >= 2 && Arr[0].IsValid() && Arr[1].IsValid())
			{
				const double X = Arr[0]->AsNumber();
				const double Y = Arr[1]->AsNumber();
				const double Z = (Arr.Num() >= 3 && Arr[2].IsValid()) ? Arr[2]->AsNumber() : 0.0;
				OutVec = FVector(X, Y, Z);
				return true;
			}
		}
		else if (Val->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> VecObj = Val->AsObject();
			double X = 0.0, Y = 0.0, Z = 0.0;
			const bool bHasX = TryGetNumberCaseInsensitive(VecObj, TEXT("x"), X);
			const bool bHasY = TryGetNumberCaseInsensitive(VecObj, TEXT("y"), Y);
			TryGetNumberCaseInsensitive(VecObj, TEXT("z"), Z);
			if (bHasX || bHasY)
			{
				OutVec = FVector(X, Y, Z);
				return true;
			}
		}
		return false;
	}

	static bool ParsePointsArray(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key, TArray<FVector>& OutPoints)
	{
		OutPoints.Reset();
		const TSharedPtr<FJsonValue> ArrVal = FindValueCaseInsensitive(Obj, Key);
		if (!ArrVal.IsValid() || ArrVal->Type != EJson::Array)
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>& Arr = ArrVal->AsArray();
		OutPoints.Reserve(Arr.Num());
		for (const TSharedPtr<FJsonValue>& Elem : Arr)
		{
			FVector Pt = FVector::ZeroVector;
			if (ParseVectorFromValue(Elem, Pt))
			{
				OutPoints.Add(Pt);
			}
		}
		return !OutPoints.IsEmpty();
	}

	static bool ParseColorFromValue(const TSharedPtr<FJsonValue>& Val, FLinearColor& OutColor)
	{
		if (!Val.IsValid())
		{
			return false;
		}
		if (Val->Type == EJson::String)
		{
			const FString Hex = Val->AsString().TrimStartAndEnd();
			if (!Hex.IsEmpty())
			{
				const FColor SRGB = FColor::FromHex(Hex);
				OutColor = FLinearColor(SRGB);
				return true;
			}
		}
		else if (Val->Type == EJson::Array)
		{
			const TArray<TSharedPtr<FJsonValue>>& Arr = Val->AsArray();
			if (Arr.Num() >= 3)
			{
				float R = static_cast<float>(Arr[0]->AsNumber());
				float G = static_cast<float>(Arr[1]->AsNumber());
				float B = static_cast<float>(Arr[2]->AsNumber());
				float A = (Arr.Num() >= 4) ? static_cast<float>(Arr[3]->AsNumber()) : 1.0f;
				// 自动兼容 0..255 整数色值与 0..1 浮点色值
				if (R > 1.01f || G > 1.01f || B > 1.01f)
				{
					R /= 255.0f; G /= 255.0f; B /= 255.0f;
					if (A > 1.01f) { A /= 255.0f; }
				}
				OutColor = FLinearColor(R, G, B, A);
				return true;
			}
		}
		else if (Val->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ColObj = Val->AsObject();
			double R = 1.0, G = 1.0, B = 1.0, A = 1.0;
			const bool bAny = TryGetNumberCaseInsensitive(ColObj, TEXT("r"), R)
				| TryGetNumberCaseInsensitive(ColObj, TEXT("g"), G)
				| TryGetNumberCaseInsensitive(ColObj, TEXT("b"), B);
			TryGetNumberCaseInsensitive(ColObj, TEXT("a"), A);
			if (bAny)
			{
				if (R > 1.01 || G > 1.01 || B > 1.01)
				{
					R /= 255.0; G /= 255.0; B /= 255.0;
					if (A > 1.01) { A /= 255.0; }
				}
				OutColor = FLinearColor(static_cast<float>(R), static_cast<float>(G), static_cast<float>(B), static_cast<float>(A));
				return true;
			}
		}
		return false;
	}

	static bool TryGetColor(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key, FLinearColor& OutColor)
	{
		return ParseColorFromValue(FindValueCaseInsensitive(Obj, Key), OutColor);
	}

	static ERVDRibbonJoinType ParseJoinType(const FString& Str, const ERVDRibbonJoinType DefaultVal)
	{
		if (Str.Equals(TEXT("Miter"), ESearchCase::IgnoreCase)) return ERVDRibbonJoinType::Miter;
		if (Str.Equals(TEXT("Square"), ESearchCase::IgnoreCase)) return ERVDRibbonJoinType::Square;
		if (Str.Equals(TEXT("Round"), ESearchCase::IgnoreCase)) return ERVDRibbonJoinType::Round;
		return DefaultVal;
	}

	static ERVDRibbonEndType ParseEndType(const FString& Str, const ERVDRibbonEndType DefaultVal)
	{
		if (Str.Equals(TEXT("Round"), ESearchCase::IgnoreCase)) return ERVDRibbonEndType::Round;
		if (Str.Equals(TEXT("Square"), ESearchCase::IgnoreCase)) return ERVDRibbonEndType::Square;
		if (Str.Equals(TEXT("ClosedLoop"), ESearchCase::IgnoreCase) || Str.Equals(TEXT("Closed"), ESearchCase::IgnoreCase)) return ERVDRibbonEndType::ClosedLoop;
		if (Str.Equals(TEXT("Butt"), ESearchCase::IgnoreCase)) return ERVDRibbonEndType::Butt;
		return DefaultVal;
	}

	static ERVDRibbonPatternMode ParsePatternMode(const FString& Str, const ERVDRibbonPatternMode DefaultVal)
	{
		if (Str.Equals(TEXT("Dashed"), ESearchCase::IgnoreCase) || Str.Equals(TEXT("Dash"), ESearchCase::IgnoreCase)) return ERVDRibbonPatternMode::Dashed;
		if (Str.Equals(TEXT("Dotted"), ESearchCase::IgnoreCase) || Str.Equals(TEXT("Dot"), ESearchCase::IgnoreCase)) return ERVDRibbonPatternMode::Dotted;
		if (Str.Equals(TEXT("Solid"), ESearchCase::IgnoreCase)) return ERVDRibbonPatternMode::Solid;
		if (Str.Equals(TEXT("FlowChevron"), ESearchCase::IgnoreCase) || Str.Equals(TEXT("Flow"), ESearchCase::IgnoreCase) || Str.Equals(TEXT("Chevron"), ESearchCase::IgnoreCase)) return ERVDRibbonPatternMode::FlowChevron;
		return DefaultVal;
	}

	static ERVDPolygonWallStyle ParseWallStyle(const FString& Str, const ERVDPolygonWallStyle DefaultVal)
	{
		if (Str.Contains(TEXT("Hex"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("蜂窝"))) return ERVDPolygonWallStyle::HexEnergyShield;
		if (Str.Contains(TEXT("Hazard"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Stripe"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("警示")) || Str.Contains(TEXT("斜纹"))) return ERVDPolygonWallStyle::HazardStripe;
		if (Str.Contains(TEXT("Cross"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Grid"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("网格"))) return ERVDPolygonWallStyle::DualLayerCrossGrid;
		if (Str.Contains(TEXT("Fog"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Dot"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("柔雾")) || Str.Contains(TEXT("波点"))) return ERVDPolygonWallStyle::FogDotMatrix;
		if (Str.Contains(TEXT("Curtain"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Beam"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("幕帘")) || Str.Contains(TEXT("光柱"))) return ERVDPolygonWallStyle::EnergyCurtain;
		if (Str.Contains(TEXT("Holo"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Scan"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("全息"))) return ERVDPolygonWallStyle::HologramScan;
		return DefaultVal;
	}

	static ERVDZoneFillStyle ParseZoneFillStyle(const FString& Str, const ERVDZoneFillStyle DefaultVal)
	{
		if (Str.Contains(TEXT("Radar"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Sweep"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("雷达"))) return ERVDZoneFillStyle::RadarSweep;
		if (Str.Contains(TEXT("Grid"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Tech"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("网格"))) return ERVDZoneFillStyle::TechGrid;
		return DefaultVal;
	}

	static ERVDVertexBeamPlacement ParseBeamPlacement(const FString& Str, const ERVDVertexBeamPlacement DefaultVal)
	{
		if (Str.Contains(TEXT("Endpoint"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("起止"))) return ERVDVertexBeamPlacement::EndpointsOnly;
		if (Str.Contains(TEXT("Corner"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("拐角"))) return ERVDVertexBeamPlacement::CornersOnly;
		if (Str.Contains(TEXT("Center"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("中心"))) return ERVDVertexBeamPlacement::CenterOnly;
		if (Str.Contains(TEXT("All"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("全部"))) return ERVDVertexBeamPlacement::AllVertices;
		return DefaultVal;
	}

	static void ParseVertexBeamStyleFromJson(const TSharedPtr<FJsonObject>& RootObj, FRVDVertexBeamStyle& InOutBeam)
	{
		const TSharedPtr<FJsonValue> BeamVal = FindValueCaseInsensitive(RootObj, TEXT("vertexBeams"));
		if (!BeamVal.IsValid())
		{
			return;
		}
		if (BeamVal->Type == EJson::Boolean)
		{
			InOutBeam.bEnableVertexBeams = BeamVal->AsBool();
			return;
		}
		if (BeamVal->Type != EJson::Object)
		{
			return;
		}

		const TSharedPtr<FJsonObject> BObj = BeamVal->AsObject();
		InOutBeam.bEnableVertexBeams = true;
		TryGetBoolCaseInsensitive(BObj, TEXT("enabled"), InOutBeam.bEnableVertexBeams);

		FString PlaceStr;
		if (TryGetStringCaseInsensitive(BObj, TEXT("placement"), PlaceStr))
		{
			InOutBeam.Placement = ParseBeamPlacement(PlaceStr, InOutBeam.Placement);
		}

		double Num = 0.0;
		if (TryGetNumberCaseInsensitive(BObj, TEXT("heightCm"), Num)) { InOutBeam.BeamHeightCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(BObj, TEXT("radiusCm"), Num)) { InOutBeam.BeamRadiusCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(BObj, TEXT("topRadiusRatio"), Num)) { InOutBeam.BeamTopRadiusRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(BObj, TEXT("segments"), Num)) { InOutBeam.BeamRadialSegments = static_cast<int32>(Num); }
		if (TryGetNumberCaseInsensitive(BObj, TEXT("emissiveStrength"), Num)) { InOutBeam.EmissiveStrength = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(BObj, TEXT("opacity"), Num)) { InOutBeam.Opacity = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(BObj, TEXT("gradientPower"), Num)) { InOutBeam.GradientPower = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(BObj, TEXT("animSpeed"), Num)) { InOutBeam.AnimSpeed = static_cast<float>(Num); }
		TryGetBoolCaseInsensitive(BObj, TEXT("showBaseRing"), InOutBeam.bShowBaseRing);
		if (TryGetNumberCaseInsensitive(BObj, TEXT("baseRingMultiplier"), Num)) { InOutBeam.BaseRingRadiusMultiplier = static_cast<float>(Num); }
		TryGetColor(BObj, TEXT("color"), InOutBeam.BeamColor);

		FString MatPath;
		if (TryGetStringCaseInsensitive(BObj, TEXT("material"), MatPath) && !MatPath.IsEmpty())
		{
			InOutBeam.CustomBeamMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(MatPath));
		}
	}

	static void ApplyStyleOverridesToRibbon(const TSharedPtr<FJsonObject>& StyleObj, FRVDRibbonStyle& InOut)
	{
		if (!StyleObj.IsValid()) return;
		double Num = 0.0;
		bool bFlag = false;
		FString Str;
		FLinearColor Col;

		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("widthCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("width"), Num)) { InOut.WidthCm = static_cast<float>(Num); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("joinType"), Str)) { InOut.JoinType = ParseJoinType(Str, InOut.JoinType); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("endType"), Str)) { InOut.EndType = ParseEndType(Str, InOut.EndType); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("miterLimit"), Num)) { InOut.MiterLimit = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("cornerFilletRadiusCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("filletRadiusCm"), Num)) { InOut.CornerFilletRadiusCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("cornerArcSegments"), Num)) { InOut.CornerArcSegments = static_cast<int32>(Num); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("patternMode"), Str) || TryGetStringCaseInsensitive(StyleObj, TEXT("pattern"), Str)) { InOut.PatternMode = ParsePatternMode(Str, InOut.PatternMode); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("dashRatio"), Num)) { InOut.DashRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("heightOffsetCm"), Num)) { InOut.HeightOffsetCm = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("endArrow"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("enableEndArrowHead"), bFlag)) { InOut.bEnableEndArrowHead = bFlag; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("arrowLengthRatio"), Num)) { InOut.ArrowLengthRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("arrowWidthRatio"), Num)) { InOut.ArrowWidthRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("uvTileLengthCm"), Num)) { InOut.UVTileLengthCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("animSpeed"), Num)) { InOut.AnimSpeed = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("emissiveStrength"), Num)) { InOut.EmissiveStrength = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("opacity"), Num)) { InOut.Opacity = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("throughWall"), bFlag)) { InOut.bThroughWall = bFlag; }
		if (TryGetColor(StyleObj, TEXT("color"), Col)) { InOut.StartColor = Col; InOut.EndColor = Col; }
		if (TryGetColor(StyleObj, TEXT("startColor"), Col)) { InOut.StartColor = Col; }
		if (TryGetColor(StyleObj, TEXT("endColor"), Col)) { InOut.EndColor = Col; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("customMaterial"), Str) && !Str.IsEmpty())
		{
			InOut.CustomMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str));
		}
	}

	static void ApplyStyleOverridesToPipe(const TSharedPtr<FJsonObject>& StyleObj, FRVDPipeStyle& InOut)
	{
		if (!StyleObj.IsValid()) return;
		double Num = 0.0;
		bool bFlag = false;
		FString Str;
		FLinearColor Col;

		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("radiusCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("pipeRadiusCm"), Num)) { InOut.RadiusCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("radialSegments"), Num)) { InOut.RadialSegments = static_cast<int32>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("cornerFilletRadiusCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("filletRadiusCm"), Num)) { InOut.CornerFilletRadiusCm = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("capEnds"), bFlag)) { InOut.bCapEnds = bFlag; }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("closedLoop"), bFlag)) { InOut.bClosedLoop = bFlag; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("heightOffsetCm"), Num)) { InOut.HeightOffsetCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("uvTileLengthCm"), Num)) { InOut.UVTileLengthCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("animSpeed"), Num)) { InOut.AnimSpeed = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("emissiveStrength"), Num)) { InOut.EmissiveStrength = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("opacity"), Num)) { InOut.Opacity = static_cast<float>(Num); }
		if (TryGetColor(StyleObj, TEXT("color"), Col)) { InOut.StartColor = Col; InOut.EndColor = Col; }
		if (TryGetColor(StyleObj, TEXT("startColor"), Col)) { InOut.StartColor = Col; }
		if (TryGetColor(StyleObj, TEXT("endColor"), Col)) { InOut.EndColor = Col; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("customMaterial"), Str) && !Str.IsEmpty())
		{
			InOut.CustomMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str));
		}
	}

	static void ApplyStyleOverridesToPolygon(const TSharedPtr<FJsonObject>& StyleObj, FRVDPolygonStyle& InOut)
	{
		if (!StyleObj.IsValid()) return;
		double Num = 0.0;
		bool bFlag = false;
		FString Str;
		FLinearColor Col;

		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("groundFill"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("generateGroundFill"), bFlag)) { InOut.bGenerateGroundFill = bFlag; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("fillStyle"), Str)) { InOut.FillStyle = ParseZoneFillStyle(Str, InOut.FillStyle); }
		if (TryGetColor(StyleObj, TEXT("color"), Col)) { InOut.FillColor = Col; InOut.WallColor = Col; InOut.OutlineColor = FLinearColor(Col.R, Col.G, Col.B, 1.0f); }
		if (TryGetColor(StyleObj, TEXT("fillColor"), Col)) { InOut.FillColor = Col; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallHeightCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("wallHeight"), Num)) { InOut.WallHeightCm = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("topCap"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("generateTopCap"), bFlag)) { InOut.bGenerateTopCap = bFlag; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("wallStyle"), Str)) { InOut.WallStyle = ParseWallStyle(Str, InOut.WallStyle); }
		if (TryGetColor(StyleObj, TEXT("wallColor"), Col)) { InOut.WallColor = Col; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallGradientPower"), Num)) { InOut.WallGradientPower = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallScanSpeed"), Num)) { InOut.WallScanSpeed = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallPatternScale"), Num)) { InOut.WallPatternScale = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallBackgroundFill"), Num)) { InOut.WallBackgroundFill = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("drawOutline"), bFlag)) { InOut.bDrawOutline = bFlag; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("outlineWidthCm"), Num)) { InOut.OutlineWidthCm = static_cast<float>(Num); }
		if (TryGetColor(StyleObj, TEXT("outlineColor"), Col)) { InOut.OutlineColor = Col; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("heightOffsetCm"), Num)) { InOut.HeightOffsetCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("uvTileSizeCm"), Num)) { InOut.UVTileSizeCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("emissiveStrength"), Num)) { InOut.EmissiveStrength = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("gridDensity"), Num)) { InOut.GridDensity = static_cast<float>(Num); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("fillMaterial"), Str) && !Str.IsEmpty()) { InOut.FillMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str)); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("wallMaterial"), Str) && !Str.IsEmpty()) { InOut.WallMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str)); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("outlineMaterial"), Str) && !Str.IsEmpty()) { InOut.OutlineMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str)); }
	}

	static void ApplyStyleOverridesToCircle(const TSharedPtr<FJsonObject>& StyleObj, FRVDCircleStyle& InOut)
	{
		if (!StyleObj.IsValid()) return;
		double Num = 0.0;
		bool bFlag = false;
		FString Str;
		FLinearColor Col;

		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("uniformCircle"), bFlag)) { InOut.bUniformCircle = bFlag; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("radius"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("radiusCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("radiusX"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("radiusXCm"), Num))
		{
			InOut.RadiusXCm = static_cast<float>(Num);
		}
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("radiusY"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("radiusYCm"), Num))
		{
			InOut.RadiusYCm = static_cast<float>(Num);
			InOut.bUniformCircle = false;
		}
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("yawDeg"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("ellipseYawDeg"), Num))
		{
			InOut.EllipseYawDeg = static_cast<float>(Num);
		}
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("segments"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("circleSegments"), Num)) { InOut.CircleSegments = static_cast<int32>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("innerHoleRatio"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("innerHoleRadiusRatio"), Num)) { InOut.InnerHoleRadiusRatio = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("groundFill"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("generateGroundFill"), bFlag)) { InOut.bGenerateGroundFill = bFlag; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("fillStyle"), Str)) { InOut.FillStyle = ParseZoneFillStyle(Str, InOut.FillStyle); }
		if (TryGetColor(StyleObj, TEXT("color"), Col)) { InOut.FillColor = Col; InOut.WallColor = Col; InOut.OutlineColor = FLinearColor(Col.R, Col.G, Col.B, 1.0f); }
		if (TryGetColor(StyleObj, TEXT("fillColor"), Col)) { InOut.FillColor = Col; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallHeightCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("wallHeight"), Num)) { InOut.WallHeightCm = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("topCap"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("generateTopCap"), bFlag)) { InOut.bGenerateTopCap = bFlag; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("wallStyle"), Str)) { InOut.WallStyle = ParseWallStyle(Str, InOut.WallStyle); }
		if (TryGetColor(StyleObj, TEXT("wallColor"), Col)) { InOut.WallColor = Col; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallGradientPower"), Num)) { InOut.WallGradientPower = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallScanSpeed"), Num)) { InOut.WallScanSpeed = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallPatternScale"), Num)) { InOut.WallPatternScale = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("wallBackgroundFill"), Num)) { InOut.WallBackgroundFill = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("drawOutline"), bFlag)) { InOut.bDrawOutline = bFlag; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("outlineWidthCm"), Num)) { InOut.OutlineWidthCm = static_cast<float>(Num); }
		if (TryGetColor(StyleObj, TEXT("outlineColor"), Col)) { InOut.OutlineColor = Col; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("heightOffsetCm"), Num)) { InOut.HeightOffsetCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("fillAnimSpeed"), Num)) { InOut.FillAnimSpeed = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("emissiveStrength"), Num)) { InOut.EmissiveStrength = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("gridDensity"), Num)) { InOut.GridDensity = static_cast<float>(Num); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("fillMaterial"), Str) && !Str.IsEmpty()) { InOut.FillMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str)); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("wallMaterial"), Str) && !Str.IsEmpty()) { InOut.WallMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str)); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("outlineMaterial"), Str) && !Str.IsEmpty()) { InOut.OutlineMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str)); }
	}

	static void ApplyStyleOverridesToPOI(const TSharedPtr<FJsonObject>& StyleObj, FRVDPOIStyle& InOut)
	{
		if (!StyleObj.IsValid()) return;
		double Num = 0.0;
		bool bFlag = false;
		FString Str;
		FLinearColor Col;

		if (TryGetStringCaseInsensitive(StyleObj, TEXT("title"), Str)) { InOut.Title = FText::FromString(Str); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("subtitle"), Str)) { InOut.Subtitle = FText::FromString(Str); }
		if (TryGetColor(StyleObj, TEXT("color"), Col) || TryGetColor(StyleObj, TEXT("accentColor"), Col)) { InOut.AccentColor = Col; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("pinHeightCm"), Num)) { InOut.PinHeightCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("anchorRadiusCm"), Num)) { InOut.AnchorRadiusCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("iconPixelSize"), Num)) { InOut.IconPixelSize = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("pulseSpeed"), Num)) { InOut.PulseSpeed = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("showAnchorPinMesh"), bFlag)) { InOut.bShowAnchorPinMesh = bFlag; }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("enableClickHit"), bFlag)) { InOut.bEnableClickHit = bFlag; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("iconTexture"), Str) && !Str.IsEmpty())
		{
			InOut.IconTexture = TSoftObjectPtr<UTexture2D>(FSoftObjectPath(Str));
		}
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("customMaterial"), Str) && !Str.IsEmpty())
		{
			InOut.CustomPulseRingMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Str));
		}
	}

	static bool SpawnFromNativeJsonObject(
		URVDDrawingSubsystem* DrawSub,
		const TSharedPtr<FJsonObject>& RootObj,
		FGuid& OutItemId,
		FString& OutError)
	{
		OutItemId.Invalidate();
		OutError.Reset();

		if (!IsValid(DrawSub) || !RootObj.IsValid())
		{
			OutError = TEXT("无效的 DrawingSubsystem 或 JSON 对象");
			return false;
		}

		FString TypeStr;
		if (!TryGetStringCaseInsensitive(RootObj, TEXT("type"), TypeStr))
		{
			OutError = TEXT("JSON 缺少必填字段 \"type\"（可选: poi / ribbon / pipe / polygon / circle / ellipse）");
			return false;
		}
		TypeStr = TypeStr.TrimStartAndEnd();

		// 支持扁平字段或嵌套 "style": { ... } 子对象两种 JSON 风格
		TSharedPtr<FJsonObject> StyleSubObj;
		if (const TSharedPtr<FJsonValue> StyleVal = FindValueCaseInsensitive(RootObj, TEXT("style")))
		{
			if (StyleVal->Type == EJson::Object)
			{
				StyleSubObj = StyleVal->AsObject();
			}
		}

		FString PresetKeyword;
		if (!TryGetStringCaseInsensitive(RootObj, TEXT("materialPreset"), PresetKeyword))
		{
			TryGetStringCaseInsensitive(RootObj, TEXT("materialKeyword"), PresetKeyword);
		}
		if (PresetKeyword.IsEmpty() && StyleSubObj.IsValid())
		{
			if (!TryGetStringCaseInsensitive(StyleSubObj, TEXT("materialPreset"), PresetKeyword))
			{
				TryGetStringCaseInsensitive(StyleSubObj, TEXT("materialKeyword"), PresetKeyword);
			}
		}

		// POI 类型
		if (TypeStr.Equals(TEXT("poi"), ESearchCase::IgnoreCase))
		{
			FVector Location = FVector::ZeroVector;
			const bool bGotLoc = ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("location")), Location)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("position")), Location)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("center")), Location);
			if (!bGotLoc)
			{
				OutError = TEXT("POI JSON 缺少 \"location\" / \"position\" 坐标字段");
				return false;
			}
			FRVDPOIStyle POIStyle = DrawSub->GetActivePOIStyle();
			ApplyStyleOverridesToPOI(RootObj, POIStyle);
			ApplyStyleOverridesToPOI(StyleSubObj, POIStyle);
			OutItemId = DrawSub->SpawnPOI(Location, POIStyle);
			if (!OutItemId.IsValid())
			{
				OutError = TEXT("SpawnPOI 失败");
				return false;
			}
			return true;
		}

		// 圆形 / 椭圆类型
		if (TypeStr.Equals(TEXT("circle"), ESearchCase::IgnoreCase)
			|| TypeStr.Equals(TEXT("ellipse"), ESearchCase::IgnoreCase)
			|| TypeStr.Equals(TEXT("circleEllipse"), ESearchCase::IgnoreCase))
		{
			FVector Center = FVector::ZeroVector;
			const bool bGotCenter = ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("center")), Center)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("location")), Center)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("position")), Center);
			if (!bGotCenter)
			{
				OutError = TEXT("圆形/椭圆 JSON 缺少 \"center\" 坐标字段");
				return false;
			}

			FRVDCircleStyle CircleStyle = DrawSub->GetActiveCircleStyle();
			CircleStyle.bUniformCircle = !TypeStr.Equals(TEXT("ellipse"), ESearchCase::IgnoreCase);
			ApplyStyleOverridesToCircle(RootObj, CircleStyle);
			ApplyStyleOverridesToCircle(StyleSubObj, CircleStyle);

			FRVDVertexBeamStyle BeamStyle = DrawSub->GetActiveVertexBeamStyle();
			ParseVertexBeamStyleFromJson(RootObj, BeamStyle);

			const FRVDVertexBeamStyle SavedBeam = DrawSub->GetActiveVertexBeamStyle();
			DrawSub->SetActiveVertexBeamStyle(BeamStyle);
			OutItemId = DrawSub->SpawnCircleEllipse(Center, CircleStyle);
			DrawSub->SetActiveVertexBeamStyle(SavedBeam);

			if (!OutItemId.IsValid())
			{
				OutError = TEXT("SpawnCircleEllipse 失败");
				return false;
			}
			if (!PresetKeyword.IsEmpty())
			{
				if (ARVDVectorShapeActor* ShapeActor = Cast<ARVDVectorShapeActor>(DrawSub->FindDrawnItemActor(OutItemId)))
				{
					URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(ShapeActor, PresetKeyword, nullptr, false);
				}
			}
			return true;
		}

		// 条带 / 管道 / 多边形均需要 points 控制点数组
		TArray<FVector> Points;
		if (!ParsePointsArray(RootObj, TEXT("points"), Points))
		{
			OutError = TEXT("JSON 缺少有效 \"points\" 坐标数组");
			return false;
		}

		FRVDVertexBeamStyle BeamStyle = DrawSub->GetActiveVertexBeamStyle();
		ParseVertexBeamStyleFromJson(RootObj, BeamStyle);
		const FRVDVertexBeamStyle SavedBeam = DrawSub->GetActiveVertexBeamStyle();
		DrawSub->SetActiveVertexBeamStyle(BeamStyle);

		bool bSmoothSpline = false;
		TryGetBoolCaseInsensitive(RootObj, TEXT("smoothSpline"), bSmoothSpline);
		if (StyleSubObj.IsValid())
		{
			TryGetBoolCaseInsensitive(StyleSubObj, TEXT("smoothSpline"), bSmoothSpline);
		}

		if (TypeStr.Equals(TEXT("ribbon"), ESearchCase::IgnoreCase))
		{
			if (Points.Num() < 2)
			{
				DrawSub->SetActiveVertexBeamStyle(SavedBeam);
				OutError = TEXT("Ribbon 至少需要 2 个控制点");
				return false;
			}
			FRVDRibbonStyle RibbonStyle = DrawSub->GetActiveRibbonStyle();
			ApplyStyleOverridesToRibbon(RootObj, RibbonStyle);
			ApplyStyleOverridesToRibbon(StyleSubObj, RibbonStyle);
			OutItemId = DrawSub->SpawnRibbon(Points, RibbonStyle, bSmoothSpline);
		}
		else if (TypeStr.Equals(TEXT("pipe"), ESearchCase::IgnoreCase))
		{
			if (Points.Num() < 2)
			{
				DrawSub->SetActiveVertexBeamStyle(SavedBeam);
				OutError = TEXT("Pipe 至少需要 2 个控制点");
				return false;
			}
			FRVDPipeStyle PipeStyle = DrawSub->GetActivePipeStyle();
			ApplyStyleOverridesToPipe(RootObj, PipeStyle);
			ApplyStyleOverridesToPipe(StyleSubObj, PipeStyle);
			OutItemId = DrawSub->SpawnPipe(Points, PipeStyle, bSmoothSpline);
		}
		else if (TypeStr.Equals(TEXT("polygon"), ESearchCase::IgnoreCase))
		{
			if (Points.Num() < 3)
			{
				DrawSub->SetActiveVertexBeamStyle(SavedBeam);
				OutError = TEXT("Polygon 至少需要 3 个边界点");
				return false;
			}
			FRVDPolygonStyle PolyStyle = DrawSub->GetActivePolygonStyle();
			ApplyStyleOverridesToPolygon(RootObj, PolyStyle);
			ApplyStyleOverridesToPolygon(StyleSubObj, PolyStyle);
			OutItemId = DrawSub->SpawnPolygon(Points, PolyStyle);
		}
		else
		{
			DrawSub->SetActiveVertexBeamStyle(SavedBeam);
			OutError = FString::Printf(TEXT("未知图元类型 \"%s\"（支持: poi / ribbon / pipe / polygon / circle / ellipse）"), *TypeStr);
			return false;
		}

		DrawSub->SetActiveVertexBeamStyle(SavedBeam);

		if (!OutItemId.IsValid())
		{
			OutError = FString::Printf(TEXT("图元 \"%s\" 几何构建失败"), *TypeStr);
			return false;
		}

		if (!PresetKeyword.IsEmpty())
		{
			if (ARVDVectorShapeActor* ShapeActor = Cast<ARVDVectorShapeActor>(DrawSub->FindDrawnItemActor(OutItemId)))
			{
				// 保留用户 JSON 中显式覆盖的颜色/尺寸，仅替换材质槽位
				URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(ShapeActor, PresetKeyword, nullptr, false);
			}
		}
		return true;
	}
}

bool URVDJsonBlueprintLibrary::SpawnFromJsonLibraryObject(
	const UObject* WorldContextObject,
	const FJsonLibraryObject& JsonObject,
	FGuid& OutItemId,
	FString& OutError)
{
	if (!JsonObject.IsValid())
	{
		OutError = TEXT("传入的 FJsonLibraryObject 无效或为空");
		return false;
	}
	return SpawnFromJsonString(WorldContextObject, JsonObject.Stringify(), OutItemId, OutError);
}

int32 URVDJsonBlueprintLibrary::SpawnBatchFromJsonLibraryList(
	const UObject* WorldContextObject,
	const FJsonLibraryList& JsonList,
	TArray<FGuid>& OutItemIds,
	FString& OutError)
{
	OutItemIds.Reset();
	if (!JsonList.IsValid())
	{
		OutError = TEXT("传入的 FJsonLibraryList 无效或为空");
		return 0;
	}
	return SpawnBatchFromJsonString(WorldContextObject, JsonList.Stringify(), OutItemIds, OutError);
}

bool URVDJsonBlueprintLibrary::UpdateItemFromJsonLibraryObject(
	const UObject* WorldContextObject,
	const FGuid ItemId,
	const FJsonLibraryObject& JsonObject,
	FString& OutError)
{
	OutError.Reset();
	URVDDrawingSubsystem* DrawSub = URVDDrawingSubsystem::Get(WorldContextObject);
	if (!IsValid(DrawSub))
	{
		OutError = TEXT("无法获取当前世界的 URVDDrawingSubsystem");
		return false;
	}
	AActor* ExistingActor = DrawSub->FindDrawnItemActor(ItemId);
	if (!IsValid(ExistingActor))
	{
		OutError = FString::Printf(TEXT("未找到 ID=%s 对应的图元"), *ItemId.ToString());
		return false;
	}

	TSharedPtr<FJsonObject> RootObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonObject.Stringify());
	if (!FJsonSerializer::Deserialize(Reader, RootObj) || !RootObj.IsValid())
	{
		OutError = TEXT("无法解析 FJsonLibraryObject 内容");
		return false;
	}

	TSharedPtr<FJsonObject> StyleSubObj;
	if (const TSharedPtr<FJsonValue> StyleVal = RVDJsonInternal::FindValueCaseInsensitive(RootObj, TEXT("style")))
	{
		if (StyleVal->Type == EJson::Object)
		{
			StyleSubObj = StyleVal->AsObject();
		}
	}

	if (ARVDPOIActor* POIActor = Cast<ARVDPOIActor>(ExistingActor))
	{
		FVector NewLoc;
		if (RVDJsonInternal::ParseVectorFromValue(RVDJsonInternal::FindValueCaseInsensitive(RootObj, TEXT("location")), NewLoc)
			|| RVDJsonInternal::ParseVectorFromValue(RVDJsonInternal::FindValueCaseInsensitive(RootObj, TEXT("position")), NewLoc))
		{
			POIActor->SetActorLocation(NewLoc);
		}
		RVDJsonInternal::ApplyStyleOverridesToPOI(RootObj, POIActor->POIStyle);
		RVDJsonInternal::ApplyStyleOverridesToPOI(StyleSubObj, POIActor->POIStyle);
		POIActor->RefreshVisuals();
		DrawSub->RefreshDrawnItemRecordFromActor(ItemId);
		return true;
	}

	if (ARVDVectorShapeActor* ShapeActor = Cast<ARVDVectorShapeActor>(ExistingActor))
	{
		RVDJsonInternal::ParseVertexBeamStyleFromJson(RootObj, ShapeActor->VertexBeamStyle);

		if (ShapeActor->ShapeType == ERVDPrimitiveType::CircleEllipse)
		{
			FVector NewCenter;
			if (RVDJsonInternal::ParseVectorFromValue(RVDJsonInternal::FindValueCaseInsensitive(RootObj, TEXT("center")), NewCenter))
			{
				ShapeActor->SetActorLocation(NewCenter);
			}
			RVDJsonInternal::ApplyStyleOverridesToCircle(RootObj, ShapeActor->CircleStyle);
			RVDJsonInternal::ApplyStyleOverridesToCircle(StyleSubObj, ShapeActor->CircleStyle);
			ShapeActor->RebuildShape();
		}
		else
		{
			if (ShapeActor->ShapeType == ERVDPrimitiveType::Ribbon)
			{
				RVDJsonInternal::ApplyStyleOverridesToRibbon(RootObj, ShapeActor->RibbonStyle);
				RVDJsonInternal::ApplyStyleOverridesToRibbon(StyleSubObj, ShapeActor->RibbonStyle);
			}
			else if (ShapeActor->ShapeType == ERVDPrimitiveType::Pipe)
			{
				RVDJsonInternal::ApplyStyleOverridesToPipe(RootObj, ShapeActor->PipeStyle);
				RVDJsonInternal::ApplyStyleOverridesToPipe(StyleSubObj, ShapeActor->PipeStyle);
			}
			else if (ShapeActor->ShapeType == ERVDPrimitiveType::Polygon)
			{
				RVDJsonInternal::ApplyStyleOverridesToPolygon(RootObj, ShapeActor->PolygonStyle);
				RVDJsonInternal::ApplyStyleOverridesToPolygon(StyleSubObj, ShapeActor->PolygonStyle);
			}

			TArray<FVector> NewPoints;
			if (RVDJsonInternal::ParsePointsArray(RootObj, TEXT("points"), NewPoints))
			{
				bool bSmooth = ShapeActor->bUseSplineSampling;
				RVDJsonInternal::TryGetBoolCaseInsensitive(RootObj, TEXT("smoothSpline"), bSmooth);
				ShapeActor->SetWorldPointsAndRebuild(NewPoints, ShapeActor->ShapeType, bSmooth);
			}
			else
			{
				ShapeActor->RebuildShape();
			}
		}

		FString PresetKeyword;
		if (RVDJsonInternal::TryGetStringCaseInsensitive(RootObj, TEXT("materialPreset"), PresetKeyword)
			|| RVDJsonInternal::TryGetStringCaseInsensitive(RootObj, TEXT("materialKeyword"), PresetKeyword))
		{
			if (!PresetKeyword.IsEmpty())
			{
				URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(ShapeActor, PresetKeyword, nullptr, false);
			}
		}

		DrawSub->RefreshDrawnItemRecordFromActor(ItemId);
		return true;
	}

	OutError = TEXT("目标 Actor 类型不受支持");
	return false;
}

FJsonLibraryList URVDJsonBlueprintLibrary::ExportDrawnItemsToJsonLibraryList(const UObject* WorldContextObject)
{
	FJsonLibraryList ResultList;
	URVDDrawingSubsystem* DrawSub = URVDDrawingSubsystem::Get(WorldContextObject);
	if (!IsValid(DrawSub))
	{
		return ResultList;
	}

	TArray<FRVDDrawnItemRecord> Records;
	DrawSub->GetAllDrawnItems(Records);
	for (const FRVDDrawnItemRecord& Rec : Records)
	{
		FJsonLibraryObject ItemObj;
		ItemObj.SetString(TEXT("id"), Rec.ItemId.ToString());
		ItemObj.SetString(TEXT("name"), Rec.DisplayName.ToString());

		const TCHAR* TypeStr = TEXT("ribbon");
		switch (Rec.PrimitiveType)
		{
		case ERVDPrimitiveType::POI:           TypeStr = TEXT("poi"); break;
		case ERVDPrimitiveType::Pipe:          TypeStr = TEXT("pipe"); break;
		case ERVDPrimitiveType::Polygon:       TypeStr = TEXT("polygon"); break;
		case ERVDPrimitiveType::CircleEllipse: TypeStr = TEXT("circle"); break;
		case ERVDPrimitiveType::Ribbon:
		default:                               TypeStr = TEXT("ribbon"); break;
		}
		ItemObj.SetString(TEXT("type"), TypeStr);
		ItemObj.SetFloat(TEXT("lengthOrPerimeterCm"), Rec.LengthOrPerimeterCm);
		ItemObj.SetFloat(TEXT("areaSquareMeters"), Rec.AreaSquareMeters);

		FJsonLibraryList PtsList;
		for (const FVector& P : Rec.WorldPoints)
		{
			FJsonLibraryObject PtObj;
			PtObj.SetNumber(TEXT("x"), P.X);
			PtObj.SetNumber(TEXT("y"), P.Y);
			PtObj.SetNumber(TEXT("z"), P.Z);
			PtsList.AddObject(PtObj);
		}
		ItemObj.SetList(TEXT("points"), PtsList);
		ResultList.AddObject(ItemObj);
	}
	return ResultList;
}

bool URVDJsonBlueprintLibrary::SpawnFromJsonString(
	const UObject* WorldContextObject,
	const FString& JsonString,
	FGuid& OutItemId,
	FString& OutError)
{
	OutItemId.Invalidate();
	OutError.Reset();

	URVDDrawingSubsystem* DrawSub = URVDDrawingSubsystem::Get(WorldContextObject);
	if (!IsValid(DrawSub))
	{
		OutError = TEXT("无法获取当前世界的 URVDDrawingSubsystem");
		return false;
	}

	TSharedPtr<FJsonObject> RootObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonString);
	if (!FJsonSerializer::Deserialize(Reader, RootObj) || !RootObj.IsValid())
	{
		OutError = TEXT("JSON 字符串语法无效（期望顶层 JSON Object）");
		return false;
	}

	return RVDJsonInternal::SpawnFromNativeJsonObject(DrawSub, RootObj, OutItemId, OutError);
}

int32 URVDJsonBlueprintLibrary::SpawnBatchFromJsonString(
	const UObject* WorldContextObject,
	const FString& JsonString,
	TArray<FGuid>& OutItemIds,
	FString& OutError)
{
	OutItemIds.Reset();
	OutError.Reset();

	URVDDrawingSubsystem* DrawSub = URVDDrawingSubsystem::Get(WorldContextObject);
	if (!IsValid(DrawSub))
	{
		OutError = TEXT("无法获取当前世界的 URVDDrawingSubsystem");
		return 0;
	}

	TSharedPtr<FJsonValue> RootVal;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonString);
	if (!FJsonSerializer::Deserialize(Reader, RootVal) || !RootVal.IsValid())
	{
		OutError = TEXT("批量 JSON 解析失败");
		return 0;
	}

	const TArray<TSharedPtr<FJsonValue>>* ItemsArray = nullptr;
	if (RootVal->Type == EJson::Array)
	{
		ItemsArray = &RootVal->AsArray();
	}
	else if (RootVal->Type == EJson::Object)
	{
		const TSharedPtr<FJsonValue> ItemsField = RVDJsonInternal::FindValueCaseInsensitive(RootVal->AsObject(), TEXT("items"));
		if (ItemsField.IsValid() && ItemsField->Type == EJson::Array)
		{
			ItemsArray = &ItemsField->AsArray();
		}
	}

	if (!ItemsArray)
	{
		OutError = TEXT("批量 JSON 须为数组 [...] 或包含 \"items\": [...] 的对象");
		return 0;
	}

	int32 SuccessCount = 0;
	TArray<FString> Errors;
	for (int32 idx = 0; idx < ItemsArray->Num(); ++idx)
	{
		const TSharedPtr<FJsonValue>& Elem = (*ItemsArray)[idx];
		if (!Elem.IsValid() || Elem->Type != EJson::Object)
		{
			Errors.Add(FString::Printf(TEXT("[%d] 非 JSON 对象"), idx));
			continue;
		}
		FGuid CreatedId;
		FString ItemErr;
		if (RVDJsonInternal::SpawnFromNativeJsonObject(DrawSub, Elem->AsObject(), CreatedId, ItemErr))
		{
			OutItemIds.Add(CreatedId);
			++SuccessCount;
		}
		else
		{
			Errors.Add(FString::Printf(TEXT("[%d] %s"), idx, *ItemErr));
		}
	}

	if (!Errors.IsEmpty())
	{
		OutError = FString::Join(Errors, TEXT("; "));
	}
	return SuccessCount;
}

FString URVDJsonBlueprintLibrary::GetExampleJsonString(const ERVDPrimitiveType PrimitiveType)
{
	switch (PrimitiveType)
	{
	case ERVDPrimitiveType::POI:
		return TEXT("{\n"
			"  \"type\": \"poi\",\n"
			"  \"location\": [1200, 600, 50],\n"
			"  \"title\": \"北侧重点监测点\",\n"
			"  \"subtitle\": \"实时车流监控\",\n"
			"  \"color\": \"#F59E0BFF\",\n"
			"  \"pinHeightCm\": 200,\n"
			"  \"anchorRadiusCm\": 48,\n"
			"  \"pulseSpeed\": 0.7\n"
			"}");

	case ERVDPrimitiveType::Pipe:
		return TEXT("{\n"
			"  \"type\": \"pipe\",\n"
			"  \"smoothSpline\": true,\n"
			"  \"points\": [[0, 0, 60], [600, 0, 120], [1100, 550, 260], [1600, 550, 60]],\n"
			"  \"materialPreset\": \"Pipe_DoubleHelix\",\n"
			"  \"style\": {\n"
			"    \"radiusCm\": 36,\n"
			"    \"color\": \"#22D3EEFF\",\n"
			"    \"animSpeed\": 0.85\n"
			"  },\n"
			"  \"vertexBeams\": {\n"
			"    \"enabled\": true,\n"
			"    \"placement\": \"EndpointsOnly\",\n"
			"    \"heightCm\": 360,\n"
			"    \"color\": \"#38BDF8FF\"\n"
			"  }\n"
			"}");

	case ERVDPrimitiveType::Polygon:
		return TEXT("{\n"
			"  \"type\": \"polygon\",\n"
			"  \"points\": [[0, 0, 50], [900, 0, 50], [900, 620, 50], [460, 620, 50], [460, 980, 50], [0, 980, 50]],\n"
			"  \"style\": {\n"
			"    \"groundFill\": true,\n"
			"    \"fillStyle\": \"TechGrid\",\n"
			"    \"fillColor\": \"#1E88E580\",\n"
			"    \"wallHeightCm\": 260,\n"
			"    \"topCap\": true,\n"
			"    \"wallStyle\": \"HexEnergyShield\",\n"
			"    \"wallColor\": \"#22D3EED8\",\n"
			"    \"wallPatternScale\": 1.2,\n"
			"    \"drawOutline\": true,\n"
			"    \"outlineWidthCm\": 22\n"
			"  },\n"
			"  \"vertexBeams\": {\n"
			"    \"enabled\": true,\n"
			"    \"placement\": \"AllVertices\",\n"
			"    \"heightCm\": 420,\n"
			"    \"radiusCm\": 20,\n"
			"    \"showBaseRing\": true\n"
			"  }\n"
			"}");

	case ERVDPrimitiveType::CircleEllipse:
		return TEXT("{\n"
			"  \"type\": \"ellipse\",\n"
			"  \"center\": [400, 400, 50],\n"
			"  \"style\": {\n"
			"    \"radiusXCm\": 520,\n"
			"    \"radiusYCm\": 320,\n"
			"    \"yawDeg\": 25,\n"
			"    \"segments\": 56,\n"
			"    \"innerHoleRatio\": 0.0,\n"
			"    \"groundFill\": true,\n"
			"    \"fillStyle\": \"RadarSweep\",\n"
			"    \"fillColor\": \"#14B8A699\",\n"
			"    \"wallHeightCm\": 240,\n"
			"    \"topCap\": false,\n"
			"    \"wallStyle\": \"EnergyCurtain\",\n"
			"    \"wallColor\": \"#2DD4BFD8\"\n"
			"  },\n"
			"  \"vertexBeams\": {\n"
			"    \"enabled\": true,\n"
			"    \"placement\": \"CenterOnly\",\n"
			"    \"heightCm\": 480,\n"
			"    \"color\": \"#5EEAD4FF\"\n"
			"  }\n"
			"}");

	case ERVDPrimitiveType::Ribbon:
	default:
		return TEXT("{\n"
			"  \"type\": \"ribbon\",\n"
			"  \"points\": [[0, 0, 50], [750, 0, 50], [750, 750, 50]],\n"
			"  \"materialPreset\": \"Ribbon_LaserPulse\",\n"
			"  \"style\": {\n"
			"    \"widthCm\": 240,\n"
			"    \"joinType\": \"Round\",\n"
			"    \"patternMode\": \"FlowChevron\",\n"
			"    \"cornerFilletRadiusCm\": 150,\n"
			"    \"endArrow\": true,\n"
			"    \"color\": \"#38BDF8FF\",\n"
			"    \"animSpeed\": 0.75\n"
			"  },\n"
			"  \"vertexBeams\": {\n"
			"    \"enabled\": true,\n"
			"    \"placement\": \"AllVertices\",\n"
			"    \"heightCm\": 340,\n"
			"    \"radiusCm\": 20,\n"
			"    \"color\": \"#7DD3FCFF\",\n"
			"    \"showBaseRing\": true\n"
			"  }\n"
			"}");
	}
}

FJsonLibraryObject URVDJsonBlueprintLibrary::BuildExampleJsonLibraryObject(const ERVDPrimitiveType PrimitiveType)
{
	return FJsonLibraryObject::Parse(GetExampleJsonString(PrimitiveType));
}
