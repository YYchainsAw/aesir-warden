#include "AI/Boss/AesirBossActionComponent.h"

#include "AesirWarden.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "TimerManager.h"
#include "AI/Boss/AesirBossAdaptationSubsystem.h"
#include "Engine/GameInstance.h"
#include "AI/Boss/AesirBossTelemetryTypes.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/Boss/AesirBossAttackTiming.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Tags/AesirGameplayTags.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "AbilitySystemInterface.h"
#include "Abilities/GameplayAbility.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Engine/World.h"
#include "GameplayAbilitySpec.h"

namespace
{
constexpr bool IsExecutableBossAction(EAesirBossAction Action)
{
	// Schema v4 reserves slot 6. Older controller assets can retain stale enum keys.
	return Action <= EAesirBossAction::UnblockableAreaSkill && Action != EAesirBossAction::UseAbility;
}
}

UAesirBossActionComponent::UAesirBossActionComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UAesirBossActionComponent::InitializeForAvatar(APawn* InAvatar)
{
	EndEncounter();
	Avatar = InAvatar;
	// Keep both phases resident across resets, including the rarely used follow-throughs.
	if (InAvatar && !BladeClips)
	{
		BladeClips = UAssetManager::GetStreamableManager().RequestAsyncLoad(AesirBossAttackTiming::BladePaths());
	}
	CurrentActionTarget = nullptr;

	if (UAbilitySystemComponent* AbilitySystem = ResolveAbilitySystem())
	{
		AbilitySystem->InitAbilityActorInfo(InAvatar, InAvatar);
	}

	GrantConfiguredAbilities();
}

void UAesirBossActionComponent::BeginEncounter()
{
	EndEncounter();
	if (UAbilitySystemComponent* ASC = ResolveAbilitySystem())
	{
		PhaseHealthHandle = ASC->GetGameplayAttributeValueChangeDelegate(
			UAesirAttributeSet::GetHealthAttribute()).AddUObject(this, &ThisClass::HandlePhaseHealth);
		RefreshPhase();
	}
}

void UAesirBossActionComponent::EndEncounter()
{
	if (PhaseHealthHandle.IsValid())
	{
		if (UAbilitySystemComponent* ASC = ResolveAbilitySystem())
			ASC->GetGameplayAttributeValueChangeDelegate(
				UAesirAttributeSet::GetHealthAttribute()).Remove(PhaseHealthHandle);
		PhaseHealthHandle.Reset();
	}
	if (UWorld* World = GetWorld()) World->GetTimerManager().ClearTimer(PhaseBraceTimer);
	PhaseResumeAt = 0.;
	bPhaseTwo = false;
	bAlternateLight = false;
	bAlternateHeavy = false;
	ComboReadyAt = 0.0;
}

bool UAesirBossActionComponent::UseAlternateOpener(EAesirBossAction Action) const
{
	return (Action == EAesirBossAction::HeavyAttack && bAlternateHeavy) ||
		(Action == EAesirBossAction::LightAttack && bAlternateLight);
}

void UAesirBossActionComponent::RecordBladeOpener(EAesirBossAction Action)
{
	if (Action == EAesirBossAction::HeavyAttack) bAlternateHeavy = !bAlternateHeavy;
	if (Action == EAesirBossAction::LightAttack) bAlternateLight = !bAlternateLight;
}

void UAesirBossActionComponent::HandlePhaseHealth(const FOnAttributeChangeData& Change)
{
	RefreshPhase();
}

