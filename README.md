# RuntimeVectorDrawing — UE 5.3 通用运行时矢量标绘插件使用手册

`RuntimeVectorDrawing` 是一个**零业务耦合、可跨项目直接移植**的 Unreal Engine 5.3 运行时与编辑期 3D 矢量标绘插件。

插件内置五大核心标绘能力——**POI 点位图标**、**无折叠多样式宽条带线（15 套 PathTracer & 科幻概念图级程序化材质）**、**防扭转 3D 管道线**、**无自交平面/3D 围墙带盖多边形（含 12 套程序化光幕、千米级 FP16 安全 `UV1` 拐角光柱、智慧城市光针频谱边界与 5 套动图复刻多色温熏黑半透围墙）**、**圆形/椭圆形/空心环 3D 雷达围栏区域**，同时提供**32 套零贴图依赖抗闪烁程序化材质 + 关键字索引 `DataTable`（43 条预设）**、**通用 3D 路径裁剪/限长/采样工具库（`URVDPathUtilityLibrary`）**、**编辑器 StaticMesh 一键烘焙器（`URVDStaticMeshBaker`）**、**按当前图元类型自动显隐参数的 Details 面板**、**零入侵运行时鼠标绘制与独立编辑器调试台**，以及**零第三方依赖的 UE 原生 JSON + 可选反射桥接接口**。

> **完整接口与 JSON 协议示例文档**：请查阅 [Docs/API与JSON接口示例手册.md](Docs/API与JSON接口示例手册.md)（包含全部 5 类图元 JSON Schema、新增高级路径特性 JSON 示例、C++ 原生 `FJsonObject` 零拷贝重载、蓝图连线及第三方 JSON 插件 1 行桥接示范）。

### 全品类几何与 27 套内置材质全景总览

![RuntimeVectorDrawing 全品类几何与 27 套内置材质总览](Docs/Images/overview_all_materials_and_geometries.jpg)

> 上图在统一 UE 5.3 DX12 展厅场景中由 `URVDJsonBlueprintLibrary::SpawnFromJsonString` 同屏生成，完整展示 **5 大类几何图元** 与 **全部 27 套零贴图程序化材质**（15 套条带 + 2 套 3D 管道 + 2 套区域填充 + 7 套 3D 围墙 + 1 套 POI 锚点）。

### Simple Path Tracer & 概念图 15 套条带线全家族对比总览

![15 套条带线全家族对比总览](Docs/Images/overview_pathtracer_ribbon_styles.jpg)

> 3 排 × 5 列完整覆盖 **直尖角 / 45° 斜切角（`CornerArcSegments=1`）/ 圆角**、**起止端柔滑渐隐（`EndFadeRatio`）**、**`UV1.y` 纯材质拐点圆环信标**、**彗星脉冲巡航**、**战术点划线 `— · — ·`**、**空心符号阵列（`○ / ◇ / □ / ●`）**、**纤细箭头阵列（`→ / »`）**、**空心双边 + 燕尾箭头**、**单 Pass 深度遮挡自动变色虚线**、**横向刻度/×/+/铁道枕木 + 纯着色器起止端标**，以及 **1:1 概念图复刻：赛博绯红蜂窝裂变数据流 & 轨道全息立式数据流光幕**。

### 12 套 3D 围墙光幕全家族对比总览（含 5 套动图复刻熏黑半透围墙）

![12 套 3D 围墙光幕全家族对比总览](Docs/Images/overview_all_12_wall_styles.jpg)

> 2 排 × 6 列完整展示全部 **12 套零贴图 3D 围墙材质**：经典 7 套（全息扫描 / 蜂窝能量盾 / 斜向警示 / 双层网格 / 柔雾波点 / 垂直幕帘 / 智慧城市光针频谱边界）+ 新增 5 套动图复刻多色温熏黑半透围墙（**动态立方体电路矩阵 / 双色温蜂窝装甲电弧 / 多层磨砂黑玻数据总线 / 碎裂多边形裂隙脉冲 / 赛博 PCB 电路主板墙**）。所有围墙均支持千米级城市电子围栏 `UV1` FP16 安全拐角光柱与 `WallBackgroundFill` 一键切换半透 ↔ 实体装甲。

### 高级路径几何特性专场（多段异材质 · 5 停点彩虹 · 立式飘带 · 3D 爬墙贴合）

![高级路径几何特性专场实机演示](Docs/Images/feature_advanced_paths.jpg)

> 同屏实机展示：**① 单条带 3 分段独立配色/异材质（`SegmentOverrides`）**、**② 5 停点全彩渐变霓虹（`ColorGradientStops`）**、**③ 立式垂直悬浮丝带（`VerticalUpright`）**、**④ 3D 表面贴合爬墙丝带（`Surface3DFollow` 紧贴 90° 两级台阶零穿模攀升）**。

