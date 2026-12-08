// MXDeliveryJobs.cpp - see the header.
#include "MXDeliveryJobs.h"
#include "MXDriveSubsystem.h"
#include "MXDriveVehicle.h"
#include "../v2/MXBikeV2TestPawn.h"
#include "../v2/MXBikeV2Component.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "UObject/UnrealType.h"
#include "Engine/GameInstance.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Engine/GameViewportClient.h"
#include "Engine/UserInterfaceSettings.h"
#include "Widgets/Layout/SBox.h"
#include "Camera/PlayerCameraManager.h"

// PRODUCTION's MXPhone::SetMark / ClearMark / ClearMarks (the town minimap): they define MX_PHONE_HAS_MARKS 1 in MXPhone.h when it lands
#ifndef MX_PHONE_HAS_MARKS
#define MX_PHONE_HAS_MARKS 1   // PRODUCTION's MXPhone::SetMark landed 11-12 (FName Id)
#endif

namespace
{
const uint64 KeyJob = 0x4D58444A4F420001ull;
const TCHAR* const SmallItems[] = { TEXT("brake pads"), TEXT("a chain and sprockets"), TEXT("spark plugs"), TEXT("grips and levers"),
                                    TEXT("an air filter"), TEXT("a clutch kit"), TEXT("a piston kit"), TEXT("inner tubes") };
const TCHAR* const BigItems[] = { TEXT("2 wheels"), TEXT("an engine"), TEXT("a fork set"), TEXT("a crate of tyres"), TEXT("a rear shock"),
                                  TEXT("a bike stand and tools") };
FString Clock(float S) { S = FMath::Max(S, 0.0f); return FString::Printf(TEXT("%d:%02d"), int32(S) / 60, int32(S) % 60); }
}

bool UMXDeliveryJobs::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) return false;
	const UWorld* W = Cast<UWorld>(Outer);
	return W && (W->WorldType == EWorldType::Game || W->WorldType == EWorldType::PIE);
}

void UMXDeliveryJobs::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	App.Owner = this;
	MXPhone::RegisterApp(&App);
	Rng.Initialize(int32(FDateTime::Now().GetTicks() & 0x7FFFFFFF));
}

void UMXDeliveryJobs::Deinitialize()
{
	MXPhone::UnregisterApp(&App);
	if (bHaveActive) MXPhone::ClearWaypoint();
	HideMarkers();
	if (ArrowW.IsValid() && GetWorld() && GetWorld()->GetGameViewport()) GetWorld()->GetGameViewport()->RemoveViewportWidgetContent(ArrowW.ToSharedRef());
	ArrowW.Reset();
	ArrowData.Reset();
#if MX_PHONE_HAS_MARKS
	MXPhone::ClearMarks(TEXT("job")); MXPhone::ClearMarks(TEXT("pickup")); MXPhone::ClearMarks(TEXT("dropoff"));
#endif
	App.Owner = nullptr;
	Super::Deinitialize();
}

TStatId UMXDeliveryJobs::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMXDeliveryJobs, STATGROUP_Tickables);
}

bool UMXDeliveryJobs::LoadPlaces()
{
	bLoaded = true;
	const FString MapName = UWorld::RemovePIEPrefix(GetWorld()->GetMapName());
	FString Txt;
	const FString Name = FString::Printf(TEXT("%s_jobs.json"), *MapName);
	if (!FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectDir() / TEXT("Data/Drive") / Name))   // Data/Drive: outside Content (no editor auto-import)
	    && !FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectContentDir() / TEXT("Drive") / Name))) return false;
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Txt), Root) || !Root.IsValid()) return false;
	auto Read = [&](const TCHAR* Field, TArray<FPlace>& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (!Root->TryGetArrayField(Field, A)) return;
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FPlace P;
			O->TryGetStringField(TEXT("name"), P.Name);
			O->TryGetStringField(TEXT("kind"), P.Kind);
			const TArray<TSharedPtr<FJsonValue>>* C = nullptr;
			if (O->TryGetArrayField(TEXT("p"), C) && C->Num() >= 3) P.P = FVector((*C)[0]->AsNumber(), (*C)[1]->AsNumber(), (*C)[2]->AsNumber());
			Out.Add(P);
		}
	};
	Read(TEXT("pickups"), Pickups);
	Read(TEXT("drops"), Drops);
	UE_LOG(LogTemp, Log, TEXT("MXJobs: %d pick-ups, %d drop-offs on %s"), Pickups.Num(), Drops.Num(), *MapName);
	return Pickups.Num() > 0 && Drops.Num() > 0;
}

