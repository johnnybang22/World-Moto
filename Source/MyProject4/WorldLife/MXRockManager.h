// MXRockManager.h - WORLD LIFE rocks (Johnny 2026-11-10: "can we throw rocks at riders?"). A pool of small rocks: a few lying on the
// ground near the player, one picked up into the hand and thrown through RIDER RIG's Attack(EMXAttack::Throw) on the player's
// UMXCombatComponent (OnThrowGrab -> PickUpNearestRock, OnThrowRelease -> ReleaseRock; the contract agreed 11-10), flying ones that hit
// people (an FMXHit to their COMBAT component: they react, fight back, the police hear about it) and stay where they land as pickups.
// Each rock is a physics sphere (6.5 cm, 1 kg, CCD) with the kit's Rock_1 mesh on it. Switch: UMXWorldLifeSubsystem::bRocks.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXRockManager.generated.h"

class USphereComponent;
class UStaticMeshComponent;
class UMXCombatComponent;
class UMXWorldLifeSubsystem;

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXRockManager : public AActor
{
	GENERATED_BODY()

public:
	AMXRockManager();
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	void Init(UMXWorldLifeSubsystem* InOwner);

	// bound to the player's combat component (RIDER RIG's throw events); scripts may call them too
	UFUNCTION(BlueprintCallable, Category="MXv2|Rocks") void PickUpNearestRock(AActor* Thrower);
	UFUNCTION(BlueprintCallable, Category="MXv2|Rocks") void ReleaseRock(FVector Dir, float SpeedCmS, AActor* AimTarget);
	UFUNCTION() void OnRockHit(UPrimitiveComponent* HitComp, AActor* Other, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	// read-outs (the HUD's debug line, tests)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") int32 NumOnGround = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") int32 Grabs = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") int32 Throws = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") int32 Hits = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") FString LastHit;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") bool bHolding = false;
	UFUNCTION(BlueprintPure, Category="MXv2|Rocks") FVector GetLastRockLocation() const;
	FString StatsLine() const;
	// 11-11 Johnny: AIM. While aiming (RIDER RIG's IsAimingThrow when it lands; until then: a rock in the hand) the screen centre's hit
	// (a trace from the camera, 60 m) is the aim point; a crosshair is drawn there; the release launches the rock from the hand on a low
	// ballistic arc to it (a moving person: led). Switch UMXWorldLifeSubsystem::bRockAim (OFF = RIDER RIG's cone aim, 11-10).
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") bool bAiming = false;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") bool bAimOnPerson = false;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") FVector AimPoint = FVector::ZeroVector;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") float LastLaunchPitchDeg = 0.0f;   // the last aimed throw's arc
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Rocks") int32 AimedThrows = 0;
	void DrawCrosshair(class UCanvas* Canvas, float S) const;

private:
	enum class ERockState : uint8 { Free, Ground, Held, Flying };
	struct FRock
	{
		USphereComponent* Body = nullptr;
		UStaticMeshComponent* Mesh = nullptr;
		ERockState State = ERockState::Free;
		float T = 0.0f;                       // seconds in this state
		TWeakObjectPtr<AActor> Thrower;
		bool bScored = false;                 // this throw already hurt someone
	};
	UPROPERTY(Transient) TArray<USphereComponent*> Bodies;   // keeps the pool referenced
	TArray<FRock> Rocks;
	TWeakObjectPtr<UMXWorldLifeSubsystem> Owner;
	TWeakObjectPtr<UMXCombatComponent> Bound;
	TWeakObjectPtr<AActor> BoundOwner;
	int32 HeldIdx = INDEX_NONE;
	int32 LastIdx = INDEX_NONE;
	float ScatterT = 0.0f;
	FRandomStream Rand;
	void BindPlayer();
	void UpdateAim();
	TWeakObjectPtr<AActor> AimActor;
	void Scatter(const FVector& Around);
	void SetState(int32 I, ERockState S);
	int32 TakeFree();
	bool GroundAt(const FVector& P, FVector& Out) const;
};
