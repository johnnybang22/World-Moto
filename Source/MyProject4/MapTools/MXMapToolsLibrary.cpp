// MXMapToolsLibrary.cpp - see the header. Editor-only bodies are guarded by WITH_EDITOR.
#include "MXMapToolsLibrary.h"

#include "Landscape.h"
#include "LandscapeProxy.h"
#include "LandscapeInfo.h"
#include "LandscapeLayerInfoObject.h"
#include "LandscapeHeightfieldCollisionComponent.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "LandscapeSubsystem.h"
#include "LandscapeEditTypes.h"
#include "EngineUtils.h"

#if WITH_EDITOR
#include "Editor.h"
#include "LandscapeEdit.h"
#include "LandscapeUtils.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogMXMapTools, Log, All);

namespace
{
	bool MXLoadExact(const FString& Path, int64 ExpectedBytes, TArray<uint8>& Out)
	{
		if (!FFileHelper::LoadFileToArray(Out, *Path)) {
			UE_LOG(LogMXMapTools, Error, TEXT("cannot read '%s'"), *Path);
			return false;
		}
		if (int64(Out.Num()) != ExpectedBytes) {
			UE_LOG(LogMXMapTools, Error, TEXT("'%s' is %lld bytes, expected %lld"), *Path, int64(Out.Num()), ExpectedBytes);
			return false;
		}
		return true;
	}
}

ALandscape* UMXMapToolsLibrary::ImportLandscapeFromRaw(UWorld* World, const FString& HeightR16Path, int32 SizeX, int32 SizeY,
	FVector Location, FVector Scale, int32 QuadsPerSection, int32 SectionsPerComponent, UMaterialInterface* Material,
	const TArray<ULandscapeLayerInfoObject*>& LayerInfos, const TArray<FString>& LayerR8Paths, const FString& ActorLabel)
{
#if WITH_EDITOR
	if (!World && GEditor) World = GEditor->GetEditorWorldContext().World();
	if (!World) { UE_LOG(LogMXMapTools, Error, TEXT("ImportLandscapeFromRaw: no world")); return nullptr; }

	const bool bQuadsOk = QuadsPerSection == 7 || QuadsPerSection == 15 || QuadsPerSection == 31 || QuadsPerSection == 63
		|| QuadsPerSection == 127 || QuadsPerSection == 255;
	const int32 QuadsPerComponent = QuadsPerSection * SectionsPerComponent;
	if (!bQuadsOk || (SectionsPerComponent != 1 && SectionsPerComponent != 2) || SizeX < 2 || SizeY < 2
		|| (SizeX - 1) % QuadsPerComponent != 0 || (SizeY - 1) % QuadsPerComponent != 0) {
		UE_LOG(LogMXMapTools, Error, TEXT("ImportLandscapeFromRaw: %dx%d does not tile into %d-quad components (%d quads/section x %d)"),
			SizeX, SizeY, QuadsPerComponent, QuadsPerSection, SectionsPerComponent);
		return nullptr;
	}
	const int64 NumSamples = int64(SizeX) * int64(SizeY);

	TArray<uint8> Bytes;
	if (!MXLoadExact(HeightR16Path, NumSamples * 2, Bytes)) return nullptr;
	TArray<uint16> Heights;
	Heights.SetNumUninitialized(int32(NumSamples));
	FMemory::Memcpy(Heights.GetData(), Bytes.GetData(), NumSamples * 2);
	Bytes.Empty();

	TArray<FLandscapeImportLayerInfo> ImportLayers;
	for (int32 i = 0; i < LayerInfos.Num(); ++i) {
		ULandscapeLayerInfoObject* Info = LayerInfos[i];
		if (!Info) { UE_LOG(LogMXMapTools, Error, TEXT("ImportLandscapeFromRaw: LayerInfos[%d] is null"), i); return nullptr; }
		FLandscapeImportLayerInfo L(Info->GetLayerName());
		L.LayerInfo = Info;
		const FString R8 = LayerR8Paths.IsValidIndex(i) ? LayerR8Paths[i] : FString();
		if (!R8.IsEmpty()) {
			if (!MXLoadExact(R8, NumSamples, L.LayerData)) return nullptr;
			L.SourceFilePath = R8;
		}
		ImportLayers.Add(MoveTemp(L));
	}

	TMap<FGuid, TArray<uint16>> HeightPerEditLayer;
	HeightPerEditLayer.Add(FGuid(), MoveTemp(Heights));        // FGuid() = the default (base) edit layer
	TMap<FGuid, TArray<FLandscapeImportLayerInfo>> WeightsPerEditLayer;
	WeightsPerEditLayer.Add(FGuid(), MoveTemp(ImportLayers));

	FActorSpawnParameters Params;
	Params.bNoFail = true;
	ALandscape* Land = World->SpawnActor<ALandscape>(Location, FRotator::ZeroRotator, Params);
	if (!Land) { UE_LOG(LogMXMapTools, Error, TEXT("ImportLandscapeFromRaw: spawn failed")); return nullptr; }
	if (Material) Land->LandscapeMaterial = Material;
	Land->SetActorRelativeScale3D(Scale);

	Land->Import(FGuid::NewGuid(), 0, 0, SizeX - 1, SizeY - 1, SectionsPerComponent, QuadsPerSection,
		HeightPerEditLayer, *HeightR16Path, WeightsPerEditLayer, ELandscapeImportAlphamapType::Additive,
		TArrayView<const FLandscapeLayer>());

	// Same follow-up as the editor's "Create" button: register every layer info (also the unpainted ones).
	for (ULandscapeLayerInfoObject* Info : LayerInfos) {
		if (Info && !Land->HasTargetLayer(Info)) {
			Land->AddTargetLayer(Info->GetLayerName(), FLandscapeTargetLayerSettings(Info), false);
		}
	}
	if (ULandscapeInfo* LInfo = Land->GetLandscapeInfo()) {
		LInfo->UpdateLayerInfoMap(Land);
	}
	if (!ActorLabel.IsEmpty()) Land->SetActorLabel(ActorLabel);
	Land->MarkPackageDirty();
	UE_LOG(LogMXMapTools, Log, TEXT("ImportLandscapeFromRaw: %dx%d, %d components, %d layers, at %s scale %s"),
		SizeX, SizeY, Land->LandscapeComponents.Num(), LayerInfos.Num(), *Location.ToString(), *Scale.ToString());
	return Land;
#else
	return nullptr;
#endif
}

