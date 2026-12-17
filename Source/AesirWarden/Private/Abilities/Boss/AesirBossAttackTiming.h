#pragma once

#include "CoreMinimal.h"

class UAnimMontage;

namespace AesirBossAttackTiming
{
	float FirstWindowPosition(const UAnimMontage& Montage);

	// Preserve at least half the windup for the boss to turn, even on a short clip.
	inline float LockPosition(float FirstWindow, float Lead)
	{
		return FirstWindow > 0.0f && Lead > 0.0f
			? FMath::Max(FirstWindow * 0.5f, FirstWindow - Lead)
			: -1.0f;
	}

	// Attack clips are one-shots. A looping section must not keep the action busy forever.
	inline bool IsStalled(float Position, double Now, float& FurthestPosition, double& LastProgress)
	{
		if (Position > FurthestPosition + KINDA_SMALL_NUMBER)
		{
			FurthestPosition = Position;
			LastProgress = Now;
		}
		return Now - LastProgress >= 1.0;
	}
}
