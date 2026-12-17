#include "Abilities/Boss/AesirBossAttackAbility.h"

#include "AesirWarden.h"
#include "AesirBossAttackTiming.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "AnimNotifies/AnimNotify_PlayMontageNotify.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "AI/Boss/AesirBossActionComponent.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AI/Boss/AesirBossTelemetryComponent.h"
#include "Tags/AesirGameplayTags.h"
#include "AbilitySystemComponent.h"
#include "Combat/AesirCombatComponent.h"
#include "GameplayEffect.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "MotionWarpingComponent.h"

namespace
{
	EAesirAttackType ResolveAttackType(EAesirBossAction Action)
	{
		switch (Action)
		{
		case EAesirBossAction::LightAttack:
			return EAesirAttackType::Light;

		case EAesirBossAction::HeavyAttack:
			return EAesirAttackType::Heavy;

		case EAesirBossAction::GapCloserSkill:
			return EAesirAttackType::GapCloser;

		case EAesirBossAction::UnblockableAreaSkill:
			return EAesirAttackType::UnblockableArea;

		default:
			return EAesirAttackType::None;
		}
	}
}

UAesirBossAttackAbility::UAesirBossAttackAbility()
{
	NetExecutionPolicy =
		EGameplayAbilityNetExecutionPolicy::ServerOnly;

	ActivationBlockedTags.AddTag(
		AesirGameplayTags::Cooldown_Boss_GlobalAttack);
}

bool UAesirBossAttackAbility::CanActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayTagContainer* SourceTags,
	const FGameplayTagContainer* TargetTags,
	FGameplayTagContainer* OptionalRelevantTags) const
{
	if (!Super::CanActivateAbility(
		Handle,
		ActorInfo,
		SourceTags,
		TargetTags,
		OptionalRelevantTags))
	{
		return false;
	}

	// Some Blueprint children serialize empty ActivationBlockedTags, which
	// drops the constructor default. Enforce the shared attack recovery here.
	const UAbilitySystemComponent* AbilitySystem = ActorInfo
		? ActorInfo->AbilitySystemComponent.Get()
		: nullptr;
	if (AbilitySystem &&
		AbilitySystem->HasMatchingGameplayTag(
			AesirGameplayTags::Cooldown_Boss_GlobalAttack))
	{
		return false;
	}

	const AActor* AvatarActor = ActorInfo
		? ActorInfo->AvatarActor.Get()
		: nullptr;
	const UAesirCombatComponent* CombatComponent = AvatarActor
		? AvatarActor->FindComponentByClass<UAesirCombatComponent>()
		: nullptr;

	return IsValid(CombatComponent) &&
		CombatComponent->CanStartAttack(
			ResolveAttackType(AttackAction));
}

