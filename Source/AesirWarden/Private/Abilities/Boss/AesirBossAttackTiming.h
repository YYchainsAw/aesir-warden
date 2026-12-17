#pragma once

#include "CoreMinimal.h"
#include "AI/Boss/AesirBossDecisionTypes.h"

class UAnimMontage;

namespace AesirBossAttackTiming
{
	inline constexpr float ComboPause = 0.35f;
	inline constexpr float ComboCooldown = 7.0f;
	inline constexpr float PhaseLockLead = 0.28f;

	inline bool ShouldEnterPhaseTwo(bool bObjective, float Health, float MaxHealth)
	{
		return bObjective && Health > 0.0f && MaxHealth > 0.0f && Health <= MaxHealth * 0.5f;
	}

	inline bool IsOpener(EAesirBossAction Action)
	{
		return Action == EAesirBossAction::LightAttack || Action == EAesirBossAction::GapCloserSkill;
	}

	inline bool CanLink(bool bPhaseTwo, double Now, double ReadyAt, float Distance, float Facing)
	{
		return bPhaseTwo && Now >= ReadyAt && Distance <= 330.0f && Facing >= 0.5f;
	}

	float LastWindowEnd(const UAnimMontage& Montage);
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
