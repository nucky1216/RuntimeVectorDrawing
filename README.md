# RuntimeVectorDrawing — UE 5.3 通用运行时矢量标绘插件使用手册

`RuntimeVectorDrawing` 是一个**零业务耦合、可跨项目直接移植**的 Unreal Engine 5.3 运行时与编辑期 3D 矢量标绘插件。

插件内置四大核心标绘能力——**POI 点位图标**、**无折叠多样式宽条带线**、**防扭转 3D 管道线**、**无自交平面/3D 围墙带盖多边形**，提供**零入侵运行时鼠标交互绘制子系统**、**开箱即用的悬浮测试工具栏**以及 **6 套自包含流光/全息材质资产**。

---

## 1. 核心特性

| 能力模块 | 核心算法与特性 | 典型场景 |
| :--- | :--- | :--- |
| **无折叠条带线（Ribbon）** | 基于 UE 5.3 内置 **Clipper2 扫描线偏移 + 约束 Delaunay 三角化（CDT）**，按任意宽度自动计算拐角折叠交点并剪除自交环（含 30° 发卡弯与“8 字形”全局自交）；支持**中心折线倒圆角（`CornerFilletRadiusCm`）**、4 种内置线型（**流光箭头 / 矩形虚线 / 圆点虚线 / 纯实线**）、末端一体化布尔并集箭头与 3D 坡度/拱高还原 | 车辆 OD 轨迹线、导航路线、动态流向走廊、虚线引导带、高亮边框 |
| **3D 管道线（Pipe）** | **拐角自适应 3D 圆弧倒角（Fillet）** 防止宽管弯头内侧折叠 + **Bishop 平行传输标架（Parallel Transport）** 消除垂直爬升与空间弯管的万向锁拧麻花；支持两端封闭圆帽与 Fresnel 立体发光管壁 | 地下综合管廊、能源/电力管线、3D 空间导管、3D OD 立体光管 |
| **多边形面 / 3D 围墙（Polygon）** | **Clipper2 `PolygonsUnion` 自交净化 + CDT 三角化**，鼠标随意绘制凹多边形甚至交叉“蝴蝶结”边也能稳定成面；自动输出精确**净面积（m²）与周长（cm）**；支持**垂直拉伸 3D 围墙/渐变全息光幕（`WallHeightCm > 0`）**、**顶部封闭盖板（`bGenerateTopCap`）**、可开关地面填充（纯电子围栏模式）与无折叠闭合高光边框 | 区域框选、电子光幕围栏、3D 建筑体块、规划地块高亮、拥堵热区 |
| **POI 点位图标（POI）** | 地面 SDF 雷达脉冲波纹圆盘 + 竖向导引柱 + 屏幕空间自适应图标/标题/副标题标牌（零蓝图依赖开箱即显，支持自定义 `UTexture2D` 与自定义 `UUserWidget`），支持点击回调 | 兴趣点标注、交通枢纽标牌、事件告警信标 |
| **运行时鼠标动态绘制** | `URVDDrawingSubsystem` 内置零入侵 Slate 输入预处理器，无需改造现有 `PlayerController` 即可实现**实时橡皮筋预览、左键落点、右键短按完成（长按拖拽仍可自由旋转视角）、撤销点、自动避让 UI 按钮** | 沙盘标绘、运行时路径规划、调试测量工具 |

---

## 2. 环境要求与跨项目接入

### 2.1 运行环境与引擎依赖
- **引擎版本**：Unreal Engine 5.3
- **引擎内置插件依赖**（无第三方外部库）：
  - `ProceduralMeshComponent`
  - `GeometryProcessing`（提供 `GeometryCore` 与 `GeometryAlgorithms`）
- **模块隔离**：
  - `RuntimeVectorDrawing`（`Runtime`）：全部几何、渲染、POI、运行时绘制与工具栏代码，打包游戏零编辑器依赖。
  - `RuntimeVectorDrawingEditor`（`Editor`）：仅包含内置材质程序化烘焙 Commandlet，打包时自动剔除。

