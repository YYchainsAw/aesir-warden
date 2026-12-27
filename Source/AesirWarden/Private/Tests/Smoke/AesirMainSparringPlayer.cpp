// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Tests/Smoke/AesirMainSparringPlayer.h"

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "Abilities/AesirPlayerAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/CapsuleComponent.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "GameFramework/Character.h"
#include "HAL/PlatformTime.h"
#include "Tags/AesirGameplayTags.h"
#include "Tests/Smoke/AesirCompanionSmokeHelpers.h"

namespace AesirMainSparring
{
bool IsProfile(const FString& Profile)
{
	return Profile == TEXT("SparAggressive") || Profile == TEXT("SparBalanced") ||
		Profile == TEXT("SparCounter") || Profile == TEXT("SparDefensive");
}

// Direct sparring skips the arena gate. Use the same navigable spawn in single and retry runs.
bool PlaceAlice(const AActor& Player, const AActor& Boss)
{
	UWorld* World = Player.GetWorld();
	for (TActorIterator<AAesirCompanionCharacter> It(World); It; ++It)
	{
		if (It->GetCompanionId() != FName(TEXT("companion.alice")) || !It->GetController()) continue;
		FVector Spawn;
		return AesirCompanionSmoke::FindNavLocationAround(World, Boss.GetActorLocation(),
			420.f, 510.f, Boss.GetActorRightVector(), It->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(),
			{ *It, &Boss, &Player }, Spawn) && It->TeleportTo(Spawn, (Boss.GetActorLocation() - Spawn).Rotation());
	}
	return false;
}

bool PlacePlayer(AAesirPlayerCharacter* Player, const ACharacter* Boss, float& PlacementDistance)
{
	const FVector Forward = Boss->GetActorForwardVector().GetSafeNormal2D();
	for (const float CandidateDistance : { 340.0f, 260.0f, 180.0f })
	{
		FVector Candidate = Boss->GetActorLocation() + Forward * CandidateDistance;
		Candidate.Z += Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
			- Boss->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		if (Player->TeleportTo(Candidate, (-Forward).Rotation()))
		{
			PlacementDistance = CandidateDistance;
			return true;
		}
	}
	return false;
}

void FPlayer::Begin(const FString& InProfile, int32 Seed, double CombatStartedAt)
{
	ReleaseGuard();
	Profile = InProfile;
	SparRng.Initialize(Seed);
	StartedAt = CombatStartedAt;
	NextSparDecisionAt = StartedAt + 0.15;
	SparAttacks = SparGuards = SparEvades = 0;
}

void FPlayer::ReleaseGuard()
{
	if (!bSparGuardHeld) return;
	bSparGuardHeld = false;
	if (const UAbilitySystemComponent* ASC = GuardAbilitySystem.Get())
	{
		if (AActor* Avatar = ASC->GetAvatarActor())
		{
			const FGameplayTag ReleaseTag = FGameplayTag::RequestGameplayTag(TEXT("Event.Player.Guard.Release"), false);
			if (ReleaseTag.IsValid())
				UAbilitySystemBlueprintLibrary::SendGameplayEventToActor(Avatar, ReleaseTag, FGameplayEventData());
		}
	}
	GuardAbilitySystem.Reset();
}

void FPlayer::Tick(AActor* Boss, AAesirCombatPrototypePlayerController* Controller)
{
	auto* Player = Cast<AAesirPlayerCharacter>(Controller->GetPawn());
	const auto* BossEnemy = Cast<AAesirEnemyCharacter>(Boss);
	UAbilitySystemComponent* PlayerASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player);
	const auto* PlayerHealth = Player ? Player->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	if (!Player || !Boss || !BossEnemy || !PlayerASC || !PlayerHealth || PlayerHealth->IsDead())
	{
		ReleaseGuard();
		return;
	}