---

## 1. 核心特性

| 能力模块 | 核心算法与特性 | 典型场景 |
| :--- | :--- | :--- |
| **无折叠条带线（Ribbon）** | 基于 UE 5.3 内置 **Clipper2 扫描线偏移 + CDT 三角化** 与**极坐标扇区拐角 UV 展开**，零折叠无穿模；内置 **UV1 进度 + 拐点距离通道**，支持 **45° 斜切/圆角**、**燕尾凹口箭头（`bSwallowtailArrowBase`）**、**起止渐隐**、**多停点渐变（`ColorGradientStops`）**、**分段异色/异材质（`SegmentOverrides`）**、**立式垂直丝带（`VerticalUpright`）**、**3D 爬墙贴合（`Surface3DFollow`）**、**纯着色器起止端标（`TBar / OpenRing / CrossX / SolidDot`）**，以及 **15 套程序化条带材质**（含单 Pass 深度遮挡变色、赛博绯红蜂窝与全息数据幕） | 车辆 OD 轨迹线、智慧交通导航、战术折线、遮挡透视寻路、立式全息轨道幕、3D 爬墙指引 |
| **路径工具库 & StaticMesh 烘焙器** | `URVDPathUtilityLibrary` 提供纯函数 **路径百分比裁剪（`TrimPathByPercent`）、最大长度截断（`LimitPathByDistance`）、去首尾碎段（`RemoveSmallEndSegments`）、沿线按距离/占比查点与切向、3D 拱形路径生成**；`URVDStaticMeshBaker` 支持编辑器一键将任意矢量图形**完整保留 UV0/UV1/顶点色/多材质槽（自动剥离 Transient MID）**烘焙为标准 `.uasset` 静态网格 | Sequencer 动态生长动画、RTS 单位沿线巡航、离线静态合批优化 |
| **3D 管道线（Pipe）** | **拐角自适应 3D 圆弧倒角（Fillet）** + **Bishop 平行传输标架（Parallel Transport）** 消除垂直爬升与空间弯管的万向锁拧麻花；内置 Fresnel 脉冲管壁与双螺旋 DNA 流光管道材质 | 地下综合管廊、能源/电力管线、3D 空间导管、立体流光连线 |
| **多边形面 / 3D 围墙（Polygon）** | **Clipper2 `PolygonsUnion` 自交净化 + CDT 三角化**，凹多边形与自交“蝴蝶结”均可稳定成面；自动输出精确**净面积（m²）与周长（cm）**；支持**垂直拉伸 3D 围墙 / 7 套程序化光幕材质**（含 **UV1 真实拐角物理距离驱动的纯材质拐角垂直光柱** 与 **智慧城市光针边界 1:1 复刻材质 `SmartCityBoundary`**，不在线/点上实例化任何额外光柱几何体）、**顶部封闭盖板**与无折叠高光边框 | 区域框选、智慧城市光针边界、电子光幕围栏、3D 建筑体块、拥堵热区 |
| **圆形 / 椭圆 / 环形区域（CircleEllipse）** | 支持**正圆 / 任意偏航角椭圆 / 空心圆环（`InnerHoleRadiusRatio`）**，支持**极坐标旋转雷达扫描底面（`RadarSweep`）**或科技网格填充（`TechGrid`），完整复用 **7 套 3D 全息围墙光幕、顶部封盖与无折叠闭合边框**（平滑圆墙自动屏蔽多边形拐角光柱） | 雷达探测圈、禁飞/警戒区、电子围栏环、覆盖半径热区 |
| **POI 点位图标（POI）** | 地面 SDF 雷达脉冲波纹圆盘 + 竖向导引柱 + 屏幕/编辑器 3D 双态自适应图标标题标牌，零蓝图依赖开箱即显，支持点击回调 | 兴趣点标注、交通枢纽标牌、事件告警信标 |
| **27 套内置材质 + 关键字 DataTable** | 内置 **27 套** `MTP_AfterDOF` 抗闪烁程序化材质，并汇总至 **`/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets`**（**38 条**中英文关键字预设），支持按关键字（如 `空心`、`遮挡`、`枕木`、`赛博`、`全息数据`、`彩虹`、`霓虹`、`彗星`、`拐点`、`智慧城市`、`频谱`、`雷达`、`蜂窝`）模糊检索与一键换肤 | 快捷换肤、业务数据映射样式、策划无代码配置 |
| **标准 JSON + 可选结构体桥接** | 基于 UE 5.3 原生 `Json` / `JsonUtilities`（**零第三方依赖**），提供 `URVDJsonBlueprintLibrary`：支持标准 JSON 字符串单体/批量/热更新/导出、C++ 原生 `FJsonObject` 零拷贝重载，以及**零依赖反射可选桥接**（宿主装有 `JsonLibrary` 时蓝图可直接连入 `FJsonLibraryObject`/`List`，未装项目亦 100% 直接编过） | 后端/算法推送矢量数据、自动化剧本生成、跨系统联动渲染 |