void UAesirBossActionComponent::RefreshPhase()
{
	auto* Enemy = Cast<AAesirEnemyCharacter>(GetAvatar());
	const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	if (bPhaseTwo || !IsValid(Enemy) || !Mode || Mode->GetMatchResult() != EAesirMatchResult::None ||
		!AesirBossAttackTiming::ShouldEnterPhaseTwo(Mode->GetMatchBoss() == Enemy,
			Enemy->GetGASHealth(), Enemy->GetGASMaxHealth()))
		return;

	bPhaseTwo = true;
	const double Now = GetWorld()->GetTimeSeconds();
	// While a stagger or a dodge owns the slot, defer the brace for a bounded
	// time. PlayPhaseBrace shortens this gate immediately when the slot is free.
	PhaseResumeAt = Now + AesirBossAttackTiming::PhaseMaxWait;
	ComboReadyAt = Now + AesirBossAttackTiming::PhaseFirstLinkDelay;
	// Close the old trace before advertising a safe approach. Do not freeze the player
	// or grant the boss invulnerability. Let any poise break from this hit resolve first.
	const bool bInterrupted = Enemy->IsAttacking();
	if (auto* Combat = Enemy->FindComponentByClass<UAesirCombatComponent>(); Combat && bInterrupted)
		Combat->CancelAttack(.12f);
	GetWorld()->GetTimerManager().SetTimer(PhaseBraceTimer, this, &ThisClass::PlayPhaseBrace,
		AesirBossAttackTiming::PhaseBraceDelay, false);
	UE_LOG(LogAesirWarden, Display, TEXT("BOSS_PHASE_TWO actor=%s health=%.1f max=%.1f interrupt=%d at=%.3f"),
		*GetNameSafe(Enemy), Enemy->GetGASHealth(), Enemy->GetGASMaxHealth(), bInterrupted, Now);
}

void UAesirBossActionComponent::PlayPhaseBrace()
{
	auto* Enemy = Cast<AAesirEnemyCharacter>(GetAvatar());
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (!bPhaseTwo || !IsValid(Enemy) || Enemy->IsDead() || !Mode || Mode->GetMatchBoss() != Enemy ||
		Mode->GetMatchResult() != EAesirMatchResult::None || GetWorld()->GetTimeSeconds() >= PhaseResumeAt)
		return;

	auto* Mesh = Enemy->GetMesh();
	auto* Anim = Mesh ? Mesh->GetAnimInstance() : nullptr;
	const bool bFree = !Enemy->IsStunned() && !Enemy->IsDodging() && !Enemy->IsDefending() &&
		!Enemy->IsExecutingMovementAction() && !Enemy->IsAttacking();
	const double Now = GetWorld()->GetTimeSeconds();
	constexpr float Retry = .08f;
	// BladeClips retains this sequence across retries. Never flush async loading on
	// encounter entry or on the threshold hit, even on an immediate arena transfer.
	auto* PhaseBrace = Cast<UAnimSequence>(AesirBossAttackTiming::PhaseBracePath().ResolveObject());
	if (PhaseBrace && PhaseBrace->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad)) PhaseBrace = nullptr;
	const bool bStreaming = !PhaseBrace && BladeClips && !BladeClips->HasLoadCompleted();
	if ((!bFree || bStreaming) && Now + Retry < PhaseResumeAt)
	{
		GetWorld()->GetTimerManager().SetTimer(PhaseBraceTimer, this, &ThisClass::PlayPhaseBrace, Retry, false);
		return;
	}
	const double StartedAt = PhaseResumeAt - AesirBossAttackTiming::PhaseMaxWait;
	const float Length = AesirBossAttackTiming::BraceDuration(Now - StartedAt);
	PhaseResumeAt = AesirBossAttackTiming::BraceResumeAt(StartedAt, Now);
	ComboReadyAt = FMath::Max(ComboReadyAt, PhaseResumeAt + 1.85);
	bool bPlayed = false;
	if (bFree && Anim && PhaseBrace && Mesh->GetSkeletalMeshAsset() &&
		PhaseBrace->GetSkeleton() == Mesh->GetSkeletalMeshAsset()->GetSkeleton() && PhaseBrace->GetPlayLength() > 0.f)
	{
		bPlayed = Anim->PlaySlotAnimationAsDynamicMontage(PhaseBrace, TEXT("DefaultSlot"), .16f, .24f,
			PhaseBrace->GetPlayLength() / Length) != nullptr;
	}
	// The phase-changing hit has already resolved. Reward the next clean contact
	// only while the new stance is visible and the boss cannot attack.
	if (bPlayed)
	{
		auto* Poise = Enemy->FindComponentByClass<UAesirPoiseComponent>();
		const float Duration = static_cast<float>(PhaseResumeAt - Now);
		if (Poise && !Poise->IsCounterWindowOpen() && Poise->OpenCounterWindow(Duration))
			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_BLADE_OPENING recovery=PhaseBrace duration=%.2f"), Duration);
	}
	if (auto* VFX = GetWorld()->GetSubsystem<UAesirCombatVFXSubsystem>())
		VFX->SpawnBossPhaseShift(Enemy);
	if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->PlayCue(EAesirAudioCue::BossPhase, Enemy->GetActorLocation());
	UE_LOG(LogAesirWarden, Display, TEXT("BOSS_PHASE_BRACE played=%d free=%d wait=%.3f resume=%.3f first_link=%.3f"),
		bPlayed, bFree, Now - StartedAt, PhaseResumeAt, ComboReadyAt);
}