FString UMXDeliveryJobs::TitleOf(const FOffer& O) const
{
	const FString From = Pickups.IsValidIndex(O.Pickup) ? Pickups[O.Pickup].Name : FString(TEXT("?"));
	const FString To = Drops.IsValidIndex(O.Drop) ? Drops[O.Drop].Name : FString(TEXT("?"));
	return FString::Printf(TEXT("%s%s: %s -> %s"), O.bBig ? TEXT("[TRUCK] ") : TEXT(""), *O.Item, *From, *To);
}

void UMXDeliveryJobs::MakeOffer()
{
	if (Pickups.Num() == 0 || Drops.Num() == 0) return;
	FOffer O;
	O.bBig = Rng.FRand() < 0.35f;
	O.Item = O.bBig ? BigItems[Rng.RandRange(0, int32(UE_ARRAY_COUNT(BigItems)) - 1)] : SmallItems[Rng.RandRange(0, int32(UE_ARRAY_COUNT(SmallItems)) - 1)];
	O.Pickup = Rng.RandRange(0, Pickups.Num() - 1);
	// mostly houses in town, sometimes a venue's pits or your own shop
	const float R = Rng.FRand();
	TArray<int32> Pool;
	for (int32 I = 0; I < Drops.Num(); I++)
		if ((R < 0.7f && Drops[I].Kind == TEXT("house")) || (R >= 0.7f && R < 0.92f && Drops[I].Kind == TEXT("pit")) || (R >= 0.92f && Drops[I].Kind == TEXT("home")))
			Pool.Add(I);
	if (Pool.Num() == 0) for (int32 I = 0; I < Drops.Num(); I++) Pool.Add(I);
	O.Drop = Pool[Rng.RandRange(0, Pool.Num() - 1)];
	O.DistM = float(FVector::Dist2D(Pickups[O.Pickup].P, Drops[O.Drop].P) / 100.0);
	if (O.DistM < 150.0f) return;   // too close to be a job
	const float Raw = O.bBig ? 120.0f + 0.12f * O.DistM : 40.0f + 0.06f * O.DistM;
	O.Pay = FMath::RoundToInt(Raw / 5.0f) * 5;
	O.Id = FName(*FString::Printf(TEXT("job%d"), ++Serial));
	Offers.Add(O);
	if (NotifyT <= 0.0f && !MXPhone::IsOpen())
	{
		MXPhone::Notify(TEXT("jobs"), FString::Printf(TEXT("New delivery: %s  $%d"), *TitleOf(O), O.Pay));
		NotifyT = 90.0f;
	}
}

// where the player is (the truck when driving, else the possessed pawn) and whether in a truck / van
bool UMXDeliveryJobs::PlayerAt(FVector& Out, bool& bInTruck, float& SpeedKmh) const
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? UGameplayStatics::GetPlayerController(W, 0) : nullptr;
	APawn* P = PC ? PC->GetPawn() : nullptr;
	if (!P) return false;
	const UMXDriveSubsystem* D = W->GetSubsystem<UMXDriveSubsystem>();
	if (D && IsValid(D->Driving))
	{
		Out = D->Driving->GetActorLocation();
		bInTruck = true;
		SpeedKmh = FMath::Abs(D->Driving->GetSpeedKmh());
		return true;
	}
	Out = P->GetActorLocation();
	bInTruck = false;
	const UMXBikeV2Component* B = P->FindComponentByClass<UMXBikeV2Component>();
	SpeedKmh = B ? float(FMath::Abs(B->SpeedKph)) : float(P->GetVelocity().Size() * 0.036);
	return true;
}

