// Fill out your copyright notice in the Description page of Project Settings.


#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Enemy/AesirBossAnimInstance.h"

#include "AbilitySystemComponent.h"
#include "GameplayEffect.h"
#include "TimerManager.h"
#include "AI/Enemy/AesirEnemyAIController.h"
#include "Abilities/AesirAbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Tags/AesirGameplayTags.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Components/CapsuleComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/PackageName.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Components/PointLightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MotionWarpingComponent.h"

// Sets default values

AAesirEnemyCharacter::AAesirEnemyCharacter()
{
	PrimaryActorTick.bCanEverTick = false;

	AbilitySystemComponent =
		CreateDefaultSubobject<UAesirAbilitySystemComponent>(
			TEXT("AbilitySystemComponent"));

	CoreAttributeSet =
		CreateDefaultSubobject<UAesirAttributeSet>(
			TEXT("CoreAttributeSet"));

	HealthComponent =
		CreateDefaultSubobject<UAesirHealthComponent>(TEXT("HealthComponent"));
	CombatComponent = 
		CreateDefaultSubobject<UAesirCombatComponent>(TEXT("CombatComponent"));
	MotionWarpingComponent =
		CreateDefaultSubobject<UMotionWarpingComponent>(
			TEXT("MotionWarpingComponent"));
	CombatStateComponent =
		CreateDefaultSubobject<UAesirCombatStateComponent>(TEXT("CombatStateComponent"));
	PoiseComponent =
		CreateDefaultSubobject<UAesirPoiseComponent>(TEXT("PoiseComponent"));
	
	// Weapon traces read socket transforms; keep bones fresh when offscreen.
	if (USkeletalMeshComponent* CharacterMesh = GetMesh())
	{
		CharacterMesh->VisibilityBasedAnimTickOption =
			EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	}

	bUseControllerRotationYaw = false;

	GetCharacterMovement()->bOrientRotationToMovement = false;
	GetCharacterMovement()->bUseControllerDesiredRotation = true;
	GetCharacterMovement()->RotationRate = FRotator(0.0f, 600.0f, 0.0f);
	GetCharacterMovement()->MaxWalkSpeed = 250.0f;

	AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;
	AIControllerClass = AAesirEnemyAIController::StaticClass();
}

UAbilitySystemComponent*
AAesirEnemyCharacter::GetAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

UAesirAbilitySystemComponent*
AAesirEnemyCharacter::GetAesirAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

float AAesirEnemyCharacter::GetGASHealth() const
{
	return CoreAttributeSet
		? CoreAttributeSet->GetHealth()
		: 0.0f;
}

float AAesirEnemyCharacter::GetGASMaxHealth() const
{
	return CoreAttributeSet
		? CoreAttributeSet->GetMaxHealth()
		: 0.0f;
}

void AAesirEnemyCharacter::InitializeDefaultAttributes()
{
	if (!AbilitySystemComponent || !CoreAttributeSet)
		return;

	if (DefaultAttributesEffect)
	{
		FGameplayEffectContextHandle Context =
			AbilitySystemComponent->MakeEffectContext();

		Context.AddSourceObject(this);

		const FGameplayEffectSpecHandle Spec =
			AbilitySystemComponent->MakeOutgoingSpec(
				DefaultAttributesEffect,
				1.0f,
				Context);

		if (Spec.Data.IsValid())
		{
			AbilitySystemComponent->ApplyGameplayEffectSpecToSelf(
				*Spec.Data.Get());
			return;
		}
	}

	const float LegacyMaxHealth = HealthComponent
		? HealthComponent->GetMaxHealth()
		: CoreAttributeSet->GetMaxHealth();

	CoreAttributeSet->SetMaxHealth(LegacyMaxHealth);
	CoreAttributeSet->SetHealth(LegacyMaxHealth);
}