void UAesirBossAttackAbility::ActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	const FGameplayEventData* TriggerEventData)
{
	Super::ActivateAbility(
		Handle,
		ActorInfo,
		ActivationInfo,
		TriggerEventData);

	AActor* AvatarActor = ActorInfo
		? ActorInfo->AvatarActor.Get()
		: nullptr;
	ActiveCombatComponent = AvatarActor
		? AvatarActor->FindComponentByClass<UAesirCombatComponent>()
		: nullptr;

	if (!IsValid(ActiveCombatComponent) ||
		ResolveAttackType(AttackAction) == EAesirAttackType::None ||
		!CommitAbility(Handle, ActorInfo, ActivationInfo))
	{
		EndAbility(
			Handle,
			ActorInfo,
			ActivationInfo,
			true,
			true);
		return;
	}

	ActiveCombatComponent->OnAttackStateChanged.AddUniqueDynamic(
		this,
		&UAesirBossAttackAbility::HandleAttackStateChanged);
	ActiveCombatComponent->OnAttackWindowStarted.AddUniqueDynamic(
		this,
		&UAesirBossAttackAbility::HandleAttackWindowStarted);

	BeginTargetFacing(AvatarActor);
	ConfigureGapCloserMotionWarpTarget(AvatarActor);

	switch (AttackAction)
	{
	case EAesirBossAction::HeavyAttack:
		ActiveCombatComponent->TryHeavyAttack();
		break;

	case EAesirBossAction::GapCloserSkill:
		ActiveCombatComponent->TryGapCloserSkill();
		break;

	case EAesirBossAction::UnblockableAreaSkill:
		ActiveCombatComponent->TryUnblockableAreaSkill();
		break;

	default:
		ActiveCombatComponent->TryLightAttack();
		break;
	}

	// A failed Montage_Play can synchronously reset the combo and end this ability.
	if (!IsActive() || !IsValid(ActiveCombatComponent))
		return;

	UAnimInstance* Anim = ActorInfo->GetAnimInstance();
	const FAnimMontageInstance* Instance = Anim ? Anim->GetActiveMontageInstance() : nullptr;
	if (!ActiveCombatComponent->IsAttacking() || !Instance || !GetWorld())
	{
		EndAbility(Handle, ActorInfo, ActivationInfo, true, true);
		return;
	}

	AttackAnim = Anim;
	AttackInstanceId = Instance->GetInstanceID();
	FurthestPosition = Instance->GetPosition();
	LastProgressSeconds = GetWorld()->GetTimeSeconds();
	const auto* Actions = FacingController.IsValid() ? FacingController->GetBossActionComponent() : nullptr;
	const bool bPhaseTwo = Actions && Actions->IsPhaseTwo();
	ComboPosition = -1.0f;
	// The player can push the boss across half health during a long montage.
	// Arm the opportunity now, evaluate the phase only at the recovery point.
	OpenerStartedAt = LastProgressSeconds;
	if (Actions && AesirBossAttackTiming::FollowUp(AttackAction, Actions->IsStartingFollowThrough()).IsSet())
	{
		const float End = AesirBossAttackTiming::LastWindowEnd(*Instance->Montage);
		if (End > 0.0f)
			ComboPosition = End + AesirBossAttackTiming::LinkDelay(AttackAction);
	}
	FacingLockPosition = AttackAction == EAesirBossAction::HeavyAttack
		? AesirBossAttackTiming::LockPosition(
			AesirBossAttackTiming::FirstWindowPosition(*Instance->Montage),
			bPhaseTwo ? FMath::Max(HeavyFacingLockLead, AesirBossAttackTiming::PhaseLockLead) : HeavyFacingLockLead)
		: -1.0f;

	GetWorld()->GetTimerManager().SetTimer(PlaybackTimer, this,
		&UAesirBossAttackAbility::CheckAttackPlayback, 0.03f, true);
}

float AesirBossAttackTiming::FirstWindowPosition(const UAnimMontage& Montage)
{
	for (const FAnimNotifyEvent& Event : Montage.Notifies)
	{
		const auto* Window = Cast<UAnimNotify_PlayMontageNotifyWindow>(Event.NotifyStateClass.Get());
		if (Window && Window->GetNotifyName() == TEXT("AttackWindow"))
			return Event.GetTriggerTime();
	}
	return -1.0f;
}

float AesirBossAttackTiming::LastWindowEnd(const UAnimMontage& Montage)
{
	float LastEnd = -1.0f;
	for (const FAnimNotifyEvent& Event : Montage.Notifies)
	{
		const auto* Window = Cast<UAnimNotify_PlayMontageNotifyWindow>(Event.NotifyStateClass.Get());
		if (Window && Window->GetNotifyName() == TEXT("AttackWindow"))
			LastEnd = FMath::Max(LastEnd, Event.GetEndTriggerTime());
	}
	return LastEnd;
}

