#include "Combat/AesirCombatComponent.h"

#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Animation/AnimNotifies/AnimNotify_PlaySound.h"
#include "Characters/Enemy/AesirFengMaoGuard.h"
#include "Components/AudioComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "GameplayEffect.h"
#include "GameplayTagContainer.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "Tags/AesirGameplayTags.h"
#include "Combat/AesirPoiseComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/PackageName.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Components/MeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"
#include "TimerManager.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "AI/Boss/AesirBossAIController.h"
#include "Characters/Enemy/AesirBossAnimInstance.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Abilities/Boss/AesirBossAttackTiming.h"
#include "AI/Boss/AesirBossActionComponent.h"

namespace
{
	const FName ComboWindowName(TEXT("ComboWindow"));
	const FName AttackWindowName(TEXT("AttackWindow"));
	const FName AttackTelegraphName(TEXT("AttackTelegraph"));

	const TCHAR* GetGuardInteractionName(
		EAesirGuardInteraction GuardInteraction)
	{
		switch (GuardInteraction)
		{
		case EAesirGuardInteraction::Blockable:
			return TEXT("Blockable");

		case EAesirGuardInteraction::PerfectGuardRequired:
			return TEXT("PerfectGuardRequired");

		case EAesirGuardInteraction::Unblockable:
			return TEXT("Unblockable");

		default:
			return TEXT("Unknown");
		}
	}

	const TCHAR* GetPerfectGuardReactionName(
		EAesirPerfectGuardReaction Reaction)
	{
		switch (Reaction)
		{
		case EAesirPerfectGuardReaction::StaggerAttacker:
			return TEXT("StaggerAttacker");

		case EAesirPerfectGuardReaction::ContinueCombo:
			return TEXT("ContinueCombo");

		default:
			return TEXT("Unknown");
		}
	}
}

UAesirCombatComponent::UAesirCombatComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false; 
}

void UAesirCombatComponent::BeginPlay()
{
	Super::BeginPlay();

	if (UAnimInstance* AnimInstance = GetOwnerAnimInstance())
	{
		AnimInstance->OnPlayMontageNotifyBegin.AddUniqueDynamic(
			this, &UAesirCombatComponent::HandleMontageNotifyBegin);
		AnimInstance->OnPlayMontageNotifyEnd.AddUniqueDynamic(
			this, &UAesirCombatComponent::HandleMontageNotifyEnd);
		AnimInstance->OnMontageEnded.AddUniqueDynamic(
			this, &UAesirCombatComponent::HandleMontageEnded);
	}
	
	CacheWeaponMesh();
	if (Cast<AAesirPlayerCharacter>(GetOwner())) BuildPlayerMoves();
}

void UAesirCombatComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RecoveryCancelTimerHandle);
		World->GetTimerManager().ClearTimer(AttackRecoilTimerHandle);
	}

	Super::EndPlay(EndPlayReason);
}

void UAesirCombatComponent::TickComponent(float DeltaTime, enum ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	
	if (!bAttackTraceActive || !IsValid(WeaponMesh)) 
		return;
	
	const FVector CurrentTraceStart =
	   WeaponMesh->GetSocketLocation(TraceStartSocketName);

	const FVector CurrentTraceEnd =
		WeaponMesh->GetSocketLocation(TraceEndSocketName);
	
	if (bDrawDebugWeaponTrace)
	{
		if (UWorld* World = GetWorld())
		{
			DrawDebugLine(
				World,
				PreviousTraceStart,
				CurrentTraceStart,
				FColor::Red,
				false,
				0.5f,
				0,
				2.0f);

			DrawDebugLine(
				World,
				PreviousTraceEnd,
				CurrentTraceEnd,
				FColor::Green,
				false,
				0.5f,
				0,
				2.0f);

			DrawDebugLine(
				World,
				CurrentTraceStart,
				CurrentTraceEnd,
				FColor::Yellow,
				false,
				0.5f,
				0,
				1.5f);
		}
	}
	if (bBossImpactPending) SampleBossImpact(CurrentTraceEnd, false);
	PerformAttackTrace(CurrentTraceStart, CurrentTraceEnd);
	
	PreviousTraceStart = CurrentTraceStart;
	PreviousTraceEnd = CurrentTraceEnd;
}