ULandscapeLayerInfoObject* UMXMapToolsLibrary::CreateLandscapeLayerInfo(FName LayerName, const FString& PackageFolder)
{
#if WITH_EDITOR
	FString Folder = PackageFolder;
	Folder.RemoveFromEnd(TEXT("/"));
	const FString AssetName = LayerName.ToString() + TEXT("_LayerInfo");
	const FString PackageName = Folder + TEXT("/") + AssetName;
	if (ULandscapeLayerInfoObject* Existing = LoadObject<ULandscapeLayerInfoObject>(nullptr, *(PackageName + TEXT(".") + AssetName),
		nullptr, LOAD_NoWarn | LOAD_Quiet)) {
		return Existing;
	}
	ULandscapeLayerInfoObject* Info = UE::Landscape::CreateTargetLayerInfo(LayerName, Folder, AssetName);
	if (!Info) UE_LOG(LogMXMapTools, Error, TEXT("CreateLandscapeLayerInfo: failed for %s in %s"), *LayerName.ToString(), *Folder);
	return Info;
#else
	return nullptr;
#endif
}

bool UMXMapToolsLibrary::ExportLandscapeHeights(ALandscape* Landscape, const FString& OutR16Path, int32& OutSizeX, int32& OutSizeY)
{
	OutSizeX = OutSizeY = 0;
#if WITH_EDITOR
	ULandscapeInfo* Info = Landscape ? Landscape->GetLandscapeInfo() : nullptr;
	int32 MinX = 0, MinY = 0, MaxX = 0, MaxY = 0;
	if (!Info || !Info->GetLandscapeExtent(MinX, MinY, MaxX, MaxY)) {
		UE_LOG(LogMXMapTools, Error, TEXT("ExportLandscapeHeights: no landscape info / extent"));
		return false;
	}
	OutSizeX = MaxX - MinX + 1;
	OutSizeY = MaxY - MinY + 1;
	TArray<uint16> Data;
	Data.SetNumZeroed(OutSizeX * OutSizeY);
	{
		FLandscapeEditDataInterface Edit(Info, false);
		Edit.GetHeightDataFast(MinX, MinY, MaxX, MaxY, Data.GetData(), 0);
	}
	return FFileHelper::SaveArrayToFile(TArrayView<const uint8>(reinterpret_cast<const uint8*>(Data.GetData()), Data.Num() * 2), *OutR16Path);
#else
	return false;
#endif
}

