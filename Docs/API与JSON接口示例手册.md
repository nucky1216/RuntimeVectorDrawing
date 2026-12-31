# RuntimeVectorDrawing — API 与 JSON 接口示例手册

> **零第三方插件依赖 + 内建可选结构体桥接**：本插件仅依赖 **Unreal Engine 5.3 原生模块**（`Json`、`JsonUtilities`、`ProceduralMeshComponent`、`GeometryProcessing`），无需安装任何第三方插件即可跨项目直接编译。
>
> 同时，插件内置基于 UE 反射与 `CustomThunk` 的**零依赖可选桥接节点**：若宿主项目已安装 `JsonLibrary`（`FJsonLibraryObject` / `FJsonLibraryList` / `FJsonLibraryValue`），或使用 UE 5.3 原生 `FJsonObjectWrapper`，抑或自定义 `USTRUCT`，均可**直接把结构体拖进蓝图引脚（或调用 C++ `SpawnFromStruct<T>`），连 `Stringify` 都不用手动连**（见 [§4.3 零依赖可选结构体自动桥接](#43-零依赖可选结构体自动桥接jsonlibrary--jsonobjectwrapper--自定义-ustruct)）。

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
   - [3.6 通用附加字段：顶点竖向光束（`vertexBeams`）与关键字换肤（`materialPreset`）](#36-通用附加字段顶点竖向光束vertexbeams与关键字换肤materialpreset)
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
6. [内置 20 条材质预设 `PresetKey` 与关键字速查表](#6-内置-20-条材质预设-presetkey-与关键字速查表)

---

## 1. 快速接口总览

### JSON 接口库：`URVDJsonBlueprintLibrary`（`RVDJsonBlueprintLibrary.h`）

| 函数名 | 蓝图中文显示名 | 适用端 | 说明 |
| :--- | :--- | :--- | :--- |
| `SpawnFromJsonString` | `从JSON字符串生成矢量几何` | 蓝图 & C++ | 解析单个 JSON Object 字符串并生成图元，返回 `FGuid` |
| `SpawnBatchFromJsonString` | `从JSON字符串批量生成矢量几何` | 蓝图 & C++ | 一次解析 `[...]` 数组或 `{"items":[...]}` 对象批量生成多个图元 |
| `UpdateItemFromJsonString` | `用JSON字符串热更新已有图元` | 蓝图 & C++ | 按 `FGuid` 原地局部覆盖已有图元的点位、样式、光束或材质 |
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
| `widthCm` / `width` | number | `140` | 条带总宽（cm），支持超宽急弯零折叠重构 |
| `joinType` | string | `"Round"` / `"Square"` / `"Miter"` | 拐角衔接样式（极坐标扇区连续 UV 展开） |
| `endType` | string | `"Butt"` / `"Round"` / `"Square"` / `"ClosedLoop"` | 起止端帽形态（`ClosedLoop` 首尾闭合） |
| `cornerFilletRadiusCm` / `filletRadiusCm` | number | `0` | 中心折线拐角圆弧倒角半径（`>0` 生效） |
| `patternMode` / `pattern` | string | `"FlowChevron"` / `"Dashed"` / `"Dotted"` / `"Solid"` | 内置线型（流光箭头/矩形虚线/圆点线/纯实线） |
| `dashRatio` | number | `0.55` | 虚线/圆点占空比（`0.1 ~ 0.9`） |
| `endArrow` / `enableEndArrowHead` | bool | `true` | 末端是否布尔并集一体化实心箭头 |
| `arrowLengthRatio` / `arrowWidthRatio` | number | `1.35` / `1.65` | 箭头长宽倍率 |
| `color` / `startColor` / `endColor` | color | 科技蓝 | 单色或起点→终点双色平滑渐变 |
| `animSpeed` | number | `0.65` | 沿线流动速度（`0` 为静止） |
| `emissiveStrength` / `opacity` | number | `0.92` / `0.78` | 自发光倍率 / 透明度 |
| `throughWall` | bool | `false` | 是否开启穿透遮挡透视显示 |
| `smoothSpline` | bool | `false` | 是否对 `points` 执行 Spline 曲线平滑采样 |
| `heightOffsetCm` | number | `5.0` | 贴地抬升防 Z-Fighting 高度 |
| `customMaterial` | string | `""` | 自定义 UE 材质资产路径（软引用） |

**完整示例：激光双轨核心流光宽条带 + 全拐点竖向光束**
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
  },
  "vertexBeams": {
    "enabled": true,
    "placement": "AllVertices",
    "heightCm": 340,
    "radiusCm": 20,
    "color": "#7DD3FCFF",
    "showBaseRing": true
  }
}
```

---

### 3.2 3D 管道线（`pipe`）

- **必填字段**：`"type": "pipe"`、`"points"`（至少 2 个点）
- **常用样式字段**：`radiusCm`（管径半径）、`radialSegments`（圆周分段 `4~48`）、`cornerFilletRadiusCm`（3D 弯头倒角半径）、`capEnds`（封端盖）、`closedLoop`（闭合环管）、`smoothSpline`、`color` / `startColor` / `endColor`、`animSpeed`、`emissiveStrength`、`opacity`、`heightOffsetCm`、`customMaterial`。

**完整示例：双螺旋 DNA 能量 3D 立体爬升管道 + 起止点光束**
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
  },
  "vertexBeams": {
    "enabled": true,
    "placement": "EndpointsOnly",
    "heightCm": 360,
    "color": "#38BDF8FF"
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
| `wallStyle` | string | `"HologramScan"` / `"HexEnergyShield"` / `"HazardStripe"` / `"DualLayerCrossGrid"` / `"FogDotMatrix"` / `"EnergyCurtain"` | 内置 6 套围墙光幕风格（亦支持中文关键字如 `"蜂窝"`、`"斜纹"`、`"光柱"`） |
| `wallColor` | color | 科技青蓝 | 围墙光幕主色 |
| `wallGradientPower` / `wallScanSpeed` / `wallPatternScale` / `wallBackgroundFill` | number | `1.8` / `0.55` / `1.0` / `0.35` | 围墙垂直渐隐幂次、动效速度、纹样缩放、底雾填充强度 |
| `drawOutline` / `outlineWidthCm` / `outlineColor` | bool/num/color | `true` / `20` | 是否生成闭合无折叠高光边框 |
| `fillMaterial` / `wallMaterial` / `outlineMaterial` | string | `""` | 分别覆写底面/围墙/边框自定义材质路径 |

**完整示例：凹 L 形六边蜂窝护盾 3D 围墙 + 顶盖 + 全顶点光束**
```json
{
  "type": "polygon",
  "points": [
    [0, 0, 50], [900, 0, 50], [900, 620, 50],
    [460, 620, 50], [460, 980, 50], [0, 980, 50]
  ],
  "style": {
    "groundFill": true,
    "fillStyle": "TechGrid",
    "fillColor": "#1E88E580",
    "wallHeightCm": 260,
    "topCap": true,
    "wallStyle": "HexEnergyShield",
    "wallColor": "#22D3EED8",
    "wallPatternScale": 1.2,
    "drawOutline": true,
    "outlineWidthCm": 22
  },
  "vertexBeams": {
    "enabled": true,
    "placement": "AllVertices",
    "heightCm": 420,
    "radiusCm": 20,
    "showBaseRing": true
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

**示例 A：椭圆形极坐标旋转雷达扫描 + 垂直光柱幕帘围墙 + 中心定位光束**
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
  },
  "vertexBeams": {
    "enabled": true,
    "placement": "CenterOnly",
    "heightCm": 480,
    "color": "#5EEAD4FF"
  }
}
```

**示例 B：空心圆环警戒隔离带（带内外双层 45° 斜纹警示围墙）**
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

### 3.6 通用附加字段：顶点竖向光束（`vertexBeams`）与关键字换肤（`materialPreset`）

- **快速开启默认光束**：直接写 `"vertexBeams": true`。
- **精细控制光束**：
  ```json
  "vertexBeams": {
    "enabled": true,
    "placement": "AllVertices",
    "heightCm": 380,
    "radiusCm": 20,
    "topRadiusRatio": 0.45,
    "segments": 12,
    "color": "#7DD3FCFF",
    "emissiveStrength": 1.35,
    "opacity": 0.82,
    "gradientPower": 1.8,
    "animSpeed": 0.8,
    "showBaseRing": true,
    "baseRingMultiplier": 2.4
  }
  ```
  - `placement` 可选：`"AllVertices"`（全部控制点/椭圆四轴端点）、`"EndpointsOnly"`（仅起止点）、`"CornersOnly"`（仅中间拐点）、`"CenterOnly"`（区域中心）。
- **关键字查表换肤**：
  - 传入 `"materialPreset": "Wall_HexShield"`（精确 RowName）或 `"materialKeyword": "蜂窝"`（中英文模糊关键词），系统自动查询 `/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets` 并套用对应材质，同时保留 JSON 中显式指定的颜色与尺寸参数。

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
      "materialPreset": "蜂窝",
      "style": { "wallHeightCm": 240, "topCap": true }
    },
    {
      "type": "ribbon",
      "points": [[-500, 0, 50], [-500, 900, 50]],
      "style": { "widthCm": 180, "patternMode": "Dashed" },
      "vertexBeams": true
    }
  ]
}
```

**原地热更新（`UpdateItemFromJsonString`，只需传入要变更的局部字段）**
```json
{
  "points": [[0, 0, 50], [1500, 0, 50], [1500, 1500, 50]],
  "style": { "widthCm": 320, "color": "#FF6B35FF" },
  "vertexBeams": { "enabled": true, "heightCm": 500 }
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
MeshComp->BuildVertexBeamsFromWorldPoints(CornerPts, BeamStyle, /*Pillar=*/ 10, /*BaseRing=*/ 11);
```

### 5.4 `FRVDGeometryBuilder`（纯数学离屏/多线程几何构建）

零 `UWorld` / `AActor` 耦合，完全线程安全，可在后台线程、Commandlet 或自动化测试中直接生成 `FRVDMeshData`：

- `FRVDGeometryBuilder::BuildRibbonMesh(ControlPoints, RibbonStyle, OutMesh)`
- `FRVDGeometryBuilder::BuildPipeMesh(ControlPoints, PipeStyle, OutMesh)`
- `FRVDGeometryBuilder::BuildPolygonMesh(BoundaryPoints, PolygonStyle, OutFill, &OutOutline, &OutWall, &OutCap)`
- `FRVDGeometryBuilder::BuildCircleEllipseMesh(CenterPoint, CircleStyle, OutFill, &OutOutline, &OutWall, &OutCap)`
- `FRVDGeometryBuilder::BuildVertexBeamsMesh(AnchorPoints, BeamStyle, OutPillars, &OutBaseRings)`

---

## 6. 内置 20 条材质预设 `PresetKey` 与关键字速查表

数据表资产路径：`/RuntimeVectorDrawing/Data/DT_RVD_MaterialPresets`（行结构 `FRVDMaterialPresetRow`）：

| `PresetKey` | 中文显示名 | 分类 | 底层材质资产 | 常用搜索关键字 |
| :--- | :--- | :--- | :--- | :--- |
| `Ribbon_FlowChevron` | 科技蓝流光箭头带 | `Ribbon` | `M_RVD_RibbonFlow` | `条带, 流光, 箭头, 导航, OD, flow, chevron` |
| `Ribbon_DashedGuide` | 虚线导引路径带 | `Ribbon` | `M_RVD_RibbonFlow` | `条带, 虚线, 引导, 规划, dashed, guide` |
| `Ribbon_DottedPath` | 圆点轨迹点线带 | `Ribbon` | `M_RVD_RibbonFlow` | `条带, 圆点, 点线, 虚点, dotted, dots` |
| `Ribbon_ThroughWallXRay` | 透视穿墙流光路径 | `Ribbon` | `M_RVD_RibbonFlow_ThroughWall` | `条带, 穿墙, 透视, throughwall, xray` |
| `Ribbon_LaserPulse` | 激光双轨核心流光带 | `Ribbon` | `M_RVD_RibbonFlow_LaserPulse` | `条带, 激光, 双轨, 脉冲, laser, pulse` |
| `Ribbon_WarningChevron` | 高警示双尖头警戒带 | `Ribbon` | `M_RVD_RibbonFlow_WarningChevron` | `条带, 警示, 警告, 危险, warning, hazard` |
| `Pipe_EnergyPulse` | 立体能量脉冲3D管道 | `Pipe` | `M_RVD_PipeEnergy` | `管道, 3D, 能量, 脉冲, pipe, tube` |
| `Pipe_DoubleHelix` | 双螺旋DNA能量管道 | `Pipe` | `M_RVD_PipeEnergy_Helix` | `管道, 螺旋, DNA, 双螺旋, helix, spiral` |
| `Zone_TechGrid` | 洁净科技细网格区域 | `ZoneFill` | `M_RVD_PolygonZone` | `区域, 多边形, 网格, 底面, zone, grid` |
| `Zone_RadarSweep` | 极坐标旋转雷达扫描区 | `ZoneFill` | `M_RVD_PolygonZone_RadarSweep` | `区域, 圆形, 椭圆, 雷达, 扫描, radar, sweep` |
| `Zone_AlertRadar` | 红色警戒雷达覆盖区 | `ZoneFill` | `M_RVD_PolygonZone_RadarSweep` | `区域, 圆形, 雷达, 红圈, 危险, alert, danger` |
| `Wall_HologramScan` | 全息渐变扫描幕墙 | `Wall` | `M_RVD_PolygonWall` | `围墙, 光幕, 全息, 扫描, hologram, scan` |
| `Wall_HexShield` | 蜂窝六边形能量护盾墙 | `Wall` | `M_RVD_PolygonWall_HexShield` | `围墙, 蜂窝, 六边形, 护盾, hex, shield` |
| `Wall_HazardStripe` | 45度斜向警示光幕墙 | `Wall` | `M_RVD_PolygonWall_HazardStripe` | `围墙, 斜纹, 警示, 施工, hazard, stripe` |
| `Wall_RedAlertHazard` | 红色禁入斜纹警戒墙 | `Wall` | `M_RVD_PolygonWall_HazardStripe` | `围墙, 红线, 禁入, 危险, red, ban` |
| `Wall_CrossGrid` | 双层视差科技网格墙 | `Wall` | `M_RVD_PolygonWall_CrossGrid` | `围墙, 网格, 双层, 视差, 十字, cross, grid` |
| `Wall_FogDotMatrix` | 柔雾波点边界幕墙 | `Wall` | `M_RVD_PolygonWall_FogDotMatrix` | `围墙, 柔雾, 波点, 点阵, 洁净, fog, dots` |
| `Wall_EnergyCurtain` | 垂直能量光柱幕帘墙 | `Wall` | `M_RVD_PolygonWall_EnergyCurtain` | `围墙, 光柱, 幕帘, 光雨, curtain, beam` |
| `Beam_HoloPillar` | 体积感全息顶点光束 | `VertexBeam` | `M_RVD_VertexBeam` | `光束, 光柱, 顶点, 拐点, 信标, beam, pillar` |
| `POI_RadarPulse` | POI地面脉冲雷达圆环 | `POI` | `M_RVD_POIPulseRing` | `POI, 点位, 锚点, 脉冲, 波纹, pulse, ring` |
