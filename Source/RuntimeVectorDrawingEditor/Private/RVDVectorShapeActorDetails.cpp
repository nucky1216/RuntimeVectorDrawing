// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDVectorShapeActorDetails.h"

#include "DetailLayoutBuilder.h"
#include "PropertyHandle.h"
#include "RVDVectorShapeActor.h"

TSharedRef<IDetailCustomization> FRVDVectorShapeActorDetails::MakeInstance()
{
	return MakeShareable(new FRVDVectorShapeActorDetails());
}

void FRVDVectorShapeActorDetails::CustomizeDetails(IDetailLayoutBuilder& DetailBuilder)
{
	TArray<TWeakObjectPtr<UObject>> SelectedObjects;
	DetailBuilder.GetObjectsBeingCustomized(SelectedObjects);

	bool bAllCircleEllipse = !SelectedObjects.IsEmpty();
	bool bAllPipe = !SelectedObjects.IsEmpty();
	bool bAnyValidShape = false;

	for (const TWeakObjectPtr<UObject>& ObjWeak : SelectedObjects)
	{
		if (const ARVDVectorShapeActor* ShapeActor = Cast<ARVDVectorShapeActor>(ObjWeak.Get()))
		{
			bAnyValidShape = true;
			if (ShapeActor->ShapeType != ERVDPrimitiveType::CircleEllipse)
			{
				bAllCircleEllipse = false;
			}
			if (ShapeActor->ShapeType != ERVDPrimitiveType::Pipe)
			{
				bAllPipe = false;
			}
		}
		else
		{
			bAllCircleEllipse = false;
			bAllPipe = false;
		}
	}

	// 监听 ShapeType 与 QuickPreset 变更，确保 Details 面板立刻重算隐藏与显露项
	IDetailLayoutBuilder* LayoutPtr = &DetailBuilder;
	auto BindForceRefresh = [LayoutPtr](const TSharedRef<IPropertyHandle>& PropHandle)
	{
		if (PropHandle->IsValidHandle())
		{
			PropHandle->SetOnPropertyValueChanged(FSimpleDelegate::CreateLambda([LayoutPtr]()
			{
				if (LayoutPtr)
				{
					LayoutPtr->ForceRefreshDetails();
				}
			}));
		}
	};

	BindForceRefresh(DetailBuilder.GetProperty(GET_MEMBER_NAME_CHECKED(ARVDVectorShapeActor, ShapeType)));
	BindForceRefresh(DetailBuilder.GetProperty(GET_MEMBER_NAME_CHECKED(ARVDVectorShapeActor, QuickPreset)));

	if (bAnyValidShape && bAllCircleEllipse)
	{
		// 圆形/椭圆形态不依赖样条线，隐藏 CenterSpline 属性行避免干扰
		DetailBuilder.HideProperty(GET_MEMBER_NAME_CHECKED(ARVDVectorShapeActor, CenterSpline));
		DetailBuilder.HideProperty(GET_MEMBER_NAME_CHECKED(ARVDVectorShapeActor, bUseSplineSampling));
	}

	if (bAnyValidShape && bAllPipe)
	{
		// 3D 管道无净面积概念，隐藏面积诊断字段
		DetailBuilder.HideProperty(GET_MEMBER_NAME_CHECKED(ARVDVectorShapeActor, LastAreaSquareMeters));
	}
}