---

## 2. 环境要求与跨项目接入

### 2.1 运行环境与依赖插件（100% 零第三方依赖）
- **引擎版本**：Unreal Engine 5.3
- **插件依赖（均为 UE 5.3 引擎内置插件）**：
  - `ProceduralMeshComponent`
  - `GeometryProcessing`（提供 `GeometryCore` 与 `GeometryAlgorithms`）
- **模块隔离**：
  - `RuntimeVectorDrawing`（`Runtime`）：全部几何、渲染、POI、运行时绘制、材质预设查表与原生 JSON 生成接口，打包零编辑器依赖、零第三方插件依赖。
  - `RuntimeVectorDrawingEditor`（`Editor`）：独立编辑器调试台（`SRVDPreviewStudioPanel`）、`ARVDVectorShapeActor` Details 面板动态显隐定制器（`FRVDVectorShapeActorDetails`）与材质/预设表烘焙 Commandlet，打包自动剔除。

### 2.2 移植到其他 UE 5.3 项目
1. 将整个 `Plugins/RuntimeVectorDrawing/` 目录拷贝到目标项目的 `Plugins/` 下（包含 `Content/Materials/` 中 27 套 `.uasset` 材质及 `Content/Data/DT_RVD_MaterialPresets.uasset`）。
2. 在目标项目的 `.uproject` 中启用依赖插件（无需任何外部商业/第三方插件）：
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

### 方式 A：PIE 运行时直接用鼠标动态绘制

进入任意关卡的 **PIE（Play In Editor）** 后，按 **`~`** 打开控制台：

```text
RVD.Toolbar           # 打开/关闭顶部悬浮绘制工具栏（也可指定 RVD.Toolbar 1 / 0）
RVD.Mode Circle       # 直接切换模式：None | POI | Ribbon | Pipe | Polygon | Circle
RVD.Clear             # 清空当前世界中所有运行时已绘制的图元
```

#### 运行时鼠标与快捷键操作表

| 操作 | 行为说明 |
| :--- | :--- |
| **鼠标移动** | 实时射线拾取场景表面（未命中碰撞体自动回退水平参考面 `Z = FallbackPlaneZCm`），同步刷新橡皮筋动态预览与长度/面积读数 |
| **左键单击** | **POI**：立即落地；**条带/管道/多边形**：追加控制点；**圆形**：第 1 点定圆心、第 2 点定半径自动完成；**椭圆**：第 1 点定中心、第 2 点定长轴与旋转角、第 3 点定短轴自动完成 |
| **右键短按（位移 < 6px） / 左键双击 / `Enter`** | 完成并固化当前绘制为正式场景图元 |
| **按住右键拖拽** | 正常透传给摄像机控制器旋转视角，不会误结束当前绘制 |
| **`Backspace` / `Ctrl + Z`** | 撤销上一个已落下的控制点 |
| **`Esc`** | 取消当前未完成的草稿并退出回指针模式 |

---

### 方式 B：编辑器态实时预览调试台 & Details 动态显隐面板

1. **独立调试台**：主菜单 **`Tools -> RVD 矢量预览调试台`**：
   - 一键在当前视口前方生成 **条带 / 3D 管道 / 围栏多边形 / 圆形雷达区 / POI** 预览 Actor；
   - 一键开启全部编辑器视口 `Realtime` 实时动效（非 PIE 下直接看流光、旋转雷达与竖向光束）；
   - 8 套几何预设快切（90° 直角 / 30° 发卡弯 / S 曲线 / 闭合环 / 自交 8 字面 / 3D 围栏+顶盖 / **圆形雷达区 / 椭圆能量围栏**）、4 种条带线型、**11 组条带风格快切（含空心双边/遮挡变色/横向刻度/赛博蜂窝/全息数据幕）**、**一键切换立式/3D 爬墙朝向**、**一键烘焙为 StaticMesh 资产**、**7 套围墙光幕（含 `墙体:城市光针(复刻)`）**、一键开关多边形墙角光柱、一键复制当前图元标准 JSON 示例；
   - **材质预设关键字检索栏**：直接输入 `智慧城市`、`光针`、`雷达`、`蜂窝`、`激光`、`警示`、`螺旋`、`幕帘` 等关键字实时过滤并一键换肤。
