// MXNpcCharacter.h - WORLD LIFE: a person who can be touched. The crowd's people are cheap pooled meshes (AMXCrowdManager); the few near the
// player (and the police officers who get out of their cars) are promoted to this: a real ACharacter with a capsule, character movement and
// RIDER RIG's shared UMXCombatComponent (punch / kick / grab / baton, health, ragdoll, get up, knocked down by cars). No AI controller and no
// navmesh: a small state machine steers it with AddMovementInput (bRunPhysicsWithNoController).
//   Civilian: walks / stands as it did in the crowd; watches the bike; bumped or hit -> gets angry (anger grows with each hit), punches back
//             within 1 m, chases a little; a weak or scared one runs away instead. Calms down after a while or when the attacker leaves.
//   Officer:  runs at its target and hits it with the baton (Attack Baton) until the target is down; AMXPoliceManager decides the rest.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "../v2/MXCombatComponent.h"   // RIDER RIG's shared COMBAT component (FMXHit, EMXAttack in the UFUNCTIONs below)
#include "MXNpcCharacter.generated.h"

class UMaterialInstanceDynamic;

UENUM()
enum class EMXNpcRole : uint8 { Civilian, Officer };

UENUM()
enum class EMXNpcMode : uint8 { Idle, Walk, Watch, Angry, Flee, Officer, Return };

UCLASS(Transient, NotBlueprintable)
class MYPROJECT4_API AMXNpcCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AMXNpcCharacter();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Npc") UMXCombatComponent* Combat = nullptr;
	UPROPERTY(Transient) UMaterialInstanceDynamic* Paint = nullptr;

	// set up for a role (pooled: called on every reuse). Seed picks the mesh / tint / temper.
	void Activate(EMXNpcRole InRole, const FVector& Where, float YawDeg, int32 Seed, const FLinearColor& Tint, bool bQuinn);
	void Deactivate();   // back to the pool: hidden, no collision, no tick
	bool IsActive() const { return bActive; }

	// the crowd / police give it things to do
	void SetWalkGoal(const FVector& Goal, float SpeedCmS);   // walk there (Walk mode); arriving -> Idle facing HomeYaw
	void SetHome(const FVector& P, float YawDeg) { Home = P; HomeYaw = YawDeg; }
	void SetTarget(AActor* InTarget) { Target = InTarget; TargetFrame = nullptr; TargetRider = nullptr; }
	// 11-10 (Johnny: "once he crashes they only beat up the MOTORCYCLE"): the bike's frame to swing at, the rider to keep clear of
	void SetTargetBike(USceneComponent* Frame, USceneComponent* Rider) { TargetFrame = Frame; TargetRider = Rider; }
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Npc") int32 BikeSwings = 0;   // baton swings at a crashed bike (tests)  // an officer's target (the player)
	void MakeAngryAt(AActor* Who, float Amount);

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Npc") EMXNpcRole NpcRole = EMXNpcRole::Civilian;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Npc") EMXNpcMode Mode = EMXNpcMode::Idle;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Npc") float Anger = 0.0f;   // 0..1+, fights over FightAt
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Npc") int32 HitsTaken = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Npc") int32 HitsLanded = 0;
	float Temper = 0.5f;        // 0 = runs from trouble, 1 = picks a fight
	float CalmT = 0.0f;         // seconds since the last provocation
	int32 CrowdIndex = INDEX_NONE;   // the pooled crowd person this one stands in for (AMXCrowdManager), -1 = an officer
	bool IsBusy() const;        // in a fight / down / fleeing: not to be demoted

	UFUNCTION() void HandleHit(const FMXHit& Hit);
	UFUNCTION() void HandleAttack(EMXAttack Kind);

private:
	void Steer(const FVector& To, float SpeedCmS, float Dt);
	void Face(const FVector& To, float Dt);
	TWeakObjectPtr<AActor> Target;
	TWeakObjectPtr<USceneComponent> TargetFrame, TargetRider;
	FVector Home = FVector::ZeroVector, Goal = FVector::ZeroVector;
	float HomeYaw = 0.0f, GoalSpeed = 130.0f, AttackCd = 0.0f, ModeT = 0.0f, BumpCd = 0.0f;
	bool bTaunted = false;   // squared up once (RIDER RIG's Taunt) in this fight / this arrest
	bool bActive = false;
};
