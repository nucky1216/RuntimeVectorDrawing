// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DataTable.h"
#include "ProceduralMeshComponent.h"
#include "RVDTypes.generated.h"

class UDataTable;
class UMaterialInterface;
class UTexture2D;
class UUserWidget;

/** 运行时矢量绘制工具模式 */
UENUM(BlueprintType)
enum class ERVDDrawToolMode : uint8
{
	/** 空闲/指针模式（不拦截鼠标） */
	None          UMETA(DisplayName = "无(指针模式)"),
	/** 点位 POI 图标标注模式（左键即落点生成） */
	POI           UMETA(DisplayName = "POI点位图标"),
	/** 无折叠宽条带线绘制模式（左键连续加点，右键/Enter完成） */
	Ribbon        UMETA(DisplayName = "无折叠条带线"),
	/** 3D 管道线绘制模式（左键连续加点，右键/Enter完成） */
	Pipe          UMETA(DisplayName = "3D管道线"),
	/** 多边形面绘制模式（左键连续加点，右键/Enter闭合完成） */
	Polygon       UMETA(DisplayName = "多边形面"),
	/** 圆形/椭圆区域绘制模式（第1点定中心，第2点定主半径完成正圆；椭圆模式第3点定副半径） */
	CircleEllipse UMETA(DisplayName = "圆形/椭圆区域")
};

/** 矢量网格图元形态（用于容器 Actor 与注册表记录） */
UENUM(BlueprintType)
enum class ERVDPrimitiveType : uint8
{
	POI           UMETA(DisplayName = "POI点位"),
	Ribbon        UMETA(DisplayName = "条带线"),
	Pipe          UMETA(DisplayName = "管道线"),
	Polygon       UMETA(DisplayName = "多边形面"),
	CircleEllipse UMETA(DisplayName = "圆形/椭圆区域")
};

/** 编辑器快捷几何与样式测试预设（用于 ARVDVectorShapeActor 及调试面板一键验收） */
UENUM(BlueprintType)
enum class ERVDEditorShapePreset : uint8
{
	/** 90° 直角急弯宽条带 */
	RightAngle90            UMETA(DisplayName = "90°直角急弯条带"),
	/** 30° 锐角发卡弯（极限宽度防折叠穿模测试） */
	Hairpin30               UMETA(DisplayName = "30°锐角发卡弯(防折叠测试)"),
	/** S 形平滑样条弯道（Spline 采样测试） */
	SCurveSmooth            UMETA(DisplayName = "S形平滑曲线(Spline)"),
	/** 闭合环形赛道 */
	ClosedLoopTrack         UMETA(DisplayName = "闭合环形赛道"),
	/** 自交 8 字多边形（Clipper2 自交净化与无重面测试） */
	SelfIntersectingFigure8 UMETA(DisplayName = "自交8字多边形(净化测试)"),
	/** 带全息围墙与顶部封盖的 3D 电子围栏 */
	HologramWallWithCap     UMETA(DisplayName = "3D电子围栏(围墙+顶盖+顶点光束)"),
	/** 圆形雷达扫描警戒区（带六边形围墙与顶盖） */
	CircleRadarZone         UMETA(DisplayName = "圆形雷达警戒区(带围墙+光束)"),
	/** 椭圆形环形能量围栏（带垂直光柱幕墙） */
	EllipseEnergyFence      UMETA(DisplayName = "椭圆形能量围栏(带围墙+顶点光束)")
};

/** 顶点竖向光束布置规则（参考 PathTracer 拐点/端点头顶光束标记） */
UENUM(BlueprintType)
enum class ERVDVertexBeamPlacement : uint8
{
	/** 所有控制点/多边形角点（圆形/椭圆时为圆心 + 4 方位角点） */
	AllVertices   UMETA(DisplayName = "全部顶点/拐点"),
	/** 仅路径起止端点（闭合图形时为首点与中心） */
	EndpointsOnly UMETA(DisplayName = "仅起止端点"),
	/** 仅内部拐角点（圆形/椭圆时为四方位锚点） */
	CornersOnly   UMETA(DisplayName = "仅拐角点"),
	/** 仅中心/质心单根信标光束 */
	CenterOnly    UMETA(DisplayName = "仅中心单光束")
};

/** 材质预设 DataTable 适用图元分类 */
UENUM(BlueprintType)
enum class ERVDMaterialCategory : uint8
{
	Ribbon     UMETA(DisplayName = "条带线"),
	Pipe       UMETA(DisplayName = "3D管道"),
	ZoneFill   UMETA(DisplayName = "区域填充/顶盖"),
	Wall       UMETA(DisplayName = "3D围墙/光幕"),
	VertexBeam UMETA(DisplayName = "顶点竖向光束"),
	POI        UMETA(DisplayName = "POI地面波纹")
};

/** 条带拐角外侧连接样式（对应 UE::Geometry::EPolygonOffsetJoinType） */
UENUM(BlueprintType)
enum class ERVDRibbonJoinType : uint8
{
	/** 圆弧圆角（推荐，宽线急弯视觉最平滑） */
	Round  UMETA(DisplayName = "圆弧圆角(Round)"),
	/** 尖角斜接（超 MiterLimit 自动截平防长刺） */
	Miter  UMETA(DisplayName = "尖角斜接(Miter)"),
	/** 统一平切斜角 */
	Square UMETA(DisplayName = "平切斜角(Square)")
};