### 2.2 移植到其他 UE 5.3 项目
1. 将整个 `Plugins/RuntimeVectorDrawing/` 目录拷贝到目标项目的 `Plugins/` 下（包含 `Content/Materials/` 中已烘焙好的 6 套 `.uasset` 材质）。
2. 在目标项目的 `.uproject` 中启用依赖插件：
   ```json
   "Plugins": [
       { "Name": "GeometryProcessing", "Enabled": true },
       { "Name": "RuntimeVectorDrawing", "Enabled": true }
   ]
   ```
3. 若其他 C++ 模块需要调用本插件 API，在其 `.Build.cs` 中添加依赖：
   ```csharp
   PrivateDependencyModuleNames.Add("RuntimeVectorDrawing");
   // 若头文件暴露了 FRVDRibbonStyle / URVDVectorMeshComponent 等类型，请放入 PublicDependencyModuleNames
   ```

---

## 3. 快速上手

### 方式 A：PIE 运行时直接用鼠标动态绘制（零配置开箱体验）

进入任意关卡的 **PIE（Play In Editor）** 后，按 **`~`** 打开控制台：

```text
RVD.Toolbar        # 打开/关闭顶部悬浮绘制工具栏（也可指定 RVD.Toolbar 1 / RVD.Toolbar 0）
RVD.Mode Ribbon    # 直接切换绘制模式：None | POI | Ribbon | Pipe | Polygon
RVD.Clear          # 清空当前世界中所有运行时已绘制的图元
```

#### 运行时鼠标与快捷键操作表

| 操作 | 行为说明 |
| :--- | :--- |
| **鼠标移动** | 实时射线拾取场景表面（未命中碰撞体时自动回退水平参考面 `Z = FallbackPlaneZCm`），同步刷新**橡皮筋动态预览**与长度/面积读数 |
| **左键单击** | **POI 模式**：立即落地生成点位图标；**条带/管道/多边形模式**：追加一个控制点 |
| **右键短按（位移 < 6px） / 左键双击 / `Enter`** | 完成并固化当前条带、管道或多边形为正式场景图元 |
| **按住右键拖拽** | 正常透传给摄像机控制器自由旋转视角，**不会误结束当前绘制** |
| **`Backspace` / `Ctrl + Z`** | 撤销上一个已落下的控制点 |
| **`Esc`** | 取消当前未完成的草稿并退出回指针模式 |

> **UI 防误触机制**：鼠标悬停或点击工具栏面板及其他可见 HUD 按钮时，绘制系统自动放行事件，不会穿透在背后场景中误落控制点。
>
> **工具栏快捷样式切换**：切换到「条带线」模式时自动展开二级样式条，可一键循环 **流光箭头 / 虚线段 / 圆点线 / 纯实线** 并开关 **中心线圆角**；切换到「多边形面」模式时自动展开 **围墙高度（`墙-` / `墙+`）**、**顶盖（开/关）** 与 **底面（开/关）** 开关，所见即所得实时预览。

---

### 方式 B：关卡编辑器视口拖放预览

1. **矢量图形（条带 / 管道 / 多边形）**：在 Place Actors 面板搜索并拖入 **`ARVDVectorShapeActor`**（中文名：`通用矢量图形Actor(条带/管道/面)`）。
   - 在视口直接拖动 `CenterSpline` 控制点或按 `Alt + 拖动` 新增拐点；
   - 在 Details 面板切换 `ShapeType`（`Ribbon` / `Pipe` / `Polygon`），拉大 `RibbonStyle.WidthCm`（如 `500 cm ~ 1200 cm`）或 `PipeStyle.RadiusCm` 即可实时观察拐角零折叠穿模重构效果。
2. **POI 点位图标**：拖入 **`ARVDPOIActor`**（中文名：`通用POI点位图标Actor`），在 Details 面板编辑 `POIStyle` 的标题、副标题、主题色、图标贴图、悬浮高度与地面脉冲波纹速度。