void UMXDeliveryJobs::SetCargo(bool bOn) const
{
	if (const UMXDriveSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UMXDriveSubsystem>() : nullptr)
		if (IsValid(D->Driving)) D->Driving->SetCargo(bOn);
}

// PRODUCTION's wallet, by name (UMXWalletSubsystem::AddMoney(amount, reason)): whatever number and text types it takes
void UMXDeliveryJobs::FlushToWallet()
{
	if (UnpaidToWallet <= 0 || !GetWorld()) return;
	UClass* C = FindObject<UClass>(nullptr, TEXT("/Script/MyProject4.MXWalletSubsystem"));
	UObject* Target = nullptr;
	if (C && C->IsChildOf(UWorldSubsystem::StaticClass())) Target = GetWorld()->GetSubsystemBase(C);
	else if (C && C->IsChildOf(UGameInstanceSubsystem::StaticClass()) && GetWorld()->GetGameInstance()) Target = GetWorld()->GetGameInstance()->GetSubsystemBase(C);
	UFunction* F = Target ? Target->FindFunction(TEXT("AddMoney")) : nullptr;
	if (!F) return;
	TArray<uint8> Buf;
	Buf.SetNumZeroed(F->ParmsSize);
	bool bAmount = false;
	for (TFieldIterator<FProperty> It(F); It && (It->PropertyFlags & CPF_Parm); ++It)
	{
		FProperty* P = *It;
		void* At = P->ContainerPtrToValuePtr<void>(Buf.GetData());
		if (P->HasAnyPropertyFlags(CPF_ReturnParm)) continue;
		if (!bAmount)
		{
			if (FIntProperty* I = CastField<FIntProperty>(P)) { I->SetPropertyValue(At, UnpaidToWallet); bAmount = true; continue; }
			if (FInt64Property* I = CastField<FInt64Property>(P)) { I->SetPropertyValue(At, UnpaidToWallet); bAmount = true; continue; }
			if (FFloatProperty* D = CastField<FFloatProperty>(P)) { D->SetPropertyValue(At, float(UnpaidToWallet)); bAmount = true; continue; }
			if (FDoubleProperty* D = CastField<FDoubleProperty>(P)) { D->SetPropertyValue(At, double(UnpaidToWallet)); bAmount = true; continue; }
		}
		if (FStrProperty* S = CastField<FStrProperty>(P)) S->SetPropertyValue(At, PayReason);
		else if (FNameProperty* N = CastField<FNameProperty>(P)) N->SetPropertyValue(At, FName(*PayReason));
		else if (FTextProperty* T = CastField<FTextProperty>(P)) T->SetPropertyValue(At, FText::FromString(PayReason));
	}
	if (!bAmount) return;
	Target->ProcessEvent(F, Buf.GetData());
	for (TFieldIterator<FProperty> It(F); It && (It->PropertyFlags & CPF_Parm); ++It) It->DestroyValue_InContainer(Buf.GetData());
	UE_LOG(LogTemp, Log, TEXT("MXJobs: $%d to the wallet"), UnpaidToWallet);
	UnpaidToWallet = 0;
}

void UMXDeliveryJobs::Pay(int32 Amount, const FString& Why)
{
	Earned += Amount;
	PayReason = UnpaidToWallet > 0 ? FString(TEXT("deliveries")) : FString::Printf(TEXT("delivery: %s"), *Why);
	UnpaidToWallet += Amount;
	FlushToWallet();
	UE_LOG(LogTemp, Log, TEXT("MXJobs: paid $%d (%s)"), Amount, *Why);
}

