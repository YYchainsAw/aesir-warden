#include "Abilities/Boss/AesirBossAttackAbility.h"

#include "AesirWarden.h"
#include "AesirBossAttackTiming.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Misc/PackageName.h"
#include "AnimNotifies/AnimNotify_PlayMontageNotify.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "AI/Boss/AesirBossActionComponent.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AI/Boss/AesirBossTelemetryComponent.h"
#include "Tags/AesirGameplayTags.h"
#include "AbilitySystemComponent.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirPoiseComponent.h"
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

UAnimMontage* AesirBossAttackTiming::BladeMontage(
	const UAnimMontage& Opener, UAnimSequence* Sequence, float Start, float End)
{
	if (!IsValid(Sequence) || !Sequence->GetSkeleton() || Sequence->GetSkeleton() != Opener.GetSkeleton() ||
		Opener.SlotAnimTracks.IsEmpty() || Start < 0.35f || End - Start < 0.1f ||
		End + 0.3f > Sequence->GetPlayLength())
		return nullptr;

	for (const auto& Source : Opener.Notifies)
	{
		const auto* Window = Cast<UAnimNotify_PlayMontageNotifyWindow>(Source.NotifyStateClass.Get());
		if (!Window || Window->GetNotifyName() != TEXT("AttackWindow")) continue;

		auto* Montage = UAnimMontage::CreateSlotAnimationAsDynamicMontage(
			Sequence, Opener.SlotAnimTracks[0].SlotName, 0.15f, 0.2f);
		if (!Montage) return nullptr;
		// Only borrow the stateless window notify, never source times, sections or combo inputs.
		FAnimNotifyEvent& Event = Montage->Notifies.AddDefaulted_GetRef();
		Event.NotifyStateClass = Source.NotifyStateClass;
		Event.NotifyName = Source.NotifyName;
		Event.MontageTickType = EMontageNotifyTickType::BranchingPoint;
		Event.Link(Montage, Start);
		Event.EndLink.Link(Montage, End);
		Event.SetDuration(End - Start);
#if WITH_EDITOR
		Montage->InitializeNotifyTrack();
#endif
		Montage->RefreshCacheData();
		return Montage;
	}
	return nullptr;
}