2. **Actor Details 面板按类型智能显隐**：
   - 选中 `ARVDVectorShapeActor` 后，切换 `ShapeType`（`Ribbon / Pipe / Polygon / CircleEllipse`）会即时隐藏所有无关样式分组、`CenterSpline`（圆形/椭圆态）与子模式关闭项（如围墙高度为 0 时的围墙与墙角光柱参数、正圆态下的短轴与旋转角、非虚线模式的 `DashRatio` 等），保持面板干净无干扰。

---

### 方式 C：原生 JSON 快速生成接口（零第三方依赖）

插件通过 **`URVDJsonBlueprintLibrary`** 基于 UE 5.3 原生 `Json` 模块提供单体生成、批量生成、合法性预校验、按 `FGuid` 原地热更新及全量导出接口，详见完整参考手册 [Docs/API与JSON接口示例手册.md](Docs/API与JSON接口示例手册.md)。

#### 核心蓝图 / C++ API 一览

| 函数名 | 输入 / 输出 | 用途 |
| :--- | :--- | :--- |
| `SpawnFromJsonString` | `(WorldContext, FString JsonString, OutItemId, OutError) -> bool` | 用标准 JSON 对象字符串生成单个图元 |
| `SpawnBatchFromJsonString` | `(WorldContext, FString JsonString, OutItemIds, OutError) -> int32` | 用 `[...]` 或 `{"items":[...]}` 批量生成多个图元 |
| `UpdateItemFromJsonString` | `(WorldContext, FGuid ItemId, FString JsonString, OutError) -> bool` | 按 `FGuid` 原地热更新已有图元的点位、样式或材质预设 |
| `ExportDrawnItemsToJsonString` | `(WorldContext, bool bPrettyPrint) -> FString` | 将当前世界全部已绘制图元导出为标准 JSON 数组字符串 |
| `ValidateJsonString` | `(FString JsonString, OutError) -> bool` | 预校验 JSON 语法与必填坐标字段，不生成场景对象 |
| `GetExampleJsonString` / `GetBatchExampleJsonString` | `(ERVDPrimitiveType)` | 获取单图元或全 5 类批量标准示例 JSON |
| `SpawnFromJsonStruct` / `SpawnBatchFromJsonStruct` / `UpdateItemFromJsonStruct` | *(零依赖 `CustomThunk` 可选桥接)* | 蓝图直接连入 `FJsonLibraryObject`/`List`、`FJsonObjectWrapper` 或任意 `USTRUCT`，免手动 `Stringify` |
| `SpawnFromJsonObject` / `SpawnFromStruct<T>` | *(纯 C++ 重载与模板)* | 原生 `TSharedPtr<FJsonObject>` 零拷贝重载与泛用结构体 1 行直调 |

> **通用格式兼容规则**：
> - **字段布局**：支持**扁平写法**或**嵌套 `"style": { ... }`** 两种结构，键名大小写不敏感；
> - **坐标格式**：支持 `[x, y, z]` 数组（省略 `z` 默认 `0`）或 `{"x": 0, "y": 0, "z": 0}` 对象；
> - **颜色格式**：支持 Hex 字符串 `"#38BDF8FF"` / `"#38BDF8"`、浮点数组 `[0.2, 0.8, 1.0, 0.9]`、整数数组 `[56, 189, 248, 255]` 或 `{"r":..., "g":..., "b":..., "a":...}`；
> - **一键关键字换肤**：任意矢量对象传入 `"materialPreset": "Ribbon_LaserPulse"` 或中文关键字 `"materialKeyword": "蜂窝"`，自动查询 `DT_RVD_MaterialPresets` 并套用对应材质（同时保留 JSON 中显式覆盖的颜色和尺寸）；
> - **多边形墙角垂直光柱**：仅在多边形围墙材质上基于 `UV1` 真实拐角物理距离表现（不在线/点/圆上生成实体圆柱），支持街道尺度至千米级城市电子围栏（`"cornerBeamWidthCm"` 支持 `4 ~ 5000 cm`，长边自动拆分拐角保真带并钳位 `UV1 <= 25000 cm` 规避 UE FP16 溢出泛白），在 `polygon` 的 `style` 中通过 `"cornerBeams": true`、`"cornerBeamStrength": 1.85`、`"cornerBeamWidthCm": 42` 调节。

#### 示例 1：激光流光宽条带（Ribbon）
```json
{
  "type": "ribbon",
  "points": [[0, 0, 50], [750, 0, 50], [750, 750, 50]],
  "materialPreset": "Ribbon_LaserPulse",
  "style": {
    "widthCm": 240,
    "joinType": "Round",
    "patternMode": "FlowChevron",
    "cornerFilletRadiusCm": 150,
    "endArrow": true,
    "color": "#38BDF8FF",
    "animSpeed": 0.75
  }
}
```