	const FVector ToBoss = Boss->GetActorLocation() - Player->GetActorLocation();
	const FRotator AimRotation = ToBoss.Rotation();
	if (UAesirTargetingComponent* Targeting = Player->FindComponentByClass<UAesirTargetingComponent>())
	{
		if (!Targeting->IsLockedOn())
		{
			Controller->SetControlRotation(AimRotation);
			if (ToBoss.Size2D() <= 1450.0f)
			{
				Targeting->ToggleLockOn();
			}
		}
	}
	else
	{
		Controller->SetControlRotation(AimRotation);
	}

	if (bSparGuardHeld && !PlayerASC->HasMatchingGameplayTag(AesirGameplayTags::State_Blocking))
	{
		bSparGuardHeld = false;
	}

	float GuardPressureRatio = 0.0f;
	if (const UAesirPlayerAttributeSet* PlayerAttrs = PlayerASC->GetSet<UAesirPlayerAttributeSet>())
	{
		if (PlayerAttrs->GetMaxGuardPressure() > 0.0f)
		{
			GuardPressureRatio = PlayerAttrs->GetGuardPressure() / PlayerAttrs->GetMaxGuardPressure();
		}
	}

	const double Now = FPlatformTime::Seconds();
	const bool bBossAttacking = BossEnemy->IsAttacking();
	const bool bBossStunned = BossEnemy->IsStunned();
	// Read the same openings shown in combat. Do not change the baseline profiles
	// or grant the player interrupts, extra input ticks or guaranteed hits.
	const bool bCounterProfile = Profile == TEXT("SparCounter");
	const auto* Poise = bCounterProfile ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
	const bool bRiposte = bCounterProfile && (Player->HasGuardCounterWindow() || Player->HasEvadeCounterWindow());
	const bool bPunish = bCounterProfile && (bRiposte || bBossStunned || (Poise && Poise->IsInCounterRecovery()));
	if (bSparGuardHeld && (Now >= SparGuardReleaseAt || GuardPressureRatio >= 0.75f || bBossStunned || bPunish))
	{
		ReleaseGuard();
	}

	const float Dist = Boss->GetDistanceTo(Player);
	const float StrafeSign = (FMath::FloorToInt(static_cast<float>(Now - StartedAt) / 2.2f) % 2 == 0)
		? 1.0f : -1.0f;

	float ForwardInput = 0.0f;
	float RightInput = 0.0f;
	if (Profile == TEXT("SparAggressive") || bCounterProfile)
	{
		if (Dist > 190.0f)
		{
			ForwardInput = 1.0f;
			RightInput = 0.15f * StrafeSign;
		}
		else
		{
			RightInput = 0.45f * StrafeSign;
		}
	}
	else if (Profile == TEXT("SparBalanced"))
	{
		if (Dist > 235.0f)
		{
			ForwardInput = 0.85f;
			RightInput = 0.35f * StrafeSign;
		}
		else if (Dist < 150.0f)
		{
			ForwardInput = -0.50f;
			RightInput = 0.60f * StrafeSign;
		}
		else
		{
			RightInput = 0.65f * StrafeSign;
		}
	}
	else
	{
		if (bBossStunned)
		{
			ForwardInput = Dist > 185.0f ? 0.90f : 0.0f;
			RightInput = 0.20f * StrafeSign;
		}
		else if (Dist > 310.0f)
		{
			ForwardInput = 0.70f;
			RightInput = 0.45f * StrafeSign;
		}
		else if (Dist < 220.0f)
		{
			ForwardInput = -0.75f;
			RightInput = 0.65f * StrafeSign;
		}
		else
		{
			RightInput = 0.75f * StrafeSign;
		}
	}

	const UAesirCombatComponent* PlayerCombat = Player->FindComponentByClass<UAesirCombatComponent>();
	const UAesirCombatStateComponent* PlayerState = Player->FindComponentByClass<UAesirCombatStateComponent>();
	const bool bInHitReact = PlayerState && PlayerState->IsInCombatState(EAesirCombatState::HitReact);
	const bool bPlayerBusy = bInHitReact || Player->IsEvading() || (PlayerCombat && PlayerCombat->IsAttacking());

	if (!bSparGuardHeld && !bPlayerBusy && (ForwardInput != 0.0f || RightInput != 0.0f))
	{
		Player->DoMove(RightInput, ForwardInput);
	}