void UAesirCombatComponent::PerformAttackTrace(const FVector& CurrentTraceStart, const FVector& CurrentTraceEnd)
{
	UWorld* World = GetWorld();
	AActor* OwnerActor = GetOwner();

	// A perfect guard can cancel the montage synchronously. Its notify end
	// must not run another closing sweep while this contact is resolving.
	if (!bAttackTraceActive || bResolvingWeaponSweep ||
		!World || !IsValid(OwnerActor) || TraceSampleCount < 2)
	{
		return;
	}
	TGuardValue<bool> Resolving(bResolvingWeaponSweep, true);
	if (const ACharacter* Player = Cast<ACharacter>(OwnerActor);
		Player && Player->IsPlayerControlled() && Player->IsLocallyControlled() &&
		(CurrentAttackType == EAesirAttackType::Light || CurrentAttackType == EAesirAttackType::Heavy))
	{
		if (UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
		{
			VFX->SamplePlayerSwing(OwnerActor, PreviousTraceStart, PreviousTraceEnd, CurrentTraceStart, CurrentTraceEnd);
		}
	}

	const APawn* Attacker = Cast<APawn>(OwnerActor);
	const bool bPlayerAttack = Attacker && Attacker->IsPlayerControlled();
	FCollisionObjectQueryParams ObjectQueryParams;
	ObjectQueryParams.AddObjectTypesToQuery(ECC_Pawn);

	FCollisionQueryParams QueryParams(
		SCENE_QUERY_STAT(AesirWeaponTrace),
		false,
		OwnerActor);

	const FCollisionShape TraceShape =
		FCollisionShape::MakeSphere(TraceRadius);
	
	if (CurrentAttackType == EAesirAttackType::None)
		return;

	float AttackDamage = LightAttackDamage;
	float AttackGuardPressure = LightAttackGuardPressure;
	EAesirGuardInteraction AttackGuardInteraction =
		LightAttackGuardInteraction;
	float AttackPoiseDamage = LightAttackPoiseDamage;

	switch (CurrentAttackType)
	{
	case EAesirAttackType::Heavy:
		AttackDamage = HeavyAttackDamage;
		AttackGuardPressure = HeavyAttackGuardPressure;
		AttackGuardInteraction = HeavyAttackGuardInteraction;
		AttackPoiseDamage = HeavyAttackPoiseDamage;
		break;

	case EAesirAttackType::GapCloser:
		AttackDamage = GapCloserDamage;
		AttackGuardPressure = GapCloserGuardPressure;
		AttackGuardInteraction = GapCloserGuardInteraction;
		AttackPoiseDamage = GapCloserPoiseDamage;
		break;

	case EAesirAttackType::UnblockableArea:
		AttackDamage = UnblockableAreaDamage;
		AttackGuardPressure = UnblockableAreaGuardPressure;
		AttackGuardInteraction = UnblockableAreaGuardInteraction;
		AttackPoiseDamage = UnblockableAreaPoiseDamage;
		break;

	default:
		break;
	}
	
	AttackDamage *= StrikeScale;
	AttackGuardPressure *= StrikeScale;
	AttackPoiseDamage *= StrikeScale;

	// Motion sweeps per blade sample, plus one sweep along the current blade
	// so zero-motion or single-frame windows still test the active weapon.
	TArray<TPair<FVector, FVector>, TInlineAllocator<16>> Segments;
	for (int32 SampleIndex = 0;
		 SampleIndex < TraceSampleCount;
		 ++SampleIndex)
	{
		const float Alpha =
			static_cast<float>(SampleIndex) /
			static_cast<float>(TraceSampleCount - 1);

		Segments.Emplace(
			FMath::Lerp(PreviousTraceStart, PreviousTraceEnd, Alpha),
			FMath::Lerp(CurrentTraceStart, CurrentTraceEnd, Alpha));
	}
	Segments.Emplace(CurrentTraceStart, CurrentTraceEnd);

	for (const TPair<FVector, FVector>& Segment : Segments)
	{
		const FVector& PreviousSample = Segment.Key;
		const FVector& CurrentSample = Segment.Value;

		TArray<FHitResult> HitResults;

		World->SweepMultiByObjectType(
			HitResults,
			PreviousSample,
			CurrentSample,
			FQuat::Identity,
			ObjectQueryParams,
			TraceShape,
			QueryParams);

		if (bDrawDebugWeaponTrace)
		{
			DrawDebugSphere(
				World, CurrentSample, TraceRadius, 12,
				FColor::Cyan, false, 0.5f);
		}

		for (const FHitResult& HitResult : HitResults)
		{
			AActor* HitActor = HitResult.GetActor();

			// A nearby follower must not receive a player hit or trigger impact feedback.
			if (!IsValid(HitActor) || !CanTraceDuelTarget(HitActor) || (bPlayerAttack && HitActor->IsA<AAesirCompanionCharacter>()))
			{
				continue;
			}

			const TWeakObjectPtr<AActor> HitActorKey(HitActor);

			if (HitActorsThisAttack.Contains(HitActorKey))
			{
				continue;
			}

			HitActorsThisAttack.Add(HitActorKey);
			
			AController* InstigatorController = Attacker ? Attacker->GetController() : nullptr;
			
			const FVector HitFromDirection =
				(HitResult.ImpactPoint - OwnerActor->GetActorLocation())
				.GetSafeNormal();
			const FVector ImpactPoint = HitResult.ImpactPoint.IsNearlyZero()
				? HitActor->GetActorLocation() + FVector(0.0f, 0.0f, 85.0f)
				: FVector(HitResult.ImpactPoint);
			const FVector ImpactNormal = HitResult.ImpactNormal.IsNearlyZero()
				? FVector::UpVector
				: FVector(HitResult.ImpactNormal);
			
			bool bHitNegated = false;

			if (!TryApplyGameplayDamage(
				HitActor,
				AttackDamage,
				AttackGuardPressure,
				AttackGuardInteraction,
				ImpactPoint,
				ImpactNormal,
				bHitNegated))
			{
				const float AppliedDamage = UGameplayStatics::ApplyPointDamage(
					HitActor,
					AttackDamage,
					HitFromDirection,
					HitResult,
					InstigatorController,
					OwnerActor,
					nullptr);
				const EAesirCombatImpactType FallbackImpact =
					CurrentAttackType == EAesirAttackType::UnblockableArea
						? EAesirCombatImpactType::UnblockableHit
						: (CurrentAttackType == EAesirAttackType::Heavy || CurrentAttackType == EAesirAttackType::GapCloser)
							? EAesirCombatImpactType::HeavyHit
							: EAesirCombatImpactType::NormalHit;
				EmitCombatImpactFeedback(FallbackImpact, HitActor, ImpactPoint, ImpactNormal, AppliedDamage);
			}
			
			// Lethal contacts have already resolved the encounter. Never stagger a falling victim.
			const auto* Enemy = Cast<AAesirEnemyCharacter>(HitActor);
			if (!bHitNegated && !(Enemy && Enemy->IsDead()))
			{
				if (UAesirPoiseComponent* HitPoiseComponent =
					HitActor->FindComponentByClass<UAesirPoiseComponent>())
				{
					HitPoiseComponent->ApplyPoiseDamage(
						AttackPoiseDamage);
				}
			}

			// CancelAttack clears the hit set. Retire the old sweep before a
			// second sample can hit this actor again with reset reaction data.
			if (!bAttackTraceActive || !HitActorsThisAttack.Contains(HitActorKey))
				return;

			if (bDrawDebugWeaponTrace)
			{
				DrawDebugPoint(
					World, HitResult.ImpactPoint, 20.0f,
					FColor::Red, false, 1.0f);
			}
		}
	}
}

bool UAesirCombatComponent::IsInExecutionRange(float Health, float MaxHealth)
{
	return Health > 0.0f && MaxHealth > 0.0f && Health <= MaxHealth * 0.20f;
}

bool UAesirCombatComponent::IsExecutionTarget(const AActor* Target)
{
	const UWorld* World = IsValid(Target) ? Target->GetWorld() : nullptr;
	const auto* Mode = World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	if (!Mode || Mode->GetMatchResult() != EAesirMatchResult::None || Mode->GetMatchBoss() != Target)
		return false;

	const UAbilitySystemComponent* ASC = Target->FindComponentByClass<UAbilitySystemComponent>();
	const auto* Stats = ASC ? ASC->GetSet<UAesirAttributeSet>() : nullptr;
	return Stats && IsInExecutionRange(Stats->GetHealth(), Stats->GetMaxHealth());
}

UAnimMontage* UAesirCombatComponent::PlayConfirmedExecution()
{
	auto* Anim = GetOwnerAnimInstance();
	const auto* Character = Cast<ACharacter>(GetOwner());
	const auto* Mesh = Character && Character->GetMesh() ? Character->GetMesh()->GetSkeletalMeshAsset() : nullptr;
	if (!Anim || !Mesh) return nullptr;

	const FString Asset = TEXT("AS_SSH_Execution_01");
	const FString Package = TEXT("/Game/Aesir/Animations/Player/Combat/Attack/") + Asset;
	auto* Sequence = FPackageName::DoesPackageExist(Package)
		? LoadObject<UAnimSequence>(nullptr, *(Package + TEXT(".") + Asset)) : nullptr;
	if (!Sequence || !Sequence->GetSkeleton() || Sequence->GetSkeleton() != Mesh->GetSkeleton() ||
		Sequence->GetPlayLength() <= 0.f) return nullptr;

	auto* Montage = Anim->PlaySlotAnimationAsDynamicMontage(Sequence, TEXT("DefaultSlot"), .12f, .04f, .5f);
	if (Montage)
		UE_LOG(LogTemp, Display, TEXT("PLAYER_EXECUTION_ANIM sequence=%s duration=%.3f"), *Asset, Montage->GetPlayLength());
	return Montage;
}

bool UAesirCombatComponent::TryApplyGameplayDamage(
	AActor* TargetActor,
	float Damage,
	float GuardPressure,
	EAesirGuardInteraction GuardInteraction,
	const FVector& ImpactLocation,
	const FVector& ImpactNormal,
	bool& bOutHitNegated)
{
	bOutHitNegated = false;
	const bool bCounterContact = PendingCounterTarget.IsValid() &&
		PendingCounterTarget.Get() == TargetActor;
	const bool bEvadeCounter = bCounterContact && bPendingEvadeCounter;
	if (bCounterContact)
		PendingCounterTarget.Reset();
	const auto* Match = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	if (Match && Match->GetMatchResult() != EAesirMatchResult::None) return true;

	UAbilitySystemComponent* TargetASC =
		UAbilitySystemBlueprintLibrary::
			GetAbilitySystemComponent(TargetActor);

	if (!TargetASC)
		return false;

	if (TargetASC->HasMatchingGameplayTag(
		AesirGameplayTags::State_Invulnerable))
	{
		bOutHitNegated = true;
		if (auto* Player = Cast<AAesirPlayerCharacter>(TargetActor);
			Player && Damage > 0.0f && Player->TryOpenEvadeCounter(GetOwner()))
		{
			EmitCombatImpactFeedback(EAesirCombatImpactType::PerfectEvade,
				TargetActor, ImpactLocation, ImpactNormal, 0.0f);
		}
		UE_LOG(LogTemp, Display,
			TEXT("GAS damage ignored: target=%s state.invulnerable"),
			*GetNameSafe(TargetActor));
		return true;
	}

	const UAesirAttributeSet* CoreAttributes =
		TargetASC->GetSet<UAesirAttributeSet>();

	const UAesirPlayerAttributeSet* PlayerAttributes =
		TargetASC->GetSet<UAesirPlayerAttributeSet>();

	const bool bIsBlocking = TargetASC->HasMatchingGameplayTag(
		AesirGameplayTags::State_Blocking);

	const bool bIsPerfectGuard =
		bIsBlocking &&
		TargetASC->HasMatchingGameplayTag(
			AesirGameplayTags::State_PerfectGuard);

	const bool bDefendedWithoutGuardPressure =
		bIsBlocking &&
		!PlayerAttributes &&
		GuardInteraction == EAesirGuardInteraction::Blockable;

	if (bDefendedWithoutGuardPressure)
	{
		if (auto* Defender = Cast<ACharacter>(TargetActor); Defender && Defender->GetMesh())
		{
			if (auto* Anim = Cast<UAesirBossAnimInstance>(Defender->GetMesh()->GetAnimInstance()))
				Anim->ReactToContact(true);
		}
		FGameplayEventData Payload;
		Payload.EventTag =
			AesirGameplayTags::Event_Combat_Defend_Blocked;
		Payload.Instigator = GetOwner();
		Payload.Target = TargetActor;
		Payload.EventMagnitude = FMath::Max(Damage, 0.0f);

		UAbilitySystemBlueprintLibrary::SendGameplayEventToActor(
			TargetActor,
			AesirGameplayTags::Event_Combat_Defend_Blocked,
			Payload);

		EmitCombatImpactFeedback(
			EAesirCombatImpactType::Blocked,
			TargetActor,
			ImpactLocation,
			ImpactNormal,
			0.0f);

		bOutHitNegated = true;
		UE_LOG(LogTemp, Display,
			TEXT("Attack defended: target=%s damage=%.1f"),
			*GetNameSafe(TargetActor),
			Payload.EventMagnitude);
		return true;
	}

	if (bIsPerfectGuard &&
		GuardInteraction != EAesirGuardInteraction::Unblockable)
	{
		FGameplayEventData Payload;
		Payload.EventTag =
			AesirGameplayTags::Event_Player_Guard_Perfect;
		Payload.Instigator = GetOwner();
		Payload.Target = TargetActor;

		UAbilitySystemBlueprintLibrary::SendGameplayEventToActor(
			TargetActor,
			AesirGameplayTags::Event_Player_Guard_Perfect,
			Payload);

		const EAesirPerfectGuardReaction Reaction =
			GetCurrentPerfectGuardReaction();
		const float RecoilDuration =
			GetCurrentPerfectGuardRecoilDuration();

		if (Reaction ==
			EAesirPerfectGuardReaction::StaggerAttacker)
		{
			ApplyCounterStagger(RecoilDuration);
		}

		EmitCombatImpactFeedback(
			EAesirCombatImpactType::PerfectGuard,
			TargetActor,
			ImpactLocation,
			ImpactNormal,
			0.0f);

		bOutHitNegated = true;

		UE_LOG(LogTemp, Display,
			TEXT("Perfect guard: target=%s rule=%s reaction=%s"),
			*GetNameSafe(TargetActor),
			GetGuardInteractionName(GuardInteraction),
			GetPerfectGuardReactionName(Reaction));
		return true;
	}

	// The standard opener supplies the real contact frame. Replace its damage
	// for the original attacker only, without depending on a CounterImpact notify.
	if (bCounterContact && !bIsBlocking && CoreAttributes && CoreAttributes->GetHealth() > 0.0f)
	{
		const float Before = CoreAttributes->GetHealth();
		if (ApplyGuardCounterHit(TargetActor, FMath::Max(HeavyAttackDamage, LightAttackDamage * 2.0f)))
		{
			if (CoreAttributes->GetHealth() < Before)
			{
				UE_LOG(LogTemp, Display, TEXT("%s target=%s health=%.1f->%.1f"),
					bEvadeCounter ? TEXT("PLAYER_EVADE_COUNTER_HIT") : TEXT("PLAYER_GUARD_COUNTER_HIT"),
					*GetNameSafe(TargetActor), Before, CoreAttributes->GetHealth());
			}
			return true;
		}
	}

	float ResolvedGuardPressure = FMath::Max(
		GuardPressure,
		0.0f);

	if (bIsBlocking &&
		GuardInteraction != EAesirGuardInteraction::Blockable &&
		PlayerAttributes)
	{
		ResolvedGuardPressure = FMath::Max(
			ResolvedGuardPressure,
			PlayerAttributes->GetMaxGuardPressure());

		UE_LOG(LogTemp, Display,
			TEXT("Guard break requested: target=%s rule=%s"),
			*GetNameSafe(TargetActor),
			GetGuardInteractionName(GuardInteraction));
	}

	if (!GameplayDamageEffect)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("%s has GAS target but no GameplayDamageEffect."),
			*GetNameSafe(GetOwner()));
		return true;
	}

	UAbilitySystemComponent* SourceASC =
		UAbilitySystemBlueprintLibrary::
			GetAbilitySystemComponent(GetOwner());

	UAbilitySystemComponent* SpecOwnerASC = SourceASC
		? SourceASC
		: TargetASC;

	FGameplayEffectContextHandle Context =
		SpecOwnerASC->MakeEffectContext();

	Context.AddInstigator(GetOwner(), GetOwner());
	Context.AddSourceObject(GetOwner());

	FGameplayEffectSpecHandle Spec =
		SpecOwnerASC->MakeOutgoingSpec(
			GameplayDamageEffect, 1.0f, Context);

	if (!Spec.Data.IsValid())
		return true;

	// Soften long multi-hit strings in the boss duel only. Guard pressure
	// and the selected difficulty retain their own tuning.
	const bool bBossContact = CurrentAttackWindowIndex != INDEX_NONE && Match &&
		Match->GetMatchBoss() == GetOwner() && Match->IsMatchPlayer(TargetActor);
	if (bBossContact)
		Damage *= AesirBossAttackTiming::ContactDamageScale(BossPlayerHitsThisMove);

	// A finisher is still one real heavy weapon contact, subject to guard,
	// dodge and the normal damage effect. Never write the boss health directly.
	const bool bExecution = CurrentAttackType == EAesirAttackType::Heavy && Damage > 0.0f &&
		!bIsBlocking && CoreAttributes && Cast<AAesirPlayerCharacter>(GetOwner()) &&
		IsExecutionTarget(TargetActor);
	bool bPunish = false;
	if (bExecution)
		Damage = FMath::Max(Damage, CoreAttributes->GetHealth());
	else if (Match && Match->IsMatchPlayer(GetOwner()) && Match->GetMatchBoss() == TargetActor &&
		!bIsBlocking && (CurrentAttackType == EAesirAttackType::Light || CurrentAttackType == EAesirAttackType::Heavy))
	{
		// The same first blade contact consumes the poise window below.
		// Guard/evade counters already resolve earlier and do not stack.
		const auto* Poise = TargetActor->FindComponentByClass<UAesirPoiseComponent>();
		bPunish = Poise && Poise->IsCounterWindowOpen();
		if (bPunish) Damage *= 1.4f;
	}

	Spec.Data->SetSetByCallerMagnitude(
		AesirGameplayTags::Data_Damage,
		FMath::Max(Damage, 0.0f));

	Spec.Data->SetSetByCallerMagnitude(
		AesirGameplayTags::Data_GuardPressure,
		ResolvedGuardPressure);

	const float HealthBefore = CoreAttributes
		? CoreAttributes->GetHealth()
		: 0.0f;

	const float GuardPressureBefore = PlayerAttributes
		? PlayerAttributes->GetGuardPressure()
		: 0.0f;
	const float MaxGuardPressure = PlayerAttributes
		? PlayerAttributes->GetMaxGuardPressure()
		: 0.0f;

	if (SourceASC)
	{
		SourceASC->ApplyGameplayEffectSpecToTarget(
			*Spec.Data,
			TargetASC);
	}
	else
	{
		TargetASC->ApplyGameplayEffectSpecToSelf(*Spec.Data);
	}

	if (CoreAttributes || PlayerAttributes)
	{
		const float HealthAfter = CoreAttributes
			? CoreAttributes->GetHealth()
			: 0.0f;

		if (bAllowCrossTypeComboBranching && bAttackTraceActive && HealthAfter < HealthBefore &&
			Match && Match->GetMatchBoss() == TargetActor && Match->IsMatchPlayer(GetOwner()))
		{
			bLandedPlayerHit = true;
		}
		if (bBossContact && HealthAfter < HealthBefore && CurrentAttackWindowIndex != INDEX_NONE)
			++BossPlayerHitsThisMove;

		const float GuardPressureAfter = PlayerAttributes
			? PlayerAttributes->GetGuardPressure()
			: 0.0f;

		const bool bBlockedWithoutBreaking =
			bIsBlocking &&
			GuardInteraction == EAesirGuardInteraction::Blockable &&
			PlayerAttributes &&
			GuardPressureAfter > GuardPressureBefore;

		if (bBlockedWithoutBreaking)
		{
			FGameplayEventData Payload;
			Payload.EventTag =
				AesirGameplayTags::Event_Player_Guard_Blocked;
			Payload.Instigator = GetOwner();
			Payload.Target = TargetActor;

			UAbilitySystemBlueprintLibrary::SendGameplayEventToActor(
				TargetActor,
				AesirGameplayTags::Event_Player_Guard_Blocked,
				Payload);

			EmitCombatImpactFeedback(
				EAesirCombatImpactType::Blocked,
				TargetActor,
				ImpactLocation,
				ImpactNormal,
				0.0f);
		}
		else if (bIsBlocking && PlayerAttributes &&
			(GuardInteraction != EAesirGuardInteraction::Blockable ||
				(GuardPressureBefore < MaxGuardPressure && GuardPressureAfter >= MaxGuardPressure)))
		{
			EmitCombatImpactFeedback(
				EAesirCombatImpactType::GuardBroken,
				TargetActor,
				ImpactLocation,
				ImpactNormal,
				FMath::Max(HealthBefore - HealthAfter, 0.0f));
		}
		else if (bExecution && HealthAfter <= 0.0f)
		{
			EmitCombatImpactFeedback(EAesirCombatImpactType::Execution,
				TargetActor, ImpactLocation, ImpactNormal, HealthBefore);
			UE_LOG(LogTemp, Display, TEXT("PLAYER_EXECUTION_HIT target=%s health=%.1f->0"),
				*GetNameSafe(TargetActor), HealthBefore);
		}
		else if (HealthAfter < HealthBefore)
		{
			const EAesirCombatImpactType HitImpact =
				CurrentAttackType == EAesirAttackType::UnblockableArea
					? EAesirCombatImpactType::UnblockableHit
					: (CurrentAttackType == EAesirAttackType::Heavy || CurrentAttackType == EAesirAttackType::GapCloser)
						? EAesirCombatImpactType::HeavyHit
						: EAesirCombatImpactType::NormalHit;
			EmitCombatImpactFeedback(
				bPunish ? EAesirCombatImpactType::CounterHit : HitImpact,
				TargetActor,
				ImpactLocation,
				ImpactNormal,
				HealthBefore - HealthAfter);
		}

		UE_LOG(LogTemp, Display,
			TEXT("GAS hit: target=%s Health=%.1f->%.1f "
				"GuardPressure=%.1f->%.1f "
				"InputDamage=%.1f InputGuardPressure=%.1f "
				"AppliedGuardPressure=%.1f GuardRule=%s"),
			*GetNameSafe(TargetActor),
			HealthBefore,
			HealthAfter,
			GuardPressureBefore,
			GuardPressureAfter,
			FMath::Max(Damage, 0.0f),
			FMath::Max(GuardPressure, 0.0f),
			ResolvedGuardPressure,
			GetGuardInteractionName(GuardInteraction));
	}

	return true;
}