bool UMXDeliveryJobs::Accept(int32 I)
{
	if (bHaveActive || !Offers.IsValidIndex(I)) return false;
	Active = Offers[I];
	Offers.RemoveAt(I);
	bHaveActive = true;
	Phase = 0;
	FVector At; bool bTruck = false; float Sp = 0.0f;
	const float ToPick = PlayerAt(At, bTruck, Sp) ? float(FVector::Dist2D(At, Pickups[Active.Pickup].P) / 100.0) : 1000.0f;
	TimeLeft = (ToPick + Active.DistM) / (Active.bBig ? 11.0f : 13.0f) * 1.8f + 90.0f;
	MXPhone::SetWaypoint(Pickups[Active.Pickup].P, FString::Printf(TEXT("Pick up: %s"), *Pickups[Active.Pickup].Name));
	UE_LOG(LogTemp, Log, TEXT("MXJobs: accepted %s ($%d, %s)"), *TitleOf(Active), Active.Pay, *Clock(TimeLeft));
	return true;
}

void UMXDeliveryJobs::Cancel()
{
	if (!bHaveActive) return;
	if (Phase == 1 && Active.bBig) SetCargo(false);
	bHaveActive = false;
	HideMarkers();
	MXPhone::ClearWaypoint();
	UE_LOG(LogTemp, Log, TEXT("MXJobs: cancelled"));
}

bool UMXDeliveryJobs::Debug(int32 Pickup, int32 Drop, bool bBig)
{
	if (!bLoaded) LoadPlaces();
	if (!Pickups.IsValidIndex(Pickup) || !Drops.IsValidIndex(Drop)) return false;
	Cancel();
	FOffer O;
	O.bBig = bBig;
	O.Item = bBig ? TEXT("2 wheels") : TEXT("brake pads");
	O.Pickup = Pickup;
	O.Drop = Drop;
	O.DistM = float(FVector::Dist2D(Pickups[Pickup].P, Drops[Drop].P) / 100.0);
	O.Pay = FMath::RoundToInt((bBig ? 120.0f + 0.12f * O.DistM : 40.0f + 0.06f * O.DistM) / 5.0f) * 5;
	O.Id = FName(*FString::Printf(TEXT("job%d"), ++Serial));
	Offers.Insert(O, 0);
	return Accept(0);
}

FString UMXDeliveryJobs::GetBadge() const
{
	if (!bHaveActive) return FString();
	const FPlace& To = Phase == 0 ? Pickups[Active.Pickup] : Drops[Active.Drop];
	return FString::Printf(TEXT("Delivery: %s %s  %s left"), Phase == 0 ? TEXT("pick up at") : TEXT("drop off at"), *To.Name, *Clock(TimeLeft));
}

void UMXDeliveryJobs::GetRows(TArray<FMXPhoneRow>& Out) const
{
	const FLinearColor Green(0.2f, 0.85f, 0.35f, 1.0f);
	if (bHaveActive)
	{
		FMXPhoneRow R;
		R.Id = TEXT("active");
		R.Title = FString::Printf(TEXT("NOW: %s"), *TitleOf(Active));
		const FPlace& To = Phase == 0 ? Pickups[Active.Pickup] : Drops[Active.Drop];
		R.Detail = FString::Printf(TEXT("%s %s  -  %s left%s"), Phase == 0 ? TEXT("pick up at") : TEXT("deliver to"), *To.Name, *Clock(TimeLeft),
		                           TimeLeft <= 0.0f ? TEXT(" (late: half pay)") : TEXT(""));
		R.Right = FString::Printf(TEXT("$%d"), Active.Pay);
		R.Action = TEXT("Waypoint");
		R.Action2 = TEXT("Cancel");
		R.Accent = Green;
		R.bHasLocation = true;
		R.Location = To.P;
		Out.Add(R);
	}
	for (const FOffer& O : Offers)
	{
		FMXPhoneRow R;
		R.Id = O.Id;
		R.Title = TitleOf(O);
		R.Detail = FString::Printf(TEXT("pick up: %s at %s  -  %.1f km%s"), *O.Item, *Pickups[O.Pickup].Name, O.DistM / 1000.0f,
		                           O.bBig ? TEXT("  -  needs the pickup or the van") : TEXT(""));
		R.Right = FString::Printf(TEXT("$%d"), O.Pay);
		R.Action = bHaveActive ? FString() : FString(TEXT("Accept"));
		R.Action2 = TEXT("Decline");
		R.bHasLocation = true;
		R.Location = Pickups[O.Pickup].P;
		Out.Add(R);
	}
}

