#pragma once

#include "CoreMinimal.h"
#include "AI/Boss/AesirBossDecisionTypes.h"

class UAnimMontage;
class UAnimSequence;

namespace AesirBossAttackTiming
{
	struct FContact
	{
		float Start;
		float End;
	};

	struct FBladeMove
	{
		const TCHAR* Clip;
		TConstArrayView<FContact> Contacts;
		bool bCombatFolder = false;
	};

	const FBladeMove* SelectBladeMove(EAesirBossAction Action, bool bPhaseTwo, bool bFollow, bool bAlternate = false);
	UAnimSequence* LoadBladeSequence(const FBladeMove& Move);
	inline constexpr float ComboPause = 0.35f;
	inline constexpr float ComboCooldown = 7.0f;
	inline constexpr float PhaseLockLead = 0.28f;

	// Count actual HP hits in this clip, not notify windows. A missed or
	// blocked opener should leave the first connecting return at full power.
	inline float ContactDamageScale(int32 PreviousHits)
	{
		return PreviousHits <= 0 ? 1.f : (PreviousHits == 1 ? 0.5f : 0.35f);
	}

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

	// Phase two openers must finish the link decision before exposing the boss.
	inline float OpeningDuration(EAesirBossAction Action, bool bPhaseTwo, bool bFollow, bool bLinkDeclined)
	{
		if (bFollow) return bPhaseTwo ? 1.9f : 0.f;
		if (bPhaseTwo && !bLinkDeclined) return 0.f;
		if (Action == EAesirBossAction::HeavyAttack || Action == EAesirBossAction::UnblockableAreaSkill)
			return bPhaseTwo ? 1.75f : 1.55f;
		return bPhaseTwo && Action == EAesirBossAction::LightAttack ? 1.45f : 0.f;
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

	UAnimMontage* BladeMontage(const UAnimMontage& Opener, UAnimSequence* Sequence, TConstArrayView<FContact> Contacts);
	bool IsReturnWindup(const UAnimMontage& Montage, float Position, float Lead);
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