void UAesirBossAttackAbility::CheckAttackPlayback()
{
	if (!IsActive() || !GetWorld())
		return;

	UAnimInstance* Anim = AttackAnim.Get();
	const FGameplayAbilityActorInfo* ActorInfo = GetCurrentActorInfo();
	const FAnimMontageInstance* Instance = Anim && ActorInfo && Anim == ActorInfo->GetAnimInstance()
		? Anim->GetMontageInstanceForID(AttackInstanceId) : nullptr;
	// Keep the normal montage-end callback authoritative, including natural blend-out.
	if (!Instance || !Instance->IsValid() ||
		AesirBossAttackTiming::IsStalled(Instance->GetPosition(), GetWorld()->GetTimeSeconds(),
			FurthestPosition, LastProgressSeconds))
	{
		UE_LOG(LogAesirWarden, Warning,
			TEXT("BOSS_ATTACK_RECOVERY action=%d instance=%d reason=%s position=%.3f"),
			static_cast<int32>(AttackAction), AttackInstanceId,
			Instance ? TEXT("stalled") : TEXT("lost"), FurthestPosition);
		K2_CancelAbility();
		return;
	}

	if (FacingLockPosition >= 0.0f && Instance->GetPosition() >= FacingLockPosition)
	{
		if (FacingController.IsValid())
		{
			UE_LOG(LogAesirWarden, Verbose,
				TEXT("BOSS_HEAVY_FACING_LOCK instance=%d position=%.3f threshold=%.3f"),
				AttackInstanceId, Instance->GetPosition(), FacingLockPosition);
		}
		HandleAttackWindowStarted();
	}

	if (ComboPosition < 0.0f || Instance->GetPosition() < ComboPosition)
		return;

	// Sample once. Leaving the arc during recovery must not trigger a late follow-up
	// when the player returns, or a hit after the opener was interrupted.
	ComboPosition = -1.0f;
	auto* Actions = FacingController.IsValid() ? FacingController->GetBossActionComponent() : nullptr;
	if (!Instance->IsActive() || !Instance->IsPlaying() || !IsValid(ActiveCombatComponent) ||
		ActiveCombatComponent->IsDamageWindowActive() || !ActiveCombatComponent->CanCancelRecovery() ||
		!Actions || !Actions->IsPhaseTwo())
		return;

	auto* Telemetry = FacingController->GetBossTelemetryComponent();
	FAesirBossComboSample Sample;
	if (!Actions->PrepareFollowThrough(AttackAction, Sample))
	{
		if (IsValid(Telemetry) && Sample.Result != TEXT("InvalidState"))
			Telemetry->RecordPhaseCombo(AttackAction, OpenerStartedAt, Sample);
		return;
	}

	// Disconnect the opener before cancelling its recovery. Both abilities use the
	// same combat delegates, focus and timer callbacks, so transfer ownership first.
	UAesirCombatComponent* Combat = ActiveCombatComponent.Get();
	UnbindFromCombatComponent();
	ClearGapCloserMotionWarpTarget();
	EndTargetFacing();
	Combat->CancelAttack();
	if (!IsActive())
		return;
	bHandedOff = IsValid(Actions) && Actions->StartFollowThrough(AttackAction, Sample);
	if (IsValid(Telemetry))
		Telemetry->RecordPhaseCombo(AttackAction, OpenerStartedAt, Sample);
	K2_EndAbility();
}

void UAesirBossAttackAbility::EndAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	bool bReplicateEndAbility,
	bool bWasCancelled)
{
	UAesirCombatComponent* CombatComponent =
		ActiveCombatComponent.Get();
	if (UWorld* World = GetWorld())
		World->GetTimerManager().ClearTimer(PlaybackTimer);
	AttackAnim.Reset();
	const bool bApplyRecovery = AttackInstanceId != INDEX_NONE && !bWasCancelled && !bHandedOff;
	bHandedOff = false;
	ComboPosition = -1.0f;
	AttackInstanceId = INDEX_NONE;
	if (bApplyRecovery && PostAttackRecoveryEffectClass && ActorInfo)
	{
		if (UAbilitySystemComponent* AbilitySystem =
			ActorInfo->AbilitySystemComponent.Get())
		{
			FGameplayEffectContextHandle Context =
				AbilitySystem->MakeEffectContext();
			Context.AddSourceObject(this);
			const FGameplayEffectSpecHandle Spec =
				AbilitySystem->MakeOutgoingSpec(
					PostAttackRecoveryEffectClass,
					GetAbilityLevel(),
					Context);
			if (Spec.IsValid())
			{
				AbilitySystem->ApplyGameplayEffectSpecToSelf(
					*Spec.Data.Get());
			}
		}
	}

	ClearGapCloserMotionWarpTarget();
	EndTargetFacing();
	UnbindFromCombatComponent();

	if (bWasCancelled && IsValid(CombatComponent) &&
		CombatComponent->IsAttacking())
	{
		CombatComponent->CancelAttack();
	}

	Super::EndAbility(
		Handle,
		ActorInfo,
		ActivationInfo,
		bReplicateEndAbility,
		bWasCancelled);
}

