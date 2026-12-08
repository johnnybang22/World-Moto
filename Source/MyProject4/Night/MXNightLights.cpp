// MXNightLights.cpp - street lights and lit windows at night, see the header.
#include "MXNightLights.h"
#include "../v2/MXClock.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

static TAutoConsoleVariable<int32> CVarMXNightLights(TEXT("mx.NightLights"), 1,
	TEXT("1 (default): street lights and lit windows at night (follows the 'Day and night' setting). 0: off, the day look at all hours."));
static TAutoConsoleVariable<int32> CVarMXNightLightsPool(TEXT("mx.NightLights.Lights"), 20, TEXT("how many real point lights hop to the street lamps nearest the player"));

static const FName NightParam(TEXT("Night"));
static const TCHAR* MpcPath = TEXT("/Game/OpenWorld/Kit/Night/MPC_OW_Night.MPC_OW_Night");

static double Smooth(double A, double B, double X)
{
	const double T = FMath::Clamp((X - A) / (B - A), 0.0, 1.0);
	return T * T * (3.0 - 2.0 * T);
}

bool UMXNightLights::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* W = Cast<UWorld>(Outer);
	return W && W->IsGameWorld();
}

TStatId UMXNightLights::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMXNightLights, STATGROUP_Tickables);
}

void UMXNightLights::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	LoadLamps();
	Mpc = LoadObject<UMaterialParameterCollection>(nullptr, MpcPath);       // may be missing (the window part is then skipped)
}

void UMXNightLights::LoadLamps()
{
	Heads.Reset();
	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *(FPaths::ProjectDir() / TEXT("Data/Town/MXWorld_lamps.txt")));
	for (const FString& L : Lines)
	{
		TArray<FString> P;
		L.ParseIntoArrayWS(P);
		if (P.Num() < 4 || L.StartsWith(TEXT("#"))) continue;
		const double X = FCString::Atod(*P[0]), Y = FCString::Atod(*P[1]), Z = FCString::Atod(*P[2]), A = FMath::DegreesToRadians(FCString::Atod(*P[3]));
		// world m (x east, y north) -> UE cm; the lamp head is ~6.2 m up with its arm 1.4 m out towards the road
		Heads.Add(FVector(X * 100.0 + FMath::Cos(A) * 140.0, -Y * 100.0 - FMath::Sin(A) * 140.0, (Z + 6.2) * 100.0));
	}
	bLoaded = true;
}

void UMXNightLights::BuildPool(int32 Count)
{
	UWorld* W = GetWorld();
	if (!W || Count <= 0) return;
	if (!Holder)
	{
		FActorSpawnParameters SP;
		SP.ObjectFlags |= RF_Transient;
		Holder = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SP);
		if (!Holder) return;
		HolderRoot = NewObject<USceneComponent>(Holder, TEXT("Root"));
		Holder->SetRootComponent(HolderRoot);
		HolderRoot->SetMobility(EComponentMobility::Movable);
		HolderRoot->RegisterComponent();
	}
	while (Pool.Num() < Count)
	{
		UPointLightComponent* L = NewObject<UPointLightComponent>(Holder, *FString::Printf(TEXT("NightLamp_%d"), Pool.Num()));
		L->SetMobility(EComponentMobility::Movable);
		L->SetupAttachment(HolderRoot);
		L->SetIntensityUnits(ELightUnits::Candelas);
		L->SetIntensity(0.0f);
		L->SetAttenuationRadius(1500.0f);
		L->SetSourceRadius(15.0f);
		L->SetLightColor(FLinearColor(1.0f, 0.80f, 0.52f));
		L->SetCastShadows(false);
		L->bUseInverseSquaredFalloff = true;
		L->RegisterComponent();
		L->SetVisibility(false);
		Pool.Add(L);
	}
}

void UMXNightLights::Assign(const FVector& Around)
{
	// the K nearest lamp heads within 120 m (K = pool size): a plain selection pass over ~500 lamps
	const int32 K = Pool.Num();
	TArray<TPair<float, int32>> Best;
	Best.Reserve(K + 1);
	const float MaxD2 = 12000.0f * 12000.0f;
	auto Closer = [](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key < B.Key; };
	for (int32 i = 0; i < Heads.Num(); ++i)
	{
		const float D2 = float(FVector::DistSquared(Heads[i], Around));
		if (D2 > MaxD2) continue;
		if (Best.Num() < K)
		{
			Best.Emplace(D2, i);
			if (Best.Num() == K) Best.Sort(Closer);
		}
		else if (D2 < Best.Last().Key)
		{
			Best.Last() = TPair<float, int32>(D2, i);
			Best.Sort(Closer);
		}
	}
	for (int32 k = 0; k < K; ++k)
	{
		UPointLightComponent* L = Pool[k];
		if (!L) continue;
		if (k < Best.Num())
		{
			L->SetWorldLocation(Heads[Best[k].Value]);
			L->SetVisibility(true);
		}
		else L->SetVisibility(false);
	}
}

void UMXNightLights::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W) return;
	const bool bOn = CVarMXNightLights.GetValueOnGameThread() != 0;
	const double H = MXClock::Hours(W);
	const float N = bOn ? float(H >= 12.0 ? Smooth(19.5, 20.5, H) : 1.0 - Smooth(5.5, 6.5, H)) : 0.0f;
	Night = N;
	if (Mpc && FMath::Abs(N - SetNight) > 0.005f)
	{
		UKismetMaterialLibrary::SetScalarParameterValue(W, Mpc, NightParam, N);
		SetNight = N;
	}
	if (!bLoaded || Heads.Num() == 0) return;
	if (N < 0.02f)
	{
		if (Pool.Num() > 0 && Pool[0] && Pool[0]->IsVisible())
		{
			for (UPointLightComponent* L : Pool) if (L) L->SetVisibility(false);
		}
		return;
	}
	BuildPool(FMath::Clamp(CVarMXNightLightsPool.GetValueOnGameThread(), 0, 48));
	for (UPointLightComponent* L : Pool) if (L) L->SetIntensity(450.0f * N);
	SinceAssign += DeltaTime;
	if (SinceAssign < 0.4f) return;
	SinceAssign = 0.0f;
	const APlayerController* PC = W->GetFirstPlayerController();
	if (!PC) return;
	FVector Around = FVector::ZeroVector;
	if (PC->PlayerCameraManager) Around = PC->PlayerCameraManager->GetCameraLocation();
	else if (PC->GetPawn()) Around = PC->GetPawn()->GetActorLocation();
	Assign(Around);
}

void UMXNightLights::Deinitialize()
{
	if (Holder) Holder->Destroy();
	Holder = nullptr;
	HolderRoot = nullptr;
	Pool.Reset();
	Super::Deinitialize();
}
