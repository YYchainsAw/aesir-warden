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
	FSoftObjectPath BladePath(const FBladeMove& Move);
	FSoftObjectPath PhaseBracePath();
	TArray<FSoftObjectPath> BladePaths();
	inline constexpr float ComboPause = 0.35f;
	inline constexpr float ComboCooldown = 7.0f;
	inline constexpr float PhaseLockLead = 0.28f;
	inline constexpr float PhaseBreather = 2.05f;
	inline constexpr float PhaseBraceDelay = 0.12f;
	inline constexpr float PhaseMaxWait = 2.75f;
	inline constexpr float BraceDuration(double Wait)
	{
		return Wait > .4 ? .88f : 1.25f;
	}
	inline constexpr float PhaseFirstLinkDelay = PhaseBreather + 1.85f;

	// Even a late, shorter brace needs enough time for one heavy retaliation.
	inline double BraceResumeAt(double PhaseStart, double BraceStart)
	{
		return FMath::Max(PhaseStart + PhaseBreather, BraceStart + BraceDuration(BraceStart - PhaseStart) + .55);
	}
	static_assert(PhaseBraceDelay + BraceDuration(PhaseBraceDelay) < PhaseBreather && PhaseBreather < PhaseFirstLinkDelay);

	// Count actual HP hits in this clip, not notify windows. A missed or
	// blocked opener still gives the return the full first-contact budget.
	inline float ContactDamageScale(int32 PreviousHits)
	{
		return PreviousHits <= 0 ? 0.70f : (PreviousHits == 1 ? 0.25f : 0.15f);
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
		if (bFollow) return bPhaseTwo ? 2.7f : 0.f;
		if (bPhaseTwo && !bLinkDeclined) return 0.f;
		if (Action == EAesirBossAction::HeavyAttack || Action == EAesirBossAction::UnblockableAreaSkill ||
			Action == EAesirBossAction::GapCloserSkill)
			return 2.5f;
		// The two phase-one light clips both commit to three cuts. Only the
		// last trace can offer a short punish, never the gaps between cuts.
		if (Action == EAesirBossAction::LightAttack) return bPhaseTwo ? 1.45f : 1.2f;
		return 0.f;
	}

	inline float LinkDelay(EAesirBossAction Opener)
	{
		// Light starts much faster than heavy. Keep a dodge opportunity after the slam.
		return Opener == EAesirBossAction::HeavyAttack ? 0.55f : ComboPause;
	}

	// Eligibility is locked at the start of the opener. Sample range and facing
	// at the end so a successful dodge can still avoid a follow-through.
	inline bool CanLink(bool bPhaseTwo, double OpenerAt, double ReadyAt, float Distance, float Facing)
	{
		return bPhaseTwo && OpenerAt >= ReadyAt && Distance <= 330.0f && Facing >= 0.5f;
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