---

### 方式 C：蓝图与 C++ 业务集成

#### 1. 蓝图一键呼出工具栏或切换绘制模式
- 调用静态节点 **`获取矢量绘制子系统（URVDDrawingSubsystem::Get）`**（自动传入当前 `WorldContextObject`）。
- 调用 **`显示运行时绘制工具栏（ShowRuntimeToolbar）`** 或 **`切换运行时绘制模式（SetDrawToolMode）`**。
- 绑定 **`OnItemCreated`**、**`OnItemRemoved`**、**`OnDrawModeChanged`**、**`OnPreviewUpdated`**、**`OnPOIClicked`** 委托响应绘制结果。

#### 2. C++ 通过子系统程序化生成与管理图元
```cpp
#include "RVDDrawingSubsystem.h"

void SpawnDemoVectors(const UObject* WorldContext)
{
    URVDDrawingSubsystem* DrawSub = URVDDrawingSubsystem::Get(WorldContext);
    if (!DrawSub) return;

    // 1) 生成无折叠宽条带线（支持急弯任意拉宽不穿模 + 中心线倒圆角 + 多线型切换）
    FRVDRibbonStyle RibbonStyle;
    RibbonStyle.WidthCm = 320.0f;
    RibbonStyle.JoinType = ERVDRibbonJoinType::Round;
    RibbonStyle.CornerFilletRadiusCm = 180.0f;                 // 可选中心折线平滑倒圆角
    RibbonStyle.PatternMode = ERVDRibbonPatternMode::Dashed;   // FlowChevron / Dashed / Dotted / Solid
    RibbonStyle.DashRatio = 0.52f;
    RibbonStyle.bEnableEndArrowHead = true;
    RibbonStyle.StartColor = FLinearColor(0.12f, 0.56f, 0.96f, 1.0f);
    RibbonStyle.EndColor = FLinearColor(0.08f, 0.85f, 0.72f, 1.0f);
    RibbonStyle.AnimSpeed = 1.2f;                              // 设为 0.0f 即静止虚线/实线
    const FGuid RibbonId = DrawSub->SpawnRibbon(
        { FVector(0, 0, 14), FVector(1200, 0, 14), FVector(1200, 1200, 14) },
        RibbonStyle,
        /*bSmoothSpline=*/ false);

    // 2) 生成 3D 防扭转管道线（自动倒角弯头 + 垂直爬升零拧麻花）
    FRVDPipeStyle PipeStyle;
    PipeStyle.RadiusCm = 45.0f;
    PipeStyle.bCapEnds = true;
    const FGuid PipeId = DrawSub->SpawnPipe(
        { FVector(0, 400, 0), FVector(800, 400, 0), FVector(800, 400, 600) },
        PipeStyle,
        false);

    // 3) 生成自交安全的多边形面（支持垂直拉伸 3D 光幕围墙 + 可选顶盖 + 高光闭合边框）
    FRVDPolygonStyle PolyStyle;
    PolyStyle.FillColor = FLinearColor(0.16f, 0.52f, 0.96f, 0.42f);
    PolyStyle.bGenerateGroundFill = true;                      // 设为 false 仅留电子围墙
    PolyStyle.WallHeightCm = 240.0f;                           // >0 自动沿外环与孔洞垂直拉伸围墙
    PolyStyle.bGenerateTopCap = true;                          // 开启顶部封闭盖板组成完整 3D 多边形柱体
    PolyStyle.WallColor = FLinearColor(0.18f, 0.72f, 1.0f, 0.80f);
    PolyStyle.bDrawOutline = true;
    PolyStyle.OutlineWidthCm = 24.0f;
    const FGuid PolyId = DrawSub->SpawnPolygon(
        { FVector(0, 0, 0), FVector(1000, 0, 0), FVector(1000, 800, 0), FVector(400, 400, 0), FVector(0, 800, 0) },
        PolyStyle);

    // 4) 生成 POI 点位图标
    FRVDPOIStyle POIStyle;
    POIStyle.Title = FText::FromString(TEXT("东侧主入口"));
    POIStyle.Subtitle = FText::FromString(TEXT("早高峰主走廊"));
    POIStyle.AccentColor = FLinearColor(0.96f, 0.62f, 0.14f, 1.0f);
    const FGuid POIId = DrawSub->SpawnPOI(FVector(1200, 1200, 0), POIStyle);
}
```

