#pragma once

#include "CoreMinimal.h"
#include "AI/Boss/AesirBossDecisionTypes.h"

class UAnimMontage;
class UAnimSequence;

namespace AesirBossAttackTiming
{
	inline constexpr float ReversalWindowStart = 0.47f;
	inline constexpr float ReversalWindowEnd = 0.66f;
	inline constexpr float CleaveWindowStart = 0.77f;
	inline constexpr float CleaveWindowEnd = 0.99f;
	inline constexpr float ComboPause = 0.35f;
	inline constexpr float ComboCooldown = 7.0f;
	inline constexpr float PhaseLockLead = 0.28f;

	inline bool ShouldEnterPhaseTwo(bool bObjective, float Health, float MaxHealth)
	{
		return bObjective && Health > 0.0f && MaxHealth > 0.0f && Health <= MaxHealth * 0.5f;
	}

	inline TOptional<EAesirBossAction> FollowUp(EAesirBossAction Action, bool bAlreadyChained)
	{
		if (bAlreadyChained)
			return {};
		switch (Action)
		{
		case EAesirBossAction::HeavyAttack:
			return EAesirBossAction::LightAttack;
		case EAesirBossAction::LightAttack:
		case EAesirBossAction::GapCloserSkill:
		case EAesirBossAction::UnblockableAreaSkill:
			return EAesirBossAction::HeavyAttack;
		default:
			return {};
		}
	}

	inline float LinkDelay(EAesirBossAction Opener)
	{
		// Light starts much faster than heavy. Keep a dodge opportunity after the slam.
		return Opener == EAesirBossAction::HeavyAttack ? 0.55f : ComboPause;
	}

	inline bool CanLink(bool bPhaseTwo, double Now, double ReadyAt, float Distance, float Facing)
	{
		return bPhaseTwo && Now >= ReadyAt && Distance <= 330.0f && Facing >= 0.5f;
	}

	// Single-swing phase-two clips retain the original attack's slot and damage notify.
	UAnimMontage* BladeMontage(const UAnimMontage& Opener, UAnimSequence* Sequence, float Start, float End);
	float ReversalStart(const UAnimMontage& Montage);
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