void UMXDeliveryJobs::OnAction(FName RowId, int32 Button)
{
	if (RowId == TEXT("active"))
	{
		if (Button == 0 && bHaveActive)
		{
			const FPlace& To = Phase == 0 ? Pickups[Active.Pickup] : Drops[Active.Drop];
			MXPhone::SetWaypoint(To.P, FString::Printf(TEXT("%s: %s"), Phase == 0 ? TEXT("Pick up") : TEXT("Deliver"), *To.Name));
		}
		else if (Button == 1) Cancel();
		return;
	}
	const int32 I = Offers.IndexOfByPredicate([RowId](const FOffer& O) { return O.Id == RowId; });
	if (I == INDEX_NONE) return;
	if (Button == 0) Accept(I);
	else Offers.RemoveAt(I);
}

void UMXDeliveryJobs::Tick(float Dt)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(MXJobs);
	if (!GetWorld() || !UGameplayStatics::GetPlayerController(GetWorld(), 0)) return;
	if (!bLoaded) LoadPlaces();
	const UMXDriveSubsystem* DS = GetWorld()->GetSubsystem<UMXDriveSubsystem>();
	if (DS && !DS->bDeliveryJobs)
	{
		if (bHaveActive) Cancel();
		Offers.Reset();
		HideMarkers();
		SyncMarks();
		return;
	}
	if (UnpaidToWallet > 0) FlushToWallet();
	NotifyT -= Dt;
	// offers come and go
	for (FOffer& O : Offers) O.AgeS += Dt;
	Offers.RemoveAll([](const FOffer& O) { return O.AgeS > 240.0f; });
	if ((OfferT -= Dt) <= 0.0f)
	{
		OfferT = 20.0f;
		if (Offers.Num() < 4) MakeOffer();
	}
	SyncMarks();
	if (!bHaveActive) { HideMarkers(); return; }
	TimeLeft -= Dt;
	FVector At; bool bTruck = false; float Sp = 0.0f;
	if (!PlayerAt(At, bTruck, Sp)) return;
	const FPlace& To = Phase == 0 ? Pickups[Active.Pickup] : Drops[Active.Drop];
	const float D = float(FVector::Dist2D(At, To.P));
	const bool bThere = D < (bTruck ? 1200.0f : 1000.0f) && FMath::Abs(At.Z - To.P.Z) < 600.0f && Sp < 15.0f;
	UpdateMarker(To, At, D, D < 1100.0f && FMath::Abs(At.Z - To.P.Z) < 600.0f);
	HintT -= Dt;
	FString Line = FString::Printf(TEXT("DELIVERY  %s %s  %.1f km  %s%s"), Phase == 0 ? TEXT("pick up") : TEXT("deliver"),
	                               *(Phase == 0 ? Active.Item + TEXT(" at ") + To.Name : TEXT("to ") + To.Name), D / 100000.0f,
	                               *Clock(TimeLeft), TimeLeft <= 0.0f ? TEXT(" LATE") : TEXT(" left"));
	if (bThere && Active.bBig && !bTruck)
	{
		Line = FString::Printf(TEXT("DELIVERY  %s is too big for the bike: come back with the pickup or the van"), *Active.Item);
	}
	else if (bThere && Phase == 0)
	{
		Phase = 1;
		if (Active.bBig) SetCargo(true);
		MXPhone::SetWaypoint(Drops[Active.Drop].P, FString::Printf(TEXT("Deliver: %s"), *Drops[Active.Drop].Name));
		MXPhone::Notify(TEXT("jobs"), FString::Printf(TEXT("Picked up %s - deliver to %s"), *Active.Item, *Drops[Active.Drop].Name));
		UE_LOG(LogTemp, Log, TEXT("MXJobs: picked up %s at %s"), *Active.Item, *Pickups[Active.Pickup].Name);
	}
	else if (bThere && Phase == 1)
	{
		const bool bLate = TimeLeft <= 0.0f;
		const int32 Amount = bLate ? Active.Pay / 2 : Active.Pay;
		if (Active.bBig) SetCargo(false);
		bHaveActive = false;
		JobsDone++;
		HideMarkers();
		MXPhone::ClearWaypoint();
		MXPhone::Notify(TEXT("jobs"), FString::Printf(TEXT("Delivered %s to %s: +$%d%s"), *Active.Item, *Drops[Active.Drop].Name, Amount, bLate ? TEXT(" (late)") : TEXT("")));
		Pay(Amount, Active.Item);
		UE_LOG(LogTemp, Log, TEXT("MXJobs: delivered %s to %s, $%d%s"), *Active.Item, *Drops[Active.Drop].Name, Amount, bLate ? TEXT(" late") : TEXT(""));
		return;
	}
	if (GEngine) GEngine->AddOnScreenDebugMessage(KeyJob, 0.0f, FColor(120, 255, 140), Line);
}

