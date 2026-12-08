// MXAIRidersSubsystem.cpp - VEHICLES AI RIDERS (2026-11-11): the map's AI riders (see the header).
#include "MXAIRidersSubsystem.h"
#include "../v2/MXVehicleComponent.h"
#include "../v2/MXBikeV2Component.h"
#include "../v2/MXTrackLayout.h"
#include "../v2/MXTimingComponent.h"
#include "MXWalletCall.h"
#include "MXLeaderboard.h"
#include "MXRaceEvents.h"
#include "MXVenueRiders.h"
#include "Engine/GameInstance.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Components/SplineComponent.h"
#include "EngineUtils.h"
#include "Async/Async.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "UObject/UObjectIterator.h"

namespace MXAIRSub
{
const TCHAR* const ReplayDir = TEXT("F:/MXApex/Replays");   // the in-game ride recorder's files
const TCHAR* const GhostDir = TEXT("F:/MXApex/Ghosts");     // Johnny's MX Bikes laps made into rides (Tools/vehicles/ue/ghost_record.py)
constexpr int32 MaxFiles = 8;                  // read at once
constexpr int64 MaxBytes = int64(400) << 20;   // rides kept
constexpr int32 EnoughStretches = 24;          // stop reading more files
const TCHAR* const NoRideList = TEXT("MXAI_noride.txt");   // Saved/: files with no riding stretch (skipped next time)
FCriticalSection NoRideLock;
constexpr int32 MaxRiders = 16;
constexpr int32 Looks[4] = { 0, 1, 2, 3 };   // AK, YZ250F, CRF450F, MX250X (the roster's MX bikes)
constexpr double PoseNearCm = 25000.0;        // within 250 m of the camera the rider is posed every frame, beyond every 4th
}

static FAutoConsoleCommandWithWorld GMXAIStatusCmd(TEXT("MXAI.Status"), TEXT("VEHICLES AI riders: the riders, what they ride, ms"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		if (UMXAIRidersSubsystem* S = W ? W->GetSubsystem<UMXAIRidersSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("MXAI %s"), *S->GetStatus());
	}));
static FAutoConsoleCommandWithWorld GMXAIRaceFinishCmd(TEXT("MXAI.RaceFinish"), TEXT("VEHICLES AI racers: the player's race finish now (the position, the wallet)"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		if (UMXAIRidersSubsystem* S = W ? W->GetSubsystem<UMXAIRidersSubsystem>() : nullptr) UE_LOG(LogTemp, Warning, TEXT("MXAI race finish (console): P%d"), S->DebugFinishRace());
	}));
static FAutoConsoleCommandWithWorld GMXAIReloadCmd(TEXT("MXAI.Reload"), TEXT("VEHICLES AI riders: re-read the ride files"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* W) {
		if (UMXAIRidersSubsystem* S = W ? W->GetSubsystem<UMXAIRidersSubsystem>() : nullptr) S->Reload();
	}));

bool UMXAIRidersSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UMXAIRidersSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void UMXAIRidersSubsystem::Deinitialize()
{
	Riders.Reset();   // the world takes its actors with it
	Rides.Reset();
	Stretches.Reset();
	Super::Deinitialize();
}

TStatId UMXAIRidersSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMXAIRidersSubsystem, STATGROUP_Tickables);
}

UMXVehicleComponent* UMXAIRidersSubsystem::FindPlayerVehicle() const
{
	const UWorld* W = GetWorld();
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	const APawn* P = PC ? PC->GetPawn() : nullptr;
	UMXVehicleComponent* VC = P ? P->FindComponentByClass<UMXVehicleComponent>() : nullptr;
	if (VC) return VC;
	// on foot (RIDER RIG's walker is possessed): the bike pawn is still in the world
	for (TObjectIterator<UMXVehicleComponent> It; It; ++It) if (It->GetWorld() == W && !It->IsTemplate()) return *It;
	return nullptr;
}

void UMXAIRidersSubsystem::StartLoading()
{
	bLoadStarted = true;
	struct FCand { FString Path; FDateTime T; int64 Size; bool bGhost; };
	TArray<FCand> C;
	FString NoRide;
	FFileHelper::LoadFileToString(NoRide, *(FPaths::ProjectSavedDir() / MXAIRSub::NoRideList));
	TSet<int64> GhostSizes;
	int32 Known = 0;
	for (const TCHAR* Dir : { MXAIRSub::GhostDir, MXAIRSub::ReplayDir })
	{
		TArray<FString> Names;
		IFileManager::Get().FindFiles(Names, *(FString(Dir) / (MapName + TEXT("_*.mxr"))), true, false);
		for (const FString& N : Names)
		{
			const FString P = FString(Dir) / N;
			// '<Map>_<yyyymmdd>_<hhmmss>.mxr' only: 'Suika_...' must not pick up a 'SuikaMX_...' file
			const FString Rest = N.Mid(MapName.Len() + 1);
			if (Rest.Len() < 15 || !FChar::IsDigit(Rest[0])) continue;
			const int64 Size = IFileManager::Get().FileSize(*P);
			const bool bGhost = Dir == MXAIRSub::GhostDir;
			if (bGhost) GhostSizes.Add(Size);
			else if (GhostSizes.Contains(Size)) continue;   // the recorder's own copy of a ghost_record.py run
			if (NoRide.Contains(FString::Printf(TEXT("%s %lld\n"), *N, Size))) { Known++; continue; }
			C.Add({ P, IFileManager::Get().GetTimeStamp(*P), Size, bGhost });
		}
	}
	// the converted MX Bikes laps (Ghosts) first, then the in-game rides LARGEST first: most files are the checks' short stand-still runs
	// (188 on MX World on 11-11, the newest 12 all of them); a long ride is a big file
	C.Sort([](const FCand& A, const FCand& B) { return A.bGhost != B.bGhost ? A.bGhost : A.Size > B.Size; });
	Queue.Reset();
	for (const FCand& X : C) Queue.Add({ X.Path, X.Size });
	UE_LOG(LogTemp, Warning, TEXT("MXAI %d ride files on %s to read (%d known stand-still ones skipped)"), Queue.Num(), *MapName, Known);
	LoadMore();
}