#### 3. 直接在现有 Actor 上挂载 `URVDVectorMeshComponent`（如 `TrafficSIm` OD 线复用模式）
若你只需在自己的业务 Actor 上高效渲染多条动态条带/管道/多边形，而不需独立 Spawn 多个 Actor，可直接挂载 `URVDVectorMeshComponent` 按 `SectionIndex` 批量绘制：

```cpp
#include "RVDPrimitivesComponent.h"

// 在任意 Section 绘制不同形态图元（内部按 Section 缓存复用 MID，零每帧材质分配）
VectorMeshComp->BuildRibbonFromSpline(MySpline, RibbonStyle, /*SectionIndex=*/ 0);
VectorMeshComp->BuildPipeFromWorldPoints(PipeWorldPts, PipeStyle, /*SectionIndex=*/ 1);
VectorMeshComp->BuildPolygonFromWorldPoints(PolyBoundaryPts, PolyStyle, /*FillSection=*/ 2, /*OutlineSection=*/ 3, /*WallSection=*/ 4, /*TopCapSection=*/ 5);
```

#### 4. 纯离线/多线程几何构建（零 UWorld / Actor 依赖）
若需要在后台线程、Commandlet 或单元测试中纯计算网格缓冲，直接调用静态类 **`FRVDGeometryBuilder`**（头文件 `RVDGeometryBuilder.h`）：
- `FRVDGeometryBuilder::SampleSplinePoints(...)`
- `FRVDGeometryBuilder::SimplifyPolylineRDP(...)`
- `FRVDGeometryBuilder::BuildArcControlPoints(...)`
- `FRVDGeometryBuilder::BuildFilletedPolyline3D(...)`
- `FRVDGeometryBuilder::BuildRibbonMesh(ControlPoints, RibbonStyle, OutMeshData)`
- `FRVDGeometryBuilder::BuildPipeMesh(ControlPoints, PipeStyle, OutMeshData)`
- `FRVDGeometryBuilder::BuildPolygonMesh(BoundaryPoints, PolygonStyle, OutFillData, &OutOutlineData, &OutWallData, &OutTopCapData)`

---

## 4. 核心架构与类职责

```mermaid
flowchart TD
    subgraph Runtime["RuntimeVectorDrawing (Runtime 模块)"]
        Types["RVDTypes.h\n样式结构体 / 枚举 / 纯网格数据"]
        Geo["FRVDGeometryBuilder\n纯静态几何核心 (Clipper2 + CDT + Fillet + Bishop)"]
        Comp["URVDVectorMeshComponent\n多Section渲染 + MID缓存复用"]
        Shape["ARVDVectorShapeActor\nSpline + 矢量图形容器"]
        POI["ARVDPOIActor + URVDPOIWidget\n地面脉冲波纹 + 屏幕图标标牌"]
        Sub["URVDDrawingSubsystem\n图元注册表 + 零入侵Slate键鼠交互 + 实时预览"]
        UI["URVDRuntimeToolbarWidget\n纯C++悬浮绘制工具栏"]
    end

    subgraph Editor["RuntimeVectorDrawingEditor (Editor 模块)"]
        Studio["SRVDPreviewStudioPanel\n独立编辑器实时预览与调参调试台"]
        Cmd["URVDMaterialAssetsBuilderCommandlet\n程序化烘焙 10 套内置材质资产"]
    end

    subgraph Biz["业务插件示例 (TrafficSIm)"]
        OD["FTrafficODRibbonMeshBuilder /\nUTrafficODRibbonComponent"]
    end

    Types --> Geo --> Comp
    Comp --> Shape
    Comp --> Sub
    Shape --> Sub
    POI --> Sub
    Sub <--> UI
    Studio --> Shape
    Studio --> POI
    Studio --> Cmd
    OD --> Geo
    OD --> Comp
```