void UAesirCombatComponent::TryLightAttack()
{
	TryComboAttack(EAesirAttackType::Light);
}

void UAesirCombatComponent::TryHeavyAttack()
{
	TryComboAttack(EAesirAttackType::Heavy);
}

void UAesirCombatComponent::TryComboAttack(EAesirAttackType RequestedType)
{
	if (CurrentComboIndex == INDEX_NONE)
	{
		PlayAttack(RequestedType, 0);
		return;
	}

	if (bAllowCrossTypeComboBranching)
	{
		if (CurrentAttackType != EAesirAttackType::Light &&
			CurrentAttackType != EAesirAttackType::Heavy)
		{
			return;
		}
	}
	else if (CurrentAttackType != RequestedType)
	{
		return;
	}

	if (bFollowUpPendingTraceEnd && !bComboWindowOpen)
		return;

	BufferedAttackType = RequestedType;
	bAttackInputBuffered = true;

	// A fresh input just after a confirmed hit's combo notify can still
	// branch. Never promote an expired queued input or cut a live swing.
	if (bLandedPlayerHit && !bComboWindowOpen && !bSecondStrikePending && !IsDamageWindowActive() &&
		GetWorld() && GetWorld()->GetTimeSeconds() <= LateComboUntil)
	{
		BufferedAttackExpireTime = -1.;
		AdvanceCombo();
		return;
	}

	// The opening heavy can branch into either chain. Hit stop slows its montage, not world time.
	BufferedOpenerEndPosition = -1.0f;
	BufferedAttackExpireTime = -1.0;
	if (bAllowCrossTypeComboBranching && !bComboWindowOpen)
	{
		UAnimInstance* Anim = GetOwnerAnimInstance();
		if (CurrentAttackType == EAesirAttackType::Heavy && CurrentComboIndex == 0 && Anim && GetCurrentMontage())
		{
			BufferedOpenerEndPosition = Anim->Montage_GetPosition(GetCurrentMontage())
				+ FMath::Max(ComboInputBufferDuration, HeavyOpenerBufferSeconds);
		}
		else if (const UWorld* World = GetWorld())
		{
			BufferedAttackExpireTime = World->GetTimeSeconds() + ComboInputBufferDuration;
		}
	}

	if (bComboWindowOpen)
		AdvanceCombo();
}

