// MXDeliveryJobs.h - bike-parts delivery jobs (DRIVE, 2026-11-11; Johnny: "you can deliver bike parts like uber").
//
// The phone's Jobs app (PRODUCTION's IMXPhoneApp, v2/MXPhone.h): up to four offers at a time, each "pick up <part> at <shop> ->
// <a house / the venue pits / your shop>", paid by distance and time. A (Accept) takes one (one job at a time), X declines; the
// active job's row: A = waypoint, X = cancel. The waypoint (MXPhone::SetWaypoint) leads to the pick-up, then to the drop-off; arriving
// slowly within 10 m (12 m in a truck) does the hand-over by itself. Small parts go by bike, on foot or in a truck; BIG parts (wheels,
// an engine, a fork set...) need the pickup or the box van: a crate rides in the bed / box. Late = half pay. Pay goes to PRODUCTION's
// wallet (UMXWalletSubsystem::AddMoney, found by name at run time, so this builds without it); before the wallet exists it is kept and
// paid when it appears. Places: Data/Drive/<Map>_jobs.json (Tools/drive/d06_jobs.py). Switch: WORLD row "Delivery jobs" (UMXDriveSubsystem::bDeliveryJobs).
// Console: MXJobs.Status, MXJobs.Accept <n>, MXJobs.Cancel, MXJobs.Debug <pickup> <drop> <big 0/1> (an offer made and accepted now).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "../v2/MXPhone.h"
#include "MXJobMarker.h"
#include "MXDeliveryJobs.generated.h"

UCLASS()
class MYPROJECT4_API UMXDeliveryJobs : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	// the phone's Jobs tab (FJobsApp forwards IMXPhoneApp here; a plain C++ base on a UCLASS is kept out of UHT's way)
	FString GetBadge() const;
	void GetRows(TArray<FMXPhoneRow>& Out) const;
	void OnAction(FName RowId, int32 Button);

	bool Accept(int32 OfferIndex);
	void Cancel();
	bool Debug(int32 Pickup, int32 Drop, bool bBig);
	FString StatusLine() const;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXJobs") int32 JobsDone = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXJobs") int32 Earned = 0;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="MXJobs") int32 UnpaidToWallet = 0;   // kept until the wallet exists

private:
	struct FPlace { FString Name, Kind; FVector P = FVector::ZeroVector; };
	struct FOffer
	{
		FName Id;
		FString Item;
		bool bBig = false;
		int32 Pickup = 0, Drop = 0;
		int32 Pay = 0;
		float TimeS = 300.0f;
		float DistM = 0.0f;
		float AgeS = 0.0f;
	};
	bool LoadPlaces();
	void MakeOffer();
	bool PlayerAt(FVector& Out, bool& bInTruck, float& SpeedKmh) const;
	void Pay(int32 Amount, const FString& Why);
	void FlushToWallet();
	void SetCargo(bool bOn) const;
	FString TitleOf(const FOffer& O) const;
	// the glowing ring / column / off-screen arrow of the active job's current target (MXJobMarker.h), client-local
	void UpdateMarker(const FPlace& To, const FVector& At, float DistCm, bool bInsideCm);
	void HideMarkers();
	void SyncMarks();   // the minimap's marks (MXPhone::SetMark, PRODUCTION): offers = "job", the active job's "pickup" / "dropoff"
	UPROPERTY(Transient) AMXJobMarker* Marker = nullptr;
	TSharedPtr<FMXJobArrowData> ArrowData;
	TSharedPtr<SWidget> ArrowW;
	FName MarkerId;
	int32 MarkerPhase = -1;
	float GroundT = 0.0f;
	uint32 MarkHash = 0;

	struct FJobsApp : public IMXPhoneApp
	{
		UMXDeliveryJobs* Owner = nullptr;
		virtual FName GetAppId() const override { return TEXT("jobs"); }
		virtual FString GetAppName() const override { return TEXT("Jobs"); }
		virtual int32 GetAppOrder() const override { return 30; }
		virtual FString GetBadge(UWorld*) const override { return Owner ? Owner->GetBadge() : FString(); }
		virtual FString GetEmptyText() const override { return TEXT("No deliveries right now. Check back soon."); }
		virtual void GetRows(UWorld*, TArray<FMXPhoneRow>& Out) const override { if (Owner) Owner->GetRows(Out); }
		virtual void OnAction(UWorld*, FName RowId, int32 Button) override { if (Owner) Owner->OnAction(RowId, Button); }
	};
	FJobsApp App;
	TArray<FPlace> Pickups, Drops;
	TArray<FOffer> Offers;
	bool bLoaded = false, bHaveActive = false;
	FOffer Active;
	int32 Phase = 0;                  // 0 to the pick-up, 1 to the drop-off
	float TimeLeft = 0.0f;
	float OfferT = 3.0f, NotifyT = 0.0f, HintT = 0.0f;
	int32 Serial = 0;
	FString PayReason = TEXT("delivery");   // the wallet's reason for what is unpaid ("delivery: brake pads")
	FRandomStream Rng = FRandomStream(1108);
};