void AAesirEnemyCharacter::HandleGASHealthChanged(
	const FOnAttributeChangeData& Data)
{
	const bool bHealthDecreased = Data.NewValue < Data.OldValue;
	const bool bFatalChange = bHealthDecreased && Data.NewValue <= 0.0f;

	if (bHealthDecreased && !bFatalChange && GetMesh())
	{
		if (auto* Anim = Cast<UAesirBossAnimInstance>(GetMesh()->GetAnimInstance()))
			Anim->ReactToContact(false);
	}

	if (bFatalChange)
	{
		if (bGASDeathHandled)
			return;

		bGASDeathHandled = true;

		if (AbilitySystemComponent)
		{
			AbilitySystemComponent->AddLooseGameplayTag(
				AesirGameplayTags::State_Dead);
			AbilitySystemComponent->CancelAllAbilities();
		}
	}

	if (HealthComponent && CoreAttributeSet)
	{
		HealthComponent->SynchronizeHealthFromGAS(
			Data.NewValue,
			CoreAttributeSet->GetMaxHealth());
	}

	if (bFatalChange && !HealthComponent)
		HandleDeath(nullptr, nullptr);
}

void AAesirEnemyCharacter::BeginPlay()
{
	// Install before the combat component binds its montage delegates in BeginPlay.
	if (ActorHasTag(TEXT("Aesir.MatchBoss")) && GetMesh())
		UAesirBossAnimInstance::Install(*GetMesh());

	Super::BeginPlay();

	TInlineComponentArray<UPrimitiveComponent*> PrimitiveComponents;
	GetComponents(PrimitiveComponents);
	for (UPrimitiveComponent* PrimitiveComponent : PrimitiveComponents)
	{
		if (IsValid(PrimitiveComponent))
		{
			PrimitiveComponent->SetCollisionResponseToChannel(
				ECC_Camera,
				ECR_Ignore);
		}
	}

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->InitAbilityActorInfo(this, this);
		InitializeDefaultAttributes();

		if (HealthComponent && CoreAttributeSet)
		{
			HealthComponent->SynchronizeHealthFromGAS(
				CoreAttributeSet->GetHealth(),
				CoreAttributeSet->GetMaxHealth());
		}

		AbilitySystemComponent->
			GetGameplayAttributeValueChangeDelegate(
				UAesirAttributeSet::GetHealthAttribute()).
			AddUObject(
				this,
				&AAesirEnemyCharacter::HandleGASHealthChanged);

		UE_LOG(LogTemp, Display,
			TEXT("Enemy GAS initialized: %s Health=%.1f/%.1f"),
			*GetNameSafe(this),
			CoreAttributeSet
				? CoreAttributeSet->GetHealth()
				: -1.0f,
			CoreAttributeSet
				? CoreAttributeSet->GetMaxHealth()
				: -1.0f);
	}

	if (!IsValid(PoiseComponent))
	{
		PoiseComponent =
			FindComponentByClass<UAesirPoiseComponent>();
	}

	if (IsValid(PoiseComponent))
	{
		PoiseComponent->OnPoiseBroken.AddUniqueDynamic(
			this,
			&AAesirEnemyCharacter::HandlePoiseBroken);
	}
	if (IsValid(HealthComponent))
	{
		HealthComponent->OnDeath.AddUniqueDynamic(
			this,
			&AAesirEnemyCharacter::HandleDeath);
	}
	if (IsValid(CombatComponent))
	{
		if (GetRootComponent())
		{
			UPointLightComponent* Light = NewObject<UPointLightComponent>(this, TEXT("BossTelegraphLight"));
			Light->SetMobility(EComponentMobility::Movable);
			Light->SetCastShadows(false);
			Light->SetVisibility(false);
			Light->SetupAttachment(GetRootComponent());
			Light->SetRelativeLocation(FVector(45.0f, 0.0f, 75.0f));
			Light->RegisterComponent();
			TelegraphLight = Light;
		}
		TelegraphStartedHandle = CombatComponent->OnAttackTelegraphStarted.AddUObject(
			this,
			&AAesirEnemyCharacter::HandleAttackTelegraphStarted);
		TelegraphEndedHandle = CombatComponent->OnAttackTelegraphEnded.AddUObject(
			this,
			&AAesirEnemyCharacter::HandleAttackTelegraphEnded);
	}
}

void AAesirEnemyCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(ExecutionFallTimer);
	if (IsValid(CombatComponent))
	{
		if (TelegraphStartedHandle.IsValid())
		{
			CombatComponent->OnAttackTelegraphStarted.Remove(TelegraphStartedHandle);
		}
		if (TelegraphEndedHandle.IsValid())
		{
			CombatComponent->OnAttackTelegraphEnded.Remove(TelegraphEndedHandle);
		}
	}
	TelegraphStartedHandle.Reset();
	TelegraphEndedHandle.Reset();
	HandleAttackTelegraphEnded();
	if (UPointLightComponent* Light = TelegraphLight.Get(); IsValid(Light))
	{
		Light->DestroyComponent();
	}
	TelegraphLight.Reset();
	Super::EndPlay(EndPlayReason);
}

void AAesirEnemyCharacter::HandlePoiseBroken()
{
	if (IsDead() || !IsValid(CombatStateComponent)) return;
	
	if (!CombatStateComponent->SetCombatState(
		EAesirCombatState::Stunned))
		return;

	HandleAttackTelegraphEnded();
	
	if (IsValid(CombatComponent))
		CombatComponent->CancelAttack();

	GetCharacterMovement()->StopMovementImmediately();

	if (UWorld* World = GetWorld())
	{
		if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			Feedback->TriggerPoiseBreakFeedback(this, nullptr);
		}
	}

	GetWorldTimerManager().SetTimer(
		StunTimerHandle,
		this,
		&AAesirEnemyCharacter::EndStun,
		StunDuration,
		false);
}

void AAesirEnemyCharacter::HandleDeath(AController* InstigatedBy, AActor* DamageCauser)
{
	if (!IsValid(CombatStateComponent)) return;

	GetWorldTimerManager().ClearTimer(StunTimerHandle);
	HandleAttackTelegraphEnded();

	if (UWorld* World = GetWorld())
	{
		if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			Feedback->ClearActorHitStop(this);
		}
	}

	if (IsValid(CombatComponent))
		CombatComponent->CancelAttack();

	GetCharacterMovement()->StopMovementImmediately();
	CombatStateComponent->SetCombatState(EAesirCombatState::Dead);
}

float AAesirEnemyCharacter::ExecutionRecoilTime(int32 Variant, float PlayerDuration)
{
	// Leave time for the longer second fall even though its player clip is shorter.
	return FMath::Min(Variant == 2 ? 0.38f : 0.78f, PlayerDuration * 0.35f);
}

float AAesirEnemyCharacter::ExecutionApproach(float Gap, float CapsuleRadii)
{
	// Never drag a distant victim into range or close through either capsule.
	if (Gap > 220.f || Gap <= 0.f)
		return 0.f;
	return FMath::Clamp(Gap - FMath::Max(CapsuleRadii + 8.f, 136.f), 0.f, 36.f);
}

bool AAesirEnemyCharacter::HasExecutionSpace(const AActor& Player, const ACharacter& Victim, int32 Variant)
{
	const UWorld* World = Victim.GetWorld();
	const auto* Body = Victim.GetCapsuleComponent();
	if (!World || !Body || (Variant != 1 && Variant != 2)) return false;
	const FVector Target = Victim.GetActorLocation();
	const FVector Direction = (Target - Player.GetActorLocation()).GetSafeNormal2D();
	if (Direction.IsNearlyZero()) return false;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirExecutionSpace), false, &Victim);
	Query.AddIgnoredActor(&Player);
	// MOVE_None discards extracted root motion. For the two matching takes,
	// keep the authored travel on the meshes while both capsules stay fixed.
	// The first lunge travels 81 cm and the body falls 124 cm backwards.
	// Include margin for the head and only keep this movement on level ground.
	const FVector From = Player.GetActorLocation();
	const FVector To = Target + Direction * (Variant == 1 ? 200.f : 32.f);
	const FVector Foot = Target - FVector::UpVector * Body->GetScaledCapsuleHalfHeight();
	const auto Corridor = FCollisionShape::MakeCapsule(32.f, 65.f);
	if (World->SweepTestByChannel(From, To, FQuat::Identity, ECC_Pawn, Corridor, Query) ||
		World->SweepTestByChannel(From, To, FQuat::Identity, ECC_Visibility, Corridor, Query))
		return false;
	for (float Fraction : {0.33f, 0.67f, 1.f})
	{
		const FVector Point = Foot + (To - Target) * Fraction;
		FHitResult Ground;
		if (!World->LineTraceSingleByChannel(Ground, Point + FVector::UpVector * 12.f,
			Point - FVector::UpVector * 12.f, ECC_Pawn, Query) || Ground.ImpactNormal.Z < 0.95)
			return false;
	}
	return true;
}

