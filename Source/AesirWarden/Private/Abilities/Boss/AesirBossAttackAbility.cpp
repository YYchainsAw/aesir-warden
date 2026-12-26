#include "Abilities/Boss/AesirBossAttackAbility.h"

#include "AesirWarden.h"
#include "AesirBossAttackTiming.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "UObject/SoftObjectPath.h"
#include "AnimNotifies/AnimNotify_PlayMontageNotify.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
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

const AesirBossAttackTiming::FBladeMove* AesirBossAttackTiming::SelectBladeMove(
	EAesirBossAction Action, bool bPhaseTwo, bool bFollow, bool bAlternate)
{
	// Seconds on Kwang's FX_weapon_tip track. Ignore the low drag between Combo5's two cuts.
	static constexpr FContact Sweeps[] = {{.49f, .68f}, {1.66f, 1.85f}, {2.90f, 3.08f}};
	static constexpr FContact Flurry[] = {{.50f, .69f}, {1.40f, 1.61f}, {2.15f, 2.35f}};
	static constexpr FContact Heavy[] = {{.77f, .97f}, {2.61f, 2.84f}};
	// The return arc of Combo8 passes behind the boss at 1.47s.
	static constexpr FContact Overheads[] = {{.98f, 1.17f}, {1.78f, 1.98f}};
	static constexpr FContact Crosscuts[] = {{.41f, .60f}, {1.53f, 1.73f}, {2.94f, 3.14f}};
	static constexpr FContact Slam[] = {{1.16f, 1.39f}};
	static constexpr FContact Reverse[] = {{.46f, .66f}};
	static constexpr FContact Cleave[] = {{.77f, .99f}};
	static const FBladeMove First = {TEXT("7"), Sweeps};
	static const FBladeMove Second = {TEXT("10"), Flurry};
	static const FBladeMove DoubleCut = {TEXT("5"), Heavy};
	static const FBladeMove OverheadPair = {TEXT("8"), Overheads, true};
	static const FBladeMove CrossCombo = {TEXT("1"), Crosscuts, true};
	static const FBladeMove GroundStrike = {TEXT("10_Stage2_Complete"), Slam};
	static const FBladeMove Reversal = {TEXT("6"), Reverse};
	static const FBladeMove Finisher = {TEXT("10_Stage3_Complete"), Cleave};
	if (bFollow && !bPhaseTwo) return nullptr;
	switch (Action)
	{
	case EAesirBossAction::LightAttack:
		if (bFollow) return &Reversal;
		if (bPhaseTwo) return &Second;
		return bAlternate ? &CrossCombo : &First;
	case EAesirBossAction::HeavyAttack:
		if (bFollow) return &Finisher;
		return bAlternate ? &OverheadPair : &DoubleCut;
	case EAesirBossAction::UnblockableAreaSkill: return bFollow ? nullptr : &GroundStrike;
	default: return nullptr; // The gap closer keeps its motion-warping montage.
	}
}

FSoftObjectPath AesirBossAttackTiming::BladePath(const FBladeMove& Move)
{
	const FString Asset = FString::Printf(TEXT("A_GreatSwordCombatAnimationV1_AttackCombo%s_IP"), Move.Clip);
	const FString Package = (Move.bCombatFolder ? TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Attack/")
		: TEXT("/Game/Aesir/Animations/Enemies/Boss/Library/IP/")) + Asset;
	return FSoftObjectPath(Package + TEXT(".") + Asset);
}

FSoftObjectPath AesirBossAttackTiming::PhaseBracePath()
{
	return FSoftObjectPath(TEXT("/Game/Aesir/Animations/Enemies/Boss/Library/IP/A_GreatSwordCombatAnimationV1_Defence_IP.A_GreatSwordCombatAnimationV1_Defence_IP"));
}

TArray<FSoftObjectPath> AesirBossAttackTiming::BladePaths()
{
	TArray<FSoftObjectPath> Paths;
	for (const auto Action : {EAesirBossAction::LightAttack, EAesirBossAction::HeavyAttack, EAesirBossAction::UnblockableAreaSkill})
	{
		for (bool bPhaseTwo : {false, true})
		{
			for (bool bAlternate : {false, true})
			{
				if (const auto* Move = SelectBladeMove(Action, bPhaseTwo, false, bAlternate))
					Paths.AddUnique(BladePath(*Move));
			}
		}
		if (const auto* Follow = SelectBladeMove(Action, true, true))
			Paths.AddUnique(BladePath(*Follow));
	}
	Paths.Add(PhaseBracePath());
	return Paths;
}