void UMXAIRidersSubsystem::LoadMore()
{
	// a batch at a time until there are enough stretches: the files with no riding stretch go on Saved/MXAI_noride.txt
	while (Queue.Num() > 0 && Pending.Num() < MXAIRSub::MaxFiles)
	{
		const TPair<FString, int64> X = Queue[0];
		Queue.RemoveAt(0);
		if (RideBytes + X.Value > MXAIRSub::MaxBytes) continue;
		PendingFiles.Add(X.Key);
		Scanned++;
		const FString Path = X.Key;
		const int64 Size = X.Value;
		Pending.Add(Async(EAsyncExecution::ThreadPool, [Path, Size]() {
			FString Error;
			TSharedPtr<FMXGhostRide> R = FMXGhostRide::Load(Path, Error);
			if (!R.IsValid())
			{
				UE_LOG(LogTemp, Log, TEXT("MXAI ride %s skipped: %s"), *FPaths::GetCleanFilename(Path), *Error);
				if (Error.StartsWith(TEXT("no riding stretch")))
				{
					FScopeLock L(&MXAIRSub::NoRideLock);
					FFileHelper::SaveStringToFile(FString::Printf(TEXT("%s %lld\n"), *FPaths::GetCleanFilename(Path), Size),
						*(FPaths::ProjectSavedDir() / MXAIRSub::NoRideList), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,
						&IFileManager::Get(), FILEWRITE_Append);
				}
			}
			return R;
		}));
	}
	LoadNotes.Reset();
	LoadNotes.Add(FString::Printf(TEXT("%d ride files of %s read, %d to go"), Scanned, *MapName, Queue.Num()));
}

void UMXAIRidersSubsystem::PollLoading()
{
	bool bNew = false;
	for (int32 I = Pending.Num() - 1; I >= 0; I--)
	{
		if (!Pending[I].IsReady()) continue;
		TSharedPtr<FMXGhostRide> R = Pending[I].Get();
		Pending.RemoveAt(I);
		if (!R.IsValid()) continue;
		Rides.Add(R);
		RideBytes += IFileManager::Get().FileSize(*R->File);
		bNew = true;
		UE_LOG(LogTemp, Warning, TEXT("MXAI ride %s: %d frames, %d stretches, %.0f s ridden"), *FPaths::GetCleanFilename(R->File), R->Frames.Num(), R->Segments.Num(), R->RiddenSeconds());
	}
	if (Pending.Num() == 0 && Queue.Num() > 0 && Stretches.Num() < MXAIRSub::EnoughStretches) LoadMore();
	if (!bNew) return;
	// the stretches round-robin over the rides (neighbouring riders ride different rides)
	Stretches.Reset();
	int32 MaxSeg = 0;
	for (const TSharedPtr<const FMXGhostRide>& R : Rides) MaxSeg = FMath::Max(MaxSeg, R->Segments.Num());
	for (int32 S = 0; S < MaxSeg; S++)
		for (int32 R = 0; R < Rides.Num(); R++)
			if (S < Rides[R]->Segments.Num()) Stretches.Add(FIntPoint(R, S));
}

bool UMXAIRidersSubsystem::GrabRiderLook(UMXVehicleComponent* VC)
{
	if (bLookGrabbed) return true;
	const UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	if (LookWaitSince < 0.0) LookWaitSince = Now;
	AActor* O = VC ? VC->GetOwner() : nullptr;
	if (!O) return false;
	TInlineComponentArray<UPoseableMeshComponent*> Ps;
	O->GetComponents(Ps);
	auto Take = [](UPoseableMeshComponent* P, TObjectPtr<USkinnedAsset>& Asset, TArray<TObjectPtr<UMaterialInterface>>& Mats) {
		if (!P || !P->GetSkinnedAsset()) return;
		Asset = P->GetSkinnedAsset();
		Mats.Reset();
		for (int32 I = 0; I < P->GetNumMaterials(); I++) Mats.Add(P->GetMaterial(I));
	};
	for (UPoseableMeshComponent* P : Ps)
	{
		if (!P) continue;
		if (P->GetFName() == TEXT("GameRiderPose")) Take(P, GameRiderAsset, GameRiderMats);
		else if (P->GetFName() == TEXT("RiderPose")) Take(P, MannequinAsset, MannequinMats);
	}
	// RIDER RIG adds the game rider's mesh after BeginPlay: wait for it up to 8 s, then go with what there is
	if (GameRiderAsset || (MannequinAsset && Now - LookWaitSince > 8.0)) bLookGrabbed = true;
	return bLookGrabbed;
}

void UMXAIRidersSubsystem::AssignNext(AMXAIRider* R, int32 RiderIndex, bool bFirst)
{
	if (!R || Stretches.Num() == 0) return;
	const int32 K = bFirst ? RiderIndex % Stretches.Num() : (NextStretch++ % Stretches.Num());
	const FIntPoint S = Stretches[K];
	const TSharedPtr<const FMXGhostRide>& Ride = Rides[S.X];
	// the first ride-out: riders sharing a stretch are spread along it; later ones start the next stretch from its beginning
	const float Offset = bFirst ? Ride->SegmentSeconds(S.Y) * FMath::Frac(0.381966f * float(RiderIndex / Stretches.Num()) + 0.13f * float(RiderIndex)) * 0.8f : 0.0f;
	R->StartGhost(Ride, S.Y, Offset);
}

void UMXAIRidersSubsystem::SyncRiderCount(int32 Want)
{
	UWorld* W = GetWorld();
	while (Riders.Num() > Want)
	{
		if (AMXAIRider* R = Riders.Last()) R->Destroy();
		Riders.Pop();
	}
	while (W && Riders.Num() < Want)
	{
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SP.ObjectFlags |= RF_Transient;
		AMXAIRider* R = W->SpawnActor<AMXAIRider>(AMXAIRider::StaticClass(), FTransform::Identity, SP);
		if (!R) break;
		const int32 I = Riders.Num();
		TArray<UMaterialInterface*> MM, GM;
		for (UMaterialInterface* M : MannequinMats) MM.Add(M);
		for (UMaterialInterface* M : GameRiderMats) GM.Add(M);
		R->SetupLook(MXAIRSub::Looks[I % 4], MannequinAsset, MM, GameRiderAsset, GM);
		Riders.Add(R);
		AssignNext(R, I, true);
	}
}

