# RuntimeVectorDrawing — API 与 JSON 接口示例手册

> **零第三方插件依赖 + 内建可选结构体桥接**：本插件仅依赖 **Unreal Engine 5.3 原生模块**（`Json`、`JsonUtilities`、`ProceduralMeshComponent`、`GeometryProcessing`），无需安装任何第三方插件即可跨项目直接编译。
>
> 同时，插件内置基于 UE 反射与 `CustomThunk` 的**零依赖可选桥接节点**：若宿主项目已安装 `JsonLibrary`（`FJsonLibraryObject` / `FJsonLibraryList` / `FJsonLibraryValue`），或使用 UE 5.3 原生 `FJsonObjectWrapper`，抑或自定义 `USTRUCT`，均可**直接把结构体拖进蓝图引脚（或调用 C++ `SpawnFromStruct<T>`），连 `Stringify` 都不用手动连**（见 [§4.3 零依赖可选结构体自动桥接](#43-零依赖可选结构体自动桥接jsonlibrary--jsonobjectwrapper--自定义-ustruct)）。

![全品类几何与 27 套内置材质全景总览](Images/overview_all_materials_and_geometries.jpg)

---

## 目录

1. [快速接口总览](#1-快速接口总览)
2. [标准 JSON 协议与通用格式约定](#2-标准-json-协议与通用格式约定)
3. [五类图元完整 JSON 协议与字段参考](#3-五类图元完整-json-协议与字段参考)
   - [3.1 条带线（`ribbon`）](#31-条带线ribbon)
   - [3.2 3D 管道线（`pipe`）](#32-3d-管道线pipe)
   - [3.3 多边形面 / 3D 围墙带盖（`polygon`）](#33-多边形面--3d-围墙带盖polygon)
   - [3.4 圆形 / 椭圆形 / 空心环雷达围栏（`circle` / `ellipse`）](#34-圆形--椭圆形--空心环雷达围栏circle--ellipse)
   - [3.5 POI 点位图标（`poi`）](#35-poi-点位图标poi)
   - [3.6 通用附加字段：关键字查表换肤（`materialPreset`）与墙角光柱作用域说明](#36-通用附加字段关键字查表换肤materialpreset与墙角光柱作用域说明)
   - [3.7 批量生成与原地热更新示例](#37-批量生成与原地热更新示例)
4. [蓝图与 C++ 调用示例](#4-蓝图与-c-调用示例)
   - [4.1 蓝图调用（标准 JSON 字符串）](#41-蓝图调用标准-json-字符串)
   - [4.2 C++ 调用（JSON 字符串 & 原生 `FJsonObject` 零拷贝重载）](#42-c-调用json-字符串--原生-fjsonobject-零拷贝重载)
   - [4.3 零依赖可选结构体自动桥接（`JsonLibrary` / `JsonObjectWrapper` / 自定义 `USTRUCT`）](#43-零依赖可选结构体自动桥接jsonlibrary--jsonobjectwrapper--自定义-ustruct)
5. [强类型 C++ / 蓝图 API 速查（非 JSON 直接调用）](#5-强类型-c--蓝图-api-速查非-json-直接调用)
   - [5.1 `URVDDrawingSubsystem`（运行时绘制与图元管理）](#51-urvddrawingsubsystem运行时绘制与图元管理)
   - [5.2 `URVDMaterialPresetLibrary`（DataTable 关键字查表换肤）](#52-urvdmaterialpresetlibrarydatatable-关键字查表换肤)
   - [5.3 `URVDVectorMeshComponent`（零额外 Actor 单组件多段渲染）](#53-urvdvectormeshcomponent零额外-actor-单组件多段渲染)
   - [5.4 `FRVDGeometryBuilder`（纯数学离屏/多线程几何构建）](#54-frvdgeometrybuilder纯数学离屏多线程几何构建)
   - [5.5 `URVDPathUtilityLibrary`（路径裁剪/限长/采样工具库）与 `URVDStaticMeshBaker`（静态网格烘焙器）](#55-urvdpathutilitylibrary路径裁剪限长采样工具库与-urvdstaticmeshbaker静态网格烘焙器)
6. [内置 38 条材质预设 `PresetKey`、实机图鉴与关键字速查表](#6-内置-38-条材质预设-presetkey实机图鉴与关键字速查表)

---

## 1. 快速接口总览

### JSON 接口库：`URVDJsonBlueprintLibrary`（`RVDJsonBlueprintLibrary.h`）

| 函数名 | 蓝图中文显示名 | 适用端 | 说明 |
| :--- | :--- | :--- | :--- |
| `SpawnFromJsonString` | `从JSON字符串生成矢量几何` | 蓝图 & C++ | 解析单个 JSON Object 字符串并生成图元，返回 `FGuid` |
| `SpawnBatchFromJsonString` | `从JSON字符串批量生成矢量几何` | 蓝图 & C++ | 一次解析 `[...]` 数组或 `{"items":[...]}` 对象批量生成多个图元 |
| `UpdateItemFromJsonString` | `用JSON字符串热更新已有图元` | 蓝图 & C++ | 按 `FGuid` 原地局部覆盖已有图元的点位、样式或材质预设 |
| `ExportDrawnItemsToJsonString` | `导出全部已绘制图元为JSON字符串` | 蓝图 & C++ | 将当前世界全部已绘制图元导出为标准 JSON 数组（支持 `bPrettyPrint`） |
| `ValidateJsonString` | `校验矢量几何JSON合法性` | 蓝图 & C++ | 仅校验语法、`type` 与必填坐标字段，不生成场景对象 |
| `GetExampleJsonString` | `获取单图元标准JSON示例` | 蓝图 & C++ | 返回指定图元类型的完整可运行示例 JSON |
| `GetBatchExampleJsonString` | `获取批量标准JSON示例` | 蓝图 & C++ | 返回覆盖全部 5 类图元的整包批量数组 JSON |
| `SpawnFromJsonStruct` | `从JSON结构体生成矢量几何(可选桥接)` | 蓝图 (`CustomThunk`) | 直连 `FJsonLibraryObject` / `FJsonObjectWrapper` / 任意 `USTRUCT` |
| `SpawnBatchFromJsonStruct` | `从JSON数组结构体批量生成矢量几何(可选桥接)` | 蓝图 (`CustomThunk`) | 直连 `FJsonLibraryList` / 含 `"items"` 的结构体批量生成 |
| `UpdateItemFromJsonStruct` | `用JSON结构体热更新已有图元(可选桥接)` | 蓝图 (`CustomThunk`) | 直连 `FJsonLibraryObject` / `FJsonObjectWrapper` 原地热更新 |
| `ExtractJsonStringFromStruct` | `从JSON结构体提取标准JSON字符串(可选桥接)` | 蓝图 (`CustomThunk`) | 通用结构体自动转标准 JSON 文本 |
| `SpawnFromJsonObject` / `UpdateItemFromJsonObject` | *(纯 C++ 重载)* | C++ 零拷贝 | 直接传引擎原生 `TSharedPtr<FJsonObject>`，省去字符串往返 |
| `SpawnFromStruct<T>` / `SpawnBatchFromStruct<T>` / `UpdateItemFromStruct<T>` | *(纯 C++ 模板)* | C++ 可选桥接 | 直接传入 `FJsonLibraryObject` / `FJsonLibraryList` / `FJsonObjectWrapper` / 自定义 `USTRUCT` |

---

## 2. 标准 JSON 协议与通用格式约定

所有 JSON 字段解析遵循以下**宽容兼容规范**，极大降低前端、后端脚本与业务对接成本：

1. **字段大小写不敏感**：`"widthCm"` / `"WidthCm"` / `"WIDTHCM"` 均可识别。
2. **扁平与嵌套 `"style"` 双兼容**：
   - 样式字段可直接平铺在顶层（`{"type":"circle","center":[0,0,0],"radiusCm":400}`），也可收拢在 `"style": { ... }` 对象内；若同时出现，`"style"` 内字段优先级更高。
3. **三维坐标多格式兼容**（单位：厘米 `cm`，UE 世界坐标）：
   - 数组：`[1200, 600, 50]` 或 `[1200, 600]`（省略 `z` 默认 `0`）；
   - 对象：`{"x": 1200, "y": 600, "z": 50}`。
4. **颜色多格式兼容**：
   - Hex 字符串：`"#38BDF8"`（RGB）或 `"#38BDF8CC"`（RGBA，自动 sRGB → Linear）；
   - 浮点数组：`[0.14, 0.78, 1.0, 0.85]`（`0..1` 线性）；
   - 字节数组：`[36, 199, 255, 217]`（任一分量 `> 1.01` 自动按 `0..255` 归一化）；
   - 对象：`{"r": 0.2, "g": 0.8, "b": 1.0, "a": 0.9}`。
5. **批量格式双兼容**：`SpawnBatchFromJsonString` 同时接受顶层数组 `[ {...}, {...} ]` 与包装对象 `{ "items": [ {...}, {...} ] }`。
6. **错误容错**：单条失败时不会中断整个批次，`OutError` 会按 `[下标] 原因` 汇总报错，已成功的图元正常返回 `FGuid`。

---

## 3. 五类图元完整 JSON 协议与字段参考

### 3.1 条带线（`ribbon`）

- **必填字段**：`"type": "ribbon"`、`"points"`（至少 2 个点）
- **常用样式字段**：

| 字段名（支持别名） | 类型 | 默认值 / 可选值 | 说明 |
| :--- | :--- | :--- | :--- |
| `orientationMode` / `orientation` | string | `"FlatGround"` / `"VerticalUpright"` / `"Surface3DFollow"` | 空间展开朝向：**贴地水平** / **立式垂直悬浮丝带（`widthCm` 作为带高）** / **3D 表面爬墙贴合（支持水平地面 + 90° 竖墙连续攀升）** |
| `widthCm` / `width` | number | `140` | 条带总宽（cm，立式模式下为丝带高度），支持超宽急弯零折叠重构 |
| `joinType` | string | `"Round"` / `"Square"` / `"Miter"` | 拐角衔接样式（极坐标扇区连续 UV 展开） |
| `endType` | string | `"Butt"` / `"Round"` / `"Square"` / `"ClosedLoop"` | 起止端帽形态（`ClosedLoop` 首尾闭合） |
| `cornerFilletRadiusCm` / `filletRadiusCm` | number | `0` | 中心折线拐角倒角半径（`>0` 生效） |
| `cornerArcSegments` | int | `6` | 拐角倒角分段数：**`1` = 45° 斜切角（`ChamferedCorner`）**，`2~16` = 平滑圆角（`RoundCorner`） |
| `ribbonStyle` / `materialStyle` | string | `"FlowStandard"` | **15 套内置条带风格**：`"FlowStandard"` / `"ThroughWall"` / `"Laser"` / `"Warning"` / `"NeonGlow"` / `"Comet"` / `"CornerNodes"` / `"DashDot"` / `"HollowRing"` / `"SlimArrow"` / **`"HollowOutline"`** / **`"Occluded"`** / **`"Ticks"`** / **`"CyberHex"`** / **`"HoloData"`**（支持中文关键字如 `"空心双边"`、`"遮挡"`、`"枕木"`、`"赛博蜂窝"`、`"全息数据"`） |
| `patternMode` / `pattern` | string | `"FlowChevron"` / `"Dashed"` / `"Dotted"` / `"Solid"` | 线型/符号变体：`FlowStandard` 为流光/虚线/圆点/实线；`SymbolArray` 为 `○/◇/□/●`；`SlimArrow` 为 `→/»`；**`Ticks` 为 `0=横向刻度|||| / 1=×叉号阵 / 2=+十字阵 / 3=双轨铁道枕木|=|=|=`** |
| `dashRatio` | number | `0.55` | 虚线/圆点/符号占空比（`0.15 ~ 0.88`） |
| `endFadeRatio` / `endFade` | number | `0.0` | 起止端柔滑渐隐占比（`0` 关闭，`0.15 ~ 0.30` 柔和首尾淡入淡出） |
| `nodeRadiusRatio` | number | `0.42` | 拐点信标圆环尺寸比例（仅 `CornerNodes` 风格生效，`0.15 ~ 0.95`） |
| `endArrow` / `enableEndArrowHead` | bool | `true` | 末端是否布尔并集一体化方向箭头 |
| `swallowtail` / `swallowtailArrowBase` | bool | `false` | 末端箭头底边是否内凹形成锋利**燕尾凹口**（搭配 `HollowOutline` 尤为精致） |
| `arrowLengthRatio` / `arrowWidthRatio` | number | `1.35` / `1.65` | 箭头长宽倍率 |
| `trimStart` / `trimEnd` | number | `0.0` / `1.0` | 按路径总长占比动态裁剪显示区间 `[trimStart, trimEnd]`（适合生长/收缩动画） |
| `maxDistanceCm` / `removeShortEndCm` | number | `0` / `0` | 最大路径长度截断上限（`>0` 生效）/ 自动剔除首尾微碎段阈值 |
| `color` / `startColor` / `endColor` | color | 科技蓝 | 单色或起点→终点双色平滑渐变 |
| `colorStops` / `colorGradientStops` | color[] | `[]` | 可选多停靠点彩色渐变数组（`>=2` 色时沿全线等距平滑插值彩虹/语义热力梯度） |
| `segments` / `segmentOverrides` | object[] | `[]` | 分段独立配色/材质覆写数组，每项支持 `{startPercent, endPercent, color, ribbonStyle, patternMode}`（单 Actor 自动拆多 Section） |
| `occludedColor` | color | 亮翠绿 | 仅 `Occluded`（`ShadedOccludedXRay`）生效：被建筑/柱体遮挡部分单 Pass 自动切换的透视虚线颜色 |
| `startCapMark` / `endCapMark` | string | `"None"` | 纯着色器起止端标（零额外几何体）：`"None"` / `"TBar"` / `"OpenRing"` / `"CrossX"` / `"SolidDot"` |
| `animSpeed` | number | `0.65` | 沿线流动速度（`0` 为静止） |
| `emissiveStrength` / `opacity` | number | `0.92` / `0.78` | 自发光倍率 / 透明度 |
| `throughWall` | bool | `false` | 是否开启穿透遮挡透视显示 |
| `smoothSpline` | bool | `false` | 是否对 `points` 执行 Spline 曲线平滑采样 |
| `heightOffsetCm` | number | `5.0` | 贴地抬升防 Z-Fighting 高度 |
| `customMaterial` | string | `""` | 自定义 UE 材质资产路径（软引用） |

**15 套条带风格全家族对照图 & 高级几何特性专场**

<img src="Images/overview_pathtracer_ribbon_styles.jpg" width="640" alt="15 套条带风格全家族对照" />

<img src="Images/feature_advanced_paths.jpg" width="640" alt="高级路径几何特性专场（多段异材质 / 彩虹渐变 / 立式丝带 / 3D 爬墙贴合）" />

**示例 A：激光双轨核心流光宽条带**

<img src="Images/mat_03_ribbon_laser_pulse.jpg" width="480" alt="M_RVD_RibbonFlow_LaserPulse 实机效果" />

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

**示例 B：拐点信标串联折线（`CornerNodes`，参考 PathTracer `CornerPointsWithLine`，纯 UV1 零额外实体）**

<img src="Images/mat_19_ribbon_corner_nodes.jpg" width="480" alt="M_RVD_Ribbon_CornerNodes 实机效果" />

```json
{
  "type": "ribbon",
  "points": [[0, 0, 50], [320, 0, 50], [180, 280, 50], [560, 280, 50], [420, 580, 50], [780, 580, 50]],
  "style": {
    "ribbonStyle": "CornerNodes",
    "widthCm": 130,
    "nodeRadiusRatio": 0.56,
    "endArrow": false,
    "color": "#38F2FFFF",
    "animSpeed": 0.80
  }
}
```

**示例 C：45° 斜切角霓虹折线（`NeonGlow` + `cornerArcSegments: 1`）与彗星脉冲巡航线（`Comet`）**

<img src="Images/mat_17_ribbon_neon_glow.jpg" width="480" alt="M_RVD_Ribbon_NeonGlow 实机效果" />

```json
{
  "type": "ribbon",
  "points": [[0, 0, 50], [450, 0, 50], [350, 200, 50], [780, 200, 50]],
  "style": {
    "ribbonStyle": "NeonGlow",
    "widthCm": 92,
    "cornerFilletRadiusCm": 95,
    "cornerArcSegments": 1,
    "endFadeRatio": 0.12,
    "endArrow": false,
    "color": "#1EC8FFFF",
    "animSpeed": 0.80
  }
}
```

**示例 D：单 Pass 深度遮挡自动变色虚线（`Occluded`）+ 3 分段独立配色/异材质（`segments`）+ 概念图 2 立式轨道全息数据幕（`HoloData` + `VerticalUpright`）**

<img src="Images/mat_24_ribbon_occluded_xray.jpg" width="480" alt="M_RVD_Ribbon_OccludedXRay 单 Pass 遮挡变色虚线" /> <img src="Images/mat_26_ribbon_cyber_hex_stream.jpg" width="480" alt="M_RVD_Ribbon_CyberHexStream 赛博蜂窝数据流带" /> <img src="Images/mat_27_ribbon_holo_data_stream.jpg" width="480" alt="M_RVD_Ribbon_HoloDataStream 立式全息数据流光幕环" />

```json
[
  {
    "type": "ribbon",
    "points": [[0, 0, 50], [450, 0, 50], [450, 420, 50], [920, 420, 50]],
    "style": {
      "ribbonStyle": "Occluded",
      "widthCm": 135,
      "cornerFilletRadiusCm": 90,
      "color": "#FF8C1AFF",
      "occludedColor": "#18F56CFF",
      "endArrow": true
    }
  },
  {
    "type": "ribbon",
    "points": [[0, 700, 50], [400, 700, 50], [800, 700, 50], [1200, 700, 50]],
    "style": {
      "widthCm": 130,
      "endArrow": true,
      "swallowtail": true,
      "segments": [
        { "startPercent": 0.0,  "endPercent": 0.34, "color": "#FF2E52FF", "ribbonStyle": "NeonGlow" },
        { "startPercent": 0.34, "endPercent": 0.67, "color": "#FFBE24FF", "ribbonStyle": "Ticks", "patternMode": "FlowChevron" },
        { "startPercent": 0.67, "endPercent": 1.0,  "color": "#20F0A4FF", "ribbonStyle": "HollowOutline" }
      ]
    }
  },
  {
    "type": "ribbon",
    "smoothSpline": true,
    "points": [[0, 1100, 60], [350, 1280, 60], [720, 1180, 60], [1050, 1340, 60]],
    "style": {
      "orientationMode": "VerticalUpright",
      "ribbonStyle": "HoloData",
      "widthCm": 180,
      "uvTileLengthCm": 420,
      "endArrow": false,
      "color": "#FFEBD2FF",
      "animSpeed": 0.72
    }
  }
]
```

---

### 3.2 3D 管道线（`pipe`）

- **必填字段**：`"type": "pipe"`、`"points"`（至少 2 个点）
- **常用样式字段**：`radiusCm`（管径半径）、`radialSegments`（圆周分段 `4~48`）、`cornerFilletRadiusCm`（3D 弯头倒角半径）、`capEnds`（封端盖）、`closedLoop`（闭合环管）、`smoothSpline`、`color` / `startColor` / `endColor`、`animSpeed`、`emissiveStrength`、`opacity`、`heightOffsetCm`、`customMaterial`。

**完整示例：双螺旋 DNA 能量 3D 立体爬升管道**

<img src="Images/mat_06_pipe_helix.jpg" width="480" alt="M_RVD_PipeEnergy_Helix 实机效果" />

```json
{
  "type": "pipe",
  "smoothSpline": true,
  "points": [[0, 0, 60], [600, 0, 120], [1100, 550, 260], [1600, 550, 60]],
  "materialPreset": "Pipe_DoubleHelix",
  "style": {
    "radiusCm": 36,
    "radialSegments": 16,
    "capEnds": true,
    "color": "#22D3EEFF",
    "animSpeed": 0.85
  }
}
```

---

### 3.3 多边形面 / 3D 围墙带盖（`polygon`）

- **必填字段**：`"type": "polygon"`、`"points"`（至少 3 个边界点，支持凹多边形与交叉自交边自动净化）
- **常用样式字段**：

| 字段名（支持别名） | 类型 | 默认值 / 可选值 | 说明 |
| :--- | :--- | :--- | :--- |
| `groundFill` / `generateGroundFill` | bool | `true` | 是否生成底面填充（设 `false` 即纯电子围墙模式） |
| `fillStyle` | string | `"TechGrid"` / `"RadarSweep"` | 底面内置填充风格 |
| `fillColor` | color | 半透蓝 | 底面填充色 |
| `wallHeightCm` / `wallHeight` | number | `0` | 垂直拉伸 3D 围墙高度（`>1cm` 自动拉伸外环与孔洞围墙） |
| `topCap` / `generateTopCap` | bool | `false` | 围墙顶部是否封闭盖板形成完整 3D 多边形柱体 |
| `wallStyle` | string | `"HologramScan"` / `"HexEnergyShield"` / `"HazardStripe"` / `"DualLayerCrossGrid"` / `"FogDotMatrix"` / `"EnergyCurtain"` / `"SmartCityBoundary"` / `"CubeMatrix"` / `"DualHexArmor"` / `"FrostedDataBus"` / `"VoronoiFracture"` / `"CyberPCB"` | 内置 **12 套**围墙光幕风格（均支持千米级 FP16 安全 `UV1` 纯材质墙角光柱；后 5 套为熏黑半透多色温动图复刻系列，支持中文别名如 `"立方体"`、`"双色温"`、`"磨砂"`、`"碎裂"`、`"电路板"`） |
| `wallColor` | color | 科技青蓝 | 围墙光幕主色 |
| `wallGradientPower` / `wallScanSpeed` / `wallPatternScale` / `wallBackgroundFill` | number | `1.8` / `0.55` / `1.0` / `0.35` | 围墙垂直渐隐幂次、动效/频谱跳动速度（`SmartCityBoundary` 设 `0` 冻结、默认 `1.15` 随机跳动）、纹样/频谱列密度缩放、底雾填充强度 |
| `cornerBeams` / `enableCornerBeams` | bool | `true` | 是否在多边形墙面真实转角处以**纯材质 `UV1` 距离通道**表现竖向尖针光束与外溢柔光（零额外几何体，且不在线/点/圆形上出现） |
| `cornerBeamStrength` | number | `1.25` | 多边形墙角光柱发光强度（推荐 `SmartCityBoundary` 设 `1.6 ~ 2.0`） |
| `cornerBeamWidthCm` | number | `48.0` | 多边形墙角光柱物理横向扩散宽度（cm，支持 `4 ~ 5000`；街道尺度推荐 `38 ~ 52`，千米级城市电子围栏推荐 `400 ~ 1500`；底层自动按拐角保真带拆分并钳位 `UV1 <= 25000 cm`，杜绝 FP16 溢出整墙泛白） |
| `drawOutline` / `outlineWidthCm` / `outlineColor` | bool/num/color | `true` / `20` | 是否生成闭合无折叠高光边框 |
| `fillMaterial` / `wallMaterial` / `outlineMaterial` | string | `""` | 分别覆写底面/围墙/边框自定义材质路径 |

**完整示例：智慧城市光针频谱边界围墙（1:1 复刻风格，凹 L 形 6 个真实转角自动生成墙角光针与柔光柱，表面内置随机跳动音乐频谱像素块）**

<img src="Images/mat_15_wall_city_boundary.jpg" width="480" alt="M_RVD_PolygonWall_CityBoundary 实机效果" />

```json
{
  "type": "polygon",
  "points": [
    [0, 0, 50], [900, 0, 50], [900, 620, 50],
    [460, 620, 50], [460, 980, 50], [0, 980, 50]
  ],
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

---

### 3.4 圆形 / 椭圆形 / 空心环雷达围栏（`circle` / `ellipse`）

- **必填字段**：`"type": "circle"` 或 `"ellipse"`、`"center"`（圆心/椭圆中心坐标）
- **专属字段**（其余围墙/底面/顶盖/边框字段与 `polygon` 完全一致）：

| 字段名（支持别名） | 类型 | 默认值 | 说明 |
| :--- | :--- | :--- | :--- |
| `radiusCm` / `radius` / `radiusXCm` | number | `400` | 正圆半径，或椭圆长半轴（cm） |
| `radiusYCm` / `radiusY` | number | `240` | 椭圆短半轴（传入后自动按椭圆构建） |
| `yawDeg` / `ellipseYawDeg` | number | `0` | 椭圆水平旋转偏航角（度） |
| `segments` / `circleSegments` | int | `48` | 圆周分段数（`12 ~ 128`） |
| `innerHoleRatio` / `innerHoleRadiusRatio` | number | `0.0` | 内孔半径比例（`0` 为实心圆，`0.05 ~ 0.92` 为空心圆环且自动生成内外双墙） |
| `fillAnimSpeed` | number | `0.45` | 极坐标雷达扇面旋转扫描速度 |

**示例 A：椭圆形极坐标旋转雷达扫描 + 垂直光柱幕帘围墙**

<img src="Images/mat_14_wall_energy_curtain.jpg" width="480" alt="椭圆雷达扫描 + 垂直能量光柱幕帘围墙 实机效果" />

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

**示例 B：空心圆环警戒隔离带（带内外双层 45° 斜纹警示围墙）**

<img src="Images/mat_11_wall_hazard_stripe.jpg" width="480" alt="空心圆环双层 45° 斜纹警示围墙 实机效果" />

```json
{
  "type": "circle",
  "center": [1800, 0, 50],
  "radiusCm": 600,
  "innerHoleRatio": 0.55,
  "groundFill": true,
  "fillStyle": "TechGrid",
  "fillColor": "#F9731655",
  "wallHeightCm": 200,
  "wallStyle": "HazardStripe",
  "wallColor": "#F97316DD",
  "topCap": false
}
```

---

### 3.5 POI 点位图标（`poi`）

- **必填字段**：`"type": "poi"`、`"location"`（或 `"position"`）
- **常用样式字段**：`title`、`subtitle`、`color` / `accentColor`、`pinHeightCm`、`anchorRadiusCm`、`iconPixelSize`、`pulseSpeed`、`showAnchorPinMesh`、`enableClickHit`、`iconTexture`（贴图资产路径）、`customMaterial`。

<img src="Images/mat_16_poi_pulse_ring.jpg" width="480" alt="M_RVD_POIPulseRing 实机效果" />

```json
{
  "type": "poi",
  "location": [1200, 600, 50],
  "title": "北侧重点监测点",
  "subtitle": "实时车流监控",
  "color": "#F59E0BFF",
  "pinHeightCm": 200,
  "anchorRadiusCm": 48,
  "pulseSpeed": 0.7
}
```

---

### 3.6 通用附加字段：关键字查表换肤（`materialPreset`）与墙角光柱作用域说明

- **关键字查表换肤**：
  - 传入 `"materialPreset": "Wall_SmartCityBoundary"`（精确 `PresetKey`）或 `"materialKeyword": "智慧城市"` / `"蜂窝"`（中英文模糊关键词），系统自动查询 `/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets` 并套用对应材质，同时保留 JSON 中显式指定的颜色与尺寸参数。
- **墙角光柱作用域约定（纯材质实现）**：
  - 墙角光柱（`cornerBeams` / `cornerBeamStrength` / `cornerBeamWidthCm`）**仅在 `polygon` 的 3D 围墙材质上通过 `UV1`（距前后真实转角物理厘米距离）渲染**，零额外实例化几何体；
  - 直边共线细分中点（折角 `< ~5.1°`）不会误触发光柱；
  - `ribbon`、`pipe`、`poi` 及平滑连续边界的 `circle`/`ellipse` 均**不生成**墙角光柱（圆形围墙自动向 `UV1` 写入大距离哨兵并置 `CornerBeamStrength = 0`）。

---

### 3.7 批量生成与原地热更新示例

**批量生成（`SpawnBatchFromJsonString`，支持 `[...]` 或 `{"items":[...]}`）**
```json
{
  "items": [
    {
      "type": "circle",
      "center": [2000, 0, 50],
      "style": {
        "radiusCm": 450,
        "fillStyle": "RadarSweep",
        "wallHeightCm": 200,
        "wallStyle": "EnergyCurtain"
      }
    },
    {
      "type": "polygon",
      "points": [[0, 2000, 50], [800, 2000, 50], [800, 2800, 50], [0, 2800, 50]],
      "materialPreset": "智慧城市",
      "style": {
        "groundFill": false,
        "wallHeightCm": 380,
        "topCap": false,
        "drawOutline": false,
        "cornerBeams": true,
        "cornerBeamStrength": 1.85
      }
    },
    {
      "type": "ribbon",
      "points": [[-500, 0, 50], [-500, 900, 50]],
      "style": { "widthCm": 180, "patternMode": "Dashed" }
    }
  ]
}
```

**原地热更新（`UpdateItemFromJsonString`，只需传入要变更的局部字段）**
```json
{
  "points": [[0, 0, 50], [1500, 0, 50], [1500, 1500, 50], [0, 1500, 50]],
  "style": {
    "wallHeightCm": 420,
    "wallColor": "#1AC7FFEB",
    "cornerBeamStrength": 2.0,
    "cornerBeamWidthCm": 46
  }
}
```

---

## 4. 蓝图与 C++ 调用示例

### 4.1 蓝图调用（标准 JSON 字符串）

1. **快速生成单图元**：
   - 搜索节点 **`从JSON字符串生成矢量几何`（`SpawnFromJsonString`）**，传入 `JsonString`（可来自 HTTP/WebSocket/前端消息，或直接连 **`获取单图元标准JSON示例`** 测试），保存输出的 `OutItemId`（`FGuid`）。
2. **原地热更新与删除**：
   - 更新：调用 **`用JSON字符串热更新已有图元`（`UpdateItemFromJsonString`）**，传入 `ItemId` 与局部增量 JSON。
   - 删除：调用 **`获取矢量绘制子系统`** → **`移除指定图元`（`RemoveDrawnItem`）**。
3. **批量生成与全量导出**：
   - 批量：调用 **`从JSON字符串批量生成矢量几何`（`SpawnBatchFromJsonString`）**。
   - 导出：调用 **`导出全部已绘制图元为JSON字符串`（`ExportDrawnItemsToJsonString`）**，直接发回服务端或存盘。

---

### 4.2 C++ 调用（JSON 字符串 & 原生 `FJsonObject` 零拷贝重载）

```cpp
#include "RVDJsonBlueprintLibrary.h"
#include "RVDDrawingSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

void DemoNativeJsonApi(const UObject* WorldContext)
{
    // 1) 从标准 JSON 字符串一键生成（适合 HTTP / WebSocket / 配置文件来源）
    const FString CircleJson = URVDJsonBlueprintLibrary::GetExampleJsonString(ERVDPrimitiveType::CircleEllipse);
    FGuid CircleId;
    FString Err;
    if (URVDJsonBlueprintLibrary::SpawnFromJsonString(WorldContext, CircleJson, CircleId, Err))
    {
        // 原地热更新半径与围墙颜色
        URVDJsonBlueprintLibrary::UpdateItemFromJsonString(
            WorldContext,
            CircleId,
            TEXT("{\"style\":{\"radiusXCm\":680,\"wallColor\":\"#F97316DD\"}}"),
            Err);
    }

    // 2) 批量生成整包图元
    TArray<FGuid> BatchIds;
    URVDJsonBlueprintLibrary::SpawnBatchFromJsonString(
        WorldContext,
        URVDJsonBlueprintLibrary::GetBatchExampleJsonString(),
        BatchIds,
        Err);

    // 3) 纯 C++ 零拷贝重载：直接传入引擎原生 TSharedPtr<FJsonObject>（零 FString 往返）
    TSharedRef<FJsonObject> NativeObj = MakeShared<FJsonObject>();
    NativeObj->SetStringField(TEXT("type"), TEXT("circle"));
    NativeObj->SetArrayField(TEXT("center"), {
        MakeShared<FJsonValueNumber>(0.0),
        MakeShared<FJsonValueNumber>(0.0),
        MakeShared<FJsonValueNumber>(50.0)
    });
    NativeObj->SetNumberField(TEXT("radiusCm"), 360.0);
    NativeObj->SetStringField(TEXT("fillStyle"), TEXT("RadarSweep"));

    FGuid NativeId;
    URVDJsonBlueprintLibrary::SpawnFromJsonObject(WorldContext, NativeObj, NativeId, Err);

    // 4) 全量导出为标准 JSON 字符串
    const FString SnapshotJson = URVDJsonBlueprintLibrary::ExportDrawnItemsToJsonString(WorldContext, /*bPrettyPrint=*/ true);
}
```

---

### 4.3 零依赖可选结构体自动桥接（`JsonLibrary` / `JsonObjectWrapper` / 自定义 `USTRUCT`）

本插件**不向 `.uplugin` 或 `.Build.cs` 添加任何 `JsonLibrary` 强依赖**，但通过 UE 运行时反射与 `CustomThunk`（`CustomStructureParam`）内建了全自动可选桥接，兼容以下三种来源：

| 输入结构体类型 | 内部自动路由机制 | 是否需要安装第三方插件 |
| :--- | :--- | :--- |
| **`FJsonLibraryObject` / `FJsonLibraryList` / `FJsonLibraryValue`** | 运行时反射探测 `/Script/JsonLibrary.JsonLibraryHelpers` 并安全调用 `Json*_Stringify` | 仅在宿主已装 `JsonLibrary` 时自动生效；**未安装的项目依然 100% 正常编译** |
| **UE 5.3 原生 `FJsonObjectWrapper`**（`JsonUtilities` / `JsonBlueprintUtilities`） | 若内部 `JsonObject` 有效直接走 **零拷贝 `SpawnFromJsonObject` 快路径**，否则读 `JsonString` | 否（UE 5.3 引擎内置） |
| **任意自定义蓝图/C++ `USTRUCT`** | 自动走 UE 5.3 引擎内置 `FJsonObjectConverter::UStructToJsonObjectString` 序列化并生成 | 否（UE 5.3 引擎内置） |

#### 蓝图直连示例（连 `Stringify` 都无需手动连）
```text
[FJsonLibraryObject] ──> [从JSON结构体生成矢量几何(可选桥接)]       ──> OutItemId (FGuid)
[FJsonLibraryList]   ──> [从JSON数组结构体批量生成矢量几何(可选桥接)] ──> OutItemIds (TArray<FGuid>)
[FJsonLibraryObject] ──> [用JSON结构体热更新已有图元(可选桥接)]      ──> ReturnValue (bool)
```

#### 宿主 C++ 模板直调示例（1 行代码）
```cpp
#include "RVDJsonBlueprintLibrary.h"
#include "JsonLibraryObject.h" // 仅由宿主项目自身引入，RuntimeVectorDrawing 插件本身零依赖

void SpawnFromHostJsonLibrary(const UObject* WorldContext, const FJsonLibraryObject& Obj, const FJsonLibraryList& List)
{
    FGuid Id;
    TArray<FGuid> Ids;
    FString Err;

    // 1) 直接传入 FJsonLibraryObject（也可传 FJsonObjectWrapper 或自定义 USTRUCT）
    URVDJsonBlueprintLibrary::SpawnFromStruct(WorldContext, Obj, Id, Err);

    // 2) 直接传入 FJsonLibraryList 批量生成
    URVDJsonBlueprintLibrary::SpawnBatchFromStruct(WorldContext, List, Ids, Err);

    // 3) 直接传入局部补丁对象原地热更新
    URVDJsonBlueprintLibrary::UpdateItemFromStruct(WorldContext, Id, Obj, Err);
}
```

---

## 5. 强类型 C++ / 蓝图 API 速查（非 JSON 直接调用）

### 5.1 `URVDDrawingSubsystem`（运行时绘制与图元管理）

```cpp
#include "RVDDrawingSubsystem.h"

URVDDrawingSubsystem* Sub = URVDDrawingSubsystem::Get(WorldContext);

// 交互绘制控制
Sub->ShowRuntimeToolbar();                            // 显示顶部悬浮交互工具栏
Sub->SetDrawToolMode(ERVDDrawToolMode::CircleEllipse);// None / POI / Ribbon / Pipe / Polygon / CircleEllipse

// 强类型程序化生成（返回唯一 FGuid）
FGuid Id1 = Sub->SpawnRibbon(Points, RibbonStyle, /*bSmoothSpline=*/ false);
FGuid Id2 = Sub->SpawnPipe(Points, PipeStyle, /*bSmoothSpline=*/ true);
FGuid Id3 = Sub->SpawnPolygon(BoundaryPts, PolyStyle);
FGuid Id4 = Sub->SpawnCircleEllipse(CenterPt, CircleStyle);
FGuid Id5 = Sub->SpawnPOI(Location, POIStyle);

// 管理与查询
Sub->SetItemVisible(Id1, false);
Sub->RemoveDrawnItem(Id2);
Sub->ClearAllDrawnItems();
```

### 5.2 `URVDMaterialPresetLibrary`（DataTable 关键字查表换肤）

```cpp
#include "RVDMaterialPresetLibrary.h"

// 1) 多关键字模糊搜索（支持中英文，空格分隔多词 AND 匹配）
TArray<FRVDMaterialPresetRow> Matches;
URVDMaterialPresetLibrary::SearchMaterialPresetsByKeyword(
    TEXT("雷达"), /*bFilterByCategory=*/ false, ERVDMaterialCategory::ZoneFill, Matches);

// 2) 一键给场景中的 ARVDVectorShapeActor 按关键字换肤并立即重建
URVDMaterialPresetLibrary::ApplyMaterialPresetByKeywordToShapeActor(MyShapeActor, TEXT("蜂窝"));
```

### 5.3 `URVDVectorMeshComponent`（零额外 Actor 单组件多段渲染）

适用于 `TrafficSIm` OD 轨迹等需要在单个 Actor 内高效合批渲染多条矢量的业务场景（内部按 Section 缓存复用 MID，零碰撞体重建开销）：

```cpp
#include "RVDPrimitivesComponent.h"

MeshComp->BuildRibbonFromSpline(MySpline, RibbonStyle, /*Section=*/ 0);
MeshComp->BuildPipeFromWorldPoints(PipePts, PipeStyle, /*Section=*/ 1);
MeshComp->BuildPolygonFromWorldPoints(PolyPts, PolyStyle, /*Fill=*/ 2, /*Outline=*/ 3, /*Wall=*/ 4, /*Cap=*/ 5);
MeshComp->BuildCircleEllipseFromWorldCenter(Center, CircleStyle, /*Fill=*/ 6, /*Outline=*/ 7, /*Wall=*/ 8, /*Cap=*/ 9);
```

### 5.4 `FRVDGeometryBuilder`（纯数学离屏/多线程几何构建）

零 `UWorld` / `AActor` 耦合，完全线程安全，可在后台线程、Commandlet 或自动化测试中直接生成 `FRVDMeshData`：

- `FRVDGeometryBuilder::BuildRibbonMesh(ControlPoints, RibbonStyle, OutMesh)`
- `FRVDGeometryBuilder::BuildPipeMesh(ControlPoints, PipeStyle, OutMesh)`
- `FRVDGeometryBuilder::BuildPolygonMesh(BoundaryPoints, PolygonStyle, OutFill, &OutOutline, &OutWall, &OutCap)`
- `FRVDGeometryBuilder::BuildCircleEllipseMesh(CenterPoint, CircleStyle, OutFill, &OutOutline, &OutWall, &OutCap)`

### 5.5 `URVDPathUtilityLibrary`（路径裁剪/限长/采样工具库）与 `URVDStaticMeshBaker`（静态网格烘焙器）

```cpp
#include "RVDPathUtilityLibrary.h"

const float TotalLenCm = URVDPathUtilityLibrary::ComputePathLength(RawPoints, false);
const TArray<FVector> GrownPts = URVDPathUtilityLibrary::TrimPathByPercent(RawPoints, 0.0f, 0.65f);
const TArray<FVector> ClampedPts = URVDPathUtilityLibrary::LimitPathByDistance(RawPoints, 1200.0f);
const TArray<FVector> CleanPts = URVDPathUtilityLibrary::RemoveSmallEndSegments(RawPoints, 25.0f, true);
FVector SampleLoc, SampleTan;
URVDPathUtilityLibrary::GetPointAlongPathByPercent(RawPoints, 0.5f, SampleLoc, SampleTan);
const TArray<FVector> FlyArcPts = URVDPathUtilityLibrary::BuildArcPathPoints(StartPos, EndPos, 280.0f, 24);
```

```cpp
// 编辑器模块（RuntimeVectorDrawingEditor）：将任意 ARVDVectorShapeActor 烘焙为持久化 UStaticMesh（保留 UV0/UV1/顶点色与多材质槽）
#include "RVDStaticMeshBaker.h"

FString BakeErr;
UStaticMesh* BakedAsset = URVDStaticMeshBaker::BakeShapeActorToStaticMesh(
    MyShapeActor, TEXT("/Game/RVD_Baked/SM_CustomPath"), /*bSavePackageToDisk=*/ true, BakeErr);
```

---

## 6. 内置 38 条材质预设 `PresetKey`、实机图鉴与关键字速查表

数据表资产路径：`/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets`（行结构 `FRVDMaterialPresetRow`）：

| 实机效果预览 | `PresetKey` | 中文显示名 | 分类 | 底层材质资产 | 常用搜索关键字 |
| :---: | :--- | :--- | :--- | :--- | :--- |
| <img src="Images/mat_01_ribbon_flow.jpg" width="180" alt="Ribbon_FlowChevron" /> | `Ribbon_FlowChevron` | 科技蓝流光箭头带 | `Ribbon` | `M_RVD_RibbonFlow` | `条带, 流光, 箭头, 导航, OD, flow, chevron` |
| <img src="Images/mat_01_ribbon_flow.jpg" width="180" alt="Ribbon_DashedGuide" /> | `Ribbon_DashedGuide` | 虚线导引路径带 | `Ribbon` | `M_RVD_RibbonFlow` | `条带, 虚线, 引导, 规划, dashed, guide` |
| <img src="Images/mat_01_ribbon_flow.jpg" width="180" alt="Ribbon_DottedPath" /> | `Ribbon_DottedPath` | 圆点轨迹点线带 | `Ribbon` | `M_RVD_RibbonFlow` | `条带, 圆点, 点线, 虚点, dotted, dots` |
| <img src="Images/mat_02_ribbon_throughwall.jpg" width="180" alt="Ribbon_ThroughWallXRay" /> | `Ribbon_ThroughWallXRay` | 透视穿墙流光路径 | `Ribbon` | `M_RVD_RibbonFlow_ThroughWall` | `条带, 穿墙, 透视, throughwall, xray` |
| <img src="Images/mat_03_ribbon_laser_pulse.jpg" width="180" alt="Ribbon_LaserPulse" /> | `Ribbon_LaserPulse` | 激光双轨核心流光带 | `Ribbon` | `M_RVD_RibbonFlow_LaserPulse` | `条带, 激光, 双轨, 脉冲, laser, pulse` |
| <img src="Images/mat_04_ribbon_warning_chevron.jpg" width="180" alt="Ribbon_WarningChevron" /> | `Ribbon_WarningChevron` | 高警示双尖头警戒带 | `Ribbon` | `M_RVD_RibbonFlow_WarningChevron` | `条带, 警示, 警告, 危险, warning, hazard` |
| <img src="Images/mat_17_ribbon_neon_glow.jpg" width="180" alt="Ribbon_NeonAmber" /> | `Ribbon_NeonAmber` | 琥珀霓虹电弧折线 | `Ribbon` | `M_RVD_Ribbon_NeonGlow` | `条带, 霓虹, 电弧, 折线, 琥珀, neon, amber` |
| <img src="Images/mat_17_ribbon_neon_glow.jpg" width="180" alt="Ribbon_NeonElectricBlue" /> | `Ribbon_NeonElectricBlue` | 电光蓝锐角霓虹线 | `Ribbon` | `M_RVD_Ribbon_NeonGlow` | `条带, 霓虹, 电光, 电流, 蓝, neon, electric` |
| <img src="Images/mat_17_ribbon_neon_glow.jpg" width="180" alt="Ribbon_NeonMagenta" /> | `Ribbon_NeonMagenta` | 洋红超亮霓虹流光带 | `Ribbon` | `M_RVD_Ribbon_NeonGlow` | `条带, 霓虹, 洋红, 粉紫, 高亮, neon, magenta` |
| <img src="Images/mat_18_ribbon_comet_pulse.jpg" width="180" alt="Ribbon_StartEndFade" /> | `Ribbon_StartEndFade` | 起止渐隐丝滑导航带 | `Ribbon` | `M_RVD_RibbonFlow` | `条带, 渐隐, 淡入淡出, 丝带, fade, translucent` |
| <img src="Images/mat_18_ribbon_comet_pulse.jpg" width="180" alt="Ribbon_CometPulse" /> | `Ribbon_CometPulse` | 彗星能量脉冲巡航线 | `Ribbon` | `M_RVD_Ribbon_CometPulse` | `条带, 彗星, 脉冲, 光团, 巡航, comet, tracer` |
| <img src="Images/mat_19_ribbon_corner_nodes.jpg" width="180" alt="Ribbon_CornerNodes" /> | `Ribbon_CornerNodes` | 拐点信标串联折线 | `Ribbon` | `M_RVD_Ribbon_CornerNodes` | `条带, 拐点, 节点, 信标, 连线, corner, node` |
| <img src="Images/mat_20_ribbon_dash_dot.jpg" width="180" alt="Ribbon_DashDotTactical" /> | `Ribbon_DashDotTactical` | 战术长短点划线 | `Ribbon` | `M_RVD_Ribbon_DashDot` | `条带, 点划线, 战术, 长短线, dashdot, morse` |
| <img src="Images/mat_21_ribbon_symbol_array.jpg" width="180" alt="Ribbon_HollowRings" /> | `Ribbon_HollowRings` | 空心圆环符号阵列线 | `Ribbon` | `M_RVD_Ribbon_SymbolArray` | `条带, 圆环, 空心圆, 符号, 阵列, ring, symbol` |
| <img src="Images/mat_21_ribbon_symbol_array.jpg" width="180" alt="Ribbon_HollowDiamonds" /> | `Ribbon_HollowDiamonds` | 空心菱形符号阵列线 | `Ribbon` | `M_RVD_Ribbon_SymbolArray` | `条带, 菱形, 方块, 符号, 阵列, diamond, square` |
| <img src="Images/mat_22_ribbon_slim_arrow.jpg" width="180" alt="Ribbon_SlimArrows" /> | `Ribbon_SlimArrows` | 纤细战术小箭头阵列 | `Ribbon` | `M_RVD_Ribbon_SlimArrow` | `条带, 小箭头, 纤细, 箭头, 方向, slim, arrow` |
| <img src="Images/mat_23_ribbon_hollow_outline.jpg" width="180" alt="Ribbon_HollowOutline" /> | `Ribbon_HollowOutline` | 空心双边轮廓线(燕尾) | `Ribbon` | `M_RVD_Ribbon_HollowOutline` | `条带, 空心, 双边, 轮廓, 描边, 燕尾, hollow, outline, swallowtail` |
| <img src="Images/mat_24_ribbon_occluded_xray.jpg" width="180" alt="Ribbon_OccludedXRay" /> | `Ribbon_OccludedXRay` | 深度遮挡变色虚线(单Pass) | `Ribbon` | `M_RVD_Ribbon_OccludedXRay` | `条带, 遮挡, 穿墙, 透视, 变色, 虚线, 深度, occluded, xray, shaded` |
| <img src="Images/mat_25_ribbon_transverse_ticks.jpg" width="180" alt="Ribbon_TransverseTicks" /> | `Ribbon_TransverseTicks` | 横向刻度短杠线(带端标) | `Ribbon` | `M_RVD_Ribbon_TransverseTicks` | `条带, 刻度, 短杠, 竖杠, 标尺, 端标, ticks, transverse, cap` |
| <img src="Images/mat_25_ribbon_transverse_ticks.jpg" width="180" alt="Ribbon_CrossXTrail" /> | `Ribbon_CrossXTrail` | 战术×交叉符号阵列线 | `Ribbon` | `M_RVD_Ribbon_TransverseTicks` | `条带, 叉号, 交叉, 符号, 警示, 禁行, cross, x, trail` |
| <img src="Images/mat_25_ribbon_transverse_ticks.jpg" width="180" alt="Ribbon_RailroadLadder" /> | `Ribbon_RailroadLadder` | 双轨铁道枕木测绘线 | `Ribbon` | `M_RVD_Ribbon_TransverseTicks` | `条带, 铁道, 枕木, 轨道, 双轨, 测绘, railroad, ladder, railway` |
| <img src="Images/mat_26_ribbon_cyber_hex_stream.jpg" width="180" alt="Ribbon_CyberHexStream" /> | `Ribbon_CyberHexStream` | 赛博绯红蜂窝数据流带(复刻) | `Ribbon` | `M_RVD_Ribbon_CyberHexStream` | `条带, 赛博, 蜂窝, 六边形, 红光, 数据流, 碎裂, 激光, 彗星, cyber, hex, stream` |
| <img src="Images/mat_27_ribbon_holo_data_stream.jpg" width="180" alt="Ribbon_HoloDataStream" /> | `Ribbon_HoloDataStream` | 轨道全息数据流光幕带(复刻) | `Ribbon` | `M_RVD_Ribbon_HoloDataStream` | `条带, 全息, 数据流, 轨道, 光幕, 卡片, UI, 流金, 立式, holo, data, orbital` |
| <img src="Images/feature_advanced_paths.jpg" width="180" alt="Ribbon_RainbowGradient" /> | `Ribbon_RainbowGradient` | 多停点全彩渐变霓虹带 | `Ribbon` | `M_RVD_Ribbon_NeonGlow` | `条带, 彩虹, 渐变, 多色, 热力, 梯度, rainbow, gradient, spectrum` |
| <img src="Images/mat_05_pipe_energy.jpg" width="180" alt="Pipe_EnergyPulse" /> | `Pipe_EnergyPulse` | 立体能量脉冲3D管道 | `Pipe` | `M_RVD_PipeEnergy` | `管道, 3D, 能量, 脉冲, pipe, tube` |
| <img src="Images/mat_06_pipe_helix.jpg" width="180" alt="Pipe_DoubleHelix" /> | `Pipe_DoubleHelix` | 双螺旋DNA能量管道 | `Pipe` | `M_RVD_PipeEnergy_Helix` | `管道, 螺旋, DNA, 双螺旋, helix, spiral` |
| <img src="Images/mat_07_zone_tech_grid.jpg" width="180" alt="Zone_TechGrid" /> | `Zone_TechGrid` | 洁净科技细网格区域 | `ZoneFill` | `M_RVD_PolygonZone` | `区域, 多边形, 网格, 底面, zone, grid` |
| <img src="Images/mat_08_zone_radar_sweep.jpg" width="180" alt="Zone_RadarSweep" /> | `Zone_RadarSweep` | 极坐标旋转雷达扫描区 | `ZoneFill` | `M_RVD_PolygonZone_RadarSweep` | `区域, 圆形, 椭圆, 雷达, 扫描, radar, sweep` |
| <img src="Images/mat_08_zone_radar_sweep.jpg" width="180" alt="Zone_AlertRadar" /> | `Zone_AlertRadar` | 红色警戒雷达覆盖区 | `ZoneFill` | `M_RVD_PolygonZone_RadarSweep` | `区域, 圆形, 雷达, 红圈, 危险, alert, danger` |
| <img src="Images/mat_09_wall_hologram_scan.jpg" width="180" alt="Wall_HologramScan" /> | `Wall_HologramScan` | 全息渐变扫描幕墙 | `Wall` | `M_RVD_PolygonWall` | `围墙, 光幕, 全息, 扫描, hologram, scan` |
| <img src="Images/mat_10_wall_hex_shield.jpg" width="180" alt="Wall_HexShield" /> | `Wall_HexShield` | 蜂窝六边形能量护盾墙 | `Wall` | `M_RVD_PolygonWall_HexShield` | `围墙, 蜂窝, 六边形, 护盾, hex, shield` |
| <img src="Images/mat_11_wall_hazard_stripe.jpg" width="180" alt="Wall_HazardStripe" /> | `Wall_HazardStripe` | 45度斜向警示光幕墙 | `Wall` | `M_RVD_PolygonWall_HazardStripe` | `围墙, 斜纹, 警示, 施工, hazard, stripe` |
| <img src="Images/mat_11_wall_hazard_stripe.jpg" width="180" alt="Wall_RedAlertHazard" /> | `Wall_RedAlertHazard` | 红色禁入斜纹警戒墙 | `Wall` | `M_RVD_PolygonWall_HazardStripe` | `围墙, 红线, 禁入, 危险, red, ban` |
| <img src="Images/mat_12_wall_cross_grid.jpg" width="180" alt="Wall_CrossGrid" /> | `Wall_CrossGrid` | 双层视差科技网格墙 | `Wall` | `M_RVD_PolygonWall_CrossGrid` | `围墙, 网格, 双层, 视差, 十字, cross, grid` |
| <img src="Images/mat_13_wall_fog_dot_matrix.jpg" width="180" alt="Wall_FogDotMatrix" /> | `Wall_FogDotMatrix` | 柔雾波点边界幕墙 | `Wall` | `M_RVD_PolygonWall_FogDotMatrix` | `围墙, 柔雾, 波点, 点阵, 洁净, fog, dots` |
| <img src="Images/mat_14_wall_energy_curtain.jpg" width="180" alt="Wall_EnergyCurtain" /> | `Wall_EnergyCurtain` | 垂直能量光柱幕帘墙 | `Wall` | `M_RVD_PolygonWall_EnergyCurtain` | `围墙, 光柱, 幕帘, 光雨, curtain, beam` |
| <img src="Images/mat_15_wall_city_boundary.jpg" width="180" alt="Wall_SmartCityBoundary" /> | `Wall_SmartCityBoundary` | 智慧城市光针频谱边界墙(复刻) | `Wall` | `M_RVD_PolygonWall_CityBoundary` | `围墙, 智慧城市, 城市, 边界, 光针, 光柱, 频谱, 像素, 方块, 跳动, 大屏, 霓虹, 蓝光, city, boundary, spire, spectrum, eq, pixel, neon, beam` |
| <img src="Images/mat_16_poi_pulse_ring.jpg" width="180" alt="POI_RadarPulse" /> | `POI_RadarPulse` | POI地面脉冲雷达圆环 | `POI` | `M_RVD_POIPulseRing` | `POI, 点位, 锚点, 脉冲, 波纹, pulse, ring` |