void UAesirBossAttackAbility::HandleAttackStateChanged(
	bool bIsAttacking)
{
	if (!bIsAttacking && IsActive())
	{
		if (AttackInstanceId != INDEX_NONE)
			K2_EndAbility();
		else
			K2_CancelAbility();
	}
}

void UAesirBossAttackAbility::HandleAttackWindowStarted()
{
	FacingLockPosition = -1.0f;
	if (FacingController.IsValid())
	{
		FacingController->LockActionFacing();
	}
}

void UAesirBossAttackAbility::BeginTargetFacing(AActor* AvatarActor)
{
	APawn* AvatarPawn = Cast<APawn>(AvatarActor);
	AAesirBossAIController* AIController = AvatarPawn
		? Cast<AAesirBossAIController>(AvatarPawn->GetController())
		: nullptr;
	UAesirBossActionComponent* ActionComponent = AIController
		? AIController->FindComponentByClass<UAesirBossActionComponent>()
		: nullptr;
	AActor* TargetActor = ActionComponent
		? ActionComponent->GetCurrentActionTarget()
		: nullptr;

	if (!IsValid(AIController) || !IsValid(TargetActor))
	{
		return;
	}

	AIController->StopMovement();
	AIController->BeginActionFacing(TargetActor);
	FacingController = AIController;
}

void UAesirBossAttackAbility::EndTargetFacing()
{
	if (FacingController.IsValid())
	{
		FacingController->EndActionFacing();
	}

	FacingController.Reset();
}

void UAesirBossAttackAbility::ConfigureGapCloserMotionWarpTarget(
	AActor* AvatarActor)
{
	if (AttackAction != EAesirBossAction::GapCloserSkill ||
		!bUseGapCloserMotionWarping ||
		!IsValid(AvatarActor) ||
		!FacingController.IsValid())
	{
		return;
	}

	const UAesirBossActionComponent* ActionComponent =
		FacingController->GetBossActionComponent();
	AActor* TargetActor = ActionComponent
		? ActionComponent->GetCurrentActionTarget()
		: nullptr;
	UMotionWarpingComponent* MotionWarping =
		AvatarActor->FindComponentByClass<UMotionWarpingComponent>();
	if (!IsValid(TargetActor) || !IsValid(MotionWarping))
	{
		return;
	}

	FVector FromTargetToBoss =
		AvatarActor->GetActorLocation() - TargetActor->GetActorLocation();
	FromTargetToBoss.Z = 0.0f;
	if (!FromTargetToBoss.Normalize())
	{
		FromTargetToBoss = -TargetActor->GetActorForwardVector();
		FromTargetToBoss.Z = 0.0f;
		FromTargetToBoss.Normalize();
	}

	FVector WarpLocation = TargetActor->GetActorLocation() +
		FromTargetToBoss * GapCloserStoppingDistance;
	WarpLocation.Z = AvatarActor->GetActorLocation().Z;

	FVector FacingDirection = TargetActor->GetActorLocation() - WarpLocation;
	FacingDirection.Z = 0.0f;
	const FRotator WarpRotation = FacingDirection.IsNearlyZero()
		? AvatarActor->GetActorRotation()
		: FacingDirection.Rotation();

	MotionWarping->AddOrUpdateWarpTargetFromTransform(
		GapCloserWarpTargetName,
		FTransform(WarpRotation, WarpLocation));
	ActiveMotionWarpingComponent = MotionWarping;
}

void UAesirBossAttackAbility::ClearGapCloserMotionWarpTarget()
{
	if (ActiveMotionWarpingComponent.IsValid())
	{
		ActiveMotionWarpingComponent->RemoveWarpTarget(
			GapCloserWarpTargetName);
	}

	ActiveMotionWarpingComponent.Reset();
}

void UAesirBossAttackAbility::UnbindFromCombatComponent()
{
	if (IsValid(ActiveCombatComponent))
	{
		ActiveCombatComponent->OnAttackStateChanged.RemoveDynamic(
			this,
			&UAesirBossAttackAbility::HandleAttackStateChanged);
		ActiveCombatComponent->OnAttackWindowStarted.RemoveDynamic(
			this,
			&UAesirBossAttackAbility::HandleAttackWindowStarted);
	}

	ActiveCombatComponent = nullptr;
}