void UMXAIRidersSubsystem::DestroyRiders()
{
	for (AMXAIRider* R : Riders) if (R) R->Destroy();
	Riders.Reset();
}

bool UMXAIRidersSubsystem::PrepareLook(UMXVehicleComponent* VC) { return VC && GrabRiderLook(VC) && (PoseAsset || GrabPlayerPose(VC)); }

void UMXAIRidersSubsystem::ApplyLook(AMXAIRider* R, int32 I, bool bSM)
{
	TArray<UMaterialInterface*> MM, GM, PM;
	for (UMaterialInterface* M : MannequinMats) MM.Add(M);
	for (UMaterialInterface* M : GameRiderMats) GM.Add(M);
	for (UMaterialInterface* M : PoseMats) PM.Add(M);
	R->SetupLook(bSM ? 4 : MXAIRSub::Looks[((I % 4) + 4) % 4], MannequinAsset, MM, GameRiderAsset, GM);
	R->SetStaticRiderPose(PoseAsset, PM, PoseBones, PoseRel);
}

FString UMXAIRidersSubsystem::LookBikeId(int32 I, bool bSM)
{
	const FMXVehicleDef D = UMXVehicleComponent::GetVehicleDef(bSM ? 4 : MXAIRSub::Looks[((I % 4) + 4) % 4]);
	return D.PhysicsId.IsEmpty() ? D.Id : D.PhysicsId;
}

FString UMXAIRidersSubsystem::LookBikeName(int32 I, bool bSM) { return UMXVehicleComponent::GetVehicleDef(bSM ? 4 : MXAIRSub::Looks[((I % 4) + 4) % 4]).Name; }

void UMXAIRidersSubsystem::Reload()
{
	DestroyRiders();
	Rides.Reset();
	Stretches.Reset();
	Pending.Reset();
	PendingFiles.Reset();
	Queue.Reset();
	RideBytes = 0;
	Scanned = 0;
	LoadNotes.Reset();
	NextStretch = 0;
	bLoadStarted = false;
}

// ---- racers ----------------------------------------------------------------------------------------------------------------------------------
bool UMXAIRidersSubsystem::SetupLine(UMXVehicleComponent* VC)
{
	UWorld* W = GetWorld();
	// MX World: its venues stream in and its ground is the traced open world; racers there are step 3 (roaming): ghosts meanwhile
	if (MapName.StartsWith(TEXT("MXWorld")))
	{
		const UMXTimingComponent* TC = VC->GetOwner()->FindComponentByClass<UMXTimingComponent>();
		if (!TC || TC->Session != 2) return false;   // MX World: racers for a race only (a race event at one of its venues)
	}
	const FVector P = VC->GetOwner()->GetActorLocation();
	AMXTrackLayout* Best = nullptr;
	double BestD = 80000.0;   // 800 m
	for (TActorIterator<AMXTrackLayout> It(W); It; ++It)
	{
		if (!It->Lap || It->Lap->GetNumberOfSplinePoints() < 4) continue;
		const double D = FVector::Dist(It->Lap->FindLocationClosestToWorldLocation(P, ESplineCoordinateSpace::World), P);
		if (D < BestD) { BestD = D; Best = *It; }
	}
	if (!Best) return false;
	std::vector<mxb::V3> Pts;
	const float Len = Best->Lap->GetSplineLength();
	for (float D = 0.0f; D < Len; D += 200.0f)
	{
		const FVector Q = Best->Lap->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
		Pts.push_back(mxb::V3(Q.X / 100.0, Q.Y / 100.0, Q.Z / 100.0));
	}
	TSharedPtr<mxai::Path> L = MakeShared<mxai::Path>();
	L->Build(Pts, true);
	L->PlanJumps();
	L->PlanSpeeds(3.0, 15.0, 6.0, 4.0);   // the harness's best on Colorado Springs (Tools/vehicles/ai, 11-11 round 2: alat 3.0, vmax 15)
	Line = L;
	LineName = Best->LayoutName.ToString();
	int32 NJ = 0; for (double J : L->Jump) NJ += J > 0.0;
	UE_LOG(LogTemp, Warning, TEXT("MXAI line: layout %s (%.0f m, %d jumps, %.0f m from the player)"), *LineName, L->Length, NJ, BestD / 100.0);
	return true;
}

bool UMXAIRidersSubsystem::GrabPlayerPose(UMXVehicleComponent* VC)
{
	AActor* O = VC->GetOwner();
	TInlineComponentArray<UPoseableMeshComponent*> Ps;
	O->GetComponents(Ps);
	UPoseableMeshComponent* Pick = nullptr;
	for (UPoseableMeshComponent* P : Ps)
		if (P && P->GetSkinnedAsset() && P->IsVisible() && (P->GetFName() == TEXT("GameRiderPose") || P->GetFName() == TEXT("RiderPose"))) { Pick = P; break; }
	if (!Pick) for (UPoseableMeshComponent* P : Ps) if (P && P->GetSkinnedAsset() && P->GetFName() == TEXT("GameRiderPose")) { Pick = P; break; }
	if (!Pick || Pick->GetBoneSpaceTransforms().Num() == 0) return false;
	PoseAsset = Pick->GetSkinnedAsset();
	PoseMats.Reset();
	for (int32 I = 0; I < Pick->GetNumMaterials(); I++) PoseMats.Add(Pick->GetMaterial(I));
	PoseBones = Pick->GetBoneSpaceTransforms();
	PoseRel = Pick->GetComponentTransform().GetRelativeTransform(O->GetActorTransform());
	return true;
}

