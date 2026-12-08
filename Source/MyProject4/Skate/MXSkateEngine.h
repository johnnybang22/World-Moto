// MXSkateEngine.h - VEHICLES 2026-11-12: the EPIC SKATEBOARDING ENGINE (Fab, Let'sMakeSomeGames, Standard licence; Johnny: "can you add it to
// project 4"; "I didnt see skateboarding from the pack i bought yesterday when testing") as the game's skateboard.
// Its content lives at /Game/SkatingFramework (migrated as is: 773 packages - the skater, its board, anims, sounds, trick / combo HUD, the rail /
// ramp / manual-pad / gap actors). VEHICLE 6 "Skateboard" with UMXVehicleComponent::bSkateEngine (default ON) = its skater
// (BP_Demo_Character): when vehicle 6 is applied the bike pawn is parked (hidden, its sim stopped), the skater spawned where it stood and
// possessed; it brings its own input mapping, camera and trick HUD. Esc / Tab / Start while skating = back to the bike pawn where the skater
// is, the pause menu opened (pick another vehicle there; closing it on vehicle 6 = skating again). OFF = our own MXSkateSim board, as before.
// Console: MXSkate.Enter / MXSkate.Exit / MXSkate.Status.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MXSkateEngine.generated.h"

class UMXVehicleComponent;

UCLASS()
class MYPROJECT4_API UMXSkateEngineSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	UFUNCTION(BlueprintCallable, Category="MXv2|Skate") bool Enter();
	UFUNCTION(BlueprintCallable, Category="MXv2|Skate") void Exit(bool bOpenMenu);
	UFUNCTION(BlueprintPure, Category="MXv2|Skate") bool IsSkating() const { return Skater.IsValid(); }
	UFUNCTION(BlueprintPure, Category="MXv2|Skate") FString GetStatus() const;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Skate") FString Info;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	UMXVehicleComponent* FindVehicle() const;
	TWeakObjectPtr<APawn> Skater;
	TWeakObjectPtr<APawn> BikePawn;
	bool bPrevMenuKey = false;
	bool bFailed = false;          // the skater class did not load: our own board stays
	double NoEnterUntil = 0.0;
};