bool UAesirCombatComponent::IsAttacking() const
{
	return CurrentAttackType != EAesirAttackType::None &&
	   CurrentComboIndex != INDEX_NONE;
}

bool UAesirCombatComponent::IsDamageWindowActive() const
{
	return bAttackTraceActive;
}

float UAesirCombatComponent::RecoveryDelay() const
{
	return bLandedPlayerHit ? FMath::Min(RecoveryCancelPostAttackWindowDelay, 0.025f)
		: RecoveryCancelPostAttackWindowDelay;
}

bool UAesirCombatComponent::CanCancelRecovery() const
{
	if (!IsAttacking() || IsDamageWindowActive())
		return false;

	const UWorld* World = GetWorld();
	return bComboWindowOpen ||
		(bHasCompletedAttackWindowThisStep && World &&
			World->GetTimeSeconds() >= AttackWindowEndedTime + RecoveryDelay());
}

void UAesirCombatComponent::ClearBufferedAttack()
{
	bFollowUpPendingTraceEnd = false;
	bAttackInputBuffered = false;
	BufferedAttackType = EAesirAttackType::None;
	BufferedAttackExpireTime = -1.0;
	BufferedOpenerEndPosition = -1.0f;
}

void UAesirCombatComponent::CancelAttack(float BlendOutTime)
{
	PendingCounterTarget.Reset();
	if (UAnimInstance* AnimInstance = GetOwnerAnimInstance())
	{
		if (UAnimMontage* CurrentMontage = GetCurrentMontage();
			CurrentMontage && AnimInstance->Montage_IsPlaying(CurrentMontage))
		{
			AnimInstance->Montage_Stop(BlendOutTime, CurrentMontage);
		}
	}

	ResetCombo();
}