### 核心类与文件索引

| 文件 | 核心符号 | 职责 |
| :--- | :--- | :--- |
| [RVDTypes.h](Source/RuntimeVectorDrawing/Public/RVDTypes.h) | `ERVDDrawToolMode`、`ERVDEditorShapePreset`、`ERVDPolygonWallStyle`、`FRVDRibbonStyle`、`FRVDPipeStyle`、`FRVDPolygonStyle`、`FRVDPOIStyle`、`FRVDMeshData`、`FRVDDrawnItemRecord`、`FRVDDrawInteractionConfig` | 全部公开枚举、可调样式参数、网格缓冲与注册记录 |
| [RVDGeometryBuilder.h](Source/RuntimeVectorDrawing/Public/RVDGeometryBuilder.h) | `FRVDGeometryBuilder` | 无 World 耦合的纯数学几何构建算法库 |
| [RVDPrimitivesComponent.h](Source/RuntimeVectorDrawing/Public/RVDPrimitivesComponent.h) | `URVDVectorMeshComponent`、`ERVDBuiltInMaterialSlot` | 通用动态网格渲染组件与内置材质加载/MID 缓存复用 |
| [RVDPOIActor.h](Source/RuntimeVectorDrawing/Public/RVDPOIActor.h) | `ARVDPOIActor`、`URVDPOIWidget` | 3D 地面雷达脉冲锚点与屏幕/编辑器3D标牌 |
| [RVDVectorShapeActor.h](Source/RuntimeVectorDrawing/Public/RVDVectorShapeActor.h) | `ARVDVectorShapeActor` | 可在编辑器拖放拉点、一键切预设并实时诊断面数/长度/面积的矢量容器 |
| [RVDDrawingSubsystem.h](Source/RuntimeVectorDrawing/Public/RVDDrawingSubsystem.h) | `URVDDrawingSubsystem` | 世界级标绘管理子系统与运行时鼠标动态绘制状态机 |
| [RVDRuntimeToolbarWidget.h](Source/RuntimeVectorDrawing/Public/RVDRuntimeToolbarWidget.h) | `URVDRuntimeToolbarWidget` | 轻量级纯 C++ 运行时测试绘制工具栏 |
| [SRVDPreviewStudioPanel.h](Source/RuntimeVectorDrawingEditor/Public/SRVDPreviewStudioPanel.h) | `SRVDPreviewStudioPanel` | 独立编辑器矢量预览调试台（`Tools -> RVD 矢量预览调试台`） |
| [RVDMaterialAssetsBuilderCommandlet.h](Source/RuntimeVectorDrawingEditor/Public/RVDMaterialAssetsBuilderCommandlet.h) | `URVDMaterialAssetsBuilderCommandlet` | 一键程序化生成/更新 10 套内置材质资产 |

---

## 5. 编辑器态实时预览调试台 & 内置材质体系

### 5.0 编辑器态（非 PIE）实时预览与调试
- **独立调试台**：编辑器主菜单 **`Tools -> RVD 矢量预览调试台`**（或 **`Window -> Tools -> RVD 矢量预览调试台`**）：
  - 一键在当前编辑视口前方地面生成并聚焦条带、3D 管道、3D 围栏多边形、POI 预览 Actor（自动打上 `RVD_EditorPreview` 标签并支持 `Ctrl+Z` 撤销清理）；
  - 一键开启编辑器视口 `Realtime` 实时动效（非 PIE 下直接观看流光、扫描与脉冲动画）；
  - 6 套几何验收预设快切（90° 直角急弯 / 30° 锐角发卡弯 / S 形曲线 / 闭合环 / 自交 8 字面 / 3D 围栏+顶盖）、4 种条带线型快切、**5 套多边形围墙示例材质快切**；
  - 顶部实时诊断条与内嵌 UE 原生 `IDetailsView`，自动跟随场景选中项实时调参并显示三角面数/顶点数/长度/净面积。