UAnimMontage* AesirBossAttackTiming::BladeMontage(
	const UAnimMontage& Opener, UAnimSequence* Sequence, TConstArrayView<FContact> Contacts)
{
	if (!IsValid(Sequence) || !Sequence->GetSkeleton() || Sequence->GetSkeleton() != Opener.GetSkeleton() ||
		Opener.SlotAnimTracks.IsEmpty() || Contacts.IsEmpty()) return nullptr;
	float PreviousEnd = 0.f;
	for (const FContact& Hit : Contacts)
	{
		if (Hit.Start < .35f || Hit.Start <= PreviousEnd || Hit.End - Hit.Start < .1f ||
			Hit.End + .30f > Sequence->GetPlayLength()) return nullptr;
		PreviousEnd = Hit.End;
	}
	for (const auto& Source : Opener.Notifies)
	{
		const auto* Window = Cast<UAnimNotify_PlayMontageNotifyWindow>(Source.NotifyStateClass.Get());
		if (!Window || Window->GetNotifyName() != TEXT("AttackWindow")) continue;
		// Ease into locomotion as the blade settles. Keep every swing and the
		// phase link in real time, trimming only the long neutral tail of openers.
		const float Tail = Sequence->GetPlayLength() - Contacts.Last().End;
		const float BlendTrigger = Contacts.Num() > 1 ? FMath::Clamp(Tail - 1.25f, .28f, .74f) : .28f;
		auto* Montage = UAnimMontage::CreateSlotAnimationAsDynamicMontage(
			Sequence, Opener.SlotAnimTracks[0].SlotName, .15f, .28f, 1.f, 1, BlendTrigger);
		if (!Montage) return nullptr;
		Montage->BlendIn.SetBlendOption(EAlphaBlendOption::Cubic);
		Montage->BlendOut.SetBlendOption(EAlphaBlendOption::Cubic);
		for (const FContact& Hit : Contacts)
		{
			FAnimNotifyEvent& Event = Montage->Notifies.AddDefaulted_GetRef();
			Event.NotifyStateClass = Source.NotifyStateClass;
			Event.NotifyName = Source.NotifyName;
			Event.MontageTickType = EMontageNotifyTickType::BranchingPoint;
			Event.Link(Montage, Hit.Start);
			Event.EndLink.Link(Montage, Hit.End);
			Event.SetDuration(Hit.End - Hit.Start);
		}
#if WITH_EDITOR
		Montage->InitializeNotifyTrack();
#endif
		Montage->RefreshCacheData();
		return Montage;
	}
	return nullptr;
}