void UAesirCombatComponent::TryGapCloserSkill()
{
	if (CurrentComboIndex == INDEX_NONE)
		PlayAttack(EAesirAttackType::GapCloser, 0);
}

void UAesirCombatComponent::TryUnblockableAreaSkill()
{
	if (CurrentComboIndex == INDEX_NONE)
		PlayAttack(EAesirAttackType::UnblockableArea, 0);
}

bool UAesirCombatComponent::CanStartAttack(
	EAesirAttackType AttackType) const
{
	const TArray<TObjectPtr<UAnimMontage>>* AttackMontages =
		GetAttackMontages(AttackType);

	return AttackType != EAesirAttackType::None &&
		!IsAttacking() &&
		GetOwnerAnimInstance() &&
		AttackMontages &&
		AttackMontages->IsValidIndex(0) &&
		IsValid((*AttackMontages)[0]);
}

void UAesirCombatComponent::ApplyCounterStagger(float Duration)
{
	const float ResolvedDuration = FMath::Max(Duration, 0.0f);

	if (ResolvedDuration <= 0.0f)
		return;

	CancelAttack();

	if (UAbilitySystemComponent* OwnerASC =
		UAbilitySystemBlueprintLibrary::
			GetAbilitySystemComponent(GetOwner()))
	{
		OwnerASC->SetLooseGameplayTagCount(
			AesirGameplayTags::State_AttackRecoiled,
			1);
	}

	if (UAesirCombatStateComponent* StateComponent =
		GetOwner()->FindComponentByClass<UAesirCombatStateComponent>())
	{
		StateComponent->SetCombatState(
			EAesirCombatState::AttackRecoiled);
	}

	if (ACharacter* OwnerCharacter = Cast<ACharacter>(GetOwner()))
	{
		OwnerCharacter->GetCharacterMovement()->
			StopMovementImmediately();
	}

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(
			AttackRecoilTimerHandle);
		World->GetTimerManager().SetTimer(
			AttackRecoilTimerHandle,
			this,
			&UAesirCombatComponent::EndAttackRecoil,
			ResolvedDuration,
			false);
	}

	UE_LOG(LogTemp, Display,
		TEXT("Attack recoil started: actor=%s duration=%.2f"),
		*GetNameSafe(GetOwner()),
		ResolvedDuration);
}

bool UAesirCombatComponent::ApplyGuardCounterHit(
	AActor* TargetActor,
	float Damage,
	float StaggerDuration)
{
	if (!IsValid(TargetActor) || TargetActor == GetOwner())
		return false;

	UAbilitySystemComponent* SourceASC =
		UAbilitySystemBlueprintLibrary::
			GetAbilitySystemComponent(GetOwner());
	UAbilitySystemComponent* TargetASC =
		UAbilitySystemBlueprintLibrary::
			GetAbilitySystemComponent(TargetActor);

	if (!SourceASC || !TargetASC || !GameplayDamageEffect)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("Guard counter hit failed: source=%s target=%s "
				"sourceASC=%s targetASC=%s damageEffect=%s"),
			*GetNameSafe(GetOwner()),
			*GetNameSafe(TargetActor),
			SourceASC ? TEXT("valid") : TEXT("none"),
			TargetASC ? TEXT("valid") : TEXT("none"),
			*GetNameSafe(GameplayDamageEffect.Get()));
		return false;
	}

	FGameplayEffectContextHandle Context =
		SourceASC->MakeEffectContext();
	Context.AddInstigator(GetOwner(), GetOwner());
	Context.AddSourceObject(GetOwner());

	FGameplayEffectSpecHandle Spec = SourceASC->MakeOutgoingSpec(
		GameplayDamageEffect,
		1.0f,
		Context);

	if (!Spec.Data.IsValid())
		return false;

	Spec.Data->SetSetByCallerMagnitude(
		AesirGameplayTags::Data_Damage,
		FMath::Max(Damage, 0.0f));
	Spec.Data->SetSetByCallerMagnitude(
		AesirGameplayTags::Data_GuardPressure,
		0.0f);

	SourceASC->ApplyGameplayEffectSpecToTarget(
		*Spec.Data,
		TargetASC);

	const UAesirAttributeSet* TargetAttributes =
		TargetASC->GetSet<UAesirAttributeSet>();
	const bool bTargetAlive = !TargetAttributes ||
		TargetAttributes->GetHealth() > 0.0f;

	if (bTargetAlive)
	{
		if (UAesirCombatComponent* TargetCombat =
			TargetActor->FindComponentByClass<
				UAesirCombatComponent>())
		{
			TargetCombat->ApplyCounterStagger(
				StaggerDuration);
		}
	}

	EmitCombatImpactFeedback(
		EAesirCombatImpactType::CounterHit,
		TargetActor,
		TargetActor->GetActorLocation() + FVector(0.0f, 0.0f, 85.0f),
		FVector::UpVector,
		Damage);

	UE_LOG(LogTemp, Display,
		TEXT("Guard counter hit: source=%s target=%s "
			"damage=%.1f stagger=%.2f"),
		*GetNameSafe(GetOwner()),
		*GetNameSafe(TargetActor),
		FMath::Max(Damage, 0.0f),
		FMath::Max(StaggerDuration, 0.0f));
	return true;
}

void UAesirCombatComponent::EndAttackRecoil()
{
	if (UAbilitySystemComponent* OwnerASC =
		UAbilitySystemBlueprintLibrary::
			GetAbilitySystemComponent(GetOwner()))
	{
		OwnerASC->SetLooseGameplayTagCount(
			AesirGameplayTags::State_AttackRecoiled,
			0);
	}

	if (UAesirCombatStateComponent* StateComponent =
		GetOwner()->FindComponentByClass<UAesirCombatStateComponent>())
	{
		if (StateComponent->IsInCombatState(
			EAesirCombatState::AttackRecoiled))
		{
			StateComponent->SetCombatState(
				EAesirCombatState::Combat);
		}
	}
}

EAesirPerfectGuardReaction
UAesirCombatComponent::GetCurrentPerfectGuardReaction() const
{
	const TArray<EAesirPerfectGuardReaction>* Reactions = nullptr;

	switch (CurrentAttackType)
	{
	case EAesirAttackType::Light:
		Reactions = &LightAttackPerfectGuardReactions;
		break;

	case EAesirAttackType::Heavy:
		Reactions = &HeavyAttackPerfectGuardReactions;
		break;

	case EAesirAttackType::GapCloser:
		Reactions = &GapCloserPerfectGuardReactions;
		break;

	default:
		break;
	}

	return Reactions && Reactions->IsValidIndex(CurrentAttackWindowIndex)
		? (*Reactions)[CurrentAttackWindowIndex]
		: EAesirPerfectGuardReaction::StaggerAttacker;
}

float UAesirCombatComponent::GetCurrentPerfectGuardRecoilDuration() const
{
	switch (CurrentAttackType)
	{
	case EAesirAttackType::Heavy:
		return HeavyAttackPerfectGuardRecoilDuration;

	case EAesirAttackType::GapCloser:
		return GapCloserPerfectGuardRecoilDuration;

	default:
		return LightAttackPerfectGuardRecoilDuration;
	}
}

UAnimInstance* UAesirCombatComponent::GetOwnerAnimInstance() const
{
	const ACharacter* OwnerCharacter = Cast<ACharacter>(GetOwner());
	if (!OwnerCharacter || !OwnerCharacter->GetMesh())
	{
		return nullptr;
	}

	return OwnerCharacter->GetMesh()->GetAnimInstance();
}

const UAnimMontage* UAesirCombatComponent::GetAttackOpener(EAesirAttackType Type) const
{
	const auto* Montages = GetAttackMontages(Type);
	return Montages && !Montages->IsEmpty() ? (*Montages)[0].Get() : nullptr;
}