- **Actor 直接调参**：
  - `ARVDVectorShapeActor` 按 `ShapeType` 自动隐藏无关样式分组，修改子组件 `DefaultMaterialOverride` 自动触发重建，Details 面板内建 6 个快捷预设按钮与 `RVD|Diagnostics` 只读统计字段。
  - `ARVDPOIActor` 在非 PIE 编辑器视口自动将 `UWidgetComponent` 切换为双面 World 空间渲染标牌，标题/副标题/图标所见即所得，进入 PIE/Game 后自动切回 `Screen` 空间。

### 5.1 内置材质体系（10 套零外部依赖程序化材质）

插件在 `/RuntimeVectorDrawing/Materials/` 下内置了 **10 套零外部贴图依赖的程序化发光材质**（参考 `PathTracer` 与 `MapBorderCollection` 经典边界风格；全套采用 `BLEND_Translucent + MSM_Unlit + MTP_AfterDOF` 隔离 Lumen ScreenTraces 间接光反馈呼吸闪烁，且在 UE 5.3 TAA 下完整进入抗锯齿管线；全系引入 `fwidth` 远景抗锯齿低通滤波，在 `BloomThreshold = -1` 与日夜自动曝光场景下均保持稳定通透不闪烁）：

| 内置资产路径 | 默认用途 | 关键渲染属性 | 可驱动动态参数 |
| :--- | :--- | :--- | :--- |
| `/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow` | 条带线默认多样式材质 | `TwoSided = true`，`MTP_AfterDOF`，能量守恒正向 `>>>` 流光箭头 / 矩形虚线 / 圆点线 / 纯实线 + 远景 `fwidth` 防频闪 | `TintColor`、`EmissiveStrength`、`Opacity`、`AnimSpeed`、`ScaleUV`、`BaseFillRatio`、`EdgeSoftness`、`PatternMode`、`DashRatio` |
| `/RuntimeVectorDrawing/Materials/M_RVD_RibbonFlow_ThroughWall` | 透视穿墙条带线（`bThroughWall = true`） | 同上，额外开启 `bDisableDepthTest = true` 穿透遮挡物显示 | 同上 |
| `/RuntimeVectorDrawing/Materials/M_RVD_PipeEnergy` | 3D 管道线默认材质 | `TwoSided = false`，`MTP_AfterDOF`，Fresnel 管壁立体轮廓光 + 沿管轴向流动脉冲环 | `TintColor`、`EmissiveStrength`、`Opacity`、`AnimSpeed`、`ScaleUV` |
| `/RuntimeVectorDrawing/Materials/M_RVD_PolygonZone` | 多边形面/顶盖半透填充 | `TwoSided = true`，`MTP_AfterDOF`，`fwidth` 抗锯齿科技细网格 + 柔和半透不遮路面 | `TintColor`、`EmissiveStrength`、`Opacity`、`GridDensity` |
| `/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall` | 围墙示例 1：全息渐变扫描幕（`HologramScan`） | `TwoSided = true`，`MTP_AfterDOF`，亮底边 + 自下而上渐变消散 + 上升扫描光带 + 细竖向标尺线 | `TintColor`、`EmissiveStrength`、`Opacity`、`GradientPower`、`ScanSpeed`、`ScaleUV`、`BackgroundFill` |
| `/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HexShield` | 围墙示例 2：蜂窝六边形能量护盾（`HexEnergyShield`） | `TwoSided = true`，`MTP_AfterDOF`，解析 SDF 六边形蜂窝晶格 + 行进能量脉冲波 + 接地亮边 | 同上 |
| `/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_HazardStripe` | 围墙示例 3：45° 斜向警示光幕（`HazardStripe`） | `TwoSided = true`，`MTP_AfterDOF`，滚动 45° 斜向警戒条纹 + 上下高光封边条 | 同上 |
| `/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_CrossGrid` | 围墙示例 4：双层视差科技网格（`DualLayerCrossGrid`） | `TwoSided = true`，`MTP_AfterDOF`，正交微网格 + 反向交错宽光束与十字节点亮点 | 同上 |
| `/RuntimeVectorDrawing/Materials/M_RVD_PolygonWall_FogDotMatrix` | 围墙示例 5：柔雾波点边界幕（`FogDotMatrix`） | `TwoSided = true`，`MTP_AfterDOF`，丝滑大气渐变光雾幕 + 规整柔和科技波点矩阵 | 同上 |
| `/RuntimeVectorDrawing/Materials/M_RVD_POIPulseRing` | POI 地面脉冲圆盘 | `TwoSided = true`，`MTP_AfterDOF`，纯 SDF 中心实点 + 固定内圈 + 双波周期扩散雷达环 | `Color`、`EmissiveStrength`、`Opacity`、`WaveSpeed` |