void AAesirEnemyCharacter::AlignForExecution(ACharacter& Player, int32 PairedVariant)
{
	const UCapsuleComponent* Body = GetCapsuleComponent();
	const UCapsuleComponent* Attacker = Player.GetCapsuleComponent();
	UWorld* World = GetWorld();
	if (!Body || !Attacker || !World)
		return;

	const FVector Start = Player.GetActorLocation();
	const FVector Target = GetActorLocation();
	const FVector Direction = (Target - Start).GetSafeNormal2D();
	const float Gap = FVector::Dist2D(Start, Target);
	FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirExecutionAlignment), false, this);
	Query.AddIgnoredActor(&Player);
	const float FeetDelta = (Start.Z - Attacker->GetScaledCapsuleHalfHeight()) -
		(Target.Z - Body->GetScaledCapsuleHalfHeight());
	if (Direction.IsNearlyZero() || Gap > 220.f || FMath::Abs(FeetDelta) > 45.f ||
		World->LineTraceTestByChannel(Start, Target, ECC_Visibility, Query) ||
		World->LineTraceTestByChannel(Start, Target, ECC_Pawn, Query))
		return;

	const float Step = ExecutionApproach(Gap, Body->GetScaledCapsuleRadius() + Attacker->GetScaledCapsuleRadius());
	// Fixed-height alignment is allowed on continuous level ground only. Keep the
	// defeated capsule at the hit point, and never bypass the player's sweep.
	if (Step > 1.f && Attacker->IsQueryCollisionEnabled())
	{
		const FVector End = Start + Direction * Step;
		const FVector Feet = End - FVector::UpVector * Attacker->GetScaledCapsuleHalfHeight();
		FHitResult Ground;
		if (World->LineTraceSingleByChannel(Ground, Feet + FVector::UpVector * 12.f,
			Feet - FVector::UpVector * 12.f, ECC_Pawn, Query) && Ground.ImpactNormal.Z > 0.96 &&
			!World->SweepTestByChannel(Start, End, FQuat::Identity, ECC_Pawn, Attacker->GetCollisionShape(), Query))
		{
			Player.SetActorLocation(End, true);
		}
	}
	Player.SetActorRotation(Direction.Rotation());
	SetActorRotation((-Direction).Rotation());
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_ALIGN gap=%.1f final=%.1f"),
		Gap, FVector::Dist2D(Player.GetActorLocation(), Target));

	if (PairedVariant == 0)
		return;

	if (!HasExecutionSpace(Player, *this, PairedVariant))
		return;
	auto* HeroAnim = Player.GetMesh() ? Player.GetMesh()->GetAnimInstance() : nullptr;
	auto* BossAnim = GetMesh()->GetAnimInstance();
	if (HeroAnim && BossAnim)
	{
		ExecutionPlayerAnim = HeroAnim;
		PreviousPlayerRootMode = HeroAnim->RootMotionMode.GetValue();
		HeroAnim->SetRootMotionMode(ERootMotionMode::NoRootMotionExtraction);
		BossAnim->SetRootMotionMode(ERootMotionMode::NoRootMotionExtraction);
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_ROOT visual=1 variant=%d"), PairedVariant);
	}
}