TArray<float> UMXMapToolsLibrary::SampleLandscapeHeights(ALandscapeProxy* Landscape, const TArray<FVector2D>& PointsCm)
{
	TArray<float> Out;
	Out.Reserve(PointsCm.Num());
	for (const FVector2D& P : PointsCm) {
		TOptional<float> H = Landscape ? Landscape->GetHeightAtLocation(FVector(P.X, P.Y, 0.0), EHeightfieldSource::Complex) : TOptional<float>();
		Out.Add(H.IsSet() ? H.GetValue() : NAN);
	}
	return Out;
}

AActor* UMXMapToolsLibrary::SpawnInstancedMeshActor(UWorld* World, UStaticMesh* Mesh, const TArray<FTransform>& Transforms,
	const FString& ActorLabel, int32 CullStartCm, int32 CullEndCm, bool bCastShadow)
{
#if WITH_EDITOR
	if (!World && GEditor) World = GEditor->GetEditorWorldContext().World();
#endif
	if (!World || !Mesh) { UE_LOG(LogMXMapTools, Error, TEXT("SpawnInstancedMeshActor: no world or mesh")); return nullptr; }
	FActorSpawnParameters Params;
	Params.bNoFail = true;
	AActor* A = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	UHierarchicalInstancedStaticMeshComponent* H = NewObject<UHierarchicalInstancedStaticMeshComponent>(A, TEXT("Instances"), RF_Transactional);
	H->SetStaticMesh(Mesh);
	H->SetMobility(EComponentMobility::Static);
	H->SetCullDistances(CullStartCm, CullEndCm);
	H->SetCastShadow(bCastShadow);
	A->SetRootComponent(H);
	A->AddInstanceComponent(H);
	H->RegisterComponent();
	H->AddInstances(Transforms, false, true);
#if WITH_EDITOR
	if (!ActorLabel.IsEmpty()) A->SetActorLabel(ActorLabel);
#endif
	A->MarkPackageDirty();
	UE_LOG(LogMXMapTools, Log, TEXT("SpawnInstancedMeshActor: %s x %d"), *Mesh->GetName(), H->GetInstanceCount());
	return A;
}

bool UMXMapToolsLibrary::BuildLandscapeData(UWorld* World, bool bNanite, bool bGrassMaps)
{
#if WITH_EDITOR
	if (!World && GEditor) World = GEditor->GetEditorWorldContext().World();
	ULandscapeSubsystem* Sub = World ? World->GetSubsystem<ULandscapeSubsystem>() : nullptr;
	if (!Sub) { UE_LOG(LogMXMapTools, Error, TEXT("BuildLandscapeData: no landscape subsystem")); return false; }
	using namespace UE::Landscape;
	if (bNanite) {
		TArray<ALandscapeProxy*> Proxies;
		for (TActorIterator<ALandscapeProxy> It(World); It; ++It) Proxies.Add(*It);
		Sub->BuildNanite(EBuildFlags::ForceRebuild | EBuildFlags::WriteFinalLog, Proxies);
		int32 UpToDate = 0;
		for (ALandscapeProxy* P : Proxies) UpToDate += P->IsNaniteMeshUpToDate() ? 1 : 0;
		UE_LOG(LogMXMapTools, Log, TEXT("BuildLandscapeData: Nanite built for %d proxies, %d up to date"), Proxies.Num(), UpToDate);
	}
	if (bGrassMaps) {
		Sub->BuildGrassMaps(EBuildFlags::WriteFinalLog);
		UE_LOG(LogMXMapTools, Log, TEXT("BuildLandscapeData: grass maps built"));
	}
	return true;
#else
	return false;
#endif
}