void UMXAIRidersSubsystem::SyncRacerCount(int32 Want, UMXVehicleComponent* VC, const mxb::GroundFn& G)
{
	UWorld* W = GetWorld();
	while (Riders.Num() > Want)
	{
		if (AMXAIRider* R = Riders.Last()) R->Destroy();
		Riders.Pop();
	}
	if (Riders.Num() >= Want || !Line.IsValid()) return;
	const mxai::Path& L = *Line;
	const FVector P = VC->GetOwner()->GetActorLocation();
	const int32 Near = L.Nearest(mxb::V3(P.X / 100.0, P.Y / 100.0, P.Z / 100.0), -1);
	// the course type: supermoto bikes at an SM venue, knobby MX bikes elsewhere (Johnny: "knobby bikes shouldnt be on sm courses")
	const UMXTimingComponent* CTC = VC->GetOwner()->FindComponentByClass<UMXTimingComponent>();
	const UMXRaceEventsSubsystem* CRE = W ? W->GetSubsystem<UMXRaceEventsSubsystem>() : nullptr;
	const bool bCourseSM = CTC && CRE && CRE->CourseOf(CTC->LayoutNameOut) == mxvr::ECourse::SM;
	TArray<UMaterialInterface*> MM, GM, PM;
	for (UMaterialInterface* M : MannequinMats) MM.Add(M);
	for (UMaterialInterface* M : GameRiderMats) GM.Add(M);
	for (UMaterialInterface* M : PoseMats) PM.Add(M);
	while (W && Riders.Num() < Want)
	{
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SP.ObjectFlags |= RF_Transient;
		AMXAIRider* R = W->SpawnActor<AMXAIRider>(AMXAIRider::StaticClass(), FTransform::Identity, SP);
		if (!R) break;
		const int32 I = Riders.Num();
		const int32 Look = bCourseSM ? 4 : MXAIRSub::Looks[I % 4];   // 4 = the MSM 450SM supermoto
		const FMXVehicleDef D = UMXVehicleComponent::GetVehicleDef(Look);
		R->SetupLook(Look, MannequinAsset, MM, GameRiderAsset, GM);
		R->SetStaticRiderPose(PoseAsset, PM, PoseBones, PoseRel);
		// ahead of the player, 14 m apart, alternating lanes; a little slower each (the field spreads out)
		const int32 At = L.Wrap(Near + int32((20.0 + 14.0 * I) / L.Step));
		R->StartRacer(Line, D.PhysicsId.IsEmpty() ? D.Id : D.PhysicsId, At, (I % 2 ? 1.0 : -1.0) * (I % 3 ? 0.8 : 0.0), 1.0 - 0.04 * I, G);
		Riders.Add(R);
	}
}

void UMXAIRidersSubsystem::TickRacers(float Dt, UMXVehicleComponent* VC, const mxb::GroundFn& G)
{
	const double H = 1.0 / 2000.0;
	const int32 Steps = FMath::Clamp(FMath::RoundToInt(FMath::Min(Dt, 0.05f) * 2000.0f), 1, 100);
	const FVector PCm = VC->GetOwner()->GetActorLocation();
	if (bHavePrevPlayer && Dt > 1e-4f) PlayerVelCms = FMath::Lerp(PlayerVelCms, (PCm - PrevPlayerCm) / Dt, 0.3f);
	PrevPlayerCm = PCm; bHavePrevPlayer = true;
	std::vector<mxai::Other> All;
	std::vector<mxai::Other> Others;
	for (int32 K = 0; K < Steps; K++)
	{
		if (K % 20 == 0)   // the drivers at 100 Hz
		{
			All.clear();
			for (AMXAIRider* R : Riders) All.push_back(R && !R->IsDown() ? R->RacerOther() : mxai::Other{ mxb::V3(1e9, 1e9, 1e9), mxb::V3(0, 0, 0) });
			const mxai::Other Player{ mxb::V3(PCm.X / 100.0, PCm.Y / 100.0, PCm.Z / 100.0), mxb::V3(PlayerVelCms.X / 100.0, PlayerVelCms.Y / 100.0, PlayerVelCms.Z / 100.0) };
			for (int32 I = 0; I < Riders.Num(); I++)
			{
				if (!Riders[I]) continue;
				Others.clear();
				Others.push_back(Player);
				for (int32 J = 0; J < int32(All.size()); J++) if (J != I) Others.push_back(All[size_t(J)]);
				Riders[I]->RacerControl(Others, 0.01);
			}
		}
		for (AMXAIRider* R : Riders) if (R) R->RacerStep(H, G);
	}
	SimClock += Steps * H;
	for (AMXAIRider* R : Riders) if (R) R->RacerAfterSteps(SimClock, G);
}