/** 条带起止端点样式（对应 UE::Geometry::EPolygonOffsetEndType） */
UENUM(BlueprintType)
enum class ERVDRibbonEndType : uint8
{
	/** 开放折线平头端点（默认） */
	Butt       UMETA(DisplayName = "平头端点(Butt)"),
	/** 开放折线半圆端点 */
	Round      UMETA(DisplayName = "圆头端点(Round)"),
	/** 开放折线延伸方头端点 */
	Square     UMETA(DisplayName = "方头端点(Square)"),
	/** 首尾相连的闭合环形条带 */
	ClosedLoop UMETA(DisplayName = "闭合环形(ClosedLoop)")
};

/** 条带表面图案样式（驱动内置 M_RVD_RibbonFlow 的 PatternMode，零额外顶点数一键切换） */
UENUM(BlueprintType)
enum class ERVDRibbonPatternMode : uint8
{
	/** 正向 >>> 流动光效箭头（默认） */
	FlowChevron = 0 UMETA(DisplayName = "流光箭头(Chevron)"),
	/** 矩形虚线段（配合 DashRatio 占空比与 AnimSpeed 控制静/动） */
	Dashed      = 1 UMETA(DisplayName = "矩形虚线(Dashed)"),
	/** 圆点/胶囊虚点线 */
	Dotted      = 2 UMETA(DisplayName = "圆点虚线(Dotted)"),
	/** 通体均匀柔和发光实线带 */
	Solid       = 3 UMETA(DisplayName = "纯实线带(Solid)")
};

/** 多边形/圆形 3D 围墙内置示例材质风格（零外部依赖纯程序化 HLSL，参考 MapBorderCollection 经典边界风格） */
UENUM(BlueprintType)
enum class ERVDPolygonWallStyle : uint8
{
	/** 全息渐变扫描幕（底部接地亮边 + 自下而上渐变消散 + 上升扫描光带） */
	HologramScan        = 0 UMETA(DisplayName = "全息渐变扫描幕(默认)"),
	/** 蜂窝六边形能量护盾墙（解析 SDF 六边形网格 + 脉冲能量波） */
	HexEnergyShield     = 1 UMETA(DisplayName = "蜂窝六边形能量盾"),
	/** 45° 斜向警示光幕（滚动斜向警戒条纹 + 上下封边高亮） */
	HazardStripe        = 2 UMETA(DisplayName = "斜向警示光幕"),
	/** 双层视差科技网格墙（正交微网格 + 反向交错扫描光束与十字节点） */
	DualLayerCrossGrid  = 3 UMETA(DisplayName = "双层视差科技网格"),
	/** 柔雾波点矩阵边界幕（丝滑大气渐变光雾 + 规整科技点阵微光） */
	FogDotMatrix        = 4 UMETA(DisplayName = "柔雾波点边界幕"),
	/** 垂直能量光柱幕帘（参考 MapBorder M_Border_Anim_C，高密度纵向流光幕帘 + 接地辉光） */
	EnergyCurtain       = 5 UMETA(DisplayName = "垂直能量光柱幕帘")
};

/** 区域地面填充内置示例材质风格（适用于多边形面与圆形/椭圆区域） */
UENUM(BlueprintType)
enum class ERVDZoneFillStyle : uint8
{
	/** 科技抗锯齿细网格半透面（默认，M_RVD_PolygonZone） */
	TechGrid   = 0 UMETA(DisplayName = "科技细网格面(默认)"),
	/** 极坐标同心距圈 + 旋转雷达扫描扇面（M_RVD_PolygonZone_RadarSweep，圆形/椭圆绝配） */
	RadarSweep = 1 UMETA(DisplayName = "极坐标雷达扫描面")
};

/** 矢量网格 UV 映射模式 */
UENUM(BlueprintType)
enum class ERVDUVMode : uint8
{
	/** U 沿中心线弧长按 UVTileLengthCm 平铺，V 跨宽/环向 [0,1]（支持流光/箭头动画材质） */
	AlongPathTiled      UMETA(DisplayName = "沿线弧长平铺(支持流光)"),
	/** U 沿中心线归一化进度 [0,1]，V 跨宽/环向 [0,1] */
	NormalizedAlongPath UMETA(DisplayName = "沿线归一化进度(0~1)"),
	/** XY 平面均匀平铺（适合纯色、棋盘格或世界空间噪点材质） */
	PlanarXY            UMETA(DisplayName = "平面XY平铺")
};

