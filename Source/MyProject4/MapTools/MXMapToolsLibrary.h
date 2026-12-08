// MXMapToolsLibrary.h - editor helpers for building MX Apex venues headlessly (Python / commandlets).
//
// UE 5.8 Python cannot create a landscape with components (spawning ALandscape gives an empty proxy and
// LandscapeEditorSubsystem does not exist), so these wrap ALandscapeProxy::Import and friends.
// Everything that touches editor-only data is compiled under WITH_EDITOR; in a game build the functions
// are inert (return nullptr / false / empty).
//
// Python (editor or -run=pythonscript commandlet):
//   lib = unreal.MXMapToolsLibrary
//   info = lib.create_landscape_layer_info("Track", "/Game/Maps/ColoradoSprings_sharedassets")
//   land = lib.import_landscape_from_raw(world, "C:/.../h.r16", 4033, 4033,
//                                        unreal.Vector(0, 0, 3450.05), unreal.Vector(27.28, 27.28, 13.4768),
//                                        63, 2, material, [info], ["C:/.../track.r8"], "Landscape_ColoradoSprings")
//   ok, sx, sy = lib.export_landscape_heights(land, "C:/.../readback.r16")
//
// File layout (both the .r16 heights and the .r8 weights): row-major, X fastest; sample (x, y) is UE
// (Location.X + x * Scale.X, Location.Y + y * Scale.Y). Heights are little-endian u16 with the usual
// landscape mapping Zcm = Location.Z + (h - 32768) * Scale.Z / 128.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MXMapToolsLibrary.generated.h"

class ALandscape;
class ALandscapeProxy;
class ULandscapeLayerInfoObject;
class UMaterialInterface;
class UStaticMesh;

UCLASS()
class MYPROJECT4_API UMXMapToolsLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Editor only. Spawns an ALandscape in World (null = the editor world) and imports SizeX*SizeY u16 heights from
	 *  HeightR16Path, plus one optional u8 weightmap per LayerInfos[i] from LayerR8Paths[i] (same size and layout; an
	 *  empty path = the layer is registered but unpainted). (Size-1) must be a multiple of QuadsPerSection *
	 *  SectionsPerComponent, QuadsPerSection one of 7/15/31/63/127/255, SectionsPerComponent 1 or 2.
	 *  Returns the landscape or nullptr (reason in the log, category LogMXMapTools). */
	UFUNCTION(BlueprintCallable, Category = "MX|MapTools", meta = (DevelopmentOnly))
	static ALandscape* ImportLandscapeFromRaw(UWorld* World, const FString& HeightR16Path, int32 SizeX, int32 SizeY,
		FVector Location, FVector Scale, int32 QuadsPerSection, int32 SectionsPerComponent, UMaterialInterface* Material,
		const TArray<ULandscapeLayerInfoObject*>& LayerInfos, const TArray<FString>& LayerR8Paths, const FString& ActorLabel);

	/** Editor only. Creates (or returns the existing) ULandscapeLayerInfoObject asset <PackageFolder>/<LayerName>_LayerInfo.
	 *  The package is created dirty; save it (unreal.EditorAssetLibrary.save_loaded_asset) with the level. */
	UFUNCTION(BlueprintCallable, Category = "MX|MapTools", meta = (DevelopmentOnly))
	static ULandscapeLayerInfoObject* CreateLandscapeLayerInfo(FName LayerName, const FString& PackageFolder);

	/** Editor only. Writes the landscape's height samples (the base edit layer as the edit-data interface sees it) to
	 *  OutR16Path in the import layout above, so a script can diff it against the source file bit for bit. */
	UFUNCTION(BlueprintCallable, Category = "MX|MapTools", meta = (DevelopmentOnly))
	static bool ExportLandscapeHeights(ALandscape* Landscape, const FString& OutR16Path, int32& OutSizeX, int32& OutSizeY);

	/** World Z (cm) of the landscape's complex collision under each UE (X, Y) point in cm; NaN where there is none.
	 *  This is the surface a line trace (FMXLandscapeTerrain) would hit. */
	UFUNCTION(BlueprintCallable, Category = "MX|MapTools")
	static TArray<float> SampleLandscapeHeights(ALandscapeProxy* Landscape, const TArray<FVector2D>& PointsCm);

	/** Spawns an actor whose root is a HierarchicalInstancedStaticMeshComponent holding one instance per world-space
	 *  transform (scatter of shrubs / trees / props from data). Works headlessly - the editor's
	 *  InstancedFoliageActor.add_instances crashes in a -run=pythonscript commandlet (FoliageEdit needs the editor mode).
	 *  Cull distances in cm (0 = never). Returns the actor (saved with the level). */
	UFUNCTION(BlueprintCallable, Category = "MX|MapTools")
	static AActor* SpawnInstancedMeshActor(UWorld* World, UStaticMesh* Mesh, const TArray<FTransform>& Transforms,
		const FString& ActorLabel, int32 CullStartCm, int32 CullEndCm, bool bCastShadow);

	/** Editor only. Runs the landscape "Build" steps headlessly through ULandscapeSubsystem: the Nanite meshes of every
	 *  landscape whose bEnableNanite is set (set it first: landscape.set_editor_property("enable_nanite", True)) and/or the
	 *  grass maps (baked density maps, so a cooked game does not need grass.GrassMap.UseRuntimeGeneration). Grass maps
	 *  render the material on the GPU: run the commandlet with -AllowCommandletRendering (not -nullrhi). Save the level after. */
	UFUNCTION(BlueprintCallable, Category = "MX|MapTools", meta = (DevelopmentOnly))
	static bool BuildLandscapeData(UWorld* World, bool bNanite, bool bGrassMaps);
};
