// MXWildlifeManager.h - WORLD LIFE 11-12: wild animals in open country (Johnny via COORD: "put wild animals"; deer, coyotes, birds, pigs).
// Herds come from Data/WorldLife/<Map>_animals.json (Tools/worldlife/t04_animals.py: the kinds are data: mesh, clips, speeds, size, flee range).
// A herd within ActivateM of the player gets pooled AMXAnimal actors (<= MaxShown in all): kinematic, a capsule solid like a person
// (tags MXDynamicGround + MXMass:<kg>), one looping clip at a time (no anim blueprint). They graze / wander inside the herd, look up when you
// come near, and run (birds fly) from you when you are close or fast. Switch: UMXWorldLifeSubsystem::bWildlife (MXLife.Wildlife).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXWildlifeManager.generated.h"

class UMXWorldLifeSubsystem;
class UCapsuleComponent;
class USkeletalMeshComponent;
class USkeletalMesh;
class UAnimSequence;

UCLASS(NotPlaceable, Transient)
class MYPROJECT4_API AMXAnimal : public AActor
{
	GENERATED_BODY()
public:
	AMXAnimal();
	UPROPERTY(VisibleAnywhere, Category="MXv2|Wildlife") UCapsuleComponent* Capsule = nullptr;
	UPROPERTY(VisibleAnywhere, Category="MXv2|Wildlife") USkeletalMeshComponent* Mesh = nullptr;
};

UCLASS(NotPlaceable, Transient)
class MYPROJECT4_API AMXWildlifeManager : public AActor
{
	GENERATED_BODY()
public:
	AMXWildlifeManager();
	void Init(UMXWorldLifeSubsystem* InLife, const FString& Path);
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	FString StatsLine() const;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Wildlife") int32 NumHerds = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Wildlife") int32 NumHerdsNear = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Wildlife") int32 NumShown = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Wildlife") int32 NumFleeing = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Wildlife") int32 Scares = 0;     // herds that ran / flew from the player
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Wildlife") float TickMs = 0.0f;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXv2|Wildlife") FString LoadInfo;
	UFUNCTION(BlueprintCallable, Category="MXv2|Wildlife") TArray<AActor*> GetAnimalActors() const;
	// checks: the nearest herd's centre (world cm) and its kinds; -1 when none
	UFUNCTION(BlueprintCallable, Category="MXv2|Wildlife") int32 NearestHerd(FVector From, FVector& OutCentre) const;

private:
	struct FKind
	{
		FString Name;
		USkeletalMesh* Mesh = nullptr;
		TArray<UAnimSequence*> Idle;
		UAnimSequence* Alert = nullptr;
		UAnimSequence* Walk = nullptr;
		UAnimSequence* Run = nullptr;
		UAnimSequence* TakeOff = nullptr;
		float Scale = 1.0f, YawOff = -90.0f, RadiusCm = 30.0f, HalfHCm = 40.0f, WalkCms = 100.0f, RunCms = 1000.0f, FleeM = 30.0f;
		int32 Mass = 50;
		bool bSolid = true, bFlier = false;
	};
	enum class EState : uint8 { Idle, Walk, Alert, Flee, Fly, Gone };
	struct FLive
	{
		AMXAnimal* A = nullptr;
		int32 Kind = 0, Herd = 0;
		EState State = EState::Idle;
		FVector Pos = FVector::ZeroVector, Goal = FVector::ZeroVector;
		float Yaw = 0.0f, T = 0.0f, Phase = 0.0f;
		UAnimSequence* Playing = nullptr;
	};
	struct FHerd
	{
		FVector Centre = FVector::ZeroVector;   // z from the first ground trace
		float R = 1000.0f;
		TArray<int32> Kinds;
		bool bActive = false, bBad = false, bGrounded = false, bScared = false;
		TArray<int32> Live;   // indices into Lives
	};

	UPROPERTY(Transient) UMXWorldLifeSubsystem* Life = nullptr;
	UPROPERTY(Transient) TArray<AMXAnimal*> Pool;
	UPROPERTY(Transient) TArray<UObject*> Keep;   // the loaded meshes / clips (GC)
	TArray<FKind> Kinds;
	TArray<FHerd> Herds;
	TArray<FLive> Lives;
	float ActivateCm = 22000.0f;
	int32 MaxShown = 24;
	float HerdT = 0.0f;
	FVector PrevPlayer = FVector::ZeroVector;
	float PlayerSpeed = 0.0f;   // cm/s, from the position change (the bike pawn's velocity reads 0)
	bool bHavePrev = false;

	bool GroundAt(const FVector& At, float& OutZ) const;
	void Activate(int32 HerdIdx);
	void Deactivate(int32 HerdIdx);
	void Play(FLive& L, UAnimSequence* Clip, bool bLoop = true);
	void UpdateOne(FLive& L, float Dt, const FVector& Player);
	AMXAnimal* TakeFromPool();
};