static UAnimSequence* LoadBossReaction(const USkeletalMeshComponent* Mesh, const FString& Name)
{
	const auto* ReactionMesh = Mesh ? Mesh->GetSkeletalMeshAsset() : nullptr;
	if (!ReactionMesh || !ReactionMesh->GetSkeleton()) return nullptr;
	const FString Package = TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Execution/") + Name;
	if (!FPackageName::DoesPackageExist(Package))
		return nullptr;
	auto* Clip = LoadObject<UAnimSequence>(nullptr, *(Package + TEXT(".") + Name));
	return Clip && Clip->GetSkeleton() == ReactionMesh->GetSkeleton() && Clip->GetPlayLength() > 0.f ? Clip : nullptr;
}

bool AAesirEnemyCharacter::BeginUnpairedFall(float Duration)
{
	if (!IsDead() || ExecutionDeath || Duration <= 0.f) return false;
	ExecutionDeath = LoadBossReaction(GetMesh(), TEXT("AS_Boss_Die_01"));
	if (!ExecutionDeath) return false;
	ExecutionFallTime = Duration;
	PlayExecutionFall();
	return true;
}

bool AAesirEnemyCharacter::BeginExecutionReaction(ACharacter* Player, int32 Variant, float PlayerDuration)
{
	const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	if (!Mode || Mode->GetMatchResult() != EAesirMatchResult::Victory || Mode->GetMatchBoss() != this ||
		!IsDead() || !IsValid(Player) || !Mode->IsMatchPlayer(Player) || ExecutionDeath ||
		PlayerDuration <= 0.f || (Variant != 1 && Variant != 2))
		return false;
	auto LoadReaction = [this](const FString& Name) { return LoadBossReaction(GetMesh(), Name); };
	// A matched target includes the recoil and the fall on the player's
	// timeline. Never substitute the other take, or play a second lead-in.
	ExecutionDeath = LoadReaction(FString::Printf(TEXT("AS_Boss_Target_%02d"), Variant));
	if (ExecutionDeath)
	{
		AlignForExecution(*Player, Variant);
		ExecutionFallTime = PlayerDuration;
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_BEGIN variant=%d recoil=0.000 death=%s hp=%.1f paired=1"),
			Variant, *GetNameSafe(ExecutionDeath.Get()), GetGASHealth());
		PlayExecutionFall();
		if (auto* HeroAnim = Player->GetMesh() ? Player->GetMesh()->GetAnimInstance() : nullptr)
		{
			UpdateExecutionContact(HeroAnim, HeroAnim->GetCurrentActiveMontage(), Variant);
		}
		return true;
	}
	for (const int32 Choice : {Variant, 3 - Variant})
	{
		ExecutionDeath = LoadReaction(FString::Printf(TEXT("AS_Boss_Die_%02d"), Choice));
		if (ExecutionDeath)
			break;
	}
	if (!ExecutionDeath)
	{
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_SKIP reason=no_compatible_death"));
		return false;
	}

	AlignForExecution(*Player);
	float RecoilTime = 0.f;
	if (UAnimInstance* Anim = GetMesh()->GetAnimInstance())
	{
		if (UAnimSequence* HurtClip = LoadReaction(TEXT("AS_Boss_Hurt_Heavy_F")))
		{
			if (Anim->PlaySlotAnimationAsDynamicMontage(HurtClip, TEXT("DefaultSlot"), 0.06f, 0.1f))
				RecoilTime = ExecutionRecoilTime(Variant, PlayerDuration);
		}
	}
	ExecutionFallTime = FMath::Max(PlayerDuration - RecoilTime - 0.08f, 0.25f);
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_BEGIN variant=%d recoil=%.3f death=%s hp=%.1f"),
		Variant, RecoilTime, *GetNameSafe(ExecutionDeath.Get()), GetGASHealth());
	if (RecoilTime > 0.f)
		GetWorldTimerManager().SetTimer(ExecutionFallTimer, this, &ThisClass::PlayExecutionFall, RecoilTime, false);
	else
		PlayExecutionFall();
	return true;
}

