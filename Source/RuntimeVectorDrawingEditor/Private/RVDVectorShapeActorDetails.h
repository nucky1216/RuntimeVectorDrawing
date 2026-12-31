// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "IDetailCustomization.h"

/**
 * ARVDVectorShapeActor 的 Details 面板动态显隐定制器：
 * - 配合属性上的 EditConditionHides，在切换 ShapeType 或 QuickPreset 时即时触发面板重排；
 * - 当当前图元为 CircleEllipse 时彻底隐藏 CenterSpline 引用与样条采样相关项；
 * - 当当前图元为 Ribbon / Pipe / Polygon / CircleEllipse 时只呈现当前形态与公共顶点光束/材质预设参数。
 */
class FRVDVectorShapeActorDetails : public IDetailCustomization
{
public:
	static TSharedRef<IDetailCustomization> MakeInstance();

	virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;
};
