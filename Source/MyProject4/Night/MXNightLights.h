// MXNightLights.h - street lights and lit windows at night (ROADS/TOWN, 2026-11-11; COORD: "streetlights and lit house windows at night
// are yours: lamps on the town roads/highway that switch on at dusk (cheap: emissive + a capped number of real lights near the player)").
// Follows PRODUCTION's world clock (v2/MXClock.h, header only): Night 0 (day) .. 1 (night), 19:30 -> 20:30 up, 05:30 -> 06:30 down; with the
// GAME row "Day and night" OFF the clock sits at 13:00 so Night stays 0. Two parts:
//   1. a pool of real point lights (default 20, no shadows) that hops to the nearest street lamps round the player (data: Data/Town/MXWorld_lamps.txt,
//      r02_lanes_export.py, one 'x y z angle_deg' line a lamp, world m);
//   2. the scalar 'Night' in the material parameter collection /Game/OpenWorld/Kit/Night/MPC_OW_Night, read by the window glass material
//      (M_OW_NightGlass: some windows glow warm, picked per window) - built by ue/n01_night_assets.py.
// Switch: console mx.NightLights 1 (default) / 0 = nothing happens (day look at all hours), mx.NightLights.Lights N = the pool size.
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MXNightLights.generated.h"

class UPointLightComponent;
class UMaterialParameterCollection;
class USceneComponent;
class AActor;

UCLASS()
class MYPROJECT4_API UMXNightLights : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return false; }
	virtual void Deinitialize() override;

	float GetNight() const { return Night; }

private:
	void LoadLamps();
	void BuildPool(int32 Count);
	void Assign(const FVector& Around);

	TArray<FVector> Heads;                                  // lamp heads, world cm (UE axes)
	UPROPERTY(Transient) TObjectPtr<AActor> Holder;
	UPROPERTY(Transient) TObjectPtr<USceneComponent> HolderRoot;
	UPROPERTY(Transient) TArray<TObjectPtr<UPointLightComponent>> Pool;
	UPROPERTY(Transient) TObjectPtr<UMaterialParameterCollection> Mpc;
	float Night = 0.0f;
	float SetNight = -1.0f;
	float SinceAssign = 99.0f;
	bool bLoaded = false;
};
