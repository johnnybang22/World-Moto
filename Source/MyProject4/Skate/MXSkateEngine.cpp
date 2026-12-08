// MXSkateEngine.cpp - VEHICLES 2026-11-12: see MXSkateEngine.h
#include "MXSkateEngine.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXBikeV2Component.h"
#include "../v2/MXSettingsComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UObjectIterator.h"

namespace MXSK
{
const TCHAR* const SkaterClass = TEXT("/Game/SkatingFramework/Blueprints/BP_Demo_Character.BP_Demo_Character_C");
}

static FAutoConsoleCommandWithWorld GMXSkateEnterCmd(TEXT("MXSkate.Enter"), TEXT("VEHICLES: on the Skate Engine skater now"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) { if (UMXSkateEngineSubsystem* S = W ? W->GetSubsystem<UMXSkateEngineSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("MXSkate enter: %s"), S->Enter() ? TEXT("ok") : *S->GetStatus()); }));
static FAutoConsoleCommandWithWorld GMXSkateExitCmd(TEXT("MXSkate.Exit"), TEXT("VEHICLES: off the Skate Engine skater, back to the bike pawn"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) { if (UMXSkateEngineSubsystem* S = W ? W->GetSubsystem<UMXSkateEngineSubsystem>() : nullptr) S->Exit(false); }));
static FAutoConsoleCommandWithWorld GMXSkateStatusCmd(TEXT("MXSkate.Status"), TEXT("VEHICLES: the Skate Engine skater's state"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) { if (UMXSkateEngineSubsystem* S = W ? W->GetSubsystem<UMXSkateEngineSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("MXSkate %s"), *S->GetStatus()); }));

bool UMXSkateEngineSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UMXSkateEngineSubsystem::GetStatId() const { RETURN_QUICK_DECLARE_CYCLE_STAT(UMXSkateEngineSubsystem, STATGROUP_Tickables); }

UMXVehicleComponent* UMXSkateEngineSubsystem::FindVehicle() const
{
	if (BikePawn.IsValid()) if (UMXVehicleComponent* VC = BikePawn->FindComponentByClass<UMXVehicleComponent>()) return VC;
	const UWorld* W = GetWorld();
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	if (const APawn* P = PC ? PC->GetPawn() : nullptr) if (UMXVehicleComponent* VC = P->FindComponentByClass<UMXVehicleComponent>()) return VC;
	for (TObjectIterator<UMXVehicleComponent> It; It; ++It) if (It->GetWorld() == W && !It->IsTemplate()) return *It;
	return nullptr;
}

bool UMXSkateEngineSubsystem::Enter()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	UMXVehicleComponent* VC = FindVehicle();
	APawn* Bike = VC ? Cast<APawn>(VC->GetOwner()) : nullptr;
	if (!PC || !Bike || Skater.IsValid()) return false;
	if (PC->GetPawn() != Bike) { Info = TEXT("not on the bike pawn (on foot / in a car)"); return false; }
	UClass* Cls = LoadClass<APawn>(nullptr, MXSK::SkaterClass);
	if (!Cls) { bFailed = true; Info = TEXT("the Skate Engine skater did not load (/Game/SkatingFramework missing?): our own board stays"); UE_LOG(LogTemp, Warning, TEXT("MXSkate %s"), *Info); return false; }
	const float Yaw = Bike->GetActorRotation().Yaw;
	FVector Loc = Bike->GetActorLocation();
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MXSkateEnter), false, Bike);
	if (W->LineTraceSingleByChannel(Hit, Loc + FVector(0, 0, 150), Loc - FVector(0, 0, 500), ECC_Visibility, Q)) Loc.Z = Hit.ImpactPoint.Z + 100.0;
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
	APawn* S = W->SpawnActor<APawn>(Cls, Loc, FRotator(0, Yaw, 0), SP);
	if (!S) { Info = TEXT("the skater did not spawn"); return false; }
	// the bike pawn parked where it stands: its sim stopped, hidden, no collision
	if (UMXBikeV2Component* B = Bike->FindComponentByClass<UMXBikeV2Component>()) B->SetComponentTickEnabled(false);
	Bike->SetActorHiddenInGame(true);
	Bike->SetActorEnableCollision(false);
	PC->Possess(S);
	PC->SetControlRotation(FRotator(-10.0f, Yaw, 0.0f));
	Skater = S; BikePawn = Bike;
	Info = TEXT("skating (the Skate Engine skater)");
	UE_LOG(LogTemp, Warning, TEXT("MXSkate: on the Skate Engine skater at %s"), *Loc.ToCompactString());
	return true;
}