bool UAesirCombatComponent::TryAttackVariant(EAesirAttackType Type, UAnimMontage* Montage)
{
	if (!CanStartAttack(Type) || !IsValid(Montage) ||
		Montage->GetSkeleton() != GetAttackOpener(Type)->GetSkeleton())
		return false;
	PlayAttack(Type, 0, Montage);
	return ActiveAttackVariant == Montage;
}

UAnimMontage* UAesirCombatComponent::GetCurrentMontage() const
{
	if (ActiveAttackVariant) return ActiveAttackVariant.Get();

	const TArray<TObjectPtr<UAnimMontage>>* AttackMontages =
		GetAttackMontages(CurrentAttackType);

	if (!AttackMontages ||
		!AttackMontages->IsValidIndex(CurrentComboIndex))
		return nullptr;

	return (*AttackMontages)[CurrentComboIndex].Get();
}

void UAesirCombatComponent::PlayAttack(EAesirAttackType AttackType, int32 ComboIndex, UAnimMontage* Variant)
{
	if (const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
		Mode && Mode->GetMatchResult() != EAesirMatchResult::None) return;
	const bool bWasAttacking = IsAttacking();
	UAnimInstance* AnimInstance = GetOwnerAnimInstance();

	const TArray<TObjectPtr<UAnimMontage>>* AttackMontages =
		GetAttackMontages(AttackType);

	if (!AnimInstance ||
		!AttackMontages ||
		!AttackMontages->IsValidIndex(ComboIndex) ||
		!(*AttackMontages)[ComboIndex])
	{
		ResetCombo();
		return;
	}

	EndAttackTrace();

	if (!PlayerMoves.IsEmpty())
	{
		if (!Variant) Variant = SelectPlayerMove(AttackType, ComboIndex);
		ConfigurePlayerMove(Variant);
	}
	CurrentAttackType = AttackType;
	BossPlayerHitsThisMove = 0;
	bLandedPlayerHit = false;
	LateComboUntil = -1.;
	CurrentComboIndex = ComboIndex;
	if (!bWasAttacking)
	{
		CurrentAttackWindowIndex = INDEX_NONE;
	}
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RecoveryCancelTimerHandle);
	}
	bHasCompletedAttackWindowThisStep = false;
	AttackWindowEndedTime = -1.0;
	ClearBufferedAttack();
	bComboWindowOpen = false;

	ActiveAttackVariant = Variant;
	if (AnimInstance->Montage_Play(GetCurrentMontage()) <= 0.0f)
	{
		ResetCombo();
		return;
	}

	PendingCounterTarget.Reset();
	if (AttackType == EAesirAttackType::Light && ComboIndex == 0)
	{
		AAesirPlayerCharacter* Player = Cast<AAesirPlayerCharacter>(GetOwner());
		AActor* Target = Player ? Player->ConsumeEvadeCounter() : nullptr;
		bPendingEvadeCounter = false;
		if (Target)
		{
			PendingCounterTarget = Target;
			bPendingEvadeCounter = true;
			UE_LOG(LogTemp, Display, TEXT("PLAYER_EVADE_COUNTER_START target=%s"), *GetNameSafe(Target));
		}
		else if (Player && Player->HasGuardCounterWindow() && Player->TryConsumeGuardCounter(Target))
		{
			PendingCounterTarget = Target;
			UE_LOG(LogTemp, Display, TEXT("PLAYER_GUARD_COUNTER_START target=%s"), *GetNameSafe(Target));
		}
	}

	BeginAttackTelegraph(AttackType);
	
	if (!bWasAttacking)
		OnAttackStateChanged.Broadcast(true);

	OnComboStepStarted.Broadcast(AttackType, ComboIndex);
}

const TArray<TObjectPtr<UAnimMontage>>* UAesirCombatComponent::GetAttackMontages(EAesirAttackType AttackType) const
{
	switch (AttackType)
	{
	case EAesirAttackType::Light:
		return &LightAttackMontages;

	case EAesirAttackType::Heavy:
		return &HeavyAttackMontages;

	case EAesirAttackType::GapCloser:
		return &GapCloserSkillMontages;

	case EAesirAttackType::UnblockableArea:
		return &UnblockableAreaSkillMontages;

	default:
		return nullptr;
	}
}

void UAesirCombatComponent::AdvanceCombo()
{
	const UWorld* World = GetWorld();
	if (BufferedAttackExpireTime >= 0.0 && World &&
		World->GetTimeSeconds() > BufferedAttackExpireTime)
	{
		ClearBufferedAttack();
		return;
	}

	// Commit a fresh player input at the combo edge, but never cut the damage trace
	// short. A subsequent defensive input can still replace it before recovery.
	if (bAllowCrossTypeComboBranching && IsDamageWindowActive())
	{
		bFollowUpPendingTraceEnd = true;
		BufferedAttackExpireTime = -1.0;
		BufferedOpenerEndPosition = -1.0f;
		return;
	}

	const EAesirAttackType TargetType =
		bAllowCrossTypeComboBranching && BufferedAttackType != EAesirAttackType::None
			? BufferedAttackType
			: CurrentAttackType;
	const int32 NextComboIndex = CurrentComboIndex + 1;
	const TArray<TObjectPtr<UAnimMontage>>* AttackMontages =
		GetAttackMontages(TargetType);

	if (AttackMontages &&
		AttackMontages->IsValidIndex(NextComboIndex) &&
		IsValid((*AttackMontages)[NextComboIndex].Get()))
	{
		PlayAttack(TargetType, NextComboIndex);
		return;
	}

	ClearBufferedAttack();
	bComboWindowOpen = false;
}

void UAesirCombatComponent::HandleMontageNotifyBegin(
	FName NotifyName,
	const FBranchingPointNotifyPayload& BranchingPointPayload)
{
	if (Cast<UAnimMontage>(BranchingPointPayload.SequenceAsset) !=
		GetCurrentMontage())
	{
		return;
	}

	if (NotifyName == AttackWindowName)
	{
		EndAttackTelegraph();
		++CurrentAttackWindowIndex;
		OnAttackWindowStarted.Broadcast();
		BeginAttackTrace();
		return;
	}

	if (NotifyName == AttackTelegraphName)
	{
		if (!bTelegraphActive && !IsDamageWindowActive())
		{
			BeginAttackTelegraph(CurrentAttackType);
		}
		return;
	}

	if (NotifyName != ComboWindowName)
	{
		return;
	}

	bComboWindowOpen = true;
	OnRecoveryCancelWindowOpened.Broadcast();

	if (IsAttacking() && bComboWindowOpen && bAttackInputBuffered)
	{
		if (BufferedOpenerEndPosition >= 0.0f)
		{
			// Use the authored window edge even if a slow frame dispatched this notify late.
			const UAnimInstance* Anim = GetOwnerAnimInstance();
			const float WindowAt = BranchingPointPayload.NotifyEvent
				? BranchingPointPayload.NotifyEvent->GetTriggerTime()
				: (Anim ? Anim->Montage_GetPosition(GetCurrentMontage()) : MAX_flt);
			if (WindowAt > BufferedOpenerEndPosition)
			{
				ClearBufferedAttack();
				return;
			}
		}
		AdvanceCombo();
	}
}