#### 示例 2：椭圆形雷达扫描 + 光柱幕帘围墙（Ellipse / Circle）
```json
{
  "type": "ellipse",
  "center": [400, 400, 50],
  "style": {
    "radiusXCm": 520,
    "radiusYCm": 320,
    "yawDeg": 25,
    "segments": 56,
    "innerHoleRatio": 0.0,
    "groundFill": true,
    "fillStyle": "RadarSweep",
    "fillColor": "#14B8A699",
    "wallHeightCm": 240,
    "topCap": false,
    "wallStyle": "EnergyCurtain",
    "wallColor": "#2DD4BFD8"
  }
}
```
> 若绘制正圆，只需将 `"type"` 设为 `"circle"` 并填 `"radiusCm": 450`；若绘制空心环带区域，设置 `"innerHoleRatio": 0.45`（范围 `0 ~ 0.92`）即可。

#### 示例 3：智慧城市光针频谱边界多边形围墙（Polygon，纯材质拐角光针 + 动态音乐频谱像素块）
```json
{
  "type": "polygon",
  "points": [[0, 0, 50], [900, 0, 50], [900, 620, 50], [460, 620, 50], [460, 980, 50], [0, 980, 50]],
  "style": {
    "groundFill": false,
    "wallHeightCm": 380,
    "topCap": false,
    "wallStyle": "SmartCityBoundary",
    "wallColor": "#1AC7FFEB",
    "wallScanSpeed": 1.15,
    "cornerBeams": true,
    "cornerBeamStrength": 1.85,
    "cornerBeamWidthCm": 42,
    "drawOutline": false
  }
}
```

#### 示例 4：双螺旋 3D 管道（Pipe）与 POI 标点
```json
[
  {
    "type": "pipe",
    "smoothSpline": true,
    "points": [[0, 0, 60], [600, 0, 120], [1100, 550, 260], [1600, 550, 60]],
    "materialPreset": "Pipe_DoubleHelix",
    "style": { "radiusCm": 36, "color": "#22D3EEFF", "animSpeed": 0.85 }
  },
  {
    "type": "poi",
    "location": [1600, 550, 60],
    "title": "能源汇流站",
    "subtitle": "正常运行",
    "color": "#F59E0BFF",
    "pinHeightCm": 200
  }
]
```

#### C++ / 蓝图调用代码示范
```cpp
#include "RVDJsonBlueprintLibrary.h"

void SpawnViaNativeJson(const UObject* WorldContext)
{
    // 1) 从标准 JSON 字符串生成单个圆形雷达围栏
    const FString CircleJson = URVDJsonBlueprintLibrary::GetExampleJsonString(ERVDPrimitiveType::CircleEllipse);
    FGuid CircleId;
    FString Err;
    URVDJsonBlueprintLibrary::SpawnFromJsonString(WorldContext, CircleJson, CircleId, Err);

    // 2) 原地热更新该圆形的半径与颜色
    URVDJsonBlueprintLibrary::UpdateItemFromJsonString(
        WorldContext,
        CircleId,
        TEXT("{\"style\":{\"radiusXCm\":680,\"wallColor\":\"#F97316DD\"}}"),
        Err);

    // 3) 一次批量生成多个图形（支持 [...] 或 {"items":[...]}）
    TArray<FGuid> Ids;
    URVDJsonBlueprintLibrary::SpawnBatchFromJsonString(
        WorldContext,
        TEXT("[{\"type\":\"poi\",\"location\":[0,0,0],\"title\":\"A点\"},{\"type\":\"circle\",\"center\":[500,0,0],\"radiusCm\":300}]"),
        Ids,
        Err);
}
```
- **蓝图用法**：直接搜索节点 **`从JSON字符串生成矢量几何`** / **`从JSON结构体生成矢量几何(可选桥接)`** / **`从JSON数组结构体批量生成矢量几何(可选桥接)`** / **`用JSON结构体热更新已有图元(可选桥接)`**；若宿主项目已安装 `JsonLibrary`，蓝图可直接将 `FJsonLibraryObject` / `FJsonLibraryList` 拖入桥接引脚（无需额外连 `Stringify`），未安装 `JsonLibrary` 的项目依然 100% 零报错编译（更多示例见 [Docs/API与JSON接口示例手册.md](Docs/API与JSON接口示例手册.md)）。

---

## 4. 32 套内置程序化材质图鉴与关键字预设表（DataTable）

插件在 `/RuntimeVectorDrawing/Materials/` 下内置 **32 套零外部贴图依赖的程序化发光材质**（全系采用 `BLEND_Translucent + MSM_Unlit + MTP_AfterDOF` 隔离 Lumen 间接光反馈闪烁，并完整进入 TAA 抗锯齿管线 + `fwidth` 远景低通防频闪），并在 **`/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets`** 中提供 **43 行中英文关键字索引预设**：