### 5.1 自定义替换材质与 UV 约定
在任意 Style 结构体（`FRVDRibbonStyle::CustomMaterial`、`FRVDPipeStyle::CustomMaterial`、`FRVDPolygonStyle::FillMaterial`、`FRVDPolygonStyle::WallMaterial`、`FRVDPOIStyle::CustomPulseRingMaterial`）或 `URVDVectorMeshComponent::DefaultMaterialOverride` 指定自定义材质即可覆盖默认外观：
- **UV 约定**：
  - 条带线（`AlongPathTiled`）：`UV.x` = 沿线弧长 / `UVTileLengthCm`（从起点向终点递增），`UV.y` = 跨条带宽度 `[0, 1]`（中轴线为 `0.5`）。
  - 3D 管道线：`UV.x` = 沿管弧长 / `UVTileLengthCm`，`UV.y` = 环向截面 `[0, 1]`。
  - 多边形底面/顶盖：`UV.xy` = 平面坐标 / `UVTileSizeCm`。
  - 多边形围墙立面：`UV.x` = 沿多边形周长 / `UVTileSizeCm`，`UV.y` = 墙体高度归一化进度（`0` 为地面底边，`1` 为墙顶边缘）。
- **顶点色约定**：网格同时写入 `VertexColors`（支持 `StartColor -> EndColor` 沿线平滑渐变），同时组件会自动尝试驱动材质上的 `Color`、`EmissiveColor`、`BaseColor`、`EmissiveStrength`、`Opacity`、`AnimSpeed`、`PatternMode`、`DashRatio`、`GridDensity`、`GradientPower`、`ScanSpeed`、`WaveSpeed` 参数（参数不存在时自动静默忽略）。

### 5.2 一键重新烘焙内置材质资产
如果修改了 `RVDMaterialAssetsBuilderCommandlet.cpp` 中的着色逻辑或默认参数，可在编辑器 **`RVD 矢量预览调试台`** 中点击“重烘焙内置材质”，或执行以下命令行重新生成 10 套 `.uasset`：
```powershell
& "<UE_5.3_DIR>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<ProjectPath>.uproject" -run=RVDMaterialAssetsBuilder -unattended -nop4 -nosplash -NullRHI
```

---

## 6. 性能设计、可观测埋点与自动化测试

### 6.1 性能基线与红线保障
- **空闲零 Tick**：`URVDDrawingSubsystem::IsTickable()` 仅在 `ActiveDrawMode != ERVDDrawToolMode::None` 时为 `true`；`ARVDPOIActor`、`ARVDVectorShapeActor` 与 `URVDVectorMeshComponent` 均默认 `bCanEverTick = false`，所有脉冲/流光动效纯 GPU 执行。
- **MID 缓存复用**：`URVDVectorMeshComponent` 按 `SectionIndex` 缓存 `UMaterialInstanceDynamic`，实时拖拽预览期间不重复创建动态材质实例。
- **零物理重建卡顿**：动态网格始终以 `bCreateCollision = false` 提交至 `UProceduralMeshComponent`，避免实时更新触发 Chaos 碰撞体烘焙卡顿。
- **Unreal Insights 性能埋点**：已内置 `TRACE_CPUPROFILER_EVENT_SCOPE` 作用域：
  - `RVD_BuildRibbonMesh`
  - `RVD_BuildPipeMesh`
  - `RVD_BuildPolygonMesh`
  - `RVD_VectorMeshCommitSection`
  - `RVD_DrawingSubsystemPreviewTick`