// ---- the glowing ring, the light column and the off-screen arrow (MXJobMarker.h) -----------------------------------------------------------------
void UMXDeliveryJobs::HideMarkers()
{
	if (IsValid(Marker)) Marker->Destroy();
	Marker = nullptr;
	MarkerPhase = -1;
	MarkerId = NAME_None;
	if (ArrowData.IsValid()) ArrowData->bShow = false;
}

void UMXDeliveryJobs::UpdateMarker(const FPlace& To, const FVector& At, float DistCm, bool bInside)
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? UGameplayStatics::GetPlayerController(W, 0) : nullptr;
	const UMXDriveSubsystem* DS = W ? W->GetSubsystem<UMXDriveSubsystem>() : nullptr;
	if (!W || !PC || !DS || !DS->bJobMarkers) { HideMarkers(); return; }
	const FLinearColor Orange(1.0f, 0.55f, 0.06f), Green(0.10f, 1.0f, 0.55f);
	if (!IsValid(Marker) || MarkerId != Active.Id || MarkerPhase != Phase)
	{
		if (!IsValid(Marker))
		{
			FActorSpawnParameters SP;
			SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Marker = W->SpawnActor<AMXJobMarker>(AMXJobMarker::StaticClass(), FTransform(To.P), SP);   // not replicated: only this player sees it
		}
		if (!Marker) return;
		MarkerId = Active.Id;
		MarkerPhase = Phase;
		Marker->SetTarget(To.P, Phase == 0 ? Orange : Green, 1100.0f);
	}
	if ((GroundT -= W->GetDeltaSeconds()) <= 0.0f) { GroundT = 1.0f; Marker->TryGround(DistCm); }
	Marker->Refresh(DistCm, bInside, W->GetRealTimeSeconds());

	// the arrow at the screen's edge while the target is off screen (or behind the camera)
	if (!ArrowW.IsValid() && W->GetGameViewport())
	{
		ArrowData = MakeShared<FMXJobArrowData>();
		ArrowW = SNew(SBox).HAlign(HAlign_Fill).VAlign(VAlign_Fill)[ SNew(SMXJobArrow).Data(ArrowData) ];
		W->GetGameViewport()->AddViewportWidgetContent(ArrowW.ToSharedRef(), 6);
	}
	if (!ArrowData.IsValid()) return;
	int32 VX = 0, VY = 0;
	PC->GetViewportSize(VX, VY);
	if (VX <= 0 || VY <= 0) { ArrowData->bShow = false; return; }
	const float Dpi = FMath::Max(0.1f, GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(FIntPoint(VX, VY)));
	const FVector2f Size(float(VX) / Dpi, float(VY) / Dpi);
	const float Margin = 70.0f;
	const FVector Tgt = To.P + FVector(0, 0, 250.0f);
	FVector2D Scr;
	const bool bFront = PC->ProjectWorldLocationToScreen(Tgt, Scr, false);
	FVector2f Dir;
	if (bFront)
	{
		const FVector2f P(float(Scr.X) / Dpi, float(Scr.Y) / Dpi);
		if (P.X > Margin && P.X < Size.X - Margin && P.Y > Margin && P.Y < Size.Y - Margin) { ArrowData->bShow = false; return; }   // on screen: the ring is the marker
		Dir = P - Size * 0.5f;
	}
	else
	{
		const APlayerCameraManager* Cm = PC->PlayerCameraManager;
		const FVector Local = (Cm ? Cm->GetCameraRotation() : FRotator::ZeroRotator).UnrotateVector(Tgt - (Cm ? Cm->GetCameraLocation() : At));
		Dir = FVector2f(float(Local.Y), FMath::Abs(float(Local.X)) * 0.35f + 50.0f);   // behind you: down, toward the side it is on
	}
	Dir = Dir.GetSafeNormal();
	const float Hw = Size.X * 0.5f - Margin, Hh = Size.Y * 0.5f - Margin;
	const float T = FMath::Min(FMath::Abs(Dir.X) > 1e-4f ? Hw / FMath::Abs(Dir.X) : 1e9f, FMath::Abs(Dir.Y) > 1e-4f ? Hh / FMath::Abs(Dir.Y) : 1e9f);
	const float M = DistCm / 100.0f;
	ArrowData->bShow = true;
	ArrowData->Pos = Size * 0.5f + Dir * T;
	ArrowData->Angle = FMath::Atan2(Dir.Y, Dir.X);
	ArrowData->Color = Phase == 0 ? Orange : Green;
	ArrowData->Label = FString::Printf(TEXT("%s  %s"), Phase == 0 ? TEXT("PICK UP") : TEXT("DELIVER"),
	                                   M >= 1000.0f ? *FString::Printf(TEXT("%.1f km"), M / 1000.0f) : *FString::Printf(TEXT("%.0f m"), M));
}