// ---- the race (the player's Session 2) ----------------------------------------------------------------------------------------------------
void UMXAIRidersSubsystem::UpdateRace(UMXVehicleComponent* VC, const mxb::GroundFn& G)
{
	UMXTimingComponent* TC = VC->GetOwner()->FindComponentByClass<UMXTimingComponent>();
	const FString Phase = (TC && TC->Session == 2) ? TC->PhaseText : FString();
	const FVector PCm = VC->GetOwner()->GetActorLocation();
	const mxb::V3 PP(PCm.X / 100.0, PCm.Y / 100.0, PCm.Z / 100.0);
	if (Phase != RacePhase)
	{
		const FString Was = RacePhase;
		RacePhase = Phase;
		if (Phase == TEXT("staged")) StageRace(TC, G);
		else if (Phase == TEXT("running") && RaceLine.IsValid())
		{
			PlayerRaceIdx = RaceLine->Nearest(PP, 0, 0, RaceStartN + 20);
			for (int32 I = 0; I < Riders.Num(); I++) if (Riders[I]) Riders[I]->ReleaseRacer(0.15 + 0.06 * I + 0.15 * FMath::FRand());   // reactions
			RaceNote = TEXT("race on");
			RaceGoAt = GetWorld()->GetTimeSeconds();
		}
		else if (Phase == TEXT("finished") && Was == TEXT("running") && RaceLine.IsValid()) FinishRace(true);
		else if (RaceLine.IsValid() && Phase != TEXT("finished")) EndRace();   // the session left / changed
	}
	if (RacePhase == TEXT("staged") && !RaceLine.IsValid() && Riders.Num() > 0 && TC) StageRace(TC, G);
	if (RacePhase == TEXT("running") && RaceLine.IsValid() && PlayerRaceIdx >= 0) PlayerRaceIdx = RaceLine->Nearest(PP, PlayerRaceIdx, 60, 60);
	// the holeshot: whoever is first past the point (a tie goes to the AI); the player's pays (PRODUCTION's wallet: AwardHoleshot, once a race)
	if (RacePhase == TEXT("running") && RaceLine.IsValid() && !bHoleshotDone && HoleshotIdx >= 0 && PlayerRaceIdx >= 0)
	{
		int32 First = INDEX_NONE;
		for (int32 I = 0; I < Riders.Num() && First == INDEX_NONE; I++) if (Riders[I] && Riders[I]->GetLineIdx() >= HoleshotIdx) First = I;
		if (First != INDEX_NONE)
		{
			bHoleshotDone = true; LastRaceHoleshot = 0;
			RaceNote = FString::Printf(TEXT("holeshot: AI racer %d"), First);
			HoleshotName = RacerName(First);
			UE_LOG(LogTemp, Warning, TEXT("MXAI race holeshot: AI racer %d first (line %.0f m)"), First, HoleshotIdx * RaceLine->Step);
		}
		else if (PlayerRaceIdx >= HoleshotIdx)
		{
			bHoleshotDone = true; LastRaceHoleshot = 1;
			const bool bPaid = MXWallet::Call(GetWorld(), TEXT("AwardHoleshot"), { MXWallet::Int(TEXT("Racers"), Riders.Num() + 1) });
			RaceNote = TEXT("HOLESHOT!");
			if (const UMXLeaderboardSubsystem* LBh = UMXLeaderboardSubsystem::Get(GetWorld())) HoleshotName = LBh->GetPlayerName();
			UE_LOG(LogTemp, Warning, TEXT("MXAI race holeshot: the player (line %.0f m)%s"), HoleshotIdx * RaceLine->Step, bPaid ? TEXT(", wallet paid") : TEXT(", no wallet (yet)"));
		}
	}
	const UWorld* W = GetWorld();
	WriteRaceHud(VC, TC);   // CAMERA+MAP's race HUD (MXRaceHud.h) + this track's race control
	if (RaceEndAt > 0.0 && W && W->GetTimeSeconds() >= RaceEndAt) EndRace();
}

void UMXAIRidersSubsystem::StageRace(UMXTimingComponent* TC, const mxb::GroundFn& G)
{
	EndRace();
	const TArray<FVector> St = TC->GetLapPointsCm(1), Lp = TC->GetLapPointsCm(0);
	if (St.Num() < 2 || Lp.Num() < 4 || Riders.Num() == 0) return;
	// the race line: the start path, then the lap as many times as the race can last (+2: they ride on past the flag)
	const int32 Laps = FMath::Clamp(TC->RaceMinutes > 0.0 ? FMath::CeilToInt(TC->RaceMinutes) + TC->RaceExtraLaps + 2 : TC->RaceLaps + 2, 3, 40);
	std::vector<mxb::V3> Pts;
	double StartLen = 0.0;
	for (int32 I = 0; I < St.Num(); I++)
	{
		Pts.push_back(mxb::V3(St[I].X / 100.0, St[I].Y / 100.0, St[I].Z / 100.0));
		if (I > 0) StartLen += FVector::Dist(St[I], St[I - 1]) / 100.0;
	}
	for (int32 K = 0; K < Laps; K++) for (const FVector& Q : Lp) Pts.push_back(mxb::V3(Q.X / 100.0, Q.Y / 100.0, Q.Z / 100.0));
	TSharedPtr<mxai::Path> L = MakeShared<mxai::Path>();
	L->Build(Pts, false);
	L->PlanJumps();
	L->PlanSpeeds(3.0, 15.0, 6.0, 4.0);
	RaceLine = L;
	RaceStartN = FMath::Max(1, int32(StartLen / L->Step));
	RaceLapN = FMath::Max(1, (L->Num() - RaceStartN) / Laps); RaceGoAt = -1.0;
	// the HOLESHOT: the layout's holeshot point on the race line (within 30 m of it), else the first real turn (past 20 m, under 35 m radius)
	HoleshotIdx = -1; bHoleshotDone = false; LastRaceHoleshot = -1; HoleshotName.Reset();
	const int32 HoleSearch = FMath::Min(L->Num() - 1, RaceStartN + 150);
	for (TActorIterator<AMXTrackLayout> It(GetWorld()); It; ++It)
		if (It->bHasHoleshot && It->LayoutName.ToString() == TC->LayoutNameOut)
		{
			const mxb::V3 HP(It->HoleshotCm.X / 100.0, It->HoleshotCm.Y / 100.0, It->HoleshotCm.Z / 100.0);
			const int32 I = L->Nearest(HP, 0, 0, HoleSearch);
			if (FMath::Sqrt(FMath::Square(L->P[I].x - HP.x) + FMath::Square(L->P[I].y - HP.y)) < 30.0) HoleshotIdx = I;
		}
	if (HoleshotIdx < 0)
		for (int32 I = int32(20.0 / L->Step); I < HoleSearch; I++) if (FMath::Abs(L->K[I]) > 1.0 / 35.0) { HoleshotIdx = I; break; }
	// the gate's slots (1-based picks; past the row = the middle again): the player's, then the racers from the nearest out; more racers
	// than slots = a second row 3 m behind
	TArray<FVector> Slots;
	for (int32 K = 1; K <= 40; K++)
	{
		const FVector C = TC->GetSlotCm(K);
		if (C.IsZero() || Slots.Contains(C)) break;
		Slots.Add(C);
	}
	if (Slots.Num() == 0) Slots.Add(TC->GetStartTransform(TC->GatePick).GetLocation() - FVector(0.0, 0.0, 100.0));
	int32 Mine = FMath::Clamp(TC->GateSlotUsed - 1, 0, Slots.Num() - 1);
	if (FVector::Dist2D(Slots[Mine], St[0]) > 8000.0)
	{
		const FVector R = FRotator(0.0, TC->GetGridYawDeg(), 0.0).RotateVector(FVector(0.0, 1.0, 0.0));
		Slots.Reset();
		for (int32 K = 0; K < 9; K++) Slots.Add(St[0] + R * (150.0 * double(K - 4)));
		Mine = 4;
		UE_LOG(LogTemp, Warning, TEXT("MXAI race: the gate slots are over 80 m from the start path (a moved sub-level): a row at the start path instead"));
	}
	TArray<int32> Order;
	for (int32 K = 0; K < Slots.Num(); K++) if (K != Mine || Slots.Num() == 1) Order.Add(K);
	Order.Sort([Mine](int32 A, int32 B) { return FMath::Abs(A - Mine) != FMath::Abs(B - Mine) ? FMath::Abs(A - Mine) < FMath::Abs(B - Mine) : A < B; });
	const double Yaw = TC->GetGridYawDeg();
	const FVector Back = -FRotator(0.0, Yaw, 0.0).Vector() * 300.0;
	for (int32 I = 0; I < Riders.Num(); I++)
	{
		if (!Riders[I]) continue;
		const int32 Row = Order.Num() ? I / Order.Num() : I, Col = Order.Num() ? I % Order.Num() : 0;
		const FVector C = (Order.Num() ? Slots[Order[Col]] : Slots[0]) + Back * double(Row + (Slots.Num() == 1 ? 1 : 0));
		Riders[I]->StageRacer(RaceLine, C, Yaw, G);
	}
	RaceNote = FString::Printf(TEXT("race staged (%d laps on the line, %d gate slots)"), Laps, Slots.Num());
	UE_LOG(LogTemp, Warning, TEXT("MXAI race: staged %d racers on %d gate slots (the player's %d), race line %.0f m (start %.0f m + %d laps)"),
	       Riders.Num(), Slots.Num(), Mine + 1, L->Length, StartLen, Laps);
}