bool UAesirBossActionComponent::PrepareFollowThrough(
	EAesirBossAction Opener, double OpenerAt, FAesirBossComboSample& Sample) const
{
	const auto Next = AesirBossAttackTiming::FollowUp(Opener, bStartingFollowThrough);
	const auto* Enemy = Cast<AAesirEnemyCharacter>(GetAvatar());
	AActor* Target = GetCurrentActionTarget();
	const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	Sample.Result = TEXT("InvalidState");
	if (!Next.IsSet() || !bPhaseTwo || !IsValid(Enemy) || !IsValid(Target) || Enemy->IsDead() ||
		Enemy->IsStunned() || !Mode || Mode->GetMatchBoss() != Enemy || !Mode->IsMatchPlayer(Target) ||
		Mode->GetMatchResult() != EAesirMatchResult::None)
		return false;

	const double Now = GetWorld()->GetTimeSeconds();
	const FVector Delta = Target->GetActorLocation() - Enemy->GetActorLocation();
	Sample.Candidate = Next.GetValue();
	Sample.WorldTimeSeconds = Now;
	Sample.CooldownRemaining = FMath::Max(0.0, ComboReadyAt - Now);
	Sample.DistanceCm = Delta.Size();
	Sample.Facing = FVector::DotProduct(Delta.GetSafeNormal2D(), Enemy->GetActorForwardVector());
	if (!AesirBossAttackTiming::CanLink(bPhaseTwo, OpenerAt, ComboReadyAt, Sample.DistanceCm, Sample.Facing))
	{
		Sample.Result = Sample.CooldownRemaining > 0.f ? TEXT("Cooldown") :
			OpenerAt < ComboReadyAt ? TEXT("CooldownAtOpener") : TEXT("OutsideArc");
		return false;
	}

	// Check cost and cooldown before cutting the opener's recovery. The full activation
	// check can run only once the combat component has released its previous attack.
	UAbilitySystemComponent* ASC = ResolveAbilitySystem();
	const auto Class = ActionAbilities.FindRef(Sample.Candidate);
	const auto* Spec = ASC && Class ? ASC->FindAbilitySpecFromClass(Class) : nullptr;
	Sample.Result = TEXT("Unavailable");
	return Spec && Spec->Ability && !Spec->IsActive() && ASC->AbilityActorInfo.IsValid() &&
		!ASC->HasMatchingGameplayTag(AesirGameplayTags::Cooldown_Boss_GlobalAttack) &&
		Spec->Ability->CheckCooldown(Spec->Handle, ASC->AbilityActorInfo.Get()) &&
		Spec->Ability->CheckCost(Spec->Handle, ASC->AbilityActorInfo.Get());
}