// the town minimap's marks: every offer's pick-up = "job", the active job's current pick-up = "pickup", its drop-off = "dropoff"; cleared when taken, expired or done
void UMXDeliveryJobs::SyncMarks()
{
	uint32 H = bHaveActive ? GetTypeHash(Active.Id) * 31u + uint32(Phase) + 7u : 1u;
	for (const FOffer& O : Offers) H = H * 1664525u + GetTypeHash(O.Id);
	if (H == MarkHash) return;
	MarkHash = H;
#if MX_PHONE_HAS_MARKS
	MXPhone::ClearMarks(TEXT("job")); MXPhone::ClearMarks(TEXT("pickup")); MXPhone::ClearMarks(TEXT("dropoff"));
	for (const FOffer& O : Offers)
		if (Pickups.IsValidIndex(O.Pickup)) MXPhone::SetMark(O.Id, Pickups[O.Pickup].P, TitleOf(O) + FString::Printf(TEXT("  $%d"), O.Pay), TEXT("job"));
	if (bHaveActive)
	{
		if (Phase == 0 && Pickups.IsValidIndex(Active.Pickup))
			MXPhone::SetMark(FName(TEXT("pickup")), Pickups[Active.Pickup].P, TEXT("Pick up: ") + Active.Item + TEXT(" at ") + Pickups[Active.Pickup].Name, TEXT("pickup"));
		if (Drops.IsValidIndex(Active.Drop))
			MXPhone::SetMark(FName(TEXT("dropoff")), Drops[Active.Drop].P, TEXT("Deliver to ") + Drops[Active.Drop].Name, TEXT("dropoff"));
	}
#endif
}