float AAesirEnemyCharacter::ExecutionContactTime(int32 Variant, float Duration)
{
	// Paired pose samples at 1/60 intervals of each clip: the thrust reaches
	// the torso at 7/60, the overhead strike lands on the fallen foe at 25/60.
	return Duration * (Variant == 1 ? 7.f : 25.f) / 60.f;
}

void AAesirEnemyCharacter::UpdateExecutionContact(
	TWeakObjectPtr<UAnimInstance> HeroAnim, TWeakObjectPtr<UAnimMontage> HeroShot, int32 Variant)
{
	if (!HeroAnim.IsValid() || !HeroShot.IsValid() || !HeroAnim->Montage_IsPlaying(HeroShot.Get()) ||
		!IsDead() || !GetMesh())
		return;

	const float Position = HeroAnim->Montage_GetPosition(HeroShot.Get());
	const float Remaining = ExecutionContactTime(Variant, HeroShot->GetPlayLength()) - Position;
	if (Remaining > KINDA_SMALL_NUMBER)
	{
		// Paired clips have no delayed fall. Reuse its cancellable timer and
		// check montage time again on wake, including after a slow frame.
		GetWorldTimerManager().SetTimer(ExecutionFallTimer,
			FTimerDelegate::CreateUObject(this, &ThisClass::UpdateExecutionContact, HeroAnim, HeroShot, Variant),
			Remaining, false);
		return;
	}

	static const FName Chest(TEXT("spine_03"));
	if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		Feedback->TriggerExecutionContact(HeroAnim->GetOwningActor(), this, GetMesh()->GetSocketLocation(Chest));
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_CONTACT variant=%d position=%.3f"), Variant, Position);
	}
}

void AAesirEnemyCharacter::PlayExecutionFall()
{
	if (!ExecutionDeath || !IsDead() || !GetMesh())
		return;

	// Dynamic montages are transient. Hold this instance's last pose instead
	// of blending the dead character back to the locomotion state machine.
	if (UAnimInstance* Anim = GetMesh()->GetAnimInstance())
	{
		if (auto* Fall = UAnimMontage::CreateSlotAnimationAsDynamicMontage(
			ExecutionDeath, TEXT("DefaultSlot"), 0.10f, 0.f))
		{
			Fall->bEnableAutoBlendOut = false;
			const float PlayRate = Fall->GetPlayLength() / ExecutionFallTime;
			if (Anim->Montage_Play(Fall, PlayRate) > 0.f)
			{
				ExecutionFall = Fall;
				UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_FALL sequence=%s rate=%.3f duration=%.3f"),
					*GetNameSafe(ExecutionDeath.Get()), PlayRate, ExecutionFallTime);
				return;
			}
		}
	}
	GetMesh()->PlayAnimation(ExecutionDeath, false);
	GetMesh()->SetPlayRate(ExecutionDeath->GetPlayLength() / ExecutionFallTime);
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_FALL sequence=%s fallback=single_node"), *GetNameSafe(ExecutionDeath.Get()));
}

void AAesirEnemyCharacter::FinishExecutionReaction()
{
	GetWorldTimerManager().ClearTimer(ExecutionFallTimer);
	if (auto* HeroAnim = ExecutionPlayerAnim.Get())
	{
		HeroAnim->SetRootMotionMode(static_cast<ERootMotionMode::Type>(PreviousPlayerRootMode));
		ExecutionPlayerAnim.Reset();
	}
	// Keep the already-dead boss in the same space as its final held pose.
	if (!ExecutionDeath || !IsDead() || !GetMesh())
		return;
	const auto* Anim = GetMesh()->GetAnimInstance();
	const float Position = Anim && ExecutionFall.IsValid() ? Anim->Montage_GetPosition(ExecutionFall.Get()) : 0.f;
	const float Length = ExecutionDeath->GetPlayLength();
	const bool bCompleted = Position >= Length - 0.05f;
	if (!bCompleted)
	{
		// If the montage disappeared, retain a terminal pose even when the
		// player's animation ended early. This actor is already permanently dead.
		GetMesh()->PlayAnimation(ExecutionDeath, false);
		GetMesh()->SetPosition(Length, false);
		GetMesh()->SetPlayRate(0.f);
	}
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_END position=%.3f length=%.3f held=%d dead=%d"),
		Position, Length, bCompleted ? 1 : 0, IsDead() ? 1 : 0);
}