/** 无折叠动态条带线构建样式（基于方案 1：Clipper2 宽度偏移 + CDT 三角化） */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDRibbonStyle
{
	GENERATED_BODY()

	/** 条带总宽度（cm）；无论拉多宽，均通过 Clipper2 自动算交点并消除拐角折叠穿模 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "条带总宽度(cm)", ClampMin = "4.0", Units = "cm"))
	float WidthCm = 140.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "拐角连接样式"))
	ERVDRibbonJoinType JoinType = ERVDRibbonJoinType::Round;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "端点样式"))
	ERVDRibbonEndType EndType = ERVDRibbonEndType::Butt;

	/** Miter 模式下的斜接倍率上限（Clipper2 下限为 2.0） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "斜接倍率上限(MiterLimit)", ClampMin = "2.0", ClampMax = "12.0", EditCondition = "JoinType == ERVDRibbonJoinType::Miter", EditConditionHides))
	float MiterLimit = 2.5f;

	/** Round 圆角模式每弧度的最大圆弧细分顶点数（防止顶点数暴增） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "圆角每弧度最大顶点数", ClampMin = "2.0", ClampMax = "32.0", EditCondition = "JoinType == ERVDRibbonJoinType::Round || EndType == ERVDRibbonEndType::Round", EditConditionHides))
	float MaxStepsPerRadian = 8.0f;

	/** 中心折线拐角倒圆角半径（cm；>0 时在偏移前先对中心折线做圆弧平滑，实现内外同心平滑圆角；0=保持原尖角折线） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "中心线拐角圆角半径(cm,0关闭)", ClampMin = "0.0", Units = "cm"))
	float CornerFilletRadiusCm = 0.0f;

	/** 中心折线圆角弧段细分数量 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "中心圆角分段数", ClampMin = "2", ClampMax = "16", EditCondition = "CornerFilletRadiusCm > 0", EditConditionHides))
	int32 CornerArcSegments = 6;

	/** 条带表面图案样式（流光箭头 / 矩形虚线 / 圆点线 / 纯实线） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "条带线型图案"))
	ERVDRibbonPatternMode PatternMode = ERVDRibbonPatternMode::FlowChevron;

	/** 虚线/圆点占空比 [0.15..0.88]（仅 Dashed / Dotted 模式下生效） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "虚线占空比", ClampMin = "0.15", ClampMax = "0.88", EditCondition = "PatternMode == ERVDRibbonPatternMode::Dashed || PatternMode == ERVDRibbonPatternMode::Dotted", EditConditionHides))
	float DashRatio = 0.52f;

	/** 从 USplineComponent 采样时的沿线步长（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "Spline采样步长(cm)", ClampMin = "10.0", Units = "cm"))
	float SplineSampleStepCm = 80.0f;

	/** RDP 折线抽稀容差（cm，<=0 关闭；消除极短碎边抖动） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "折线抽稀容差(cm)", ClampMin = "0.0", Units = "cm"))
	float SimplifyToleranceCm = 3.0f;

	/** 3D 曲线存在明显高低起伏/拱高时，对边界长边共线细分的最大边长（cm，<=0 关闭） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "3D拱高边界最大细分边长(cm)", ClampMin = "0.0", Units = "cm"))
	float Max3DSubdivisionEdgeLengthCm = 120.0f;

	/** 整体 Z 轴高度偏移（cm，用于贴地避开路面标线 Z-Fighting） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "高度偏移(cm)", Units = "cm"))
	float HeightOffsetCm = 8.0f;

	/** 是否在开放路径末端通过 2D 布尔并集融合一体化无穿模方向箭头 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon|Arrow", meta = (DisplayName = "启用末端一体化方向箭头", EditCondition = "EndType != ERVDRibbonEndType::ClosedLoop", EditConditionHides))
	bool bEnableEndArrowHead = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon|Arrow", meta = (DisplayName = "箭头长度倍率", ClampMin = "0.6", ClampMax = "4.0", EditCondition = "EndType != ERVDRibbonEndType::ClosedLoop && bEnableEndArrowHead", EditConditionHides))
	float ArrowLengthRatio = 1.45f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon|Arrow", meta = (DisplayName = "箭头宽度倍率", ClampMin = "1.2", ClampMax = "4.0", EditCondition = "EndType != ERVDRibbonEndType::ClosedLoop && bEnableEndArrowHead", EditConditionHides))
	float ArrowWidthRatio = 2.15f;

	/** 是否额外生成朝下底面（仰视透视空中弧线时可开启） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Ribbon", meta = (DisplayName = "生成双面(含底面)"))
	bool bGenerateBottomFace = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "UV映射模式"))
	ERVDUVMode UVMode = ERVDUVMode::AlongPathTiled;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "UV平铺周期长度(cm)", ClampMin = "10.0", Units = "cm", EditCondition = "UVMode != ERVDUVMode::NormalizedAlongPath", EditConditionHides))
	float UVTileLengthCm = 400.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "起点颜色"))
	FLinearColor StartColor = FLinearColor(0.12f, 0.56f, 0.96f, 1.0f);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "终点颜色"))
	FLinearColor EndColor = FLinearColor(0.12f, 0.56f, 0.96f, 1.0f);

	/** 流动脉冲/箭头动画速度（0 = 静止，>0 沿正向流动；驱动 M_RVD_RibbonFlow 的 AnimSpeed） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "流光动画速度", ClampMin = "-10.0", ClampMax = "10.0"))
	float AnimSpeed = 1.2f;

	/** 自发光强度倍率（驱动材质 EmissiveStrength，内置 EyeAdaptationInverse 适配日夜景） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自发光强度", ClampMin = "0.0", ClampMax = "20.0"))
	float EmissiveStrength = 1.8f;

	/** 条带整体不透明度 [0.05..1.0] */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "不透明度", ClampMin = "0.05", ClampMax = "1.0"))
	float Opacity = 0.92f;

	/** 是否使用透视穿墙版材质（参考 PathTracer ThroughWall，隔遮挡物依然可见） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "启用透视穿墙显示(ThroughWall)"))
	bool bThroughWall = false;

	/** 可选自定义材质（软引用；留空自动使用插件内置 M_RVD_RibbonFlow / ThroughWall 材质） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义条带材质"))
	TSoftObjectPtr<UMaterialInterface> CustomMaterial;
};

/** 3D 管道线构建样式（拐角自适应倒圆角防穿模 + Bishop 平行传输标架防 3D 扭转） */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDPipeStyle
{
	GENERATED_BODY()

	/** 管道截面半径（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "管道半径(cm)", ClampMin = "2.0", Units = "cm"))
	float RadiusCm = 35.0f;

	/** 截面圆环边数（8~32，默认 16 兼顾圆润与性能） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "截面边数", ClampMin = "4", ClampMax = "48"))
	int32 RadialSegments = 16;

	/** 拐角自动倒圆角半径（cm；<=0 时自动按 RadiusCm * 1.35 推导并钳位至相邻段长 45% 防穿模） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "拐角倒圆半径(cm,0自动)", ClampMin = "0.0", Units = "cm"))
	float CornerFilletRadiusCm = 0.0f;

	/** 每个拐角倒圆弧的分段数 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "拐角圆弧分段数", ClampMin = "2", ClampMax = "16"))
	int32 CornerArcSegments = 6;

	/** 是否对管道两端生成封闭圆帽 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "封闭两端管口", EditCondition = "!bClosedLoop", EditConditionHides))
	bool bCapEnds = true;

	/** 是否闭合首尾成环形管道 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "闭合环形管道"))
	bool bClosedLoop = false;

	/** Spline 采样步长（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "Spline采样步长(cm)", ClampMin = "10.0", Units = "cm"))
	float SplineSampleStepCm = 80.0f;

	/** RDP 折线抽稀容差（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "折线抽稀容差(cm)", ClampMin = "0.0", Units = "cm"))
	float SimplifyToleranceCm = 3.0f;

	/** 整体垂直抬升偏置（cm，默认自动抬升至少一个管半径以便贴地放置时不陷地） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Pipe", meta = (DisplayName = "高度偏移(cm)", Units = "cm"))
	float HeightOffsetCm = 35.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "UV映射模式"))
	ERVDUVMode UVMode = ERVDUVMode::AlongPathTiled;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "UV平铺周期长度(cm)", ClampMin = "10.0", Units = "cm", EditCondition = "UVMode != ERVDUVMode::NormalizedAlongPath", EditConditionHides))
	float UVTileLengthCm = 300.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "起点颜色"))
	FLinearColor StartColor = FLinearColor(0.08f, 0.76f, 0.58f, 1.0f);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "终点颜色"))
	FLinearColor EndColor = FLinearColor(0.08f, 0.76f, 0.58f, 1.0f);

	/** 管道沿线能量环流动速度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "流光脉冲速度", ClampMin = "-10.0", ClampMax = "10.0"))
	float AnimSpeed = 1.0f;

	/** 管道自发光强度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自发光强度", ClampMin = "0.0", ClampMax = "20.0"))
	float EmissiveStrength = 1.6f;

	/** 管道不透明度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "不透明度", ClampMin = "0.05", ClampMax = "1.0"))
	float Opacity = 0.88f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义管道材质"))
	TSoftObjectPtr<UMaterialInterface> CustomMaterial;
};

/** 多边形面构建样式（Clipper2 自交净化 + CDT 三角化 + 可选无折叠闭合边框 + 3D 围墙与顶盖） */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDPolygonStyle
{
	GENERATED_BODY()

	/** 是否生成地面底部填充面（设为 false + WallHeightCm > 0 可呈现纯透明电子光墙围栏） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon", meta = (DisplayName = "生成地面填充面"))
	bool bGenerateGroundFill = true;

	/** 地面填充/顶盖内置材质风格（科技细网格 / 极坐标雷达扫描） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon", meta = (DisplayName = "填充面示例材质风格", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	ERVDZoneFillStyle FillStyle = ERVDZoneFillStyle::TechGrid;

	/** 填充面颜色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon", meta = (DisplayName = "填充面颜色", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	FLinearColor FillColor = FLinearColor(0.16f, 0.52f, 0.96f, 0.55f);

	/** 多边形垂直围墙/全息光幕拉伸高度（cm；<=0 为纯平面多边形，>0 沿净化后的外环与孔洞垂直生成立面围墙） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "围墙拉伸高度(cm,0为纯平面)", ClampMin = "0.0", Units = "cm"))
	float WallHeightCm = 0.0f;

	/** 当 WallHeightCm > 0 时，是否在围墙顶部生成封闭顶盖（组成完整 3D 多边形柱体） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "生成顶部封闭盖板(带盖)", EditCondition = "WallHeightCm > 0", EditConditionHides))
	bool bGenerateTopCap = false;

	/** 围墙/光幕内置示例材质风格（当自定义 WallMaterial 留空时生效，支持编辑器与运行时一键切换） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "围墙示例材质风格", EditCondition = "WallHeightCm > 0", EditConditionHides))
	ERVDPolygonWallStyle WallStyle = ERVDPolygonWallStyle::HologramScan;

	/** 围墙/光幕主色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "围墙颜色", EditCondition = "WallHeightCm > 0", EditConditionHides))
	FLinearColor WallColor = FLinearColor(0.18f, 0.72f, 1.0f, 0.80f);

	/** 围墙自下而上渐变消散指数（参考 PathTracer M_PT_Gradient / MapBorder TopFade；值越小上部越实，值越大顶部越柔和透明） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "围墙垂直渐变衰减指数", ClampMin = "0.2", ClampMax = "6.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallGradientPower = 1.65f;

	/** 围墙动画/扫描光带移动速度（0=静止渐变光墙） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "围墙动效速度", ClampMin = "-5.0", ClampMax = "5.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallScanSpeed = 0.55f;

	/** 围墙纹样平铺密度缩放（驱动六边形/斜纹/网格/点阵/光柱 ScaleUV，值越大图案越密） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "围墙纹样密度缩放", ClampMin = "0.2", ClampMax = "8.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallPatternScale = 1.0f;

	/** 围墙底幕半透填充度（参考 MapBorderCollection BackgroundFill，控制图案缝隙处的半透衬底） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Wall", meta = (DisplayName = "围墙底幕填充度", ClampMin = "0.0", ClampMax = "1.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallBackgroundFill = 0.22f;

	/** 可选自定义围墙材质（留空按 WallStyle 加载内置示例材质；也可直接指定项目任意边界材质如 MapBorderCollection 实例） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义围墙材质", EditCondition = "WallHeightCm > 0", EditConditionHides))
	TSoftObjectPtr<UMaterialInterface> WallMaterial;

	/** 是否同时生成一圈无折叠高光闭合边框线 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Outline", meta = (DisplayName = "生成闭合边框线"))
	bool bDrawOutline = true;

	/** 边框线宽度（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Outline", meta = (DisplayName = "边框宽度(cm)", ClampMin = "2.0", Units = "cm", EditCondition = "bDrawOutline", EditConditionHides))
	float OutlineWidthCm = 24.0f;

	/** 边框线颜色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon|Outline", meta = (DisplayName = "边框颜色", EditCondition = "bDrawOutline", EditConditionHides))
	FLinearColor OutlineColor = FLinearColor(0.35f, 0.82f, 1.0f, 1.0f);

	/** 整体高度抬升偏移（cm，避开与地面 Z-Fighting） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon", meta = (DisplayName = "高度偏移(cm)", Units = "cm"))
	float HeightOffsetCm = 6.0f;

	/** 3D 坡度地面下边界最大细分边长（cm，<=0 不细分） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon", meta = (DisplayName = "边界最大细分边长(cm)", ClampMin = "0.0", Units = "cm"))
	float Max3DSubdivisionEdgeLengthCm = 180.0f;

	/** 是否生成底面 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Polygon", meta = (DisplayName = "生成双面(含底面)"))
	bool bGenerateBottomFace = false;

	/** UV 平铺尺寸（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "UV平铺尺寸(cm)", ClampMin = "10.0", Units = "cm"))
	float UVTileSizeCm = 400.0f;

	/** 填充区域自发光倍率 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "填充发光强度", ClampMin = "0.0", ClampMax = "15.0"))
	float EmissiveStrength = 1.25f;

	/** 填充面科技细网格密度缩放（驱动内置 M_RVD_PolygonZone / RadarSweep） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "细网格/距圈密度", ClampMin = "0.5", ClampMax = "20.0", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	float GridDensity = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义填充材质", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	TSoftObjectPtr<UMaterialInterface> FillMaterial;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义边框材质", EditCondition = "bDrawOutline", EditConditionHides))
	TSoftObjectPtr<UMaterialInterface> OutlineMaterial;
};

/** 圆形 / 椭圆形区域构建样式（支持正圆、椭圆、空心圆环、全息围墙、顶部封盖、极坐标雷达扫描与高光边框） */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDCircleStyle
{
	GENERATED_BODY()

	/** 是否保持正圆（勾选后自动以 RadiusXCm 作为圆半径并隐藏椭圆短轴与偏航角） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "保持正圆(关闭则为椭圆)"))
	bool bUniformCircle = true;

	/** 圆半径 / 椭圆 X 半轴（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "半径 / 椭圆长半轴X(cm)", ClampMin = "10.0", Units = "cm"))
	float RadiusXCm = 420.0f;

	/** 椭圆 Y 半轴（cm；仅关闭“保持正圆”时生效） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "椭圆短半轴Y(cm)", ClampMin = "10.0", Units = "cm", EditCondition = "!bUniformCircle", EditConditionHides))
	float RadiusYCm = 260.0f;

	/** 椭圆水平偏航旋转角（度；仅关闭“保持正圆”时生效） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "椭圆旋转角(度)", ClampMin = "-180.0", ClampMax = "180.0", EditCondition = "!bUniformCircle", EditConditionHides))
	float EllipseYawDeg = 0.0f;

	/** 圆周细分边数（越大切线越圆滑，默认 48） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "圆周细分边数", ClampMin = "12", ClampMax = "128"))
	int32 CircleSegments = 48;

	/** 可选空心圆环内孔半径比例 [0..0.92]（0 = 实心圆/椭圆；>0 = 挖空圆心形成环形区域及内外双圈围墙） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "空心内环半径比(0实心)", ClampMin = "0.0", ClampMax = "0.92"))
	float InnerHoleRadiusRatio = 0.0f;

	/** 是否生成地面填充面 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "生成地面填充面"))
	bool bGenerateGroundFill = true;

	/** 圆形/椭圆填充面内置示例材质风格（默认极坐标雷达扫描，亦可切回科技细网格） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "填充面示例材质风格", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	ERVDZoneFillStyle FillStyle = ERVDZoneFillStyle::RadarSweep;

	/** 填充面颜色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "填充面颜色", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	FLinearColor FillColor = FLinearColor(0.14f, 0.68f, 0.98f, 0.52f);

	/** 垂直围墙拉伸高度（cm；0 = 纯平面圆形/椭圆，>0 = 生成圆柱/椭圆柱全息围墙） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "围墙拉伸高度(cm,0为纯平面)", ClampMin = "0.0", Units = "cm"))
	float WallHeightCm = 220.0f;

	/** 围墙顶部是否封闭带盖 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "生成顶部封闭盖板(带盖)", EditCondition = "WallHeightCm > 0", EditConditionHides))
	bool bGenerateTopCap = false;

	/** 围墙内置示例材质风格 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "围墙示例材质风格", EditCondition = "WallHeightCm > 0", EditConditionHides))
	ERVDPolygonWallStyle WallStyle = ERVDPolygonWallStyle::HexEnergyShield;

	/** 围墙颜色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "围墙颜色", EditCondition = "WallHeightCm > 0", EditConditionHides))
	FLinearColor WallColor = FLinearColor(0.14f, 0.78f, 1.0f, 0.84f);

	/** 围墙垂直渐变衰减指数 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "围墙垂直渐变衰减指数", ClampMin = "0.2", ClampMax = "6.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallGradientPower = 1.45f;

	/** 围墙动效速度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "围墙动效速度", ClampMin = "-5.0", ClampMax = "5.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallScanSpeed = 0.55f;

	/** 围墙纹样平铺密度缩放 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "围墙纹样密度缩放", ClampMin = "0.2", ClampMax = "8.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallPatternScale = 1.0f;

	/** 围墙底幕半透填充度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Wall", meta = (DisplayName = "围墙底幕填充度", ClampMin = "0.0", ClampMax = "1.0", EditCondition = "WallHeightCm > 0", EditConditionHides))
	float WallBackgroundFill = 0.20f;

	/** 是否生成闭合外圈边框线 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Outline", meta = (DisplayName = "生成闭合边框线"))
	bool bDrawOutline = true;

	/** 边框宽度（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Outline", meta = (DisplayName = "边框宽度(cm)", ClampMin = "2.0", Units = "cm", EditCondition = "bDrawOutline", EditConditionHides))
	float OutlineWidthCm = 20.0f;

	/** 边框颜色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle|Outline", meta = (DisplayName = "边框颜色", EditCondition = "bDrawOutline", EditConditionHides))
	FLinearColor OutlineColor = FLinearColor(0.35f, 0.88f, 1.0f, 1.0f);

	/** 高度偏移（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Circle", meta = (DisplayName = "高度偏移(cm)", Units = "cm"))
	float HeightOffsetCm = 6.0f;

	/** 填充面/雷达扫描动画速度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "雷达/填充动效速度", ClampMin = "-5.0", ClampMax = "5.0", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	float FillAnimSpeed = 0.45f;

	/** UV 平铺尺寸（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "UV平铺尺寸(cm)", ClampMin = "10.0", Units = "cm"))
	float UVTileSizeCm = 400.0f;

	/** 自发光强度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "填充发光强度", ClampMin = "0.0", ClampMax = "15.0"))
	float EmissiveStrength = 1.15f;

	/** 细网格/同心距圈密度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "网格/距圈密度", ClampMin = "0.5", ClampMax = "20.0", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	float GridDensity = 4.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义填充材质", EditCondition = "bGenerateGroundFill || (WallHeightCm > 0 && bGenerateTopCap)", EditConditionHides))
	TSoftObjectPtr<UMaterialInterface> FillMaterial;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义围墙材质", EditCondition = "WallHeightCm > 0", EditConditionHides))
	TSoftObjectPtr<UMaterialInterface> WallMaterial;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Visual", meta = (DisplayName = "自定义边框材质", EditCondition = "bDrawOutline", EditConditionHides))
	TSoftObjectPtr<UMaterialInterface> OutlineMaterial;
};

/** 顶点/拐点竖向全息光束样式（参考 PathTracer 路径节点光柱标记，单 Section 批处理零额外组件开销） */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDVertexBeamStyle
{
	GENERATED_BODY()

	/** 是否在图元顶点/拐点处生成竖向全息光束 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "启用顶点竖向光束"))
	bool bEnableVertexBeams = false;

	/** 光束布置位置策略 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束布置位置", EditCondition = "bEnableVertexBeams", EditConditionHides))
	ERVDVertexBeamPlacement Placement = ERVDVertexBeamPlacement::AllVertices;

	/** 光束竖向高度（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束高度(cm)", ClampMin = "20.0", Units = "cm", EditCondition = "bEnableVertexBeams", EditConditionHides))
	float BeamHeightCm = 360.0f;

	/** 光束底端半径（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束底端半径(cm)", ClampMin = "3.0", Units = "cm", EditCondition = "bEnableVertexBeams", EditConditionHides))
	float BeamRadiusCm = 22.0f;

	/** 光束顶端半径相对底端倍率（<1 向上收束尖锥，=1 笔直光柱，>1 向上散射光束） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束顶端半径倍率", ClampMin = "0.15", ClampMax = "2.5", EditCondition = "bEnableVertexBeams", EditConditionHides))
	float BeamTopRadiusRatio = 1.0f;

	/** 光束柱面圆周分段数 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束柱面分段数", ClampMin = "6", ClampMax = "24", EditCondition = "bEnableVertexBeams", EditConditionHides))
	int32 BeamRadialSegments = 12;

	/** 光束主色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束颜色", EditCondition = "bEnableVertexBeams", EditConditionHides))
	FLinearColor BeamColor = FLinearColor(0.32f, 0.88f, 1.0f, 1.0f);

	/** 光束自发光强度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束发光强度", ClampMin = "0.1", ClampMax = "15.0", EditCondition = "bEnableVertexBeams", EditConditionHides))
	float EmissiveStrength = 1.35f;

	/** 光束不透明度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束不透明度", ClampMin = "0.05", ClampMax = "1.0", EditCondition = "bEnableVertexBeams", EditConditionHides))
	float Opacity = 0.82f;

	/** 光束自下而上渐变消散指数 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束垂直渐隐指数", ClampMin = "0.3", ClampMax = "6.0", EditCondition = "bEnableVertexBeams", EditConditionHides))
	float GradientPower = 1.75f;

	/** 光束能量脉冲上升速度（0=静止渐变光柱） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "光束流光速度", ClampMin = "-5.0", ClampMax = "5.0", EditCondition = "bEnableVertexBeams", EditConditionHides))
	float AnimSpeed = 0.75f;

	/** 是否在每个顶点光束底座生成贴地脉冲锚环圆盘 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "生成底部锚点光环", EditCondition = "bEnableVertexBeams", EditConditionHides))
	bool bShowBaseRing = true;

	/** 底部锚点光环相对光束半径倍率 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "底部光环半径倍率", ClampMin = "1.2", ClampMax = "6.0", EditCondition = "bEnableVertexBeams && bShowBaseRing", EditConditionHides))
	float BaseRingRadiusMultiplier = 2.6f;

	/** 可选自定义光束材质（留空自动加载插件内置 M_RVD_VertexBeam） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|VertexBeam", meta = (DisplayName = "自定义光束材质", EditCondition = "bEnableVertexBeams", EditConditionHides))
	TSoftObjectPtr<UMaterialInterface> CustomBeamMaterial;
};

/**
 * 材质预设 DataTable 行结构（对应内置 /RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets）：
 * - 用关键字、中文名称与适用分类统一管理插件全部内置示例材质与项目自定义扩展材质；
 * - 支持运行时/编辑器通过关键字模糊检索并一键应用材质及推荐配色/动效参数。
 */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDMaterialPresetRow : public FTableRowBase
{
	GENERATED_BODY()

	/** 预设唯一语义键（与 DataTable RowName 保持一致） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "预设键(Key)"))
	FName PresetKey = NAME_None;

	/** 中文展示名称 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "中文名称"))
	FText DisplayName;

	/** 适用的图元材质槽位分类 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "适用分类"))
	ERVDMaterialCategory Category = ERVDMaterialCategory::Ribbon;

	/** 中英文检索关键字（逗号或空格分隔，如 "蜂窝,六边形,护盾,hex,shield,电子围栏"） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "检索关键字"))
	FString Keywords;

	/** 视觉特征与使用场景描述 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "效果说明"))
	FString Description;

	/** 目标材质软引用（留空则仅套用下方推荐配色/参数） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "材质资产"))
	TSoftObjectPtr<UMaterialInterface> Material;

	/** 推荐主色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "推荐颜色"))
	FLinearColor RecommendedColor = FLinearColor(0.14f, 0.72f, 1.0f, 0.85f);

	/** 推荐发光强度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "推荐发光强度"))
	float RecommendedEmissiveStrength = 1.05f;

	/** 推荐不透明度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "推荐不透明度"))
	float RecommendedOpacity = 0.84f;

	/** 推荐动画速度 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "推荐动效速度"))
	float RecommendedAnimSpeed = 0.65f;

	/** 推荐图案平铺密度缩放 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "推荐纹样缩放"))
	float RecommendedPatternScale = 1.0f;

	/** 推荐条带图案模式（仅 Category == Ribbon 时有效） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Preset", meta = (DisplayName = "推荐条带线型", EditCondition = "Category == ERVDMaterialCategory::Ribbon", EditConditionHides))
	ERVDRibbonPatternMode RecommendedRibbonPattern = ERVDRibbonPatternMode::FlowChevron;
};

/** POI 点位图标标注样式 */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDPOIStyle
{
	GENERATED_BODY()

	/** 点位主标题（空时自动按序号命名如 POI #1） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "点位标题"))
	FText Title;

	/** 可选副标题/说明文字 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "副标题说明"))
	FText Subtitle;

	/** 标牌与地面锚点主题色 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "主题色"))
	FLinearColor AccentColor = FLinearColor(0.96f, 0.58f, 0.14f, 1.0f);

	/** 可选自定义 POI 图标贴图（软引用；留空显示矢量圆点徽章） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "图标贴图"))
	TSoftObjectPtr<UTexture2D> IconTexture;

	/** 可选自定义屏幕空间标牌 UMG 类（留空自动使用内置纯 C++ URVDPOIWidget） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "自定义标牌控件类"))
	TSoftClassPtr<UUserWidget> CustomWidgetClass;

	/** 屏幕图标像素尺寸 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "图标像素尺寸", ClampMin = "12.0", ClampMax = "128.0"))
	float IconPixelSize = 28.0f;

	/** 悬浮标牌距地面锚点的垂直高度（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "标牌悬浮高度(cm)", ClampMin = "10.0", Units = "cm"))
	float PinHeightCm = 180.0f;

	/** 地面锚点圆盘半径（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "地面锚点半径(cm)", ClampMin = "5.0", Units = "cm"))
	float AnchorRadiusCm = 42.0f;

	/** 是否显示地面锚点圆盘与垂直牵引杆 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "显示锚点光盘与牵引杆"))
	bool bShowAnchorPinMesh = true;

	/** 地面脉冲波纹扩散速度（驱动内置 M_RVD_POIPulseRing，参考 PathTracer M_PT_Mark_Wave） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "地面脉冲扩散速度", ClampMin = "0.0", ClampMax = "5.0"))
	float PulseSpeed = 0.65f;

	/** 可选自定义地面波纹盘材质（留空自动使用插件内置 M_RVD_POIPulseRing） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "自定义地面波纹材质"))
	TSoftObjectPtr<UMaterialInterface> CustomPulseRingMaterial;

	/** 是否启用点击拾取（用于运行时点击点位触发回调） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|POI", meta = (DisplayName = "启用鼠标点击拾取"))
	bool bEnableClickHit = true;
};

/** 通用纯网格构建数据包（支持条带、管道、多边形共享，零 UObject 耦合便于单元测试与后台生成） */
struct RUNTIMEVECTORDRAWING_API FRVDMeshData
{
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> VertexColors;
	TArray<FProcMeshTangent> Tangents;

	/** 诊断与几何量测指标 */
	int32 InputPointCount = 0;
	int32 ProcessedPointCount = 0;
	int32 OutputPolygonCount = 0;
	int32 OutputHoleCount = 0;
	double ExpectedNetAreaCm2 = 0.0;
	double TriangulatedAreaCm2 = 0.0;
	double PerimeterOrLengthCm = 0.0;
	bool bSucceeded = false;
	FString FailureReason;

	void Reset()
	{
		Vertices.Reset();
		Triangles.Reset();
		Normals.Reset();
		UVs.Reset();
		VertexColors.Reset();
		Tangents.Reset();
		InputPointCount = 0;
		ProcessedPointCount = 0;
		OutputPolygonCount = 0;
		OutputHoleCount = 0;
		ExpectedNetAreaCm2 = 0.0;
		TriangulatedAreaCm2 = 0.0;
		PerimeterOrLengthCm = 0.0;
		bSucceeded = false;
		FailureReason.Reset();
	}

	int32 GetTriangleCount() const { return Triangles.Num() / 3; }
	bool IsValidMesh() const { return bSucceeded && Vertices.Num() >= 3 && Triangles.Num() >= 3; }
};

/** 运行时已创建矢量图元的只读句柄与元数据快照 */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDDrawnItemRecord
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Registry", meta = (DisplayName = "图元唯一ID"))
	FGuid ItemId;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Registry", meta = (DisplayName = "图元类型"))
	ERVDPrimitiveType PrimitiveType = ERVDPrimitiveType::Ribbon;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Registry", meta = (DisplayName = "显示名称"))
	FText DisplayName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Registry", meta = (DisplayName = "世界坐标控制点"))
	TArray<FVector> WorldPoints;

	/** 长度或周长（cm） */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Registry", meta = (DisplayName = "长度/周长(cm)"))
	float LengthOrPerimeterCm = 0.0f;

	/** 多边形净面积（m²，非多边形为 0） */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Registry", meta = (DisplayName = "面积(平方米)"))
	float AreaSquareMeters = 0.0f;

	/** 关联生成的场景 Actor */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RVD|Registry", meta = (DisplayName = "承载Actor"))
	TWeakObjectPtr<AActor> SpawnedActor;
};

/** 运行时鼠标绘制交互会话参数 */
USTRUCT(BlueprintType)
struct RUNTIMEVECTORDRAWING_API FRVDDrawInteractionConfig
{
	GENERATED_BODY()

	/** 鼠标射线拾取通道（默认 ECC_Visibility） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Input", meta = (DisplayName = "射线拾取通道"))
	TEnumAsByte<ECollisionChannel> TraceChannel = ECC_Visibility;

	/** 最大拾取射线长度（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Input", meta = (DisplayName = "最大射线距离(cm)", ClampMin = "1000.0", Units = "cm"))
	float MaxTraceDistanceCm = 500000.0f;

	/** 射线未命中任何几何体时，是否自动与水平参考平面 Z = FallbackPlaneZCm 求交 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Input", meta = (DisplayName = "无命中回退水平面"))
	bool bFallbackToHorizontalPlane = true;

	/** 回退水平参考面 Z 高度（cm） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Input", meta = (DisplayName = "回退水平面高度Z(cm)", Units = "cm"))
	float FallbackPlaneZCm = 0.0f;

	/** 连续落点最小防抖间距（cm，避免双击或手抖产生零长度退化点） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Input", meta = (DisplayName = "相邻点最小间距(cm)", ClampMin = "2.0", Units = "cm"))
	float MinPointSpacingCm = 15.0f;

	/** 是否自动拦截 Slate 鼠标与快捷键事件（true=零侵入直接开画；false=仅由外部手动调用 API） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Input", meta = (DisplayName = "启用内置鼠标键鼠交互"))
	bool bEnableBuiltInMouseInput = true;

	/** 完成一条图元后是否自动保持当前工具模式继续画下一条（false=画完自动切回指针模式） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RVD|Input", meta = (DisplayName = "完成后保持连续绘制"))
	bool bStayInModeAfterCommit = true;
};