bool UAesirBossActionComponent::StartFollowThrough(
	EAesirBossAction Opener, double OpenerAt, FAesirBossComboSample& Sample)
{
	// CancelAttack may have fired gameplay delegates. Revalidate before committing.
	if (!PrepareFollowThrough(Opener, OpenerAt, Sample) || !CanExecuteAction(Sample.Candidate, GetCurrentActionTarget()))
		return false;

	// Suppress recursion even if a hit stop or a long montage outlasts the cooldown.
	TGuardValue<bool> StartingFollowThrough(bStartingFollowThrough, true);
	FollowThroughVariant.Reset();
	if (!ResolveAbilitySystem()->TryActivateAbilityByClass(ActionAbilities.FindRef(Sample.Candidate)) ||
		!IsActionActive(Sample.Candidate))
	{
		Sample.Result = TEXT("ActivationFailed");
		return false;
	}

	Sample.Result = TEXT("Started");
	Sample.Variant = FollowThroughVariant;
	const auto* Adaptation = UGameInstance::GetSubsystem<UAesirBossAdaptationSubsystem>(GetWorld()->GetGameInstance());
	ComboReadyAt = GetWorld()->GetTimeSeconds() +
		(Adaptation ? Adaptation->GetTuning().ComboCooldown : AesirBossAttackTiming::ComboCooldown);
	UE_LOG(LogAesirWarden, Display, TEXT("BOSS_PHASE_COMBO opener=%s follow=%s variant=%s next=%.3f"),
		*UEnum::GetValueAsString(Opener),
		*StaticEnum<EAesirBossAction>()->GetNameStringByValue(static_cast<int64>(Sample.Candidate)),
		*Sample.Variant, ComboReadyAt);
	return true;
}

FAesirBossActionOutcome UAesirBossActionComponent::TryExecuteAction(
	EAesirBossAction Action,
	AActor* Target)
{
	auto Resolve = [this, Action, Target](
		EAesirBossActionResult Result)
	{
		const FAesirBossActionOutcome Outcome =
			MakeOutcome(Action, Result, Target);
		PublishOutcome(Outcome);
		return Outcome;
	};

	const EAesirBossActionResult ValidationResult =
		ValidateAction(Action, Target);
	if (ValidationResult != EAesirBossActionResult::Accepted)
		return Resolve(ValidationResult);

	UAbilitySystemComponent* AbilitySystem = ResolveAbilitySystem();
	const TSubclassOf<UGameplayAbility>* AbilityClass =
		ActionAbilities.Find(Action);

	CurrentActionTarget = Target;

	// All eight configured actions run over time. GAS can return true even when
	// commit, montage startup or the initial MoveTo failed synchronously.
	if (!AbilitySystem->TryActivateAbilityByClass(*AbilityClass) ||
		!IsActionActive(Action))
	{
		CurrentActionTarget = nullptr;
		return Resolve(EAesirBossActionResult::BlockedByGAS);
	}

	return Resolve(EAesirBossActionResult::Accepted);
}

bool UAesirBossActionComponent::CancelAction(
	EAesirBossAction Action)
{
	if (!IsExecutableBossAction(Action)) return false;
	const TSubclassOf<UGameplayAbility>* AbilityClass =
		ActionAbilities.Find(Action);
	UAbilitySystemComponent* AbilitySystem = ResolveAbilitySystem();

	if (!AbilityClass || !AbilityClass->Get() || !IsValid(AbilitySystem))
	{
		return false;
	}

	FGameplayAbilitySpec* AbilitySpec =
		AbilitySystem->FindAbilitySpecFromClass(*AbilityClass);
	if (!AbilitySpec || !AbilitySpec->IsActive())
	{
		return false;
	}

	AbilitySystem->CancelAbilityHandle(AbilitySpec->Handle);
	return true;
}