void AAesirEnemyCharacter::HandleAttackTelegraphStarted(
	EAesirAttackType AttackType,
	EAesirGuardInteraction GuardInteraction)
{
	if (IsDead())
	{
		return;
	}

	if (UWorld* World = GetWorld(); World && (AttackType == EAesirAttackType::Heavy ||
		GuardInteraction != EAesirGuardInteraction::Blockable))
	{
		const AAesirCombatPrototypeGameMode* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		if (Mode && Mode->GetMatchBoss() == this && Mode->GetMatchResult() == EAesirMatchResult::None)
		{
			if (UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
			{
				VFX->StartBossWarning(this, GuardInteraction == EAesirGuardInteraction::Unblockable);
			}
		}
	}

	UPointLightComponent* Light = TelegraphLight.Get();
	if (!IsValid(Light))
	{
		return;
	}

	switch (GuardInteraction)
	{
	case EAesirGuardInteraction::Unblockable:
		Light->SetLightColor(FLinearColor(1.0f, 0.08f, 0.06f));
		Light->SetIntensity(14000.0f);
		Light->SetAttenuationRadius(520.0f);
		break;

	case EAesirGuardInteraction::PerfectGuardRequired:
		Light->SetLightColor(FLinearColor(1.0f, 0.63f, 0.10f));
		Light->SetIntensity(9000.0f);
		Light->SetAttenuationRadius(400.0f);
		break;

	case EAesirGuardInteraction::Blockable:
	default:
		Light->SetLightColor(FLinearColor(0.84f, 0.91f, 1.0f));
		Light->SetIntensity(3500.0f);
		Light->SetAttenuationRadius(260.0f);
		break;
	}

	Light->SetVisibility(true);
}

void AAesirEnemyCharacter::HandleAttackTelegraphEnded()
{
	if (UWorld* World = GetWorld())
	{
		if (UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
		{
			VFX->StopBossWarning(this);
		}
	}
	if (UPointLightComponent* Light = TelegraphLight.Get(); IsValid(Light))
	{
		Light->SetVisibility(false);
	}
}

void AAesirEnemyCharacter::EndStun()
{
	if (IsDead()) return;

	if (IsValid(PoiseComponent))
		PoiseComponent->ResetPoise();

	if (IsValid(CombatStateComponent))
		CombatStateComponent->SetCombatState(
			EAesirCombatState::Combat);
}

bool AAesirEnemyCharacter::TryAttack()
{
	if (IsDead() ||
		IsStunned() ||
		!IsValid(CombatComponent) ||
		CombatComponent->IsAttacking())
		return false;

	CombatComponent->TryLightAttack();

	return CombatComponent->IsAttacking();
}

bool AAesirEnemyCharacter::IsAttacking() const
{
	return IsValid(CombatComponent) && CombatComponent->IsAttacking();
}

bool AAesirEnemyCharacter::IsDodging() const
{
	return IsValid(AbilitySystemComponent) &&
		AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Dodging);
}

bool AAesirEnemyCharacter::IsDefending() const
{
	return IsValid(AbilitySystemComponent) &&
		AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Blocking);
}

bool AAesirEnemyCharacter::IsExecutingMovementAction() const
{
	if (!IsValid(AbilitySystemComponent))
		return false;

	return AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Pursuing) ||
		AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Disengaging);
}

bool AAesirEnemyCharacter::IsDead() const
{
	return (CoreAttributeSet && CoreAttributeSet->GetHealth() <= 0.0f) ||
		(IsValid(HealthComponent) && HealthComponent->IsDead());
}

bool AAesirEnemyCharacter::IsStunned() const
{
	return IsValid(CombatStateComponent) &&
		(CombatStateComponent->IsInCombatState(
			EAesirCombatState::Stunned) ||
		 CombatStateComponent->IsInCombatState(
			EAesirCombatState::AttackRecoiled));
}