void UAesirCombatComponent::HandleMontageNotifyEnd(
	FName NotifyName,
	const FBranchingPointNotifyPayload& BranchingPointPayload)
{
	if (Cast<UAnimMontage>(BranchingPointPayload.SequenceAsset) !=
		GetCurrentMontage())
	{
		return;
	}

	if (NotifyName == AttackWindowName)
	{
		EndAttackTrace();
		if (!IsAttacking())
			return;

		// Only the final contact enters recovery. Each window has its own hit set.
		if (bSecondStrikePending)
		{
			bSecondStrikePending = false;
			return;
		}
		UWorld* World = GetWorld();
		bHasCompletedAttackWindowThisStep = true;
		AttackWindowEndedTime = World ? World->GetTimeSeconds() : -1.0;

		const float Delay = RecoveryDelay();
		if (World && Delay > KINDA_SMALL_NUMBER)
		{
			World->GetTimerManager().SetTimer(
				RecoveryCancelTimerHandle,
				FTimerDelegate::CreateWeakLambda(this, [this]()
				{
					if (CanCancelRecovery() && !bComboWindowOpen)
					{
						OnRecoveryCancelWindowOpened.Broadcast();
					}
				}),
				Delay,
				false);
		}

		// A combo notify may have opened while the damage window still blocked cancellation.
		if (bComboWindowOpen || Delay <= KINDA_SMALL_NUMBER)
		{
			OnRecoveryCancelWindowOpened.Broadcast();
		}
		if (bFollowUpPendingTraceEnd)
		{
			AdvanceCombo();
		}
		return;
	}

	if (NotifyName != ComboWindowName)
	{
		return;
	}

	if (bComboWindowOpen && bLandedPlayerHit && GetWorld())
		LateComboUntil = GetWorld()->GetTimeSeconds() + 0.14;
	bComboWindowOpen = false;
	if (!bFollowUpPendingTraceEnd)
		ClearBufferedAttack();
}

void UAesirCombatComponent::HandleMontageEnded(
	UAnimMontage* Montage,
	bool bInterrupted)
{
	if (Montage && Montage == GetCurrentMontage())
	{
		// A replacement can reuse the same asset before the interrupted instance
		// finishes blending out. Its late callback must not close the new tell.
		if (const auto* Anim = GetOwnerAnimInstance(); bInterrupted && Anim && Anim->Montage_IsPlaying(Montage))
			return;
		ResetCombo();
	}
}

void UAesirCombatComponent::ResetCombo()
{
	const bool bWasAttacking = IsAttacking();
	bBossImpactPending = false;

	EndAttackTelegraph();
	EndAttackTrace();
	PendingCounterTarget.Reset();
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RecoveryCancelTimerHandle);
	}
	bHasCompletedAttackWindowThisStep = false;
	AttackWindowEndedTime = -1.0;
	ClearBufferedAttack();
	ActiveAttackVariant = nullptr;
	bSecondStrikePending = false;
	bFireStrike = false;
	StrikeScale = 1.f;
	CurrentAttackType = EAesirAttackType::None;
	BossPlayerHitsThisMove = 0;
	bLandedPlayerHit = false;
	LateComboUntil = -1.;
	CurrentComboIndex = INDEX_NONE;
	CurrentAttackWindowIndex = INDEX_NONE;
	bComboWindowOpen = false;

	if (bWasAttacking)
		OnAttackStateChanged.Broadcast(false);
}

EAesirGuardInteraction UAesirCombatComponent::GetGuardInteractionForAttack(EAesirAttackType AttackType) const
{
	switch (AttackType)
	{
	case EAesirAttackType::Heavy:
		return HeavyAttackGuardInteraction;
	case EAesirAttackType::GapCloser:
		return GapCloserGuardInteraction;
	case EAesirAttackType::UnblockableArea:
		return UnblockableAreaGuardInteraction;
	case EAesirAttackType::Light:
	default:
		return LightAttackGuardInteraction;
	}
}

bool UAesirCombatComponent::GetActiveTelegraph(
	EAesirAttackType& OutAttackType, EAesirGuardInteraction& OutGuardInteraction) const
{
	if (!bTelegraphActive || !IsAttacking())
	{
		return false;
	}

	OutAttackType = CurrentAttackType;
	OutGuardInteraction = GetGuardInteractionForAttack(CurrentAttackType);
	return true;
}

bool UAesirCombatComponent::ResumeAttackTelegraph(const UAnimMontage* Montage)
{
	if (!Montage || Montage != ActiveAttackVariant.Get() || !IsAttacking() ||
		bTelegraphActive || IsDamageWindowActive() || CurrentAttackWindowIndex == INDEX_NONE)
		return false;

	BeginAttackTelegraph(CurrentAttackType);
	return true;
}

void UAesirCombatComponent::BeginAttackTelegraph(EAesirAttackType AttackType)
{
	if (AttackType == EAesirAttackType::None)
	{
		EndAttackTelegraph();
		return;
	}

	bTelegraphActive = true;
	const auto Guard = GetGuardInteractionForAttack(AttackType);
	auto* World = GetWorld();
	const auto* Mode = World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	if (Mode && Mode->GetMatchBoss() == GetOwner() && Mode->GetMatchResult() == EAesirMatchResult::None &&
		(AttackType == EAesirAttackType::Heavy || Guard != EAesirGuardInteraction::Blockable))
	{
		// The original heavy montage already contains a windup notify.
		const UAnimMontage* Montage = GetCurrentMontage();
		const bool bArea = AttackType == EAesirAttackType::UnblockableArea;
		const bool bAuthoredWindup = Montage && Montage->Notifies.ContainsByPredicate([](const FAnimNotifyEvent& Event)
		{
			return Cast<UAnimNotify_PlaySound>(Event.Notify.Get()) != nullptr;
		});
		if (auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
		{
			if (bArea || (AttackType == EAesirAttackType::Heavy && !bAuthoredWindup))
				AttackWarningSound = Audio->PlayCue(bArea ? EAesirAudioCue::BossAreaTell : EAesirAudioCue::BossWarning,
					GetOwner()->GetActorLocation());
			else if (AttackType == EAesirAttackType::Heavy)
				Audio->DuckCombatBed(.65f);
		}
		if (auto* FX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
			FX->StartBossWarning(GetOwner(), WeaponMesh, TraceStartSocketName, TraceEndSocketName,
				AttackType == EAesirAttackType::UnblockableArea, Guard == EAesirGuardInteraction::Unblockable);
	}
	OnAttackTelegraphStarted.Broadcast(AttackType, Guard);
}

void UAesirCombatComponent::EndAttackTelegraph()
{
	if (!bTelegraphActive)
	{
		return;
	}

	bTelegraphActive = false;
	if (UAudioComponent* Warning = AttackWarningSound.Get())
	{
		Warning->FadeOut(.045f, 0.f);
	}
	AttackWarningSound.Reset();
	if (auto* World = GetWorld())
		if (auto* FX = World->GetSubsystem<UAesirCombatVFXSubsystem>()) FX->StopBossWarning(GetOwner());
	OnAttackTelegraphEnded.Broadcast();
}

void UAesirCombatComponent::EmitCombatImpactFeedback(
	EAesirCombatImpactType ImpactType,
	AActor* TargetActor,
	const FVector& ImpactLocation,
	const FVector& ImpactNormal,
	float Damage) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		FAesirCombatImpactEvent Event;
		Event.ImpactType = ImpactType;
		Event.Attacker = GetOwner();
		Event.Target = TargetActor;
		Event.ImpactLocation = ImpactLocation;
		Event.ImpactNormal = ImpactNormal;
		Event.Damage = Damage;
		Feedback->TriggerCombatImpact(Event);
	}

	// Parries, counters and area impacts have their own contact cues.
	if (Damage <= 0.f || (ImpactType != EAesirCombatImpactType::HeavyHit &&
		ImpactType != EAesirCombatImpactType::NormalHit)) return;

	const ACharacter* Attacker = Cast<ACharacter>(GetOwner());
	auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>();
	if (Attacker && Attacker->IsPlayerControlled())
	{
		if (Audio && Attacker->IsLocallyControlled())
			Audio->PlayPlayerHit(ImpactLocation, CurrentAttackType == EAesirAttackType::Heavy);
		return;
	}

	if (CurrentAttackType == EAesirAttackType::Heavy && IsValid(HeavyAttackImpactSound.Get()))
	{
		UGameplayStatics::PlaySoundAtLocation(this, HeavyAttackImpactSound, ImpactLocation, .62f);
		return;
	}
	const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (Audio && Attacker && Mode && Mode->GetMatchBoss() == Attacker)
		Audio->PlayCue(EAesirAudioCue::BossHit, ImpactLocation);
	else if (Audio && Cast<AAesirFengMaoGuard>(Attacker))
		Audio->PlayCue(CurrentAttackType == EAesirAttackType::Heavy ?
			EAesirAudioCue::HitHeavy : EAesirAudioCue::HitLight, ImpactLocation);
}