| 分类 | 实机效果预览 | 内置材质资产 | 代表 `PresetKey` | 典型检索关键词 |
| :--- | :---: | :--- | :--- | :--- |
| **条带线** | <img src="Docs/Images/mat_01_ribbon_flow.jpg" width="240" alt="M_RVD_RibbonFlow" /> | `M_RVD_RibbonFlow` | `Ribbon_FlowChevron` / `Ribbon_DashedGuide` / `Ribbon_DottedPath` / `Ribbon_StartEndFade` | 条带、流光、箭头、虚线、圆点、渐隐、OD |
| **条带线** | <img src="Docs/Images/mat_02_ribbon_throughwall.jpg" width="240" alt="M_RVD_RibbonFlow_ThroughWall" /> | `M_RVD_RibbonFlow_ThroughWall` | `Ribbon_ThroughWallXRay` | 透视、穿墙、高亮、throughwall、xray |
| **条带线** | <img src="Docs/Images/mat_03_ribbon_laser_pulse.jpg" width="240" alt="M_RVD_RibbonFlow_LaserPulse" /> | `M_RVD_RibbonFlow_LaserPulse` | `Ribbon_LaserPulse` | 激光、双轨、脉冲、科幻、laser |
| **条带线** | <img src="Docs/Images/mat_04_ribbon_warning_chevron.jpg" width="240" alt="M_RVD_RibbonFlow_WarningChevron" /> | `M_RVD_RibbonFlow_WarningChevron` | `Ribbon_WarningChevron` | 警示、警告、危险、管制、warning、hazard |
| **条带线** | <img src="Docs/Images/mat_17_ribbon_neon_glow.jpg" width="240" alt="M_RVD_Ribbon_NeonGlow" /> | `M_RVD_Ribbon_NeonGlow` | `Ribbon_NeonAmber` / `Ribbon_NeonElectricBlue` / `Ribbon_NeonMagenta` | 霓虹、电弧、折线、斜切角、neon、glow |
| **条带线** | <img src="Docs/Images/mat_18_ribbon_comet_pulse.jpg" width="240" alt="M_RVD_Ribbon_CometPulse" /> | `M_RVD_Ribbon_CometPulse` | `Ribbon_CometPulse` | 彗星、脉冲、光团、巡航、拖尾、comet、tracer |
| **条带线** | <img src="Docs/Images/mat_19_ribbon_corner_nodes.jpg" width="240" alt="M_RVD_Ribbon_CornerNodes" /> | `M_RVD_Ribbon_CornerNodes` | `Ribbon_CornerNodes` | 拐点、节点、信标、折线、连线、corner、node |
| **条带线** | <img src="Docs/Images/mat_20_ribbon_dash_dot.jpg" width="240" alt="M_RVD_Ribbon_DashDot" /> | `M_RVD_Ribbon_DashDot` | `Ribbon_DashDotTactical` | 点划线、战术、长短线、工程、dashdot、morse |
| **条带线** | <img src="Docs/Images/mat_21_ribbon_symbol_array.jpg" width="240" alt="M_RVD_Ribbon_SymbolArray" /> | `M_RVD_Ribbon_SymbolArray` | `Ribbon_HollowRings` / `Ribbon_HollowDiamonds` | 圆环、菱形、方块、符号、阵列、ring、diamond |
| **条带线** | <img src="Docs/Images/mat_22_ribbon_slim_arrow.jpg" width="240" alt="M_RVD_Ribbon_SlimArrow" /> | `M_RVD_Ribbon_SlimArrow` | `Ribbon_SlimArrows` | 小箭头、纤细、箭头、方向、战术、slim、arrow |
| **条带线** | <img src="Docs/Images/mat_23_ribbon_hollow_outline.jpg" width="240" alt="M_RVD_Ribbon_HollowOutline" /> | `M_RVD_Ribbon_HollowOutline` | `Ribbon_HollowOutline` | 空心、双边、轮廓、描边、燕尾、hollow、outline、swallowtail |
| **条带线** | <img src="Docs/Images/mat_24_ribbon_occluded_xray.jpg" width="240" alt="M_RVD_Ribbon_OccludedXRay" /> | `M_RVD_Ribbon_OccludedXRay` | `Ribbon_OccludedXRay` | 遮挡、穿墙、透视、变色、虚线、深度、occluded、xray、shaded |
| **条带线** | <img src="Docs/Images/mat_25_ribbon_transverse_ticks.jpg" width="240" alt="M_RVD_Ribbon_TransverseTicks" /> | `M_RVD_Ribbon_TransverseTicks` | `Ribbon_TransverseTicks` / `Ribbon_CrossXTrail` / `Ribbon_RailroadLadder` | 刻度、短杠、叉号、十字、铁道、枕木、端标、ticks、cross、ladder |
| **条带线** | <img src="Docs/Images/mat_26_ribbon_cyber_hex_stream.jpg" width="240" alt="M_RVD_Ribbon_CyberHexStream" /> | `M_RVD_Ribbon_CyberHexStream` | `Ribbon_CyberHexStream` | 赛博、蜂窝、六边形、红光、碎裂、激光、彗星、cyber、hex、stream |
| **条带线** | <img src="Docs/Images/mat_27_ribbon_holo_data_stream.jpg" width="240" alt="M_RVD_Ribbon_HoloDataStream" /> | `M_RVD_Ribbon_HoloDataStream` | `Ribbon_HoloDataStream` | 全息、数据流、轨道、光幕、卡片、流金、立式、holo、data、orbital |
| **3D管道** | <img src="Docs/Images/mat_05_pipe_energy.jpg" width="240" alt="M_RVD_PipeEnergy" /> | `M_RVD_PipeEnergy` | `Pipe_EnergyPulse` | 管道、3D、能量、脉冲、pipe、tube |
| **3D管道** | <img src="Docs/Images/mat_06_pipe_helix.jpg" width="240" alt="M_RVD_PipeEnergy_Helix" /> | `M_RVD_PipeEnergy_Helix` | `Pipe_DoubleHelix` | 螺旋、DNA、双螺旋、能量管、helix |
| **区域填充** | <img src="Docs/Images/mat_07_zone_tech_grid.jpg" width="240" alt="M_RVD_PolygonZone" /> | `M_RVD_PolygonZone` | `Zone_TechGrid` | 区域、多边形、网格、底面、zone、grid |
| **区域填充** | <img src="Docs/Images/mat_08_zone_radar_sweep.jpg" width="240" alt="M_RVD_PolygonZone_RadarSweep" /> | `M_RVD_PolygonZone_RadarSweep` | `Zone_RadarSweep` / `Zone_AlertRadar` | 圆形、椭圆、雷达、扫描、警戒、红圈、radar |
| **3D围墙** | <img src="Docs/Images/mat_09_wall_hologram_scan.jpg" width="240" alt="M_RVD_PolygonWall" /> | `M_RVD_PolygonWall` | `Wall_HologramScan` | 围墙、光幕、全息、扫描、渐变、hologram |
| **3D围墙** | <img src="Docs/Images/mat_10_wall_hex_shield.jpg" width="240" alt="M_RVD_PolygonWall_HexShield" /> | `M_RVD_PolygonWall_HexShield` | `Wall_HexShield` | 蜂窝、六边形、护盾、电子围栏、hex、shield |
| **3D围墙** | <img src="Docs/Images/mat_11_wall_hazard_stripe.jpg" width="240" alt="M_RVD_PolygonWall_HazardStripe" /> | `M_RVD_PolygonWall_HazardStripe` | `Wall_HazardStripe` / `Wall_RedAlertHazard` | 斜纹、警示、施工、禁入、红线、hazard、stripe |
| **3D围墙** | <img src="Docs/Images/mat_12_wall_cross_grid.jpg" width="240" alt="M_RVD_PolygonWall_CrossGrid" /> | `M_RVD_PolygonWall_CrossGrid` | `Wall_CrossGrid` | 网格、双层、视差、十字、科技、cross、grid |
| **3D围墙** | <img src="Docs/Images/mat_13_wall_fog_dot_matrix.jpg" width="240" alt="M_RVD_PolygonWall_FogDotMatrix" /> | `M_RVD_PolygonWall_FogDotMatrix` | `Wall_FogDotMatrix` | 柔雾、波点、点阵、洁净、都市、fog、dots |
| **3D围墙** | <img src="Docs/Images/mat_14_wall_energy_curtain.jpg" width="240" alt="M_RVD_PolygonWall_EnergyCurtain" /> | `M_RVD_PolygonWall_EnergyCurtain` | `Wall_EnergyCurtain` | 光柱、幕帘、光雨、垂直、curtain、beam |
| **3D围墙** | <img src="Docs/Images/mat_15_wall_city_boundary.jpg" width="240" alt="M_RVD_PolygonWall_CityBoundary" /> | `M_RVD_PolygonWall_CityBoundary` | `Wall_SmartCityBoundary` | 智慧城市、边界、光针、光柱、频谱、像素、方块、跳动、city、spire、spectrum、eq |
| **3D围墙** | <img src="Docs/Images/mat_28_wall_cube_matrix.jpg" width="240" alt="M_RVD_PolygonWall_CubeMatrix" /> | `M_RVD_PolygonWall_CubeMatrix` | `Wall_KineticCubeMatrix` | 立方体、方砖、矩阵、绯红、电路缝、折角、cube、matrix、kinetic |
| **3D围墙** | <img src="Docs/Images/mat_29_wall_dual_hex_armor.jpg" width="240" alt="M_RVD_PolygonWall_DualHexArmor" /> | `M_RVD_PolygonWall_DualHexArmor` | `Wall_DualToneHexArmor` | 双色温、蜂窝装甲、电弧、暖金、冷青、dualhex、armor、arc |
| **3D围墙** | <img src="Docs/Images/mat_30_wall_frosted_data_bus.jpg" width="240" alt="M_RVD_PolygonWall_FrostedDataBus" /> | `M_RVD_PolygonWall_FrostedDataBus` | `Wall_FrostedDataBus` | 磨砂、黑玻、玻璃、数据总线、景深、彗星、frosted、databus |
| **3D围墙** | <img src="Docs/Images/mat_31_wall_voronoi_fracture.jpg" width="240" alt="M_RVD_PolygonWall_VoronoiFracture" /> | `M_RVD_PolygonWall_VoronoiFracture` | `Wall_VoronoiFracture` | 碎裂、裂隙、熔岩、冲击波、多边形碎块、voronoi、fracture |
| **3D围墙** | <img src="Docs/Images/mat_32_wall_cyber_pcb.jpg" width="240" alt="M_RVD_PolygonWall_CyberPCB" /> | `M_RVD_PolygonWall_CyberPCB` | `Wall_CyberPCBTrace` | PCB、主板、电路板、集成电路、走线、过孔、无缝、pcb、circuit |
| **POI** | <img src="Docs/Images/mat_16_poi_pulse_ring.jpg" width="240" alt="M_RVD_POIPulseRing" /> | `M_RVD_POIPulseRing` | `POI_RadarPulse` | POI、点位、锚点、脉冲、波纹、雷达 |

