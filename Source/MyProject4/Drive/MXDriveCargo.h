// MXDriveCargo.h - what rides in a drivable truck / van (DRIVE job, 2026-11-12).
// Johnny (11-11): "items will be acquired and be brought along in the vehicles or you have to go home to change".
//
// The truck's cargo list is the truth for "Vehicle:<id>" (PRODUCTION's FMXItem.Where). The API is on UMXDriveSubsystem (MXDriveSubsystem.h);
// everything is keyed by a PLAYER ID string (the profile's GUID; see UMXDriveSubsystem::PlayerIdProvider) and refuses on a client: only the
// server changes cargo. A vehicle belongs to one player: the home-apron trucks to the local player, any other the first to get in.
#pragma once

#include "CoreMinimal.h"

struct FMXCargoItem
{
	FString InstanceId;     // PRODUCTION's FMXItem.InstanceId (a GUID string), unique per item
	FName ItemId;           // the catalogue id
	int32 Slots = 1;        // the room it takes: small 1, a tyre pair 2, a big part 4 (the vehicle's capacity is in slots)
};

enum class EMXCargoResult : uint8
{
	Ok, NotServer, NoVehicle, NotYours, Full, TooFar, NotAtHome, NotFound, Duplicate
};

inline const TCHAR* MXCargoResultText(EMXCargoResult R)
{
	switch (R)
	{
	case EMXCargoResult::Ok:        return TEXT("ok");
	case EMXCargoResult::NotServer: return TEXT("only the server changes cargo");
	case EMXCargoResult::NoVehicle: return TEXT("no such vehicle");
	case EMXCargoResult::NotYours:  return TEXT("that is not your vehicle");
	case EMXCargoResult::Full:      return TEXT("the vehicle is full");
	case EMXCargoResult::TooFar:    return TEXT("stand next to your vehicle");
	case EMXCargoResult::NotAtHome: return TEXT("load and unload at home");
	case EMXCargoResult::NotFound:  return TEXT("that item is not in the vehicle");
	default:                        return TEXT("that item is already in a vehicle");
	}
}

DECLARE_MULTICAST_DELEGATE_TwoParams(FMXCargoChanged, const FString& /*PlayerId*/, const FString& /*VehicleId*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FMXCargoOpen, const FString& /*PlayerId*/, const FString& /*VehicleId*/);