	if (Now < NextSparDecisionAt)
	{
		return;
	}
	NextSparDecisionAt = Now + 0.25;
	if (bPlayerBusy)
	{
		return;
	}

	auto StartGuard = [this, PlayerASC, Now, GuardPressureRatio](double HoldSeconds)
	{
		if (bSparGuardHeld || GuardPressureRatio >= 0.70f)
		{
			return;
		}
		const FGameplayTag GuardTag = FGameplayTag::RequestGameplayTag(TEXT("Ability.Player.Guard"), false);
		if (GuardTag.IsValid() && PlayerASC->TryActivateAbilitiesByTag(FGameplayTagContainer(GuardTag)))
		{
			bSparGuardHeld = true;
			GuardAbilitySystem = PlayerASC;
			SparGuardReleaseAt = Now + HoldSeconds;
			++SparGuards;
		}
	};

	auto StartEvade = [this, Player, StrafeSign](float EvadeForward)
	{
		ReleaseGuard();
		Player->DoMove(0.55f * StrafeSign, EvadeForward);
		Player->DoEvade();
		if (Player->IsEvading())
		{
			++SparEvades;
		}
	};

	auto StartAttack = [this, Player, PlayerCombat](float HeavyChance)
	{
		ReleaseGuard();
		if (SparRng.FRand() < HeavyChance)
		{
			Player->DoHeavyAttack();
		}
		else
		{
			Player->DoLightAttack();
		}
		if (PlayerCombat && PlayerCombat->IsAttacking())
		{
			++SparAttacks;
		}
	};

	const float Roll = SparRng.FRand();
	if (Profile == TEXT("SparAggressive"))
	{
		if (bBossAttacking && Dist < 300.0f)
		{
			if (Roll < 0.30f)
			{
				StartEvade(-1.0f);
			}
			else if (Roll < 0.45f)
			{
				StartGuard(0.55);
			}
			else if (Dist <= 235.0f)
			{
				StartAttack(0.35f);
			}
		}
		else if (Dist <= 235.0f)
		{
			StartAttack(0.35f);
		}
	}
	else if (bCounterProfile)
	{
		if (bPunish || !bBossAttacking)
		{
			if (Dist <= 235.f)
				StartAttack(bRiposte ? 0.f : bPunish ? 0.55f : 0.33f);
		}
		else if (Dist < 340.f && !bSparGuardHeld)
		{
			const auto* Combat = Boss->FindComponentByClass<UAesirCombatComponent>();
			EAesirAttackType Type;
			EAesirGuardInteraction Interaction;
			const bool bUnblockable = Combat && Combat->GetActiveTelegraph(Type, Interaction) &&
				Interaction == EAesirGuardInteraction::Unblockable;
			if (bUnblockable || GuardPressureRatio >= 0.7f || Roll < 0.4f)
				StartEvade(bUnblockable ? -1.f : 0.f);
			else
				StartGuard(0.75);
		}
	}
	else if (Profile == TEXT("SparBalanced"))
	{
		if (bBossAttacking && Dist < 340.0f)
		{
			if (Roll < 0.40f)
			{
				StartEvade(-1.0f);
			}
			else if (Roll < 0.80f)
			{
				StartGuard(0.75);
			}
		}
		else if (Dist <= 235.0f && (bBossStunned || Roll < 0.90f))
		{
			StartAttack(0.33f);
		}
	}
	else
	{
		if (bBossAttacking && Dist < 380.0f)
		{
			if (Roll < 0.45f)
			{
				StartGuard(0.95);
			}
			else if (Roll < 0.90f)
			{
				StartEvade(-1.0f);
			}
		}
		else if (bBossStunned && Dist <= 235.0f)
		{
			StartAttack(0.45f);
		}
		else if (Dist <= 235.0f)
		{
			if (Roll < 0.55f)
			{
				StartAttack(0.25f);
			}
			else
			{
				StartGuard(0.65);
			}
		}
	}
}
}

#endif