void UAesirCombatComponent::CacheWeaponMesh()
{
	AActor* OwnerActor = GetOwner();
	if (!OwnerActor) return;

	WeaponMesh = nullptr;

	TArray<UMeshComponent*> MeshComponents;
	OwnerActor->GetComponents<UMeshComponent>(MeshComponents);

	for (UMeshComponent* MeshComponent : MeshComponents)
	{
		if (IsValid(MeshComponent) &&
			MeshComponent->ComponentHasTag(WeaponComponentTag) &&
			MeshComponent->DoesSocketExist(TraceStartSocketName) &&
			MeshComponent->DoesSocketExist(TraceEndSocketName))
		{
			WeaponMesh = MeshComponent;
			UE_LOG(
				LogTemp,
				Log,
				TEXT("Weapon mesh cached: %s (trace sockets: %s, %s)"),
				*WeaponMesh->GetName(),
				*TraceStartSocketName.ToString(),
				*TraceEndSocketName.ToString());
			return;
		}
	}

	UE_LOG(
		LogTemp,
		Warning,
		TEXT("No weapon mesh found with tag %s and trace sockets %s/%s on %s"),
		*WeaponComponentTag.ToString(),
		*TraceStartSocketName.ToString(),
		*TraceEndSocketName.ToString(),
		*OwnerActor->GetName());
}

void UAesirCombatComponent::BeginAttackTrace()
{
	if (bAttackTraceActive || !IsValid(WeaponMesh))
	{
		return;
	}

	if (!WeaponMesh->DoesSocketExist(TraceStartSocketName) ||
		!WeaponMesh->DoesSocketExist(TraceEndSocketName))
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("Weapon trace sockets are missing."));
		return;
	}

	PreviousTraceStart =
		WeaponMesh->GetSocketLocation(TraceStartSocketName);

	PreviousTraceEnd =
		WeaponMesh->GetSocketLocation(TraceEndSocketName);

	bAttackTraceActive = true;
	SetComponentTickEnabled(true);

	HitActorsThisAttack.Reset();

	UWorld* World = GetWorld();
	if (!World) { return; }
	UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>();
	AActor* Owner = GetOwner();
	if (const ACharacter* Player = Cast<ACharacter>(Owner); Player && Player->IsPlayerControlled())
	{
		if (Player->IsLocallyControlled() &&
			(CurrentAttackType == EAesirAttackType::Light || CurrentAttackType == EAesirAttackType::Heavy))
		{
			const bool bHeavy = CurrentAttackType == EAesirAttackType::Heavy;
			if (VFX)
			{
				VFX->StartPlayerSwing(Owner, WeaponMesh, TraceEndSocketName, PreviousTraceStart, bHeavy, bFireStrike, PendingCounterTarget.IsValid());
			}
			if (UAesirEncounterAudioSubsystem* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
			{
				Audio->PlayPlayerSwing((PreviousTraceStart + PreviousTraceEnd) * 0.5f, bHeavy);
			}
		}
		return;
	}

	const bool bArea = CurrentAttackType == EAesirAttackType::UnblockableArea;
	auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>();
	const FVector BladeCenter = (PreviousTraceStart + PreviousTraceEnd) * .5f;
	if (Cast<AAesirFengMaoGuard>(Owner))
	{
		if (Audio) Audio->PlayCue(CurrentAttackType == EAesirAttackType::Heavy ?
			EAesirAudioCue::PolearmHeavy : EAesirAudioCue::Polearm, BladeCenter);
		return;
	}
	const AAesirCombatPrototypeGameMode* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (!Mode || Mode->GetMatchBoss() != Owner || Mode->GetMatchResult() != EAesirMatchResult::None)
	{
		return;
	}
	if (Audio && !bArea)
	{
		Audio->PlayCue(CurrentAttackType == EAesirAttackType::GapCloser ?
			EAesirAudioCue::BossLunge : EAesirAudioCue::BossSweep, BladeCenter);
	}
	if (VFX)
	{
		const APawn* Pawn = Cast<APawn>(Owner);
		const auto* AI = Pawn ? Cast<AAesirBossAIController>(Pawn->GetController()) : nullptr;
		const auto* Actions = AI ? AI->GetBossActionComponent() : nullptr;
		VFX->StartBossSwing(Owner, WeaponMesh, TraceEndSocketName, PreviousTraceStart, CurrentAttackType,
			Actions && Actions->IsPhaseTwo());
	}
	if (!bArea && CurrentAttackType != EAesirAttackType::Heavy) return;

	// A damage window opens while the blade is still descending.
	bBossImpactPending = true;
	SampleBossImpact(PreviousTraceEnd, false);
}

void UAesirCombatComponent::SampleBossImpact(const FVector& BladeTip, bool bLastSample)
{
	auto* World = GetWorld();
	auto* Owner = GetOwner();
	if (!World || !Owner) return;
	const FVector Center = Owner->GetActorLocation();
	const bool bArea = CurrentAttackType == EAesirAttackType::UnblockableArea;
	// Only a committed ground strike gets a fallback on a low-frame-rate final
	// sample. A horizontal heavy swing must not raise debris under an airborne tip.
	if (BladeTip.Z > Center.Z - 35. && !(bArea && bLastSample)) return;
	const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (!Mode || Mode->GetMatchBoss() != Owner || Mode->GetMatchResult() != EAesirMatchResult::None) return;
	FHitResult Floor;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirBossImpactFloor), false, Owner);
	const FVector At(BladeTip.X, BladeTip.Y, Center.Z);
	if (!World->LineTraceSingleByObjectType(Floor, At, At - FVector(0,0,255),
		FCollisionObjectQueryParams(ECC_WorldStatic), Query) || Floor.ImpactNormal.Z < .65)
	{
		if (!bArea || !bLastSample || !World->LineTraceSingleByObjectType(Floor, Center,
			Center - FVector(0,0,255), FCollisionObjectQueryParams(ECC_WorldStatic), Query)) return;
	}
	if (BladeTip.Z - Floor.ImpactPoint.Z > 55. && !(bArea && bLastSample)) return;
	bBossImpactPending = false;
	if (auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
	{
		Audio->PlayCue(EAesirAudioCue::BossSlam, Floor.ImpactPoint);
		if (bArea) Audio->PlayCue(EAesirAudioCue::BossRubble, Floor.ImpactPoint);
	}
	if (auto* FX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
		FX->SpawnBossAttackImpact(Owner, CurrentAttackType, Floor.ImpactPoint + FVector(0,0,4));
}

void UAesirCombatComponent::EndAttackTrace()
{
	if (!bAttackTraceActive)
	{
		return;
	}

	// Close the window with a final sweep: at low frame rates a whole
	// BranchingPoint window can begin and end before TickComponent runs.
	if (IsValid(WeaponMesh) &&
		WeaponMesh->DoesSocketExist(TraceStartSocketName) &&
		WeaponMesh->DoesSocketExist(TraceEndSocketName))
	{
		const FVector CurrentTraceStart =
			WeaponMesh->GetSocketLocation(TraceStartSocketName);
		const FVector CurrentTraceEnd =
			WeaponMesh->GetSocketLocation(TraceEndSocketName);
		if (bBossImpactPending) SampleBossImpact(CurrentTraceEnd, true);
		PerformAttackTrace(CurrentTraceStart, CurrentTraceEnd);
		PreviousTraceStart = CurrentTraceStart;
		PreviousTraceEnd = CurrentTraceEnd;
	}

	bBossImpactPending = false;
	bAttackTraceActive = false;
	if (auto* VFX = GetWorld() ? GetWorld()->GetSubsystem<UAesirCombatVFXSubsystem>() : nullptr)
		VFX->StopWeaponSwing(GetOwner());

	SetComponentTickEnabled(false);
	HitActorsThisAttack.Reset();
}