bool UAesirBossActionComponent::CanExecuteAction(
	EAesirBossAction Action,
	AActor* Target) const
{
	return ValidateAction(Action, Target) ==
		EAesirBossActionResult::Accepted;
}

bool UAesirBossActionComponent::IsActionActive(
	EAesirBossAction Action) const
{
	if (!IsExecutableBossAction(Action)) return false;
	const TSubclassOf<UGameplayAbility>* AbilityClass =
		ActionAbilities.Find(Action);
	UAbilitySystemComponent* AbilitySystem = ResolveAbilitySystem();

	if (!AbilityClass || !AbilityClass->Get() || !AbilitySystem)
		return false;

	const FGameplayAbilitySpec* AbilitySpec =
		AbilitySystem->FindAbilitySpecFromClass(*AbilityClass);

	return AbilitySpec && AbilitySpec->IsActive();
}

AActor* UAesirBossActionComponent::GetCurrentActionTarget() const
{
	return CurrentActionTarget;
}

APawn* UAesirBossActionComponent::GetAvatar() const
{
	return Avatar;
}

UAbilitySystemComponent*
UAesirBossActionComponent::ResolveAbilitySystem() const
{
	const IAbilitySystemInterface* AbilitySystemOwner =
		Cast<IAbilitySystemInterface>(GetAvatar());

	return AbilitySystemOwner
		? AbilitySystemOwner->GetAbilitySystemComponent()
		: nullptr;
}

bool UAesirBossActionComponent::ActionRequiresTarget(
	EAesirBossAction Action) const
{
	return Action == EAesirBossAction::LightAttack ||
		Action == EAesirBossAction::HeavyAttack ||
		Action == EAesirBossAction::Pursue ||
		Action == EAesirBossAction::Disengage ||
		Action == EAesirBossAction::GapCloserSkill ||
		Action == EAesirBossAction::UnblockableAreaSkill;
}

bool UAesirBossActionComponent::IsDefeatedTarget(AActor* Target)
{
	if (!IsValid(Target)) return false;
	if (const auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Target))
	{
		if (ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Dead)) return true;
		if (const auto* Attributes = ASC->GetSet<UAesirAttributeSet>())
			return Attributes->GetMaxHealth() > 0.f && Attributes->GetHealth() <= 0.f;
	}
	const auto* Health = Target->FindComponentByClass<UAesirHealthComponent>();
	return Health && Health->IsDead();
}