### 一键重新烘焙全部 32 套材质与 43 行预设 DataTable
在编辑器调试台点击 **“重烘焙27材质+预设表”**，或执行命令行：
```powershell
& "<UE_5.3_DIR>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<ProjectPath>.uproject" -run=RVDMaterialAssetsBuilder -unattended -nop4 -nosplash -NullRHI
```

---

## 5. 性能设计、可观测埋点与自动化测试

- **空闲零 Tick**：`URVDDrawingSubsystem::IsTickable()` 仅在激活鼠标绘制时返回 `true`；`ARVDVectorShapeActor`、`ARVDPOIActor` 与 `URVDVectorMeshComponent` 默认 `bCanEverTick = false`，全部动效纯 GPU 执行。
- **零实体光柱开销 + 单 Pass 遮挡变色 + MID 缓存复用**：多边形拐角垂直光柱通过墙面 `UV1` 纯材质完成，`M_RVD_Ribbon_OccludedXRay` 在单次 DrawCall 内通过 `SceneDepth - PixelDepth` 切换前景实线/遮挡虚线，所有 Section 按槽位复用 `UMaterialInstanceDynamic` 且始终以 `bCreateCollision = false` 提交避免 Chaos 重建卡顿。
- **Unreal Insights 埋点**：`RVD_BuildRibbonMesh`、`RVD_BuildPipeMesh`、`RVD_BuildPolygonMesh`、`RVD_BuildCircleEllipseMesh`、`RVD_VectorMeshCommitSection`、`RVD_DrawingSubsystemPreviewTick`。
- **自动化测试回归（13 项全链路用例，含 5 项 `TrafficSim.ODRibbon` 联动共 18 项）**：
  ```powershell
  & "<UE_5.3_DIR>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<ProjectPath>.uproject" -ExecCmds="Automation RunTests RuntimeVectorDrawing; Quit" -unattended -nop4 -nosplash -NullRHI
  ```
  覆盖：发卡弯无折叠、90°/锐角拐角极坐标连续 UV、圆角与虚线、3D 管道外法线、凹/自交多边形、3D 围墙与顶盖、**圆形/旋转空心椭圆/极坐标雷达 UV/多边形墙体 UV1 真实拐角距离与共线点防误出光柱**、**路径裁剪/限长/去碎段/沿线采样/3D 拱高、燕尾箭头、多停点彩虹渐变、3 分段异材质条带、立式丝带与 3D 爬墙贴合**、**StaticMesh 烘焙 UV0+UV1 完整性与零 Transient MID 残留**、运行时绘制生命周期、**27 套材质 + `DT_RVD_MaterialPresets`（38 行）关键字检索**、**8 套编辑器预设 + 15 套条带风格 + 7 套围墙风格**，以及 **原生 JSON 预校验/单体生成/批量生成/原地热更新/C++ 零拷贝/零依赖反射可选桥接/全量导出**。