void UMXSkateEngineSubsystem::Exit(bool bOpenMenu)
{
	UWorld* W = GetWorld();
	APawn* S = Skater.Get();
	APawn* Bike = BikePawn.Get();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	if (!S || !Bike) { Skater.Reset(); return; }
	const FVector Loc = S->GetActorLocation();
	const float Yaw = S->GetActorRotation().Yaw;
	Bike->SetActorLocationAndRotation(Loc + FVector(0, 0, 20), FRotator(0, Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
	Bike->SetActorHiddenInGame(false);
	Bike->SetActorEnableCollision(true);
	if (UMXBikeV2Component* B = Bike->FindComponentByClass<UMXBikeV2Component>()) { B->SetComponentTickEnabled(true); B->ResetBike(); }
	if (PC) { PC->Possess(Bike); PC->SetControlRotation(FRotator(-10.0f, Yaw, 0.0f)); }
	S->Destroy();
	// the skater's trick / combo HUD (its grind component adds it to the viewport): off with it
	// (by reflection: the module has no UMG dependency)
	for (TObjectIterator<UObject> It; It; ++It)
		if (It->GetClass()->GetName().Contains(TEXT("WB_Player_HUD")) && !It->IsTemplate() && It->GetWorld() == W)
			if (UFunction* F = It->FindFunction(TEXT("RemoveFromParent"))) It->ProcessEvent(F, nullptr);
	Skater.Reset();
	NoEnterUntil = W ? W->GetTimeSeconds() + 1.0 : 0.0;
	Info = TEXT("off the skater");
	UE_LOG(LogTemp, Warning, TEXT("MXSkate: off the Skate Engine skater%s"), bOpenMenu ? TEXT(" (the menu)") : TEXT(""));
	if (bOpenMenu) if (UMXSettingsComponent* M = Bike->FindComponentByClass<UMXSettingsComponent>()) M->OpenMenu();
}

void UMXSkateEngineSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->HasBegunPlay()) return;
	APlayerController* PC = W->GetFirstPlayerController();
	UMXVehicleComponent* VC = FindVehicle();
	if (!PC || !VC) return;
	const bool bWant = VC->bSkateEngine && !bFailed && VC->GetAppliedId() == TEXT("Skateboard");
	if (Skater.IsValid())
	{
		// Esc / Tab / Start = back to the bike pawn and the menu; vehicle 6 left (or the switch OFF) = off
		const bool bKey = PC->IsInputKeyDown(EKeys::Escape) || PC->IsInputKeyDown(EKeys::Tab) || PC->IsInputKeyDown(EKeys::Gamepad_Special_Right);
		const bool bEdge = bKey && !bPrevMenuKey;
		bPrevMenuKey = bKey;
		if (bEdge) Exit(true);
		else if (!bWant) Exit(false);
		else if (Skater->GetActorLocation().Z < -200000.0) Exit(false);   // fell out of the world
		return;
	}
	bPrevMenuKey = PC->IsInputKeyDown(EKeys::Escape) || PC->IsInputKeyDown(EKeys::Tab) || PC->IsInputKeyDown(EKeys::Gamepad_Special_Right);
	if (!bWant || W->GetTimeSeconds() < NoEnterUntil) return;
	const UMXSettingsComponent* M = VC->GetOwner()->FindComponentByClass<UMXSettingsComponent>();
	if (M && M->IsMenuOpen()) return;   // picking a vehicle: on the skater when the menu closes
	Enter();
}

FString UMXSkateEngineSubsystem::GetStatus() const
{
	const APawn* S = Skater.Get();
	return FString::Printf(TEXT("%s%s"), *Info, S ? *FString::Printf(TEXT(" | skater %s at %s, %.0f km/h"), *S->GetClass()->GetName(), *S->GetActorLocation().ToCompactString(), S->GetVelocity().Size() * 0.036) : TEXT(""));
}
