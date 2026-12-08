// MXWalletCall.h - VEHICLES (2026-11-11): PRODUCTION's wallet (/Script/MyProject4.MXWalletSubsystem, a game-instance subsystem) called by
// reflection, so the AI racers / race events build and run before, after and without it. Every call returns false (and leaves OutRet)
// when there is no wallet, no such UFUNCTION or a parameter it does not have. Parameters by name: int32 / int64 / float / double / FName.
//   MXWallet::Call(World, TEXT("AwardHoleshot"), { MXWallet::Int(TEXT("Racers"), 6) });
//   int64 Ret = 0; MXWallet::Call(World, TEXT("SomeFunc"), { MXWallet::Name(TEXT("RaceId"), Id), MXWallet::Int(TEXT("Stake"), 500) }, &Ret);   // a return value (bool / int32 / int64)
//   (no betting against the AI: Johnny 11-11, "bets are between players" - PRODUCTION's player pot is for multiplayer)
#pragma once

#include "CoreMinimal.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "UObject/UnrealType.h"
#include <initializer_list>

namespace MXWallet
{
struct FArg { const TCHAR* Key = nullptr; int64 I = 0; double F = 0.0; FName N; };
inline FArg Int(const TCHAR* Key, int64 V) { FArg A; A.Key = Key; A.I = V; A.F = double(V); return A; }
inline FArg Real(const TCHAR* Key, double V) { FArg A; A.Key = Key; A.F = V; A.I = int64(V); return A; }
inline FArg Name(const TCHAR* Key, FName V) { FArg A; A.Key = Key; A.N = V; return A; }

inline UGameInstanceSubsystem* Get(const UWorld* W)
{
	UClass* C = FindObject<UClass>(nullptr, TEXT("/Script/MyProject4.MXWalletSubsystem"));
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	if (!C || !GI || !C->IsChildOf(UGameInstanceSubsystem::StaticClass())) return nullptr;
	return GI->GetSubsystemBase(C);
}

inline bool Has(const UWorld* W, const TCHAR* Func)
{
	UGameInstanceSubsystem* S = Get(W);
	return S && S->FindFunction(Func);
}

inline bool Call(const UWorld* W, const TCHAR* Func, std::initializer_list<FArg> Args, int64* OutRet = nullptr)
{
	UGameInstanceSubsystem* S = Get(W);
	UFunction* F = S ? S->FindFunction(Func) : nullptr;
	if (!F) return false;
	TArray<uint8> Buf;
	Buf.SetNumZeroed(FMath::Max<int32>(F->ParmsSize, 1));
	for (TFieldIterator<FProperty> It(F); It && It->HasAnyPropertyFlags(CPF_Parm); ++It) It->InitializeValue_InContainer(Buf.GetData());
	bool bOk = true;
	for (const FArg& A : Args)
	{
		FProperty* P = F->FindPropertyByName(FName(A.Key));
		if (!P) { bOk = false; break; }
		void* V = P->ContainerPtrToValuePtr<void>(Buf.GetData());
		if (FIntProperty* IP = CastField<FIntProperty>(P)) IP->SetPropertyValue(V, int32(A.I));
		else if (FInt64Property* LP = CastField<FInt64Property>(P)) LP->SetPropertyValue(V, A.I);
		else if (FFloatProperty* FP = CastField<FFloatProperty>(P)) FP->SetPropertyValue(V, float(A.F));
		else if (FDoubleProperty* DP = CastField<FDoubleProperty>(P)) DP->SetPropertyValue(V, A.F);
		else if (FNameProperty* NP = CastField<FNameProperty>(P)) NP->SetPropertyValue(V, A.N);
		else { bOk = false; break; }
	}
	if (bOk)
	{
		S->ProcessEvent(F, Buf.GetData());
		if (OutRet)
			if (FProperty* R = F->GetReturnProperty())
			{
				const void* V = R->ContainerPtrToValuePtr<void>(Buf.GetData());
				if (const FBoolProperty* B = CastField<FBoolProperty>(R)) *OutRet = B->GetPropertyValue(V) ? 1 : 0;
				else if (const FInt64Property* L = CastField<FInt64Property>(R)) *OutRet = L->GetPropertyValue(V);
				else if (const FIntProperty* I = CastField<FIntProperty>(R)) *OutRet = I->GetPropertyValue(V);
			}
	}
	for (TFieldIterator<FProperty> It(F); It && It->HasAnyPropertyFlags(CPF_Parm); ++It) It->DestroyValue_InContainer(Buf.GetData());
	return bOk;
}
}
