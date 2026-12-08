// MXProperty.h - a property the player can buy (ROADS/TOWN, 2026-11-11). Johnny: "mansion can go near the main house. and when
// you get enough money you can buy it". The actor holds the building (House), a perimeter fence (Fence, always blocking), a driveway
// gate (Gate: closed and blocking until owned) and a sign by the drive ("FOR SALE $<price>" -> "SOLD").
// No money logic here: PRODUCTION's money system finds properties (AMXProperty::GetAll), shows its Buy prompt near GetBuyPoint(),
// spends the price, saves the owned ids and calls SetOwned(true) (also after loading a save). OnOwnedChanged fires on every change.
// Placed by Tools/openworld/town/ue/m01_mansion.py in MXWorld_Home. Switch: console mx.Mansion 1 (default) / 0 = the mansion property
// is hidden with no collision (the old world). Console: MXProperty.List, MXProperty.SetOwned <id> <0|1> (tests; nothing is saved).
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MXProperty.generated.h"

class UStaticMeshComponent;
class UInstancedStaticMeshComponent;
class UTextRenderComponent;

DECLARE_MULTICAST_DELEGATE_TwoParams(FMXPropertyOwnedChanged, class AMXProperty*, bool);

UCLASS()
class MYPROJECT4_API AMXProperty : public AActor
{
	GENERATED_BODY()
public:
	AMXProperty();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MX Property") FName PropertyId = TEXT("mansion");
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MX Property") FText DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MX Property") int32 Price = 250000;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "MX Property") float BuyRadius = 600.0f;          // cm, round the sign

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MX Property") TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MX Property") TObjectPtr<UStaticMeshComponent> House;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MX Property") TObjectPtr<UInstancedStaticMeshComponent> Fence;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MX Property") TObjectPtr<UInstancedStaticMeshComponent> Gate;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MX Property") TObjectPtr<UStaticMeshComponent> SignBoard;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MX Property") TObjectPtr<UTextRenderComponent> SignText;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MX Property") TObjectPtr<UTextRenderComponent> SignTextBack;

	UFUNCTION(BlueprintCallable, Category = "MX Property") void SetOwned(bool bInOwned);
	UFUNCTION(BlueprintPure, Category = "MX Property") bool IsOwned() const { return bOwned; }
	UFUNCTION(BlueprintPure, Category = "MX Property") FText GetDisplayName() const { return DisplayName; }
	UFUNCTION(BlueprintPure, Category = "MX Property") FVector GetBuyPoint() const;
	// false when switched off (mx.Mansion 0) or already owned
	UFUNCTION(BlueprintPure, Category = "MX Property") bool IsForSale() const;

	static TArray<AMXProperty*> GetAll(const UWorld* World);
	FMXPropertyOwnedChanged OnOwnedChanged;

protected:
	virtual void BeginPlay() override;
	virtual void OnConstruction(const FTransform& Transform) override;

private:
	bool bOwned = false;
	bool bEnabled = true;
	void Apply();
	FText SignLine() const;
};
