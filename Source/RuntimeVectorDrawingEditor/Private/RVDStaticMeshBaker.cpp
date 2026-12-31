// Copyright Epic Games, Inc. All Rights Reserved.

#include "RVDStaticMeshBaker.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "ProceduralMeshConversion.h"
#include "RVDPrimitivesComponent.h"
#include "RVDVectorShapeActor.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

UStaticMesh* URVDStaticMeshBaker::BakeShapeActorToStaticMesh(
	ARVDVectorShapeActor* SourceActor,
	const FString& TargetPackagePath,
	const bool bSavePackageToDisk,
	FString& OutError)
{
	OutError.Reset();

	if (!IsValid(SourceActor) || !IsValid(SourceActor->VectorMeshComp))
	{
		OutError = TEXT("源 ARVDVectorShapeActor 或其 VectorMeshComp 无效");
		return nullptr;
	}

	UProceduralMeshComponent* ProcMeshComp = SourceActor->VectorMeshComp->GetProceduralMeshComponent();
	if (!IsValid(ProcMeshComp) || ProcMeshComp->GetNumSections() <= 0)
	{
		OutError = TEXT("目标矢量图形尚无有效网格段，请先构建图形后再烘焙");
		return nullptr;
	}

	FMeshDescription MeshDesc = BuildMeshDescription(ProcMeshComp);
	if (MeshDesc.Polygons().Num() <= 0)
	{
		OutError = TEXT("转换得到的 FMeshDescription 三角面数为 0");
		return nullptr;
	}

	FString SafePkgPath = TargetPackagePath.TrimStartAndEnd();
	if (SafePkgPath.IsEmpty())
	{
		const FString CleanLabel = SourceActor->GetActorLabel().Replace(TEXT(" "), TEXT("_"));
		SafePkgPath = FString::Printf(TEXT("/Game/RVD_Baked/SM_%s"), CleanLabel.IsEmpty() ? TEXT("RVDShape") : *CleanLabel);
	}
	if (!SafePkgPath.StartsWith(TEXT("/")))
	{
		SafePkgPath = TEXT("/Game/RVD_Baked/") + SafePkgPath;
	}

	UPackage* Pkg = CreatePackage(*SafePkgPath);
	if (!Pkg)
	{
		OutError = FString::Printf(TEXT("无法创建目标资产包：%s"), *SafePkgPath);
		return nullptr;
	}
	Pkg->FullyLoad();

	const FName AssetName(*FPackageName::GetLongPackageAssetName(SafePkgPath));
	UStaticMesh* StaticMesh = FindObject<UStaticMesh>(Pkg, *AssetName.ToString());
	if (!StaticMesh)
	{
		StaticMesh = NewObject<UStaticMesh>(Pkg, AssetName, RF_Public | RF_Standalone);
	}
	else
	{
		StaticMesh->GetStaticMaterials().Reset();
	}

	StaticMesh->InitResources();
	StaticMesh->SetLightingGuid();

	// 严格保留完整精度 UV0/UV1（绝不让自动 LightmapUV 覆写 UV1 路径进度/拐点距离通道）
	FStaticMeshSourceModel& SrcModel = (StaticMesh->GetNumSourceModels() == 0)
		? StaticMesh->AddSourceModel()
		: StaticMesh->GetSourceModel(0);
	SrcModel.BuildSettings.bRecomputeNormals = false;
	SrcModel.BuildSettings.bRecomputeTangents = false;
	SrcModel.BuildSettings.bRemoveDegenerates = false;
	SrcModel.BuildSettings.bUseHighPrecisionTangentBasis = true;
	SrcModel.BuildSettings.bUseFullPrecisionUVs = true;
	SrcModel.BuildSettings.bGenerateLightmapUVs = false;

	// 建立 BuildMeshDescription 生成的 PolygonGroupMaterialSlotName 到持久化父材质的精确映射（剥离 Transient MID 防止存盘报错）
	TMap<FName, UMaterialInterface*> SlotNameToPersistentMat;
	const int32 NumSecs = ProcMeshComp->GetNumSections();
	for (int32 SecIdx = 0; SecIdx < NumSecs; ++SecIdx)
	{
		UMaterialInterface* RawMat = ProcMeshComp->GetMaterial(SecIdx);
		if (!RawMat)
		{
			RawMat = UMaterial::GetDefaultMaterial(MD_Surface);
		}
		const FName RawSlotName = RawMat->GetFName();
		UMaterialInterface* PersistentMat = RawMat;
		if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(RawMat))
		{
			PersistentMat = IsValid(MID->Parent) ? MID->Parent.Get() : UMaterial::GetDefaultMaterial(MD_Surface);
		}
		if (!IsValid(PersistentMat) || PersistentMat->HasAnyFlags(RF_Transient))
		{
			PersistentMat = UMaterial::GetDefaultMaterial(MD_Surface);
		}
		SlotNameToPersistentMat.FindOrAdd(RawSlotName) = PersistentMat;
	}

	// 按 MeshDesc 的 PolygonGroup 顺序精确对齐 StaticMaterials 槽名，确保多段条带/多边形围墙各段材质严格一一对应
	{
		FStaticMeshAttributes Attrs(MeshDesc);
		TPolygonGroupAttributesConstRef<FName> PGSlotNames = Attrs.GetPolygonGroupMaterialSlotNames();
		for (const FPolygonGroupID PGID : MeshDesc.PolygonGroups().GetElementIDs())
		{
			const FName SlotName = PGSlotNames[PGID];
			UMaterialInterface* const* FoundMat = SlotNameToPersistentMat.Find(SlotName);
			UMaterialInterface* FinalMat = (FoundMat && IsValid(*FoundMat)) ? *FoundMat : UMaterial::GetDefaultMaterial(MD_Surface);
			StaticMesh->GetStaticMaterials().Add(FStaticMaterial(FinalMat, SlotName, SlotName));
		}
	}

	StaticMesh->CreateMeshDescription(0, MoveTemp(MeshDesc));
	StaticMesh->CommitMeshDescription(0);

	StaticMesh->Build(false);
	StaticMesh->PostEditChange();
	StaticMesh->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(StaticMesh);

	if (bSavePackageToDisk)
	{
		const FString FileName = FPackageName::LongPackageNameToFilename(SafePkgPath, FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(FileName), true);

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Pkg, StaticMesh, *FileName, SaveArgs))
		{
			OutError = FString::Printf(TEXT("StaticMesh 已在内存构建，但保存磁盘失败：%s"), *FileName);
			return nullptr;
		}
	}

	return StaticMesh;
}