### 6.2 自动化测试回归
插件内置 8 项覆盖几何无折叠、中心线圆角与多线型、3D 管道外法线、自交多边形面积精度、3D 围墙与顶盖拉伸、运行时状态机、10 套内置材质属性及编辑器快捷预设/围墙样式切换的自动化用例（位于 `Source/RuntimeVectorDrawing/Private/Tests/RVDGeometryAndDrawingTest.cpp`）：
- `RuntimeVectorDrawing.Geometry.RibbonFoldFreeHairpinAndSelfIntersect`
- `RuntimeVectorDrawing.Geometry.RibbonFilletAndPatternModes`
- `RuntimeVectorDrawing.Geometry.PipeFilletAndBishopFrameOutwardNormals`
- `RuntimeVectorDrawing.Geometry.PolygonSelfIntersectBowtieAndConcave`
- `RuntimeVectorDrawing.Geometry.PolygonExtrudedWallAndTopCap`
- `RuntimeVectorDrawing.Runtime.DrawingSubsystemSessionLifecycle`
- `RuntimeVectorDrawing.Assets.BuiltInPathTracerStyleMaterialsValid`
- `RuntimeVectorDrawing.Editor.PresetsWallStylesAndDiagnostics`

独立进程运行命令：
```powershell
& "<UE_5.3_DIR>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<ProjectPath>.uproject" -ExecCmds="Automation RunTests RuntimeVectorDrawing; Quit" -unattended -nop4 -nosplash -NullRHI
```

---

## 7. 常见问题（FAQ）

1. **希望用项目自己的 Enhanced Input 或自定义交互接管鼠标，不想用插件内置的 Slate 输入拦截怎么办？**
   - 通过 `FRVDDrawInteractionConfig` 设置 `bEnableBuiltInMouseInput = false` 并调用 `DrawSub->SetInteractionConfig(Config)`；随后在自己的输入回调中手动调用 `UpdateHoverPreviewPoint`、`AddDrawPoint`、`UndoLastPoint`、`CommitCurrentDrawing`、`CancelCurrentDrawing` 即可完全接管。
2. **场景里某处没有地面碰撞体，鼠标画线打空怎么办？**
   - 默认开启了 `InteractionConfig.bFallbackToHorizontalPlane = true`，射线未命中碰撞体时会自动与水平参考面 `Z = FallbackPlaneZCm` 求交，保证在空白地图或高架间隙中依然可以顺畅落点。
3. **贴地条带线或多边形面如何避免与地面贴花/路面标线发生 Z-Fighting 闪烁？**
   - 推荐将 `HeightOffsetCm` 保持在 **`3.5 cm ~ 6.0 cm`**（高于路面标线 `+0.8cm` 偏置，同时远低于汽车底盘 `15~22cm` 净空防止车底共面闪烁），若多条条带交叉叠放，可为不同 `SectionIndex` 错开 `0.8 cm ~ 1.5 cm` 的微小分层高度；同时保持 `bGenerateBottomFace = false`（使用内置材质原生的 GPU `TwoSided = true` 单层双面渲染）。
4. **如何给 POI 换上项目自己的图标或自定义样式卡片？**
   - 仅换图标：直接配置 `FRVDPOIStyle::IconTexture`（软引用）与 `IconPixelSize`。
   - 完全定制标牌样式：新建 `UUserWidget`（推荐继承 `URVDPOIWidget` 并覆写皮肤），配置到 `FRVDPOIStyle::CustomWidgetClass` 即可。