// PRODUCTION's wallet (v2/MXWalletSubsystem.h, a game-instance subsystem): AwardRaceFinish(int32 Position, int32 Racers), called by
// reflection so this builds before it lands; false = no wallet (yet) / another signature
static bool MXAIRSub_AwardRaceFinish(UWorld* W, int32 Position, int32 Racers, bool bPay)
{
	UClass* C = FindObject<UClass>(nullptr, TEXT("/Script/MyProject4.MXWalletSubsystem"));
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	if (!C || !GI || !C->IsChildOf(UGameInstanceSubsystem::StaticClass())) return false;
	UGameInstanceSubsystem* S = GI->GetSubsystemBase(C);
	UFunction* F = S ? S->FindFunction(TEXT("AwardRaceFinish")) : nullptr;
	struct FParms { int32 Position; int32 Racers; } P{ Position, Racers };
	if (!F || F->ParmsSize != int32(sizeof(FParms))) return false;
	if (bPay) S->ProcessEvent(F, &P);   // the check's forced finish only looks (no test money in Johnny's wallet)
	return true;
}

int32 UMXAIRidersSubsystem::FinishRace(bool bPay)
{
	if (!RaceLine.IsValid() || PlayerRaceIdx < 0) return 0;
	int32 Ahead = 0;
	for (AMXAIRider* R : Riders) if (R && R->GetLineIdx() > PlayerRaceIdx) Ahead++;
	LastRacePosition = Ahead + 1;
	LastRaceRacers = Riders.Num() + 1;
	WriteRaceResults();   // the HUD's results board
	UMXRaceEventsSubsystem* REv = GetWorld()->GetSubsystem<UMXRaceEventsSubsystem>();
	const bool bEvent = REv && REv->IsPlayerRacing() && REv->GetTracks().Num() > 0;   // track races: the wallet pays the event's OVERALL (MXRaceEventFormat.cpp)
	const bool bPaid = MXAIRSub_AwardRaceFinish(GetWorld(), LastRacePosition, LastRaceRacers, bPay && !bEvent);
	RaceNote = FString::Printf(TEXT("last race P%d of %d"), LastRacePosition, LastRaceRacers);
	FString At;
	for (AMXAIRider* R : Riders) At += R ? FString::Printf(TEXT(" %.0f"), R->GetLineIdx() * RaceLine->Step) : FString(TEXT(" -"));
	UE_LOG(LogTemp, Warning, TEXT("MXAI race finish: the player P%d of %d (line %.0f m; the racers at%s m)%s"), LastRacePosition, LastRaceRacers,
	       PlayerRaceIdx * RaceLine->Step, *At, bPaid ? (bPay ? TEXT(", wallet paid") : TEXT(", wallet there (a test: not paid)")) : TEXT(", no wallet (yet)"));
	const UWorld* W = GetWorld();
	// the LEADERBOARD (a real race only): the finishing order by name, and each AI racer's race pace (race time x one lap / distance) once a lap is done
	if (bPay && W) if (UMXLeaderboardSubsystem* LB = UMXLeaderboardSubsystem::Get(W))
	{
		const UMXVehicleComponent* PVC = FindPlayerVehicle();
		const UMXTimingComponent* PTC = PVC ? PVC->GetOwner()->FindComponentByClass<UMXTimingComponent>() : nullptr;
		FString Map = W->GetMapName(); Map.RemoveFromStart(W->StreamingLevelsPrefix);
		const FString Lay = Map + TEXT("/") + (PTC ? PTC->LayoutNameOut : FString(TEXT("?")));
		TArray<TPair<int32, int32>> Ord;   // (line idx, -1 = the player / racer slot)
		Ord.Emplace(PlayerRaceIdx, -1);
		for (int32 I = 0; I < Riders.Num(); I++) if (Riders[I]) Ord.Emplace(Riders[I]->GetLineIdx(), I);
		Ord.StableSort([](const TPair<int32, int32>& A, const TPair<int32, int32>& B) { return A.Key > B.Key || (A.Key == B.Key && A.Value < B.Value); });
		TArray<FString> Names; TArray<bool> AI;
		for (const TPair<int32, int32>& O : Ord) { Names.Add(O.Value < 0 ? LB->GetPlayerName() : (RacerNames.IsValidIndex(O.Value) ? RacerNames[O.Value] : UMXLeaderboardSubsystem::AIRacerName(O.Value))); AI.Add(O.Value >= 0); }
		if (bEvent) REv->ReportPlayerRace(Names);   // a moto / main of a track event: its overall records the win
		else LB->RecordRace(Lay, Names, AI);
		const double RaceS = RaceGoAt >= 0.0 ? W->GetTimeSeconds() - RaceGoAt : 0.0;
		for (int32 I = 0; I < Riders.Num(); I++)
			if (Riders[I] && RaceS > 10.0 && RaceLapN > 0 && Riders[I]->GetLineIdx() - RaceStartN >= RaceLapN)
				LB->RecordLap(Lay, RacerNames.IsValidIndex(I) ? RacerNames[I] : UMXLeaderboardSubsystem::AIRacerName(I), RaceS * RaceLapN / double(Riders[I]->GetLineIdx()), PTC ? PTC->BikeId : FString(), true);
	}
	RaceEndAt = (W ? W->GetTimeSeconds() : 0.0) + 8.0;   // they ride on past the flag, then back to the lap
	return LastRacePosition;
}