float AesirBossAttackTiming::ReversalStart(const UAnimMontage& Montage)
{
	float PreviousEnd = -1.f;
	float LastStart = -1.f;
	float LastEnd = -1.f;
	for (const auto& Event : Montage.Notifies)
	{
		const auto* Window = Cast<UAnimNotify_PlayMontageNotifyWindow>(Event.NotifyStateClass.Get());
		if (!Window || Window->GetNotifyName() != TEXT("AttackWindow")) continue;
		PreviousEnd = LastEnd;
		LastStart = Event.GetTriggerTime();
		LastEnd = Event.GetEndTriggerTime();
	}
	// Start from the backswing of Combo1's final strike, never inside an earlier window.
	return PreviousEnd > 0.f && LastStart - PreviousEnd >= 0.6f ? LastStart - 0.55f : 0.f;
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

	auto* Actions = FacingController.IsValid() ? FacingController->GetBossActionComponent() : nullptr;
	const bool bPhaseTwo = Actions && Actions->IsPhaseTwo();
	const bool bFollow = bPhaseTwo && Actions->IsStartingFollowThrough();
	const bool bLight = AttackAction == EAesirBossAction::LightAttack;
	bool bCustom = false;
	if (bFollow)
	{
		const TCHAR* Asset = bLight ? TEXT("AS_Boss_Reversal") : TEXT("AS_Boss_Cleave");
		const FString Package = FString(TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Attack/")) + Asset;
		const EAesirAttackType Type = ResolveAttackType(AttackAction);
		const auto* Opener = ActiveCombatComponent->GetAttackOpener(Type);
		if (Opener && FPackageName::DoesPackageExist(Package))
		{
			auto* Sequence = LoadObject<UAnimSequence>(nullptr, *(Package + TEXT(".") + Asset));
			auto* Variant = AesirBossAttackTiming::BladeMontage(*Opener, Sequence,
				bLight ? AesirBossAttackTiming::ReversalWindowStart : AesirBossAttackTiming::CleaveWindowStart,
				bLight ? AesirBossAttackTiming::ReversalWindowEnd : AesirBossAttackTiming::CleaveWindowEnd);
			bCustom = Variant && ActiveCombatComponent->TryAttackVariant(Type, Variant);
			if (!IsActive() || !IsValid(ActiveCombatComponent)) return;
			if (bCustom) BladeVariant = Asset;
		}
	}

	if (!bCustom)
	{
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
	if (bFollow && IsValid(Actions))
	{
		if (!bCustom && bLight)
		{
			const float Start = AesirBossAttackTiming::ReversalStart(*Instance->Montage);
			if (Start > 0.f) Anim->Montage_SetPosition(Instance->Montage, Start);
			BladeVariant = Start > 0.f ? TEXT("Combo1_Reversal") : TEXT("StandardLight");
		}
		else if (!bCustom)
		{
			// Draw out the lift, then release into the authored heavy strikes at their original rate.
			RestoreBladeRateAt = AesirBossAttackTiming::FirstWindowPosition(*Instance->Montage) - 0.4f;
			if (RestoreBladeRateAt > 0.f) Anim->Montage_SetPlayRate(Instance->Montage, 0.68f);
			BladeVariant = RestoreBladeRateAt > 0.f ? TEXT("Combo8_DelayedCleave") : TEXT("StandardHeavy");
		}
		if (bCustom)
		{
			// Stretch only the backswing. Restore full speed before contact.
			if (bLight)
			{
				RestoreBladeRateAt = 0.24f;
				Anim->Montage_SetPlayRate(Instance->Montage, 0.57f);
			}
			BladeRecoveryAt = AesirBossAttackTiming::LastWindowEnd(*Instance->Montage);
			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_BLADE_TELL variant=%s instance=%d"),
				*BladeVariant, AttackInstanceId);
		}
		Actions->SetFollowThroughVariant(BladeVariant);
	}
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
	const float HeavyLead = bPhaseTwo
		? FMath::Max(HeavyFacingLockLead, AesirBossAttackTiming::PhaseLockLead) : HeavyFacingLockLead;
	FacingLockPosition = (bCustom || AttackAction == EAesirBossAction::HeavyAttack)
		? AesirBossAttackTiming::LockPosition(
			AesirBossAttackTiming::FirstWindowPosition(*Instance->Montage), bCustom ? 0.36f : HeavyLead)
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

	if (RestoreBladeRateAt > 0.f && Instance->GetPosition() >= RestoreBladeRateAt)
	{
		Anim->Montage_SetPlayRate(Instance->Montage, 1.f);
		RestoreBladeRateAt = -1.f;
	}

	if (FacingLockPosition >= 0.0f && Instance->GetPosition() >= FacingLockPosition)
	{
		if (FacingController.IsValid())
		{
			UE_LOG(LogAesirWarden, Verbose,
				TEXT("BOSS_HEAVY_FACING_LOCK instance=%d position=%.3f threshold=%.3f"),
				AttackInstanceId, Instance->GetPosition(), FacingLockPosition);
		}
		FacingLockPosition = -1.0f;
		if (FacingController.IsValid()) FacingController->LockActionFacing();
	}

	// Pay off defending the single-swing follow-up, never a cancelled windup
	// or the pause between strikes in a fallback multi-hit montage.
	if (bBladeWindowStarted && BladeRecoveryAt > 0.f && Instance->GetPosition() >= BladeRecoveryAt &&
		Instance->IsActive() && IsValid(ActiveCombatComponent) && !ActiveCombatComponent->IsDamageWindowActive())
	{
		BladeRecoveryAt = -1.f;
		const auto* Actions = FacingController.IsValid() ? FacingController->GetBossActionComponent() : nullptr;
		AActor* Boss = ActorInfo->AvatarActor.Get();
		auto* Poise = IsValid(Boss) ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
		constexpr float Duration = 1.2f;
		if (Actions && Actions->IsPhaseTwo() && Poise && Poise->OpenCounterWindow(Duration))
		{
			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_BLADE_OPENING variant=%s instance=%d duration=%.2f"),
				*BladeVariant, AttackInstanceId, Duration);
		}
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
	BladeVariant.Reset();
	BladeRecoveryAt = -1.f;
	bBladeWindowStarted = false;
	RestoreBladeRateAt = -1.f;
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
	if (!BladeVariant.IsEmpty())
	{
		bBladeWindowStarted = true;
		UE_LOG(LogAesirWarden, Display, TEXT("BOSS_BLADE_WINDOW variant=%s instance=%d"),
			*BladeVariant, AttackInstanceId);
	}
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
