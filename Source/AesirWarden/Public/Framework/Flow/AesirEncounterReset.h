// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"

class AAesirPlayerCharacter;
class AActor;
class ACharacter;

namespace AesirEncounter
{
	/** Normalize a living player at lesson completion and arena handoff. Never resurrect a dead pawn. */
	void RestorePlayer(AAesirPlayerCharacter& Player);
	inline bool InBridgeArea(const FVector& Point)
	{
		return Point.X >= 6950. && Point.X <= 14400. && Point.Y >= -1200. && Point.Y <= 5600.;
	}
	inline bool BelowBridge(const FVector& Point)
	{
		return Point.Z <= 600. && InBridgeArea(Point);
	}
	bool MoveToBridge(ACharacter& Character);
	bool MoveToMarker(ACharacter& Character, const AActor& Marker, const AActor* Other = nullptr, const AActor* Boss = nullptr);
}