int32 UMXAIRidersSubsystem::DebugFinishRace()
{
	return RacePhase == TEXT("running") ? FinishRace(false) : 0;
}

void UMXAIRidersSubsystem::EndRace()
{
	if (!RaceLine.IsValid()) return;
	RaceLine.Reset();
	RaceEndAt = -1.0;
	PlayerRaceIdx = -1;
	if (Line.IsValid())
		for (AMXAIRider* R : Riders)
			if (R) R->SetRacerLine(Line, Line->Nearest(R->RacerOther().Pos, -1), 0.0);
}

// 11-12 PHYSICS RIDER CONTACT (MXBRiderContact.h; COORD / Johnny: "collisions with ai riders is weak" - the AI bikes had no collision at all):
// once a frame every riding bike in this world - each player's UMXBikeV2Component (every player id: no player-0 lookup) and every AI racer that
// stepped this frame or the last (this subsystem's and the track races') - gets one impulse per touching pair, a push over its next frame of
// substeps. Server / standalone only (the sims are server-authoritative; a client never solves). bRiderContact OFF = pass through (before
// 11-12). A new hit on a bike (none for 0.25 s) is logged: "MXv2 RIDER CONTACT".
static void MXSolveRiderContacts(UWorld* W, float Dt)
{
	if (!W || W->GetNetMode() == NM_Client || Dt <= 0.0f) return;
	std::vector<mxb::ContactBike> Bs;
	TArray<UMXBikeV2Component*> Ps;
	TArray<AMXAIRider*> As;
	for (TObjectIterator<UMXBikeV2Component> It; It; ++It)
	{
		UMXBikeV2Component* C = *It;
		if (!C || C->IsTemplate() || C->GetWorld() != W) continue;
		mxb::BikeSim* S = C->GetSimForContact();
		if (!S || C->bCrashed) { C->RiderPush.clear(); continue; }
		mxb::ContactBike B; B.sim = S; B.push = &C->RiderPush;
		Bs.push_back(B); Ps.Add(C); As.Add(nullptr);
	}
	for (TActorIterator<AMXAIRider> It(W); It; ++It)
	{
		AMXAIRider* R = *It;
		mxb::BikeSim* S = R ? R->GetSimForContact() : nullptr;
		if (!S) continue;
		if (R->IsDown() || R->LastStepFrame + 2 < GFrameCounter) { R->RiderPush.clear(); continue; }
		mxb::ContactBike B; B.sim = S; B.push = &R->RiderPush;
		Bs.push_back(B); Ps.Add(nullptr); As.Add(R);
	}
	if (mxb::SolveRiderContacts(Bs, FMath::Min(double(Dt), 0.05)) == 0) return;
	const double Now = W->GetTimeSeconds();
	for (int32 I = 0; I < int32(Bs.size()); I++)
	{
		const mxb::RiderPush& P = *Bs[size_t(I)].push;
		if (P.hits == 0) continue;
		UMXBikeV2Component* C = Ps[I];
		AMXAIRider* R = As[I];
		double& Last = C ? C->RiderContactLastT : R->ContactLastT;
		const bool bNew = Now - Last > 0.25;
		Last = Now;
		if (C) { C->RiderContactLastKmh = float(P.closing * 3.6); C->RiderContactLastDvKmh = float(P.dv * 3.6); if (bNew) C->RiderContactHits++; }
		if (R && bNew) R->ContactHits++;
		if (bNew)
			UE_LOG(LogTemp, Warning, TEXT("MXv2 RIDER CONTACT: %s closing %.0f km/h, speed change %.1f km/h this frame%s"), C ? *C->GetOwner()->GetName() : *R->GetName(),
			       P.closing * 3.6, P.dv * 3.6, P.knock ? TEXT(", KNOCKED DOWN") : TEXT(""));
	}
}

void UMXAIRidersSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->HasBegunPlay()) return;
	MXSolveRiderContacts(W, DeltaTime);   // 11-12 PHYSICS: rider-to-rider contact (every bike, every player id)
	if (MapName.IsEmpty())
	{
		MapName = W->GetMapName();
		MapName.RemoveFromStart(W->StreamingLevelsPrefix);
	}
	UMXVehicleComponent* VC = FindPlayerVehicle();
	if (!VC) return;
	const int32 Want = VC->bAIRiders ? FMath::Clamp(VC->AIRiderCount, 0, MXAIRSub::MaxRiders) : 0;
	if (VC->AIRiderMode != LastMode) { LastMode = VC->AIRiderMode; DestroyRiders(); bRacers = false; Line.Reset(); RaceLine.Reset(); RacePhase.Reset(); NextLineTry = 0.0; }
	// TRACK RACES: the track's own riders are out at the track the player is at (MXVenueRiders.h): no second set here
	if (const UMXVenueRidersSubsystem* VR = W->GetSubsystem<UMXVenueRidersSubsystem>())
		if (VR->IsNearActive())
		{
			if (Riders.Num()) { DestroyRiders(); bRacers = false; Line.Reset(); RaceLine.Reset(); RacePhase.Reset(); }
			VC->AIRiderInfo = Info = TEXT("AI riders: the track's own riders are out (track races)");
			return;
		}
	// RACERS: a layout near, the player's ground up, the rider looks and pose taken
	if (VC->AIRiderMode == 0 && Want > 0)
	{
		const UMXBikeV2Component* Bike = VC->GetOwner()->FindComponentByClass<UMXBikeV2Component>();
		const mxb::GroundFn* G = Bike ? &Bike->GetGroundFn() : nullptr;
		if (Line.IsValid() && !RaceLine.IsValid() && MapName.StartsWith(TEXT("MXWorld")))   // MX World: the race over -> the ghosts again
		{
			const UMXTimingComponent* TC = VC->GetOwner()->FindComponentByClass<UMXTimingComponent>();
			if (!TC || TC->Session != 2) Line.Reset();
		}
		if (!Line.IsValid() && W->GetTimeSeconds() >= NextLineTry && !SetupLine(VC)) NextLineTry = W->GetTimeSeconds() + 2.0;
		if (Line.IsValid() && G && *G)
		{
			if (!bRacers) { DestroyRiders(); bRacers = true; }
			if (!GrabRiderLook(VC) || (!PoseAsset && !GrabPlayerPose(VC)))
			{
				VC->AIRiderInfo = Info = TEXT("AI riders: waiting for the rider mesh");
				return;
			}
			const double T0 = FPlatformTime::Seconds();
			if (!RaceLine.IsValid()) SyncRacerCount(Want, VC, *G);   // no new racers mid-race
			UpdateRace(VC, *G);
			TickRacers(DeltaTime, VC, *G);
			const float Ms = float((FPlatformTime::Seconds() - T0) * 1000.0);
			GameMsTotal = GameMsTotal <= 0.0f ? Ms : FMath::Lerp(GameMsTotal, Ms, 0.05f);
			GameMsPerRider = Riders.Num() ? GameMsTotal / Riders.Num() : 0.0f;
			int32 Crashes = 0, Laps = 0;
			for (AMXAIRider* R : Riders) if (R) { Crashes += R->RacerCrashes; Laps += R->GetLaps(); }
			VC->AIRiderInfo = Info = FString::Printf(TEXT("%d racers on %s (%s, %.0f m): %d laps, %d crashes so far, %.3f ms each%s%s"), Riders.Num(), *LineName, *MapName,
			                                         Line->Length, Laps, Crashes, GameMsPerRider, RaceNote.IsEmpty() ? TEXT("") : TEXT(" | "), *RaceNote);
			return;
		}
		if (bRacers) { DestroyRiders(); bRacers = false; }
	}
	if (Want > 0 && !bLoadStarted) StartLoading();
	PollLoading();
	if (Want > 0 && !GrabRiderLook(VC))
	{
		VC->AIRiderInfo = Info = TEXT("AI riders: waiting for the rider mesh");
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	SyncRiderCount(Stretches.Num() > 0 ? Want : 0);
	FVector Cam = VC->GetOwner()->GetActorLocation();
	if (const APlayerController* PC = W->GetFirstPlayerController()) if (PC->PlayerCameraManager) Cam = PC->PlayerCameraManager->GetCameraLocation();
	const uint64 Frame = GFrameCounter;
	for (int32 I = 0; I < Riders.Num(); I++)
	{
		AMXAIRider* R = Riders[I];
		if (!R) continue;
		const bool bPose = FVector::DistSquared(R->GetActorLocation(), Cam) < FMath::Square(MXAIRSub::PoseNearCm) || ((Frame + uint64(I)) % 4) == 0;
		if (!R->TickGhost(DeltaTime, bPose)) AssignNext(R, I, false);
	}
	const float Ms = float((FPlatformTime::Seconds() - T0) * 1000.0);
	GameMsTotal = GameMsTotal <= 0.0f ? Ms : FMath::Lerp(GameMsTotal, Ms, 0.05f);
	GameMsPerRider = Riders.Num() ? GameMsTotal / Riders.Num() : 0.0f;
	if (Want == 0) Info = VC->bAIRiders ? TEXT("AI riders: count 0") : TEXT("AI riders: off");
	else if (Pending.Num() > 0 && Stretches.Num() == 0) Info = FString::Printf(TEXT("AI riders: reading %d ride files of %s"), Pending.Num(), *MapName);
	else if (Stretches.Num() == 0) Info = FString::Printf(TEXT("AI riders: no rides recorded on %s yet (ride it with the recorder on, save the ride)"), *MapName);
	else
	{
		float Min = 0.0f;
		for (const TSharedPtr<const FMXGhostRide>& R : Rides) Min += R->RiddenSeconds() / 60.0f;
		Info = FString::Printf(TEXT("%d ghost riders on %s from %d of Johnny's rides (%d stretches, %.0f min)%s, %.3f ms each"), Riders.Num(), *MapName, Rides.Num(),
		                       Stretches.Num(), Min, VC->AIRiderMode == 0 ? TEXT(" (racers need a track layout near: none here)") : TEXT(""), GameMsPerRider);
	}
	VC->AIRiderInfo = Info;
}

FString UMXAIRidersSubsystem::GetStatus() const
{
	FString S = FString::Printf(TEXT("%s | game %.3f ms total"), *Info, GameMsTotal);
	for (const FString& N : LoadNotes) S += TEXT(" | ") + N;
	for (int32 I = 0; I < Riders.Num(); I++) if (Riders[I]) S += FString::Printf(TEXT(" | %d %s @ %.0f %.0f %.0f"), I, *Riders[I]->Describe(),
		Riders[I]->GetActorLocation().X, Riders[I]->GetActorLocation().Y, Riders[I]->GetActorLocation().Z);
	return S;
}