FString UMXDeliveryJobs::StatusLine() const
{
	FString S = FString::Printf(TEXT("MXJobs: %d offers, done %d, earned $%d, unpaid to wallet $%d"), Offers.Num(), JobsDone, Earned, UnpaidToWallet);
	if (bHaveActive) S += FString::Printf(TEXT(" | active %s phase %d, %s left"), *TitleOf(Active), Phase, *Clock(TimeLeft));
	for (int32 I = 0; I < Offers.Num(); I++) S += FString::Printf(TEXT(" | %d: %s $%d"), I, *TitleOf(Offers[I]), Offers[I].Pay);
	if (IsValid(Marker))
	{
		const FVector L = Marker->GetActorLocation();
		S += FString::Printf(TEXT(" | marker (%.0f %.0f %.0f) grounded %d, arrow %d (%.0f %.0f) '%s'"), L.X, L.Y, L.Z, Marker->IsGrounded() ? 1 : 0,
		                     ArrowData.IsValid() && ArrowData->bShow ? 1 : 0, ArrowData.IsValid() ? ArrowData->Pos.X : 0.0f, ArrowData.IsValid() ? ArrowData->Pos.Y : 0.0f,
		                     ArrowData.IsValid() ? *ArrowData->Label : TEXT(""));
	}
	return S;
}

namespace
{
UMXDeliveryJobs* Jobs(UWorld* W) { return W ? W->GetSubsystem<UMXDeliveryJobs>() : nullptr; }
FAutoConsoleCommandWithWorldAndArgs CmdJStatus(TEXT("MXJobs.Status"), TEXT("Log the delivery jobs"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDeliveryJobs* J = Jobs(W)) UE_LOG(LogTemp, Warning, TEXT("%s"), *J->StatusLine()); }));
FAutoConsoleCommandWithWorldAndArgs CmdJAccept(TEXT("MXJobs.Accept"), TEXT("MXJobs.Accept <offer>: take an offer"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { if (UMXDeliveryJobs* J = Jobs(W)) J->Accept(A.Num() ? FCString::Atoi(*A[0]) : 0); }));
FAutoConsoleCommandWithWorldAndArgs CmdJCancel(TEXT("MXJobs.Cancel"), TEXT("Cancel the active delivery"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UMXDeliveryJobs* J = Jobs(W)) J->Cancel(); }));
FAutoConsoleCommandWithWorldAndArgs CmdJDebug(TEXT("MXJobs.Debug"), TEXT("MXJobs.Debug <pickup> <drop> <big 0/1>: make and accept that job"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{ if (UMXDeliveryJobs* J = Jobs(W)) J->Debug(A.Num() > 0 ? FCString::Atoi(*A[0]) : 0, A.Num() > 1 ? FCString::Atoi(*A[1]) : 0, A.Num() > 2 && FCString::Atoi(*A[2]) != 0); }));
FAutoConsoleCommandWithWorldAndArgs CmdJMarkers(TEXT("MXJobs.Markers"), TEXT("MXJobs.Markers 0|1: the glowing delivery ring / light column / off-screen arrow (default 1)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UMXDriveSubsystem* D = W ? W->GetSubsystem<UMXDriveSubsystem>() : nullptr)
		{
			if (A.Num()) D->bJobMarkers = FCString::Atoi(*A[0]) != 0;
			UE_LOG(LogTemp, Warning, TEXT("MXJobs.Markers %d"), D->bJobMarkers ? 1 : 0);
		}
	}));
}