EAesirBossActionResult UAesirBossActionComponent::ValidateAction(
	EAesirBossAction Action,
	AActor* Target) const
{
	APawn* ControlledAvatar = GetAvatar();
	if (!IsValid(ControlledAvatar))
		return EAesirBossActionResult::InvalidAvatar;

	if (!ControlledAvatar->HasAuthority())
		return EAesirBossActionResult::NotAuthority;

	if (!IsExecutableBossAction(Action))
		return EAesirBossActionResult::NotConfigured;

	// Defend and Dodge can run without a target, but a supplied target must
	// still belong to this encounter when a delayed model answer arrives.
	if ((ActionRequiresTarget(Action) || Target) &&
		(!IsValid(Target) || Target == ControlledAvatar ||
		 Target->GetWorld() != ControlledAvatar->GetWorld() || IsDefeatedTarget(Target)))
		return EAesirBossActionResult::InvalidTarget;

	if (const AAesirEnemyCharacter* EnemyAvatar =
		Cast<AAesirEnemyCharacter>(ControlledAvatar))
	{
		if (EnemyAvatar->IsDead())
			return EAesirBossActionResult::Dead;

		if (EnemyAvatar->IsStunned())
			return EAesirBossActionResult::Stunned;

		if (bPhaseTwo && GetWorld()->GetTimeSeconds() < PhaseResumeAt)
			return EAesirBossActionResult::Busy;

		// Use the same gate for the policy mask and actual execution.
		// This overlaps the montage tail rather than adding time after it.
		if (const auto* Poise = EnemyAvatar->FindComponentByClass<UAesirPoiseComponent>();
			Poise && Poise->IsInCounterRecovery())
			return EAesirBossActionResult::Busy;

		if (EnemyAvatar->IsAttacking() ||
			EnemyAvatar->IsDodging() ||
			EnemyAvatar->IsDefending() ||
			EnemyAvatar->IsExecutingMovementAction())
		{
			return EAesirBossActionResult::Busy;
		}
	}

	UAbilitySystemComponent* AbilitySystem = ResolveAbilitySystem();
	if (!IsValid(AbilitySystem))
		return EAesirBossActionResult::MissingAbilitySystem;

	const TSubclassOf<UGameplayAbility>* AbilityClass =
		ActionAbilities.Find(Action);
	if (!AbilityClass || !AbilityClass->Get())
		return EAesirBossActionResult::NotConfigured;

	const FGameplayAbilitySpec* AbilitySpec =
		AbilitySystem->FindAbilitySpecFromClass(*AbilityClass);
	if (!AbilitySpec)
		return EAesirBossActionResult::AbilityNotGranted;

	if (AbilitySpec->IsActive())
		return EAesirBossActionResult::Busy;

	if (!AbilitySpec->Ability ||
		!AbilitySystem->AbilityActorInfo.IsValid() ||
		!AbilitySpec->Ability->CanActivateAbility(
			AbilitySpec->Handle,
			AbilitySystem->AbilityActorInfo.Get()))
	{
		return EAesirBossActionResult::BlockedByGAS;
	}

	if (Action == EAesirBossAction::Pursue && IsValid(Target))
	{
		if (FVector::Dist2D(ControlledAvatar->GetActorLocation(), Target->GetActorLocation()) <= 200.0f)
		{
			return EAesirBossActionResult::BlockedByGAS;
		}
	}

	return EAesirBossActionResult::Accepted;
}

void UAesirBossActionComponent::GrantConfiguredAbilities()
{
	APawn* ControlledAvatar = GetAvatar();
	UAbilitySystemComponent* AbilitySystem = ResolveAbilitySystem();

	if (!IsValid(ControlledAvatar) ||
		!ControlledAvatar->HasAuthority() ||
		!IsValid(AbilitySystem))
	{
		return;
	}

	for (const TPair<EAesirBossAction,
		TSubclassOf<UGameplayAbility>>& Pair : ActionAbilities)
	{
		if (!IsExecutableBossAction(Pair.Key) || !Pair.Value ||
			AbilitySystem->FindAbilitySpecFromClass(Pair.Value))
		{
			continue;
		}

		AbilitySystem->GiveAbility(
			FGameplayAbilitySpec(
				Pair.Value,
				1,
				INDEX_NONE,
				ControlledAvatar));
	}
}

FAesirBossActionOutcome UAesirBossActionComponent::MakeOutcome(
	EAesirBossAction Action,
	EAesirBossActionResult Result,
	AActor* Target) const
{
	FAesirBossActionOutcome Outcome;
	Outcome.Action = Action;
	Outcome.Result = Result;
	Outcome.Target = Target;

	if (const UWorld* World = GetWorld())
		Outcome.WorldTimeSeconds = World->GetTimeSeconds();

	return Outcome;
}

void UAesirBossActionComponent::PublishOutcome(
	const FAesirBossActionOutcome& Outcome)
{
	if (!Outcome.WasAccepted())
	{
		UE_LOG(LogAesirWarden, Verbose,
			TEXT("BOSS_ACTION_REJECTED action=%s reason=%s target=%s time=%.3f"),
			*UEnum::GetValueAsString(Outcome.Action),
			*UEnum::GetValueAsString(Outcome.Result),
			*GetNameSafe(Outcome.Target.Get()),
			Outcome.WorldTimeSeconds);
	}

	OnActionResolved.Broadcast(Outcome);
}
