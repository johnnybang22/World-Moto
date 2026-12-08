// MXProperty.cpp - a property the player can buy, see the header.
#include "MXProperty.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarMXMansion(TEXT("mx.Mansion"), 1,
	TEXT("1 (default): the mansion near home base is in the world, for sale. 0: it is hidden, with no collision (the old world)."));

AMXProperty::AMXProperty()
{
	PrimaryActorTick.bCanEverTick = false;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	Root->SetMobility(EComponentMobility::Static);
	House = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("House"));
	House->SetupAttachment(Root);
	House->SetMobility(EComponentMobility::Static);
	Fence = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("Fence"));
	Fence->SetupAttachment(Root);
	Fence->SetMobility(EComponentMobility::Static);
	Gate = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("Gate"));
	Gate->SetupAttachment(Root);
	Gate->SetMobility(EComponentMobility::Movable);           // hidden + no collision once owned
	SignBoard = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SignBoard"));
	SignBoard->SetupAttachment(Root);
	SignBoard->SetMobility(EComponentMobility::Static);
	SignText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("SignText"));
	SignText->SetupAttachment(Root);          // not the board: it is a scaled cube
	SignTextBack = CreateDefaultSubobject<UTextRenderComponent>(TEXT("SignTextBack"));
	SignTextBack->SetupAttachment(Root);
	for (UTextRenderComponent* T : { SignText.Get(), SignTextBack.Get() })
	{
		T->SetHorizontalAlignment(EHTA_Center);
		T->SetVerticalAlignment(EVRTA_TextCenter);
		T->SetWorldSize(32.0f);
		T->SetTextRenderColor(FColor(180, 20, 20));
		T->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	DisplayName = NSLOCTEXT("MXProperty", "Mansion", "Mansion");
}

FText AMXProperty::SignLine() const
{
	if (bOwned) return NSLOCTEXT("MXProperty", "Sold", "SOLD");
	return FText::Format(NSLOCTEXT("MXProperty", "ForSale", "FOR SALE\n${0}"), FText::AsNumber(Price));
}

void AMXProperty::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	SignText->SetText(SignLine());
	SignTextBack->SetText(SignLine());
}

void AMXProperty::BeginPlay()
{
	Super::BeginPlay();
	bEnabled = !(PropertyId == FName(TEXT("mansion")) && CVarMXMansion.GetValueOnGameThread() == 0);
	if (!bEnabled)
	{
		SetActorHiddenInGame(true);
		SetActorEnableCollision(false);
		return;
	}
	Apply();
}

void AMXProperty::SetOwned(bool bInOwned)
{
	if (bOwned == bInOwned) return;                         // the wallet re-applies saved ids every 0.5 s: no churn
	bOwned = bInOwned;
	Apply();
	OnOwnedChanged.Broadcast(this, bOwned);
}

void AMXProperty::Apply()
{
	if (!bEnabled) return;
	// the gate: closed and blocking while for sale, gone (open) once owned
	Gate->SetHiddenInGame(bOwned);
	Gate->SetCollisionEnabled(bOwned ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryAndPhysics);
	SignText->SetText(SignLine());
	SignTextBack->SetText(SignLine());
	SignText->SetTextRenderColor(bOwned ? FColor(20, 120, 30) : FColor(180, 20, 20));
	SignTextBack->SetTextRenderColor(bOwned ? FColor(20, 120, 30) : FColor(180, 20, 20));
}

FVector AMXProperty::GetBuyPoint() const
{
	return SignBoard ? SignBoard->GetComponentLocation() : GetActorLocation();
}

bool AMXProperty::IsForSale() const
{
	return bEnabled && !bOwned;
}

TArray<AMXProperty*> AMXProperty::GetAll(const UWorld* World)
{
	TArray<AMXProperty*> Out;
	if (!World) return Out;
	for (TActorIterator<AMXProperty> It(const_cast<UWorld*>(World)); It; ++It)
	{
		Out.Add(*It);
	}
	return Out;
}

static FAutoConsoleCommandWithWorldAndArgs GMXPropertySetOwned(TEXT("MXProperty.SetOwned"),
	TEXT("MXProperty.SetOwned <id> <0|1>: mark a property owned / for sale (a test; nothing is saved)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (Args.Num() < 2) return;
		for (AMXProperty* P : AMXProperty::GetAll(World))
		{
			if (P->PropertyId == FName(*Args[0])) P->SetOwned(FCString::Atoi(*Args[1]) != 0);
		}
	}));

static FAutoConsoleCommandWithWorld GMXPropertyList(TEXT("MXProperty.List"), TEXT("List the properties: id, price, owned, for sale, location."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		for (AMXProperty* P : AMXProperty::GetAll(World))
		{
			UE_LOG(LogTemp, Warning, TEXT("MXProperty %s price %d owned %d for_sale %d at %s"), *P->PropertyId.ToString(), P->Price,
				P->IsOwned() ? 1 : 0, P->IsForSale() ? 1 : 0, *P->GetActorLocation().ToString());
		}
	}));
