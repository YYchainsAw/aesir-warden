// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

class AAesirPlayerCharacter;
class AActor;
class ACharacter;

namespace AesirEncounter
{
	/** Normalize a living player at lesson completion and arena handoff. Never resurrect a dead pawn. */
	void RestorePlayer(AAesirPlayerCharacter& Player);
	bool MoveToMarker(ACharacter& Character, const AActor& Marker, const AActor* Other = nullptr, const AActor* Boss = nullptr);
}