bool AesirBossAttackTiming::IsReturnWindup(const UAnimMontage& Montage, float Position, float Lead)
{
	// A blade montage contains only ordered contact windows. Never repeat the
	// opener cue or let an earlier strike arm the warning for a later one.
	for (int32 Index = 1; Index < Montage.Notifies.Num(); ++Index)
	{
		const float Remaining = Montage.Notifies[Index].GetTriggerTime() - Position;
		if (Remaining > 0.f)
			return Remaining <= Lead && Position >= Montage.Notifies[Index - 1].GetEndTriggerTime();
	}
	return false;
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
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	const auto* Move = Mode && Mode->GetMatchBoss() == AvatarActor
		? AesirBossAttackTiming::SelectBladeMove(AttackAction, bPhaseTwo, bFollow,
			Actions && Actions->UseAlternateOpener(AttackAction)) : nullptr;
	if (Move)
	{
		const EAesirAttackType Type = ResolveAttackType(AttackAction);
		const auto* Opener = ActiveCombatComponent->GetAttackOpener(Type);
		// Never wait on disk mid-swing. The authored opener below covers a late or missing clip.
		auto* Sequence = Cast<UAnimSequence>(AesirBossAttackTiming::BladePath(*Move).ResolveObject());
		if (Sequence && Sequence->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad)) Sequence = nullptr;
		auto* Variant = Opener ? AesirBossAttackTiming::BladeMontage(*Opener, Sequence, Move->Contacts) : nullptr;
		bCustom = Variant && ActiveCombatComponent->TryAttackVariant(Type, Variant);
		if (!IsActive() || !IsValid(ActiveCombatComponent)) return;
		if (bCustom)
		{
			if (Actions && !bFollow) Actions->RecordBladeOpener(AttackAction);
			BladeVariant = Sequence->GetName();
			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_GREATSWORD clip=%s phase=%d follow=%d contacts=%d"),
				*BladeVariant, bPhaseTwo ? 2 : 1, bFollow, Move->Contacts.Num());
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
			// The warped dash keeps its authored montage and damage windows.
			BladeVariant = TEXT("GapCloser");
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
	// Keep the original start time for both the link eligibility check and telemetry.
	OpenerStartedAt = LastProgressSeconds;
	if (Actions && AesirBossAttackTiming::FollowUp(AttackAction, Actions->IsStartingFollowThrough()).IsSet())
	{
		const float End = AesirBossAttackTiming::LastWindowEnd(*Instance->Montage);
		if (End > 0.0f)
		{
			ComboPosition = End + AesirBossAttackTiming::LinkDelay(AttackAction);
			if (!bPhaseTwo && (bCustom || AttackAction == EAesirBossAction::GapCloserSkill)) BladeRecoveryAt = End;
		}
	}
	const float HeavyLead = bPhaseTwo
		? FMath::Max(HeavyFacingLockLead, AesirBossAttackTiming::PhaseLockLead) : HeavyFacingLockLead;
	FacingLockPosition = ((bCustom && bFollow) || AttackAction == EAesirBossAction::HeavyAttack ||
		(bCustom && AttackAction == EAesirBossAction::UnblockableAreaSkill))
		? AesirBossAttackTiming::LockPosition(
			AesirBossAttackTiming::FirstWindowPosition(*Instance->Montage), bCustom && bFollow ? 0.36f : HeavyLead)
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

	if (bBladeWindowStarted && Instance->IsPlaying() && Instance->IsActive() &&
		IsValid(ActiveCombatComponent) && AesirBossAttackTiming::IsReturnWindup(
			*Instance->Montage, Instance->GetPosition(), AttackAction == EAesirBossAction::HeavyAttack ? .48f : .32f) &&
		ActiveCombatComponent->ResumeAttackTelegraph(Instance->Montage))
	{
		UE_LOG(LogAesirWarden, Display, TEXT("BOSS_BLADE_RETURN_TELL variant=%s instance=%d position=%.3f"),
			*BladeVariant, AttackInstanceId, Instance->GetPosition());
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

	// Wait for the last trace. Crossing half health before this point
	// still permits a link, but never link after advertising a punish.
	if (bBladeWindowStarted && BladeRecoveryAt > 0.f && Instance->GetPosition() >= BladeRecoveryAt &&
		Instance->IsActive() && IsValid(ActiveCombatComponent) && !ActiveCombatComponent->IsDamageWindowActive())
	{
		BladeRecoveryAt = -1.f;
		const auto* Actions = FacingController.IsValid() ? FacingController->GetBossActionComponent() : nullptr;
		AActor* Boss = ActorInfo->AvatarActor.Get();
		auto* Poise = IsValid(Boss) ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
		const float Duration = Actions ? AesirBossAttackTiming::OpeningDuration(
			AttackAction, Actions->IsPhaseTwo(), ComboPosition < 0.f, false) : 0.f;
		if (Duration > 0.f && Poise && Poise->OpenCounterWindow(Duration))
		{
			ComboPosition = -1.f;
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
	if (!Actions->PrepareFollowThrough(AttackAction, OpenerStartedAt, Sample))
	{
		// No opening between cuts or when a valid follow-through is pending.
		const float Duration = AesirBossAttackTiming::OpeningDuration(AttackAction, true, false,
			Sample.Result == TEXT("Cooldown") || Sample.Result == TEXT("CooldownAtOpener") || Sample.Result == TEXT("OutsideArc"));
		if (bBladeWindowStarted && Duration > 0.f)
		{
			AActor* Boss = ActorInfo->AvatarActor.Get();
			auto* Poise = IsValid(Boss) ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
			if (Poise && !Poise->IsCounterWindowOpen() && Poise->OpenCounterWindow(Duration))
				UE_LOG(LogAesirWarden, Display, TEXT("BOSS_BLADE_OPENING recovery=%s duration=%.2f"), *Sample.Result, Duration);
		}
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
	bHandedOff = IsValid(Actions) && Actions->StartFollowThrough(AttackAction, OpenerStartedAt, Sample);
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
