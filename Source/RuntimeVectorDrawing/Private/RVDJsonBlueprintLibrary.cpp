// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDJsonBlueprintLibrary.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/DataTable.h"
#include "Engine/Texture2D.h"
#include "JsonObjectConverter.h"
#include "JsonObjectWrapper.h"
#include "Materials/MaterialInterface.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Policies/PrettyJsonPrintPolicy.h"
#include "RVDMaterialPresetLibrary.h"
#include "RVDPOIActor.h"
#include "RVDDrawingSubsystem.h"
#include "RVDVectorShapeActor.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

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

	static ERVDRibbonMaterialStyle ParseRibbonStyle(const FString& Str, const ERVDRibbonMaterialStyle DefaultVal)
	{
		if (Str.Contains(TEXT("Occluded"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Shaded"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("遮挡"))) return ERVDRibbonMaterialStyle::ShadedOccludedXRay;
		if (Str.Contains(TEXT("HollowOutline"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("DoubleOutline"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("空心双边")) || Str.Contains(TEXT("轮廓"))) return ERVDRibbonMaterialStyle::HollowDoubleOutline;
		if (Str.Contains(TEXT("CyberHex"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("HexStream"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("赛博蜂窝")) || Str.Contains(TEXT("蜂窝带"))) return ERVDRibbonMaterialStyle::CyberHexStream;
		if (Str.Contains(TEXT("HoloData"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("DataStream"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Orbital"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("全息数据")) || Str.Contains(TEXT("数据流幕"))) return ERVDRibbonMaterialStyle::HoloDataStream;
		if (Str.Contains(TEXT("Tick"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Ladder"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Railroad"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("CrossX"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("刻度")) || Str.Contains(TEXT("枕木")) || Str.Contains(TEXT("铁道")) || Str.Contains(TEXT("叉号"))) return ERVDRibbonMaterialStyle::TransverseTicks;
		if (Str.Contains(TEXT("ThroughWall"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("XRay"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("穿墙"))) return ERVDRibbonMaterialStyle::ThroughWallXRay;
		if (Str.Contains(TEXT("Laser"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("激光"))) return ERVDRibbonMaterialStyle::LaserDualRail;
		if (Str.Contains(TEXT("Warning"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Hazard"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("警示"))) return ERVDRibbonMaterialStyle::WarningChevron;
		if (Str.Contains(TEXT("Neon"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Glow"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("霓虹")) || Str.Contains(TEXT("电弧"))) return ERVDRibbonMaterialStyle::NeonGlowCore;
		if (Str.Contains(TEXT("Comet"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Tracer"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("彗星"))) return ERVDRibbonMaterialStyle::CometEnergyPulse;
		if (Str.Contains(TEXT("Corner"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Node"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("拐点")) || Str.Contains(TEXT("信标"))) return ERVDRibbonMaterialStyle::CornerNodesConnector;
		if (Str.Contains(TEXT("DashDot"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Morse"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("点划"))) return ERVDRibbonMaterialStyle::DashDotTactical;
		if (Str.Contains(TEXT("Symbol"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Ring"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Diamond"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Hollow"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("圆环")) || Str.Contains(TEXT("菱形")) || Str.Contains(TEXT("符号"))) return ERVDRibbonMaterialStyle::HollowSymbolTrail;
		if (Str.Contains(TEXT("Slim"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Arrow"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("细箭头")) || Str.Contains(TEXT("小箭头"))) return ERVDRibbonMaterialStyle::SlimArrowTrail;
		if (Str.Contains(TEXT("Flow"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Standard"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("标准"))) return ERVDRibbonMaterialStyle::FlowStandard;
		return DefaultVal;
	}

	static ERVDRibbonOrientationMode ParseOrientationMode(const FString& Str, const ERVDRibbonOrientationMode DefaultVal)
	{
		if (Str.Contains(TEXT("Vertical"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Upright"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("立式")) || Str.Contains(TEXT("竖立"))) return ERVDRibbonOrientationMode::VerticalUpright;
		if (Str.Contains(TEXT("Surface3D"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("3D"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("WallFollow"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("爬墙"))) return ERVDRibbonOrientationMode::Surface3DFollow;
		if (Str.Contains(TEXT("Flat"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Ground"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("水平"))) return ERVDRibbonOrientationMode::FlatGround;
		return DefaultVal;
	}

	static ERVDRibbonEndCapMark ParseEndCapMark(const FString& Str, const ERVDRibbonEndCapMark DefaultVal)
	{
		if (Str.Contains(TEXT("TBar"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Bar"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("横杠"))) return ERVDRibbonEndCapMark::TBar;
		if (Str.Contains(TEXT("Ring"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Circle"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("圆环"))) return ERVDRibbonEndCapMark::OpenRing;
		if (Str.Contains(TEXT("Cross"), ESearchCase::IgnoreCase) || Str.Equals(TEXT("X"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("叉"))) return ERVDRibbonEndCapMark::CrossX;
		if (Str.Contains(TEXT("Dot"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Solid"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("圆点"))) return ERVDRibbonEndCapMark::SolidDot;
		if (Str.Contains(TEXT("None"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("无"))) return ERVDRibbonEndCapMark::None;
		return DefaultVal;
	}

	static ERVDPolygonWallStyle ParseWallStyle(const FString& Str, const ERVDPolygonWallStyle DefaultVal)
	{
		if (Str.Contains(TEXT("Cube"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Matrix"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Kinetic"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("立方体")) || Str.Contains(TEXT("方砖"))) return ERVDPolygonWallStyle::KineticCubeMatrix;
		if (Str.Contains(TEXT("DualHex"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("HexArmor"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("DualTone"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("双色蜂窝")) || Str.Contains(TEXT("双色温")) || Str.Contains(TEXT("蜂窝装甲"))) return ERVDPolygonWallStyle::DualToneHexArmor;
		if (Str.Contains(TEXT("Frosted"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("DataBus"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("GlassBus"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("磨砂")) || Str.Contains(TEXT("黑玻")) || Str.Contains(TEXT("数据总线"))) return ERVDPolygonWallStyle::FrostedDataBus;
		if (Str.Contains(TEXT("Voronoi"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Fracture"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Crack"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Lava"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("碎裂")) || Str.Contains(TEXT("裂隙"))) return ERVDPolygonWallStyle::VoronoiFracture;
		if (Str.Contains(TEXT("PCB"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Circuit"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Motherboard"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("主板")) || Str.Contains(TEXT("电路板"))) return ERVDPolygonWallStyle::CyberPCBTrace;
		if (Str.Contains(TEXT("City"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Boundary"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Spire"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Spectrum"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("智慧城市")) || Str.Contains(TEXT("光针")) || Str.Contains(TEXT("频谱")) || Str.Contains(TEXT("边界"))) return ERVDPolygonWallStyle::SmartCityBoundary;
		if (Str.Contains(TEXT("Hex"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("蜂窝"))) return ERVDPolygonWallStyle::HexEnergyShield;
		if (Str.Contains(TEXT("Hazard"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Stripe"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("警示")) || Str.Contains(TEXT("斜纹"))) return ERVDPolygonWallStyle::HazardStripe;
		if (Str.Contains(TEXT("Cross"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Grid"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("网格"))) return ERVDPolygonWallStyle::DualLayerCrossGrid;
		if (Str.Contains(TEXT("Fog"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Dot"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("柔雾")) || Str.Contains(TEXT("波点"))) return ERVDPolygonWallStyle::FogDotMatrix;
		if (Str.Contains(TEXT("Curtain"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("幕帘"))) return ERVDPolygonWallStyle::EnergyCurtain;
		if (Str.Contains(TEXT("Holo"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Scan"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("全息"))) return ERVDPolygonWallStyle::HologramScan;
		return DefaultVal;
	}

	static ERVDZoneFillStyle ParseZoneFillStyle(const FString& Str, const ERVDZoneFillStyle DefaultVal)
	{
		if (Str.Contains(TEXT("Radar"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Sweep"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("雷达"))) return ERVDZoneFillStyle::RadarSweep;
		if (Str.Contains(TEXT("Grid"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("Tech"), ESearchCase::IgnoreCase) || Str.Contains(TEXT("网格"))) return ERVDZoneFillStyle::TechGrid;
		return DefaultVal;
	}

	static void ApplyStyleOverridesToRibbon(const TSharedPtr<FJsonObject>& StyleObj, FRVDRibbonStyle& InOut)
	{
		if (!StyleObj.IsValid()) return;
		double Num = 0.0;
		bool bFlag = false;
		FString Str;
		FLinearColor Col;

		if (TryGetStringCaseInsensitive(StyleObj, TEXT("orientationMode"), Str) || TryGetStringCaseInsensitive(StyleObj, TEXT("orientation"), Str)) { InOut.OrientationMode = ParseOrientationMode(Str, InOut.OrientationMode); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("widthCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("width"), Num)) { InOut.WidthCm = static_cast<float>(Num); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("joinType"), Str)) { InOut.JoinType = ParseJoinType(Str, InOut.JoinType); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("endType"), Str)) { InOut.EndType = ParseEndType(Str, InOut.EndType); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("miterLimit"), Num)) { InOut.MiterLimit = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("cornerFilletRadiusCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("filletRadiusCm"), Num)) { InOut.CornerFilletRadiusCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("cornerArcSegments"), Num)) { InOut.CornerArcSegments = static_cast<int32>(Num); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("ribbonStyle"), Str) || TryGetStringCaseInsensitive(StyleObj, TEXT("materialStyle"), Str)) { InOut.MaterialStyle = ParseRibbonStyle(Str, InOut.MaterialStyle); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("patternMode"), Str) || TryGetStringCaseInsensitive(StyleObj, TEXT("pattern"), Str)) { InOut.PatternMode = ParsePatternMode(Str, InOut.PatternMode); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("dashRatio"), Num)) { InOut.DashRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("endFadeRatio"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("endFade"), Num)) { InOut.EndFadeRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("nodeRadiusRatio"), Num)) { InOut.NodeRadiusRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("heightOffsetCm"), Num)) { InOut.HeightOffsetCm = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("endArrow"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("enableEndArrowHead"), bFlag)) { InOut.bEnableEndArrowHead = bFlag; }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("swallowtail"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("swallowtailArrowBase"), bFlag)) { InOut.bSwallowtailArrowBase = bFlag; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("arrowLengthRatio"), Num)) { InOut.ArrowLengthRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("arrowWidthRatio"), Num)) { InOut.ArrowWidthRatio = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("trimStart"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("trimStartPercent"), Num)) { InOut.TrimStartPercent = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("trimEnd"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("trimEndPercent"), Num)) { InOut.TrimEndPercent = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("maxDistanceCm"), Num)) { InOut.MaxDistanceCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("removeShortEndCm"), Num) || TryGetNumberCaseInsensitive(StyleObj, TEXT("removeShortEndSegmentCm"), Num)) { InOut.RemoveShortEndSegmentCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("uvTileLengthCm"), Num)) { InOut.UVTileLengthCm = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("animSpeed"), Num)) { InOut.AnimSpeed = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("emissiveStrength"), Num)) { InOut.EmissiveStrength = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("opacity"), Num)) { InOut.Opacity = static_cast<float>(Num); }
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("throughWall"), bFlag)) { InOut.bThroughWall = bFlag; }
		if (TryGetColor(StyleObj, TEXT("color"), Col)) { InOut.StartColor = Col; InOut.EndColor = Col; }
		if (TryGetColor(StyleObj, TEXT("startColor"), Col)) { InOut.StartColor = Col; }
		if (TryGetColor(StyleObj, TEXT("endColor"), Col)) { InOut.EndColor = Col; }
		if (TryGetColor(StyleObj, TEXT("occludedColor"), Col)) { InOut.OccludedColor = Col; }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("startCapMark"), Str) || TryGetStringCaseInsensitive(StyleObj, TEXT("startCap"), Str)) { InOut.StartCapMark = ParseEndCapMark(Str, InOut.StartCapMark); }
		if (TryGetStringCaseInsensitive(StyleObj, TEXT("endCapMark"), Str) || TryGetStringCaseInsensitive(StyleObj, TEXT("endCap"), Str)) { InOut.EndCapMark = ParseEndCapMark(Str, InOut.EndCapMark); }
		// 解析多停靠点渐变色数组 colorStops / colorGradientStops
		{
			TSharedPtr<FJsonValue> StopsVal = FindValueCaseInsensitive(StyleObj, TEXT("colorStops"));
			if (!StopsVal.IsValid()) { StopsVal = FindValueCaseInsensitive(StyleObj, TEXT("colorGradientStops")); }
			if (StopsVal.IsValid() && StopsVal->Type == EJson::Array)
			{
				InOut.ColorGradientStops.Reset();
				for (const TSharedPtr<FJsonValue>& StopElem : StopsVal->AsArray())
				{
					FLinearColor StopCol;
					if (ParseColorFromValue(StopElem, StopCol))
					{
						InOut.ColorGradientStops.Add(StopCol);
					}
				}
			}
		}
		// 解析分段独立配色/材质数组 segments / segmentOverrides
		{
			TSharedPtr<FJsonValue> SegsVal = FindValueCaseInsensitive(StyleObj, TEXT("segments"));
			if (!SegsVal.IsValid()) { SegsVal = FindValueCaseInsensitive(StyleObj, TEXT("segmentOverrides")); }
			if (SegsVal.IsValid() && SegsVal->Type == EJson::Array)
			{
				InOut.SegmentOverrides.Reset();
				for (const TSharedPtr<FJsonValue>& SegElem : SegsVal->AsArray())
				{
					if (!SegElem.IsValid() || SegElem->Type != EJson::Object) { continue; }
					const TSharedPtr<FJsonObject> SegObj = SegElem->AsObject();
					FRVDRibbonSegmentOverride Seg;
					double SNum = 0.0;
					FString SStr;
					FLinearColor SCol;
					if (TryGetNumberCaseInsensitive(SegObj, TEXT("startPercent"), SNum) || TryGetNumberCaseInsensitive(SegObj, TEXT("start"), SNum)) { Seg.StartPercent = static_cast<float>(SNum); }
					if (TryGetNumberCaseInsensitive(SegObj, TEXT("endPercent"), SNum) || TryGetNumberCaseInsensitive(SegObj, TEXT("end"), SNum)) { Seg.EndPercent = static_cast<float>(SNum); }
					if (TryGetColor(SegObj, TEXT("color"), SCol) || TryGetColor(SegObj, TEXT("segmentColor"), SCol)) { Seg.SegmentColor = SCol; }
					if (TryGetStringCaseInsensitive(SegObj, TEXT("ribbonStyle"), SStr) || TryGetStringCaseInsensitive(SegObj, TEXT("materialStyle"), SStr))
					{
						Seg.bOverrideMaterialStyle = true;
						Seg.MaterialStyle = ParseRibbonStyle(SStr, InOut.MaterialStyle);
					}
					if (TryGetStringCaseInsensitive(SegObj, TEXT("patternMode"), SStr) || TryGetStringCaseInsensitive(SegObj, TEXT("pattern"), SStr))
					{
						Seg.bOverridePatternMode = true;
						Seg.PatternMode = ParsePatternMode(SStr, InOut.PatternMode);
					}
					InOut.SegmentOverrides.Add(Seg);
				}
			}
		}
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
		if (TryGetBoolCaseInsensitive(StyleObj, TEXT("cornerBeams"), bFlag) || TryGetBoolCaseInsensitive(StyleObj, TEXT("enableCornerBeams"), bFlag)) { InOut.bEnableCornerBeams = bFlag; }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("cornerBeamStrength"), Num)) { InOut.CornerBeamStrength = static_cast<float>(Num); }
		if (TryGetNumberCaseInsensitive(StyleObj, TEXT("cornerBeamWidthCm"), Num)) { InOut.CornerBeamWidthCm = static_cast<float>(Num); }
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

			OutItemId = DrawSub->SpawnCircleEllipse(Center, CircleStyle);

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
			OutError = FString::Printf(TEXT("未知图元类型 \"%s\"（支持: poi / ribbon / pipe / polygon / circle / ellipse）"), *TypeStr);
			return false;
		}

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
	static bool ValidateNativeJsonObject(const TSharedPtr<FJsonObject>& RootObj, FString& OutError)
	{
		OutError.Reset();
		if (!RootObj.IsValid())
		{
			OutError = TEXT("JSON 对象无效");
			return false;
		}

		FString TypeStr;
		if (!TryGetStringCaseInsensitive(RootObj, TEXT("type"), TypeStr) || TypeStr.TrimStartAndEnd().IsEmpty())
		{
			OutError = TEXT("缺少必填字段 \"type\"（支持: poi / ribbon / pipe / polygon / circle / ellipse）");
			return false;
		}
		TypeStr = TypeStr.TrimStartAndEnd();

		if (TypeStr.Equals(TEXT("poi"), ESearchCase::IgnoreCase))
		{
			FVector Loc;
			const bool bOk = ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("location")), Loc)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("position")), Loc)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("center")), Loc);
			if (!bOk)
			{
				OutError = TEXT("POI 缺少有效坐标字段 \"location\" / \"position\"");
			}
			return bOk;
		}

		if (TypeStr.Equals(TEXT("circle"), ESearchCase::IgnoreCase)
			|| TypeStr.Equals(TEXT("ellipse"), ESearchCase::IgnoreCase)
			|| TypeStr.Equals(TEXT("circleEllipse"), ESearchCase::IgnoreCase))
		{
			FVector Center;
			const bool bOk = ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("center")), Center)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("location")), Center)
				|| ParseVectorFromValue(FindValueCaseInsensitive(RootObj, TEXT("position")), Center);
			if (!bOk)
			{
				OutError = TEXT("圆形/椭圆缺少有效中心坐标字段 \"center\"");
			}
			return bOk;
		}

		TArray<FVector> Pts;
		if (TypeStr.Equals(TEXT("ribbon"), ESearchCase::IgnoreCase) || TypeStr.Equals(TEXT("pipe"), ESearchCase::IgnoreCase))
		{
			if (!ParsePointsArray(RootObj, TEXT("points"), Pts) || Pts.Num() < 2)
			{
				OutError = FString::Printf(TEXT("\"%s\" 至少需要 2 个有效 \"points\" 坐标"), *TypeStr);
				return false;
			}
			return true;
		}

		if (TypeStr.Equals(TEXT("polygon"), ESearchCase::IgnoreCase))
		{
			if (!ParsePointsArray(RootObj, TEXT("points"), Pts) || Pts.Num() < 3)
			{
				OutError = TEXT("\"polygon\" 至少需要 3 个有效 \"points\" 边界坐标");
				return false;
			}
			return true;
		}

		OutError = FString::Printf(TEXT("未知图元类型 \"%s\"（支持: poi / ribbon / pipe / polygon / circle / ellipse）"), *TypeStr);
		return false;
	}
}

bool URVDJsonBlueprintLibrary::SpawnFromJsonObject(
	const UObject* WorldContextObject,
	const TSharedPtr<FJsonObject>& RootObj,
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
	return RVDJsonInternal::SpawnFromNativeJsonObject(DrawSub, RootObj, OutItemId, OutError);
}

bool URVDJsonBlueprintLibrary::UpdateItemFromJsonObject(
	const UObject* WorldContextObject,
	const FGuid ItemId,
	const TSharedPtr<FJsonObject>& RootObj,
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
	if (!RootObj.IsValid())
	{
		OutError = TEXT("传入的 JSON 对象无效");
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

bool URVDJsonBlueprintLibrary::UpdateItemFromJsonString(
	const UObject* WorldContextObject,
	const FGuid ItemId,
	const FString& JsonString,
	FString& OutError)
{
	OutError.Reset();
	TSharedPtr<FJsonObject> RootObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonString);
	if (!FJsonSerializer::Deserialize(Reader, RootObj) || !RootObj.IsValid())
	{
		OutError = TEXT("JSON 字符串语法无效（期望顶层 JSON Object）");
		return false;
	}
	return UpdateItemFromJsonObject(WorldContextObject, ItemId, RootObj, OutError);
}

FString URVDJsonBlueprintLibrary::ExportDrawnItemsToJsonString(
	const UObject* WorldContextObject,
	const bool bPrettyPrint)
{
	TArray<TSharedPtr<FJsonValue>> JsonItems;

	if (URVDDrawingSubsystem* DrawSub = URVDDrawingSubsystem::Get(WorldContextObject))
	{
		TArray<FRVDDrawnItemRecord> Records;
		DrawSub->GetAllDrawnItems(Records);
		JsonItems.Reserve(Records.Num());

		for (const FRVDDrawnItemRecord& Rec : Records)
		{
			TSharedRef<FJsonObject> ItemObj = MakeShared<FJsonObject>();
			ItemObj->SetStringField(TEXT("id"), Rec.ItemId.ToString());
			ItemObj->SetStringField(TEXT("name"), Rec.DisplayName.ToString());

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
			ItemObj->SetStringField(TEXT("type"), TypeStr);
			ItemObj->SetNumberField(TEXT("lengthOrPerimeterCm"), Rec.LengthOrPerimeterCm);
			ItemObj->SetNumberField(TEXT("areaSquareMeters"), Rec.AreaSquareMeters);

			TArray<TSharedPtr<FJsonValue>> PtsArray;
			PtsArray.Reserve(Rec.WorldPoints.Num());
			for (const FVector& P : Rec.WorldPoints)
			{
				TSharedRef<FJsonObject> PtObj = MakeShared<FJsonObject>();
				PtObj->SetNumberField(TEXT("x"), P.X);
				PtObj->SetNumberField(TEXT("y"), P.Y);
				PtObj->SetNumberField(TEXT("z"), P.Z);
				PtsArray.Add(MakeShared<FJsonValueObject>(PtObj));
			}
			ItemObj->SetArrayField(TEXT("points"), PtsArray);
			JsonItems.Add(MakeShared<FJsonValueObject>(ItemObj));
		}
	}

	FString OutputStr;
	if (bPrettyPrint)
	{
		const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&OutputStr);
		FJsonSerializer::Serialize(JsonItems, Writer);
	}
	else
	{
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&OutputStr);
		FJsonSerializer::Serialize(JsonItems, Writer);
	}
	return OutputStr;
}

bool URVDJsonBlueprintLibrary::ValidateJsonString(const FString& JsonString, FString& OutError)
{
	OutError.Reset();
	TSharedPtr<FJsonValue> RootVal;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonString);
	if (!FJsonSerializer::Deserialize(Reader, RootVal) || !RootVal.IsValid())
	{
		OutError = TEXT("JSON 语法解析失败");
		return false;
	}

	if (RootVal->Type == EJson::Object)
	{
		const TSharedPtr<FJsonObject> Obj = RootVal->AsObject();
		if (const TSharedPtr<FJsonValue> ItemsVal = RVDJsonInternal::FindValueCaseInsensitive(Obj, TEXT("items")))
		{
			if (ItemsVal->Type == EJson::Array)
			{
				const TArray<TSharedPtr<FJsonValue>>& Arr = ItemsVal->AsArray();
				if (Arr.IsEmpty())
				{
					OutError = TEXT("\"items\" 数组不能为空");
					return false;
				}
				for (int32 i = 0; i < Arr.Num(); ++i)
				{
					FString ElemErr;
					if (!Arr[i].IsValid() || Arr[i]->Type != EJson::Object || !RVDJsonInternal::ValidateNativeJsonObject(Arr[i]->AsObject(), ElemErr))
					{
						OutError = FString::Printf(TEXT("items[%d]: %s"), i, ElemErr.IsEmpty() ? TEXT("非 JSON Object") : *ElemErr);
						return false;
					}
				}
				return true;
			}
		}
		return RVDJsonInternal::ValidateNativeJsonObject(Obj, OutError);
	}

	if (RootVal->Type == EJson::Array)
	{
		const TArray<TSharedPtr<FJsonValue>>& Arr = RootVal->AsArray();
		if (Arr.IsEmpty())
		{
			OutError = TEXT("JSON 数组不能为空");
			return false;
		}
		for (int32 i = 0; i < Arr.Num(); ++i)
		{
			FString ElemErr;
			if (!Arr[i].IsValid() || Arr[i]->Type != EJson::Object || !RVDJsonInternal::ValidateNativeJsonObject(Arr[i]->AsObject(), ElemErr))
			{
				OutError = FString::Printf(TEXT("[%d]: %s"), i, ElemErr.IsEmpty() ? TEXT("非 JSON Object") : *ElemErr);
				return false;
			}
		}
		return true;
	}

	OutError = TEXT("顶层 JSON 须为 Object {...} 或 Array [...]");
	return false;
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
			"  }\n"
			"}");

	case ERVDPrimitiveType::Polygon:
		return TEXT("{\n"
			"  \"type\": \"polygon\",\n"
			"  \"points\": [[0, 0, 50], [900, 0, 50], [900, 620, 50], [460, 620, 50], [460, 980, 50], [0, 980, 50]],\n"
			"  \"style\": {\n"
			"    \"groundFill\": false,\n"
			"    \"wallHeightCm\": 380,\n"
			"    \"topCap\": false,\n"
			"    \"wallStyle\": \"SmartCityBoundary\",\n"
			"    \"wallColor\": \"#1AC7FFEB\",\n"
			"    \"wallScanSpeed\": 1.15,\n"
			"    \"cornerBeams\": true,\n"
			"    \"cornerBeamStrength\": 1.85,\n"
			"    \"cornerBeamWidthCm\": 42,\n"
			"    \"drawOutline\": false\n"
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
			"  }\n"
			"}");
	}
}

FString URVDJsonBlueprintLibrary::GetBatchExampleJsonString()
{
	return FString::Printf(
		TEXT("[\n%s,\n%s,\n%s,\n%s,\n%s\n]"),
		*GetExampleJsonString(ERVDPrimitiveType::Ribbon),
		*GetExampleJsonString(ERVDPrimitiveType::Pipe),
		*GetExampleJsonString(ERVDPrimitiveType::Polygon),
		*GetExampleJsonString(ERVDPrimitiveType::CircleEllipse),
		*GetExampleJsonString(ERVDPrimitiveType::POI));
}

// ==================== 零依赖可选结构体自动桥接实现 ====================

namespace RVDJsonBridgeInternal
{
	/**
	 * 若宿主项目加载了第三方 JsonLibrary 插件，通过 UE 反射调用 UJsonLibraryHelpers::Json*_Stringify；
	 * 全程不引入任何 JsonLibrary 头文件或模块链接依赖，确保无 JsonLibrary 的项目 100% 干净编译。
	 */
	static bool TryStringifyViaJsonLibraryReflection(
		const UScriptStruct* StructDef,
		const void* StructPtr,
		FString& OutJsonString,
		FString& OutError)
	{
		if (!StructDef || !StructPtr)
		{
			return false;
		}

		const FName StructName = StructDef->GetFName();
		FName HelperFuncName = NAME_None;
		if (StructName == TEXT("JsonLibraryObject"))
		{
			HelperFuncName = TEXT("JsonObject_Stringify");
		}
		else if (StructName == TEXT("JsonLibraryList"))
		{
			HelperFuncName = TEXT("JsonList_Stringify");
		}
		else if (StructName == TEXT("JsonLibraryValue"))
		{
			HelperFuncName = TEXT("JsonValue_Stringify");
		}
		else
		{
			return false;
		}

		UClass* HelpersClass = FindObject<UClass>(nullptr, TEXT("/Script/JsonLibrary.JsonLibraryHelpers"));
		if (!HelpersClass)
		{
			OutError = TEXT("检测到 JsonLibrary 结构体，但未找到 /Script/JsonLibrary.JsonLibraryHelpers 反射类");
			return false;
		}

		UFunction* StringifyFn = HelpersClass->FindFunctionByName(HelperFuncName);
		if (!StringifyFn || StringifyFn->ParmsSize <= 0)
		{
			OutError = FString::Printf(TEXT("未在 UJsonLibraryHelpers 找到反射函数 %s"), *HelperFuncName.ToString());
			return false;
		}

		FStructProperty* TargetParamProp = nullptr;
		FStrProperty* ReturnStrProp = CastField<FStrProperty>(StringifyFn->GetReturnProperty());
		for (TFieldIterator<FProperty> PropIt(StringifyFn); PropIt; ++PropIt)
		{
			FProperty* Prop = *PropIt;
			if (!Prop->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				if (FStructProperty* SP = CastField<FStructProperty>(Prop))
				{
					if (SP->Struct == StructDef)
					{
						TargetParamProp = SP;
						break;
					}
				}
			}
		}

		if (!TargetParamProp || !ReturnStrProp)
		{
			OutError = FString::Printf(TEXT("JsonLibraryHelpers::%s 反射签名不匹配"), *HelperFuncName.ToString());
			return false;
		}

		// 安全对齐分配并构造/销毁全部参数，确保 TSharedPtr 引用计数与 FString 堆内存零泄漏
		TArray<uint8> ParmsBuf;
		ParmsBuf.AddZeroed(StringifyFn->ParmsSize);
		for (TFieldIterator<FProperty> PropIt(StringifyFn); PropIt; ++PropIt)
		{
			(*PropIt)->InitializeValue_InContainer(ParmsBuf.GetData());
		}

		TargetParamProp->CopyCompleteValue_InContainer(ParmsBuf.GetData(), StructPtr);
		HelpersClass->GetDefaultObject()->ProcessEvent(StringifyFn, ParmsBuf.GetData());
		OutJsonString = ReturnStrProp->GetPropertyValue_InContainer(ParmsBuf.GetData());

		for (TFieldIterator<FProperty> PropIt(StringifyFn); PropIt; ++PropIt)
		{
			(*PropIt)->DestroyValue_InContainer(ParmsBuf.GetData());
		}

		if (OutJsonString.TrimStartAndEnd().IsEmpty())
		{
			OutError = TEXT("传入的 JsonLibrary 对象/数组为空或无效");
			return false;
		}
		return true;
	}
}

bool URVDJsonBlueprintLibrary::ExtractJsonStringFromUStruct(
	const UScriptStruct* StructDef,
	const void* StructPtr,
	FString& OutJsonString,
	FString& OutError)
{
	OutJsonString.Reset();
	OutError.Reset();

	if (!StructDef || !StructPtr)
	{
		OutError = TEXT("传入的结构体引脚为空或非有效 USTRUCT");
		return false;
	}

	// 1. 优先识别 UE 5.3 原生 FJsonObjectWrapper（JsonUtilities / JsonBlueprintUtilities）
	if (StructDef == FJsonObjectWrapper::StaticStruct())
	{
		const FJsonObjectWrapper* Wrapper = static_cast<const FJsonObjectWrapper*>(StructPtr);
		if (Wrapper->JsonObject.IsValid())
		{
			if (Wrapper->JsonObjectToString(OutJsonString) && !OutJsonString.IsEmpty())
			{
				return true;
			}
		}
		if (!Wrapper->JsonString.TrimStartAndEnd().IsEmpty())
		{
			OutJsonString = Wrapper->JsonString;
			return true;
		}
		OutError = TEXT("传入的 FJsonObjectWrapper 内容为空");
		return false;
	}

	// 2. 自动探测第三方 JsonLibrary（FJsonLibraryObject / FJsonLibraryList / FJsonLibraryValue）
	const FName StructName = StructDef->GetFName();
	if (StructName == TEXT("JsonLibraryObject")
		|| StructName == TEXT("JsonLibraryList")
		|| StructName == TEXT("JsonLibraryValue"))
	{
		return RVDJsonBridgeInternal::TryStringifyViaJsonLibraryReflection(StructDef, StructPtr, OutJsonString, OutError);
	}

	// 3. 通用兜底：任意 UE USTRUCT 均可通过引擎内置 FJsonObjectConverter 自动序列化为标准 JSON
	if (FJsonObjectConverter::UStructToJsonObjectString(StructDef, StructPtr, OutJsonString, 0, 0) && !OutJsonString.IsEmpty())
	{
		return true;
	}

	OutError = FString::Printf(TEXT("无法将结构体 %s 转换为 JSON 字符串"), *StructDef->GetName());
	return false;
}

bool URVDJsonBlueprintLibrary::SpawnFromUStruct(
	const UObject* WorldContextObject,
	const UScriptStruct* StructDef,
	const void* StructPtr,
	FGuid& OutItemId,
	FString& OutError)
{
	OutItemId.Invalidate();
	OutError.Reset();

	// 对 UE 原生 FJsonObjectWrapper 走零拷贝快路径
	if (StructDef == FJsonObjectWrapper::StaticStruct() && StructPtr != nullptr)
	{
		const FJsonObjectWrapper* Wrapper = static_cast<const FJsonObjectWrapper*>(StructPtr);
		if (Wrapper->JsonObject.IsValid())
		{
			return SpawnFromJsonObject(WorldContextObject, Wrapper->JsonObject, OutItemId, OutError);
		}
	}

	FString JsonStr;
	if (!ExtractJsonStringFromUStruct(StructDef, StructPtr, JsonStr, OutError))
	{
		return false;
	}
	return SpawnFromJsonString(WorldContextObject, JsonStr, OutItemId, OutError);
}

int32 URVDJsonBlueprintLibrary::SpawnBatchFromUStruct(
	const UObject* WorldContextObject,
	const UScriptStruct* StructDef,
	const void* StructPtr,
	TArray<FGuid>& OutItemIds,
	FString& OutError)
{
	OutItemIds.Reset();
	OutError.Reset();

	FString JsonStr;
	if (!ExtractJsonStringFromUStruct(StructDef, StructPtr, JsonStr, OutError))
	{
		return 0;
	}
	return SpawnBatchFromJsonString(WorldContextObject, JsonStr, OutItemIds, OutError);
}

bool URVDJsonBlueprintLibrary::UpdateItemFromUStruct(
	const UObject* WorldContextObject,
	const FGuid ItemId,
	const UScriptStruct* StructDef,
	const void* StructPtr,
	FString& OutError)
{
	OutError.Reset();

	// 对 UE 原生 FJsonObjectWrapper 走零拷贝快路径
	if (StructDef == FJsonObjectWrapper::StaticStruct() && StructPtr != nullptr)
	{
		const FJsonObjectWrapper* Wrapper = static_cast<const FJsonObjectWrapper*>(StructPtr);
		if (Wrapper->JsonObject.IsValid())
		{
			return UpdateItemFromJsonObject(WorldContextObject, ItemId, Wrapper->JsonObject, OutError);
		}
	}

	FString JsonStr;
	if (!ExtractJsonStringFromUStruct(StructDef, StructPtr, JsonStr, OutError))
	{
		return false;
	}
	return UpdateItemFromJsonString(WorldContextObject, ItemId, JsonStr, OutError);
}

bool URVDJsonBlueprintLibrary::SpawnFromJsonStruct(const UObject*, const int32&, FGuid&, FString&)
{
	checkNoEntry();
	return false;
}

int32 URVDJsonBlueprintLibrary::SpawnBatchFromJsonStruct(const UObject*, const int32&, TArray<FGuid>&, FString&)
{
	checkNoEntry();
	return 0;
}

bool URVDJsonBlueprintLibrary::UpdateItemFromJsonStruct(const UObject*, FGuid, const int32&, FString&)
{
	checkNoEntry();
	return false;
}

bool URVDJsonBlueprintLibrary::ExtractJsonStringFromStruct(const int32&, FString&, FString&)
{
	checkNoEntry();
	return false;
}

DEFINE_FUNCTION(URVDJsonBlueprintLibrary::execSpawnFromJsonStruct)
{
	P_GET_OBJECT(UObject, WorldContextObject);

	Stack.MostRecentPropertyAddress = nullptr;
	Stack.MostRecentProperty = nullptr;
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	const FStructProperty* StructProp = CastField<FStructProperty>(Stack.MostRecentProperty);
	const void* StructPtr = Stack.MostRecentPropertyAddress;

	P_GET_STRUCT_REF(FGuid, OutItemId);
	P_GET_PROPERTY_REF(FStrProperty, OutError);
	P_FINISH;

	P_NATIVE_BEGIN;
	*(bool*)RESULT_PARAM = SpawnFromUStruct(
		WorldContextObject,
		StructProp ? StructProp->Struct : nullptr,
		StructPtr,
		OutItemId,
		OutError);
	P_NATIVE_END;
}

DEFINE_FUNCTION(URVDJsonBlueprintLibrary::execSpawnBatchFromJsonStruct)
{
	P_GET_OBJECT(UObject, WorldContextObject);

	Stack.MostRecentPropertyAddress = nullptr;
	Stack.MostRecentProperty = nullptr;
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	const FStructProperty* StructProp = CastField<FStructProperty>(Stack.MostRecentProperty);
	const void* StructPtr = Stack.MostRecentPropertyAddress;

	P_GET_TARRAY_REF(FGuid, OutItemIds);
	P_GET_PROPERTY_REF(FStrProperty, OutError);
	P_FINISH;

	P_NATIVE_BEGIN;
	*(int32*)RESULT_PARAM = SpawnBatchFromUStruct(
		WorldContextObject,
		StructProp ? StructProp->Struct : nullptr,
		StructPtr,
		OutItemIds,
		OutError);
	P_NATIVE_END;
}

DEFINE_FUNCTION(URVDJsonBlueprintLibrary::execUpdateItemFromJsonStruct)
{
	P_GET_OBJECT(UObject, WorldContextObject);
	P_GET_STRUCT(FGuid, ItemId);

	Stack.MostRecentPropertyAddress = nullptr;
	Stack.MostRecentProperty = nullptr;
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	const FStructProperty* StructProp = CastField<FStructProperty>(Stack.MostRecentProperty);
	const void* StructPtr = Stack.MostRecentPropertyAddress;

	P_GET_PROPERTY_REF(FStrProperty, OutError);
	P_FINISH;

	P_NATIVE_BEGIN;
	*(bool*)RESULT_PARAM = UpdateItemFromUStruct(
		WorldContextObject,
		ItemId,
		StructProp ? StructProp->Struct : nullptr,
		StructPtr,
		OutError);
	P_NATIVE_END;
}

DEFINE_FUNCTION(URVDJsonBlueprintLibrary::execExtractJsonStringFromStruct)
{
	Stack.MostRecentPropertyAddress = nullptr;
	Stack.MostRecentProperty = nullptr;
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	const FStructProperty* StructProp = CastField<FStructProperty>(Stack.MostRecentProperty);
	const void* StructPtr = Stack.MostRecentPropertyAddress;

	P_GET_PROPERTY_REF(FStrProperty, OutJsonString);
	P_GET_PROPERTY_REF(FStrProperty, OutError);
	P_FINISH;

	P_NATIVE_BEGIN;
	*(bool*)RESULT_PARAM = ExtractJsonStringFromUStruct(
		StructProp ? StructProp->Struct : nullptr,
		StructPtr,
		OutJsonString,
		OutError);
	P_NATIVE_END;
}
