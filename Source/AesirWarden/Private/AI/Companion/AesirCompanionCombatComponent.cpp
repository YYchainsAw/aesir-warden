#include "AI/Companion/AesirCompanionCombatComponent.h"

#include "AesirWarden.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "AIController.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/Companion/AesirCompanionAttributeSet.h"
#include "Abilities/Companion/AesirCompanionCombatAbility.h"
#include "BrainComponent.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Engine/GameInstance.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/RootMotionSource.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationSystem.h"
#include "Sound/SoundBase.h"
#include "Tags/AesirGameplayTags.h"

namespace
{
constexpr int32 MaxDirectiveRecords = 4096;
constexpr double LocalExecutionWindowSeconds = 5.0;
// Local bow positioning only. Preserve the service's range contract for remote directives.
constexpr float ArcherRange = 780.f;
constexpr float FiringPositionAcceptanceRadius = 35.0f;
constexpr double PoiseBurstPositionReplanInterval = 0.75;
constexpr TCHAR LocalPoiseBurstSource[] = TEXT("local_poise_burst");
constexpr TCHAR LocalAutonomousAttackSource[] = TEXT("local_autonomous_attack");

bool CanApproachForBasicAttack(const CompanionCombat::FDirective& Directive, const FString& Failure)
{
	return Directive.AbilityId == TEXT("ability.alice.basic_attack") &&
		(Failure == TEXT("TARGET_OUT_OF_RANGE") ||
			(Directive.bLocalAutonomousAttack && Failure == TEXT("TARGET_OCCLUDED")));
}

bool HasClearCombatSight(const UWorld& World, const AActor& Companion, const FVector& Origin, const AActor& Target)
{
	const FVector SightOffset(0.0, 0.0, 50.0);
	const FCollisionQueryParams Params(SCENE_QUERY_STAT(CompanionCombatVisibility), false, &Companion);
	FHitResult Hit;
	return !World.LineTraceSingleByChannel(Hit, Origin + SightOffset, Target.GetActorLocation() + SightOffset,
		ECC_Visibility, Params) || Hit.GetActor() == &Target;
}

bool SameBinding(const CompanionScoped::FBinding& A, const CompanionScoped::FBinding& B)
{
	return A.GameId == B.GameId && A.PlayerId == B.PlayerId && A.SaveId == B.SaveId &&
		A.CompanionId == B.CompanionId && A.ServiceInstanceId == B.ServiceInstanceId &&
		A.RunId == B.RunId && A.RunBindingId == B.RunBindingId && A.MemoryEpoch == B.MemoryEpoch &&
		A.EncounterId == B.EncounterId && A.EncounterRevision == B.EncounterRevision &&
		A.ControlRevision == B.ControlRevision;
}
bool IsTerminalResult(const FString& Result)
{
	return Result == TEXT("executed") || Result == TEXT("rejected") || Result == TEXT("expired") || Result == TEXT("cancelled");
}
}

UAesirCompanionCombatComponent::UAesirCompanionCombatComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

UAbilitySystemComponent* UAesirCompanionCombatComponent::GetASC() const
{
	return UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetOwner());
}

void UAesirCompanionCombatComponent::InitializeAbilities()
{
	UAbilitySystemComponent* ASC = GetASC();
	if (!ASC || !GetOwner()->HasAuthority()) { return; }
	for (const TSubclassOf<UAesirCompanionCombatAbility> Class :
		{TSubclassOf<UAesirCompanionCombatAbility>(UAesirCompanionBasicAttackAbility::StaticClass()),
		 TSubclassOf<UAesirCompanionCombatAbility>(UAesirCompanionExplosionAbility::StaticClass())})
	{
		const FString Id = Class.GetDefaultObject()->GetServiceAbilityId();
		if (!AbilityHandles.Contains(Id)) { AbilityHandles.Add(Id, ASC->GiveAbility(FGameplayAbilitySpec(Class, 1, INDEX_NONE, this))); }
	}
}

const UAesirCompanionCombatAbility* UAesirCompanionCombatComponent::GetAbility(const FString& AbilityId) const
{
	if (AbilityId == TEXT("ability.alice.basic_attack")) { return GetDefault<UAesirCompanionBasicAttackAbility>(); }
	if (AbilityId == TEXT("ability.alice.explosion")) { return GetDefault<UAesirCompanionExplosionAbility>(); }
	return nullptr;
}

TMap<FString, FString> UAesirCompanionCombatComponent::GetAbilityActionCatalog() const
{
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetOwner());
	if (!Companion || Companion->GetCompanionId() != FName(TEXT("companion.alice"))) { return {}; }
	return {{TEXT("ability.alice.basic_attack"), TEXT("basic_attack")},
		{TEXT("ability.alice.explosion"), TEXT("burst")}};
}

TMap<FString, FString> UAesirCompanionCombatComponent::GetAbilityStates() const
{
	TMap<FString, FString> States;
	const UAbilitySystemComponent* ASC = GetASC();
	const UAesirHealthComponent* Health = GetOwner()->FindComponentByClass<UAesirHealthComponent>();
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetOwner());
	const USkeletalMeshComponent* Mesh = Companion ? Companion->GetMesh() : nullptr;
	const bool bHeadlessFixture = Companion && Companion->GetClass() == AAesirCompanionCharacter::StaticClass() &&
		Mesh && !Mesh->GetSkeletalMeshAsset() && !Mesh->GetAnimInstance();
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	for (const auto& Pair : GetAbilityActionCatalog())
	{
		const UAesirCompanionCombatAbility* Ability = GetAbility(Pair.Key);
		const double* ReadyAt = Cooldowns.Find(Pair.Key);
		FString State = TEXT("ready");
		UAnimMontage* Montage = nullptr;
		float PlayRate = 1.0f;
		const bool bAnimationReady = bHeadlessFixture || (Companion && Mesh && Mesh->GetAnimInstance() &&
			Companion->GetCombatAnimation(Pair.Key, Montage, PlayRate));
		if (!ASC || !Health || Health->IsDead() || !AbilityHandles.Contains(Pair.Key) || !bAnimationReady) { State = TEXT("unavailable"); }
		else if (ReadyAt && Now < *ReadyAt) { State = TEXT("cooldown"); }
		else if (PendingDirective.IsSet() || ASC->GetNumericAttribute(UAesirCompanionAttributeSet::GetResourceAttribute()) < Ability->GetResourceCost()) { State = TEXT("blocked"); }
		States.Add(Pair.Key, State);
	}
	return States;
}

float UAesirCompanionCombatComponent::GetResourcePercent() const
{
	const UAbilitySystemComponent* ASC = GetASC();
	if (!ASC) { return 0.0f; }
	const float Maximum = ASC->GetNumericAttribute(UAesirCompanionAttributeSet::GetMaxResourceAttribute());
	return Maximum > 0.0f ? FMath::Clamp(100.0f * ASC->GetNumericAttribute(UAesirCompanionAttributeSet::GetResourceAttribute()) / Maximum, 0.0f, 100.0f) : 0.0f;
}

FAesirExplosionHUDStatus UAesirCompanionCombatComponent::GetExplosionHUDStatus() const
{
	FAesirExplosionHUDStatus Status;
	const UWorld* World = GetWorld();
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetOwner());
	AActor* Target = Hostile.Get();
	if (!bHasContext || bResetting || !World || World->bIsTearingDown || !IsValid(Companion) ||
		!Companion->HasAuthority() || !IsValid(Companion->GetController()) || !IsValid(Target) ||
		Target->GetWorld() != World)
	{
		return Status;
	}

	const UAbilitySystemComponent* ASC = GetASC();
	const UAbilitySystemComponent* TargetASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Target);
	const UAesirHealthComponent* Health = Companion->FindComponentByClass<UAesirHealthComponent>();
	const UAesirHealthComponent* TargetHealth = Target->FindComponentByClass<UAesirHealthComponent>();
	const UAesirCompanionExplosionAbility* Ability = GetDefault<UAesirCompanionExplosionAbility>();
	static const FString AbilityId = Ability->GetServiceAbilityId();
	if (!ASC || !Health || Health->IsDead() || ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Dead) ||
		!TargetASC || !TargetHealth || TargetHealth->IsDead() || TargetASC->HasMatchingGameplayTag(AesirGameplayTags::State_Dead) ||
		!AbilityHandles.Contains(AbilityId))
	{
		return Status;
	}

	const USkeletalMeshComponent* Mesh = Companion->GetMesh();
	const bool bHeadlessFixture = Companion->GetClass() == AAesirCompanionCharacter::StaticClass() &&
		Mesh && !Mesh->GetSkeletalMeshAsset() && !Mesh->GetAnimInstance();
	UAnimMontage* Montage = nullptr;
	float PlayRate = 1.0f;
	if (!bHeadlessFixture && (!Mesh || !Mesh->GetSkeletalMeshAsset() || !Mesh->GetAnimInstance() ||
		!Companion->GetCombatAnimation(AbilityId, Montage, PlayRate)))
	{
		return Status;
	}

	Status.Resource = ASC->GetNumericAttribute(UAesirCompanionAttributeSet::GetResourceAttribute());
	Status.MaxResource = ASC->GetNumericAttribute(UAesirCompanionAttributeSet::GetMaxResourceAttribute());
	if (const double* ReadyAt = Cooldowns.Find(AbilityId))
	{
		Status.CooldownRemaining = static_cast<float>(FMath::Max(0.0, *ReadyAt - World->GetTimeSeconds()));
	}

	if (bAbilityStarted && PendingDirective.IsSet() && PendingDirective->AbilityId == AbilityId)
	{
		Status.State = EAesirExplosionHUDState::Casting;
		return Status;
	}
	if (Status.CooldownRemaining > 0.0f)
	{
		Status.State = EAesirExplosionHUDState::Cooldown;
		return Status;
	}

	const UAesirCombatStateComponent* CombatState = Companion->FindComponentByClass<UAesirCombatStateComponent>();
	const EAesirCombatState State = CombatState ? CombatState->GetCombatState() : EAesirCombatState::Idle;
	const UAesirCombatComponent* Combat = Companion->FindComponentByClass<UAesirCombatComponent>();
	if (PendingDirective.IsSet() || ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Stunned) ||
		State == EAesirCombatState::Attacking || State == EAesirCombatState::Stunned || State == EAesirCombatState::HitReact ||
		State == EAesirCombatState::Evading || State == EAesirCombatState::AttackRecoiled || (Combat && Combat->IsAttacking()) ||
		TargetHealth->IsInvulnerable() || TargetASC->HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable) ||
		TargetASC->HasMatchingGameplayTag(AesirGameplayTags::State_Dodging) ||
		FVector::DistSquared(Companion->GetActorLocation(), Target->GetActorLocation()) > FMath::Square(Ability->GetRange()))
	{
		Status.State = EAesirExplosionHUDState::Blocked;
		return Status;
	}

	Status.State = Status.Resource < Ability->GetResourceCost()
		? EAesirExplosionHUDState::InsufficientResource : EAesirExplosionHUDState::Ready;
	return Status;
}

void UAesirCompanionCombatComponent::SetCombatContext(const CompanionScoped::FBinding& Binding,
	AActor* PrimaryHostile, int64 LocalGeneration)
{
	if (bHasContext && (!SameBinding(CurrentBinding, Binding) || Hostile.Get() != PrimaryHostile || Generation != LocalGeneration))
	{
		ResetCombatContext(TEXT("CONTEXT_REPLACED"), true);
	}
	CurrentBinding = Binding;
	Hostile = PrimaryHostile;
	Generation = LocalGeneration;
	bHasContext = !Binding.EncounterId.IsEmpty() && !Binding.RunBindingId.IsEmpty() && IsValid(PrimaryHostile);
	InitializeAbilities();
}

void UAesirCompanionCombatComponent::ClearScopedCombatContext()
{
	bHasContext = false;
	Hostile.Reset();
	CurrentBinding = CompanionScoped::FBinding();
	Records.Empty();
}

void UAesirCompanionCombatComponent::ResetCombatContext(const FString& Reason, bool bPreserveLocalDirective)
{
	if (bResetting) { return; }
	if (bPreserveLocalDirective && PendingDirective.IsSet() && PendingDirective->IsLocalBattleDirective())
	{
		// The network lease can close while the player and this Boss are still fighting.
		ClearScopedCombatContext();
		return;
	}
	// A target death can synchronously close its encounter inside ApplyGameplayEffect.
	// Record that already-applied damage before cancelling/clearing the captured directive.
	if (bApplyingDamage) { DeferredResetReason = Reason; return; }
	TGuardValue<bool> Guard(bResetting, true);
	if (!bPreserveLocalDirective) { StopArcherStep(); StopPoiseBurstPosition(); }
	CancellationReason = Reason;
	StopApproach();
	if (ActiveAbility.IsValid())
	{
		if (UAbilitySystemComponent* ASC = GetASC())
		{
			if (const FGameplayAbilitySpecHandle* Handle = AbilityHandles.Find(ActiveAbility->GetServiceAbilityId())) { ASC->CancelAbilityHandle(*Handle); }
		}
	}
	if (PendingDirective.IsSet()) { Report(PendingDirective.GetValue(), TEXT("cancelled"), Reason); }
	PendingDirective.Reset();
	ActiveAbility.Reset();
	bAbilityStarted = false;
	ClearBehaviorTreeExecution();
	RestoreBehavior();
	ClearScopedCombatContext();
	if (!bPreserveLocalDirective) { LocalDirectiveRecords.Empty(); }
	CancellationReason.Empty();
	OnPendingDirectiveChanged.Broadcast();
}

void UAesirCompanionCombatComponent::SetBehaviorTreeRoutingEnabled(bool bEnabled)
{
	if (bBehaviorTreeRoutingEnabled == bEnabled) { return; }
	bBehaviorTreeRoutingEnabled = bEnabled;
	if (!bEnabled && PendingDirective.IsSet() && (bWaitingForBehaviorTree || bBehaviorTreeExecution))
	{
		const FString RetiredId = PendingDirective->DirectiveId;
		AbortBehaviorTreeDirective(RetiredId, TEXT("BT_ROUTE_DISABLED"));
	}
}

bool UAesirCompanionCombatComponent::GetCombatDirectiveResult(const FString& DirectiveId, FString& OutResult) const
{
	const FRecord* Record = Records.Find(DirectiveId);
	if (!Record) { Record = LocalDirectiveRecords.Find(DirectiveId); }
	if (!Record) { return false; }
	OutResult = Record->Result;
	return true;
}

void UAesirCompanionCombatComponent::ClearBehaviorTreeExecution()
{
	if (UWorld* World = GetWorld()) { World->GetTimerManager().ClearTimer(QueuedDirectiveTimer); }
	bWaitingForBehaviorTree = false;
	bBehaviorTreeExecution = false;
}

bool UAesirCompanionCombatComponent::StartPendingDirectiveFromBehaviorTree(const FString& DirectiveId)
{
	if (!bBehaviorTreeRoutingEnabled || !PendingDirective.IsSet() || PendingDirective->DirectiveId != DirectiveId || bResetting) { return false; }
	if (bBehaviorTreeExecution) { return true; }
	if (!bWaitingForBehaviorTree) { return false; }
	ClearBehaviorTreeExecution();
	bBehaviorTreeExecution = true;
	return StartPendingExecution();
}

void UAesirCompanionCombatComponent::AbortBehaviorTreeDirective(const FString& DirectiveId, const FString& Reason)
{
	if (bWaitingForBehaviorTree || bBehaviorTreeExecution)
	{
		CancelPendingDirective(DirectiveId, Reason);
	}
}

void UAesirCompanionCombatComponent::CancelPoiseBurst(const FString& DirectiveId, const FString& Reason)
{
	if (PendingDirective.IsSet() && PendingDirective->bLocalPoiseBurst)
	{
		CancelPendingDirective(DirectiveId, Reason);
	}
}

EAesirPoiseBurstPosition UAesirCompanionCombatComponent::UpdatePoiseBurstPosition(AActor* Target)
{
	using EPosition = EAesirPoiseBurstPosition;
	UWorld* World = GetWorld();
	AAesirCompanionCharacter* Alice = Cast<AAesirCompanionCharacter>(GetOwner());
	AAIController* Controller = Alice ? Cast<AAIController>(Alice->GetController()) : nullptr;
	UPathFollowingComponent* Following = Controller ? Controller->GetPathFollowingComponent() : nullptr;
	UBehaviorTreeComponent* Tree = Controller ? Cast<UBehaviorTreeComponent>(Controller->GetBrainComponent()) : nullptr;
	const auto* Mode = World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	const UAesirHealthComponent* Health = Alice ? Alice->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	const UAesirHealthComponent* TargetHealth = IsValid(Target) ? Target->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	const UAesirCompanionCombatAbility* Burst = GetAbility(TEXT("ability.alice.explosion"));
	if (!World || World->bIsTearingDown || bResetting || PendingDirective.IsSet() ||
		!IsValid(Alice) || !Alice->HasAuthority() || !Health || Health->IsDead() ||
		!IsValid(Target) || Target->GetWorld() != World || !TargetHealth || TargetHealth->IsDead() ||
		(Mode && (Mode->GetMatchResult() != EAesirMatchResult::None || Mode->GetMatchBoss() != Target)) ||
		!IsValid(Following) || !IsValid(Tree) || !Burst)
	{
		StopPoiseBurstPosition();
		return EPosition::Unavailable;
	}

	if (PoiseBurstPositionTree.Get() != Tree || PoiseBurstPositionController.Get() != Controller ||
		PoiseBurstPositionPath.Get() != Following || !Tree->IsPaused())
	{
		StopPoiseBurstPosition();
		if (!Tree->IsRunning()) { return EPosition::Unavailable; }
		PoiseBurstPositionTree = Tree;
		PoiseBurstPositionController = Controller;
		PoiseBurstPositionPath = Following;
		const FAIRequestID FollowMoveId = Following->GetCurrentRequestId();
		Tree->PauseLogic(TEXT("Alice holding a poise burst firing position"));
		// Pausing the tree does not pause the follow path it already started.
		if (FollowMoveId.IsValid() && Following->GetCurrentRequestId() == FollowMoveId)
		{
			Following->AbortMove(*this, FPathFollowingResultFlags::ForcedScript, FollowMoveId);
		}
		if (PoiseBurstPositionTree.Get() != Tree || PendingDirective.IsSet()) { return EPosition::Unavailable; }
	}

	const UAesirCombatStateComponent* State = Alice->FindComponentByClass<UAesirCombatStateComponent>();
	const EAesirCombatState CombatState = State ? State->GetCombatState() : EAesirCombatState::Idle;
	const UAbilitySystemComponent* ASC = GetASC();
	const UCharacterMovementComponent* Movement = Alice->GetCharacterMovement();
	if (!Movement || Movement->MovementMode == MOVE_None || Movement->MaxWalkSpeed <= 0.0f ||
		(CombatState != EAesirCombatState::Idle && CombatState != EAesirCombatState::Combat) ||
		(ASC && ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Stunned)))
	{
		StopPoiseBurstMove();
		return EPosition::Unavailable;
	}

	const bool bMoving = IsMovingToPoiseBurstPosition();
	const FVector TargetLocation = Target->GetActorLocation();
	const float Range = Burst->GetRange();
	const float HoldRange = bMoving ? Range - FiringPositionAcceptanceRadius : Range;
	if (FVector::DistSquared(Alice->GetActorLocation(), TargetLocation) <= FMath::Square(HoldRange) &&
		HasClearCombatSight(*World, *Alice, Alice->GetActorLocation(), *Target))
	{
		StopPoiseBurstMove();
		return EPosition::Holding;
	}

	const double Now = World->GetTimeSeconds();
	if (bMoving)
	{
		if (Now < PoiseBurstPositionNextPlanAt) { return EPosition::Moving; }
		const FVector ArrivalCenter = PoiseBurstPositionGoal +
			FVector(0.0, 0.0, Alice->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2.0);
		if (Now - PoiseBurstPositionMoveStartedAt < MaxApproachDuration &&
			FVector::DistSquared(ArrivalCenter, TargetLocation) <= FMath::Square(Range - FiringPositionAcceptanceRadius) &&
			HasClearCombatSight(*World, *Alice, ArrivalCenter, *Target))
		{
			return EPosition::Moving;
		}
	}

	StopPoiseBurstMove();
	if (Now < PoiseBurstPositionNextPlanAt || Following->GetStatus() != EPathFollowingStatus::Idle)
	{
		return EPosition::Unavailable;
	}
	PoiseBurstPositionNextPlanAt = Now + PoiseBurstPositionReplanInterval;
	FVector Goal;
	if (!FindFiringPosition(*Alice, *Target, Range, Goal)) { return EPosition::Unavailable; }

	FAIMoveRequest Move(Goal);
	Move.SetProjectGoalLocation(false);
	Move.SetAcceptanceRadius(FiringPositionAcceptanceRadius);
	Move.SetUsePathfinding(true);
	Move.SetAllowPartialPath(false);
	Move.SetReachTestIncludesAgentRadius(false);
	Move.SetReachTestIncludesGoalRadius(false);
	const FPathFollowingRequestResult Requested = Controller->MoveTo(Move);
	if (PoiseBurstPositionTree.Get() != Tree || PendingDirective.IsSet())
	{
		if (Requested.MoveId.IsValid() && Following->GetCurrentRequestId() == Requested.MoveId)
		{
			Following->AbortMove(*this, FPathFollowingResultFlags::ForcedScript, Requested.MoveId);
		}
		return EPosition::Unavailable;
	}
	if (Requested.Code != EPathFollowingRequestResult::RequestSuccessful) { return EPosition::Unavailable; }
	PoiseBurstPositionMoveId = Requested.MoveId;
	PoiseBurstPositionGoal = Goal;
	PoiseBurstPositionMoveStartedAt = Now;
	UE_LOG(LogAesirWarden, Display, TEXT("Companion poise burst standby position: goal=%s"), *Goal.ToCompactString());
	return EPosition::Moving;
}

bool UAesirCompanionCombatComponent::IsMovingToPoiseBurstPosition() const
{
	const UPathFollowingComponent* Following = PoiseBurstPositionPath.Get();
	return Following && PoiseBurstPositionMoveId.IsValid() && Following->GetCurrentRequestId() == PoiseBurstPositionMoveId &&
		Following->GetStatus() != EPathFollowingStatus::Idle;
}

void UAesirCompanionCombatComponent::StopPoiseBurstMove()
{
	UPathFollowingComponent* Following = PoiseBurstPositionPath.Get();
	const FAIRequestID MoveId = PoiseBurstPositionMoveId;
	PoiseBurstPositionMoveId = FAIRequestID::InvalidRequest;
	if (Following && MoveId.IsValid() && Following->GetCurrentRequestId() == MoveId)
	{
		Following->AbortMove(*this, FPathFollowingResultFlags::ForcedScript, MoveId);
	}
}

void UAesirCompanionCombatComponent::StopPoiseBurstPosition()
{
	const TWeakObjectPtr<UBehaviorTreeComponent> PausedTree = PoiseBurstPositionTree;
	const TWeakObjectPtr<AAIController> PausingController = PoiseBurstPositionController;
	PoiseBurstPositionTree.Reset();
	PoiseBurstPositionController.Reset();
	PoiseBurstPositionNextPlanAt = 0.0;
	StopPoiseBurstMove();
	PoiseBurstPositionPath.Reset();

	UBehaviorTreeComponent* Tree = PausedTree.Get();
	const AAIController* Controller = PausingController.Get();
	const AActor* Owner = GetOwner();
	const UAesirHealthComponent* Health = IsValid(Owner) ? Owner->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	const UWorld* World = GetWorld();
	const auto* Mode = World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	if (Tree && Controller && Controller->GetPawn() == Owner && Controller->GetBrainComponent() == Tree &&
		Tree->TreeHasBeenStarted() && Tree->IsPaused() && Health && !Health->IsDead() &&
		World && !World->bIsTearingDown && (!Mode || Mode->GetMatchResult() == EAesirMatchResult::None))
	{
		Tree->ResumeLogic(TEXT("Alice released the poise burst firing position"));
	}
}

static bool IsArrowProtected(const UAesirHealthComponent& Health, const UAbilitySystemComponent& ASC)
{
	return Health.IsInvulnerable() || ASC.HasMatchingGameplayTag(AesirGameplayTags::State_Dead) ||
		ASC.HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable) ||
		ASC.HasMatchingGameplayTag(AesirGameplayTags::State_Dodging);
}

bool UAesirCompanionCombatComponent::ShouldHoldArrow(AActor* Target)
{
	const auto* Health = IsValid(Target) ? Target->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	const auto* ASC = Health ? UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Target) : nullptr;
	return !Health || Health->IsDead() || !ASC || IsArrowProtected(*Health, *ASC);
}

bool UAesirCompanionCombatComponent::CanFollowUp(const AActor* Target) const
{
	const AActor* Alice = GetOwner();
	return Alice && IsValid(Target) && !PendingDirective.IsSet() && GetWorld() &&
		FVector::DistSquared(Alice->GetActorLocation(), Target->GetActorLocation()) <= FMath::Square(ArcherRange) &&
		HasClearCombatSight(*GetWorld(), *Alice, Alice->GetActorLocation(), *Target);
}

bool UAesirCompanionCombatComponent::StartArcherStep(AActor* Target, bool bEvade)
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetOwner());
	UWorld* World = GetWorld();
	auto* Movement = Alice ? Alice->GetCharacterMovement() : nullptr;
	auto* Health = Alice ? Alice->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	if (!World || World->bIsTearingDown || !Movement || !Movement->IsMovingOnGround() ||
		!Alice->HasAuthority() || !Health || Health->IsDead() || !IsValid(Target) || StepSource ||
		PendingDirective.IsSet() || IsMovingToPoiseBurstPosition() || bResetting ||
		(GetASC() && GetASC()->HasMatchingGameplayTag(AesirGameplayTags::State_Stunned))) return false;

	auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	const FVector Feet = Alice->GetNavAgentLocation();
	const auto* Data = Nav ? Nav->GetNavDataForProps(Alice->GetNavAgentPropertiesRef(), Feet) : nullptr;
	if (!Data) return false;
	const FVector Start = Alice->GetActorLocation();
	const FVector Forward = (Target->GetActorLocation() - Start).GetSafeNormal2D();
	if (Forward.IsNearlyZero()) return false;
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
	const auto* Capsule = Alice->GetCapsuleComponent();
	const auto Shape = FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius(), Capsule->GetScaledCapsuleHalfHeight() - 4.f);
	const FCollisionQueryParams Params(SCENE_QUERY_STAT(AliceFootwork), false, Alice);
	const bool bRetreat = bEvade || FVector::Dist2D(Start, Target->GetActorLocation()) < 340.;
	const double Side = bStepRight ? 1. : -1.;
	// Reject walls, drops, occupied lanes and paths that would require a detour.
	for (double Sign : { Side, -Side, 0. })
	{
		const FVector Offset = Right * Sign * (bRetreat ? 125. : 160.) - Forward * (bRetreat ? 155. : 0.);
		if (Offset.IsNearlyZero()) continue;
		FNavLocation End;
		FVector Obstruction;
		if (!Nav->ProjectPointToNavigation(Feet + Offset, End, FVector(32, 32, 55), Data) ||
			FMath::Abs(End.Location.Z - Feet.Z) > 38. ||
			UNavigationSystemV1::NavigationRaycast(World, Feet, End.Location, Obstruction, nullptr, Cast<AAIController>(Alice->GetController())))
			continue;
		const FVector Delta = (End.Location - Feet).GetSafeNormal2D() * FVector::Dist2D(End.Location, Feet);
		if (Delta.SizeSquared() < FMath::Square(100.) ||
			World->SweepTestByChannel(Start, Start + Delta, FQuat::Identity, ECC_Pawn, Shape, Params) ||
			(!bEvade && !HasClearCombatSight(*World, *Alice, Start + Delta, *Target))) continue;

		// CharacterMovement sweeps the capsule for the whole step. No teleport or immunity.
		auto Source = MakeShared<FRootMotionSource_ConstantForce>();
		Source->InstanceName = TEXT("AliceArcherStep");
		Source->Priority = 450;
		Source->AccumulateMode = ERootMotionAccumulateMode::Override;
		Source->Duration = bEvade ? 0.34f : 0.46f;
		Source->Force = Delta / Source->Duration;
		Source->FinishVelocityParams.Mode = ERootMotionFinishVelocityMode::SetVelocity;
		StepSource = Movement->ApplyRootMotionSource(Source);
		if (!StepSource) return false;
		StepTarget = Target;
		bRestoreOrientToMovement = Movement->bOrientRotationToMovement;
		Movement->bOrientRotationToMovement = false;
		Alice->SetActorRotation(Forward.Rotation());
		bStepRight = Sign < 0.;
		Alice->PlayCombatStep(bRetreat ? TEXT("step.back") : Sign > 0. ? TEXT("step.right") : TEXT("step.left"), Source->Force.Size());
		if (auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
			Audio->PlayCue(EAesirAudioCue::AliceStep, Alice->GetActorLocation());
		World->GetTimerManager().SetTimer(StepTimer, this, &ThisClass::StopArcherStep, Source->Duration, false);
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_STEP: evade=%d retreat=%d planned_cm=%.0f"), bEvade, bRetreat, Delta.Size());
		return true;
	}
	return false;
}

void UAesirCompanionCombatComponent::StopArcherStep()
{
	if (!StepSource) return;
	if (UWorld* World = GetWorld()) World->GetTimerManager().ClearTimer(StepTimer);
	if (auto* Alice = Cast<AAesirCompanionCharacter>(GetOwner()))
	{
		if (auto* Movement = Alice->GetCharacterMovement())
		{
			Movement->RemoveRootMotionSourceByID(StepSource);
			Movement->bOrientRotationToMovement = bRestoreOrientToMovement;
		}
		Alice->StopCombatStep();
	}
	StepTarget.Reset();
	StepSource = 0;
}

void UAesirCompanionCombatComponent::YieldAutonomousBasicAttack(bool bCancelActiveCast)
{
	if (PendingDirective.IsSet() && PendingDirective->bLocalAutonomousAttack && (bCancelActiveCast || !bAbilityStarted))
	{
		const FString DirectiveId = PendingDirective->DirectiveId;
		CancelPendingDirective(DirectiveId, TEXT("AUTONOMY_YIELDED"));
	}
}

void UAesirCompanionCombatComponent::CancelPendingDirective(const FString& DirectiveId, const FString& Reason)
{
	if (bResetting || !PendingDirective.IsSet() || PendingDirective->DirectiveId != DirectiveId) { return; }
	// The target's death can cancel the directive before the damage effect returns.
	if (bApplyingDamage) { DeferredDirectiveCancellationReason = Reason; return; }
	CancellationReason = Reason;
	if (ActiveAbility.IsValid())
	{
		if (UAbilitySystemComponent* ASC = GetASC())
		{
			if (const FGameplayAbilitySpecHandle* Handle = AbilityHandles.Find(ActiveAbility->GetServiceAbilityId()))
			{
				ASC->CancelAbilityHandle(*Handle);
			}
		}
	}
	if (PendingDirective.IsSet() && PendingDirective->DirectiveId == DirectiveId)
	{
		// GAS may defer its end while a montage-start callback is on the stack.
		if (ActiveAbility.IsValid() && ActiveAbility->IsActive()) { return; }
		ActiveAbility.Reset();
		bAbilityStarted = false;
		FinishPendingDirective(TEXT("cancelled"), Reason);
	}
	CancellationReason.Empty();
}

void UAesirCompanionCombatComponent::UpdateQueuedDirective()
{
	if (!bWaitingForBehaviorTree || !PendingDirective.IsSet()) { return; }
	FString Failure;
	if (!ValidateCapturedAbility(PendingDirective->AbilityId, Failure, false))
	{
		FinishPendingDirective(Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure);
	}
}

AActor* UAesirCompanionCombatComponent::GetDirectiveTarget(const CompanionCombat::FDirective& Directive) const
{
	return Directive.IsLocalBattleDirective() ? Directive.LocalTarget.Get() : Hostile.Get();
}

AActor* UAesirCompanionCombatComponent::GetCombatTarget() const
{
	return PendingDirective.IsSet() ? GetDirectiveTarget(PendingDirective.GetValue()) : Hostile.Get();
}

bool UAesirCompanionCombatComponent::IsContextCurrent(const CompanionCombat::FDirective& Directive) const
{
	if (Directive.IsLocalBattleDirective()) { return Directive.LocalTarget.IsValid(); }
	return bHasContext && SameBinding(CurrentBinding, Directive.Binding) && Directive.ContextGeneration == Generation;
}

bool UAesirCompanionCombatComponent::SameDirective(const CompanionCombat::FDirective& A, const CompanionCombat::FDirective& B)
{
	return SameBinding(A.Binding, B.Binding) && A.ContextGeneration == B.ContextGeneration &&
		A.RequestId == B.RequestId && A.SnapshotId == B.SnapshotId && A.DirectiveId == B.DirectiveId &&
		A.AgentId == B.AgentId && A.Domain == B.Domain && A.ActionType == B.ActionType &&
		A.AbilityId == B.AbilityId && A.TargetId == B.TargetId && A.Source == B.Source && A.PolicyRevision == B.PolicyRevision &&
		A.Priority == B.Priority && A.ValidUntilSeconds == B.ValidUntilSeconds &&
		A.bLocalPoiseBurst == B.bLocalPoiseBurst && A.bLocalAutonomousAttack == B.bLocalAutonomousAttack &&
		A.LocalTarget.HasSameIndexAndSerialNumber(B.LocalTarget);
}

bool UAesirCompanionCombatComponent::ValidateOwnerAndTarget(const CompanionCombat::FDirective& Directive, FString& Failure, bool bRequireReach) const
{
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetOwner());
	if (!Companion || !Companion->HasAuthority() || !IsValid(Companion->GetController())) { Failure = TEXT("COMPANION_UNCONTROLLABLE"); return false; }
	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || !IsContextCurrent(Directive) ||
		Directive.AgentId != Companion->GetCompanionId().ToString()) { Failure = TEXT("CONTEXT_STALE"); return false; }
	if (const AAesirCombatPrototypeGameMode* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		Mode && Mode->GetMatchResult() != EAesirMatchResult::None)
	{
		Failure = TEXT("ENCOUNTER_NOT_ACTIVE"); return false;
	}
	AActor* Target = GetDirectiveTarget(Directive);
	int32 ActiveLocalBossFlows = 0;
	for (TActorIterator<AAesirLevelFlowDirector> It(World); It; ++It)
	{
		if (!IsValid(*It)) { continue; }
		if (It->GetFlowState() != EAesirLevelFlowState::BossCombat ||
			(Directive.IsLocalBattleDirective() && It->GetActiveEncounterBoss() != Target))
		{
			Failure = TEXT("ENCOUNTER_NOT_ACTIVE"); return false;
		}
		++ActiveLocalBossFlows;
	}
	if (Directive.IsLocalBattleDirective() && ActiveLocalBossFlows != 1) { Failure = TEXT("ENCOUNTER_NOT_ACTIVE"); return false; }
	if (!FMath::IsFinite(Directive.ValidUntilSeconds) || FPlatformTime::Seconds() >= Directive.ValidUntilSeconds) { Failure = TEXT("DIRECTIVE_EXPIRED"); return false; }
	const UAesirHealthComponent* Health = Companion->FindComponentByClass<UAesirHealthComponent>();
	const UAbilitySystemComponent* ASC = GetASC();
	if (!Health || Health->IsDead() || !ASC || ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Dead)) { Failure = TEXT("COMPANION_DEAD"); return false; }
	const UAesirCombatStateComponent* State = Companion->FindComponentByClass<UAesirCombatStateComponent>();
	if (ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Stunned) || (State &&
		(State->GetCombatState() == EAesirCombatState::Stunned || State->GetCombatState() == EAesirCombatState::HitReact ||
		 State->GetCombatState() == EAesirCombatState::Evading || State->GetCombatState() == EAesirCombatState::AttackRecoiled)))
	{
		Failure = TEXT("COMPANION_UNINTERRUPTIBLE"); return false;
	}
	if (!IsValid(Target) || !Target->IsA<AAesirEnemyCharacter>() || Target == Companion ||
		Target->GetWorld() != World || Directive.TargetId != TEXT("encounter.primary_hostile")) { Failure = TEXT("TARGET_UNAVAILABLE"); return false; }
	const UAesirHealthComponent* TargetHealth = Target->FindComponentByClass<UAesirHealthComponent>();
	UAbilitySystemComponent* TargetASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Target);
	if (!TargetHealth || TargetHealth->IsDead() || !TargetASC || !TargetASC->HasAttributeSetForAttribute(UAesirAttributeSet::GetHealthAttribute())) { Failure = TEXT("TARGET_UNAVAILABLE"); return false; }
	if (IsArrowProtected(*TargetHealth, *TargetASC)) { Failure = TEXT("TARGET_NOT_DAMAGEABLE"); return false; }
	const UAesirCompanionCombatAbility* Ability = GetAbility(Directive.AbilityId);
	if (!Ability) { Failure = TEXT("ABILITY_NOT_SUPPORTED"); return false; }
	if (!bRequireReach) { return true; }
	const float Range = Directive.bLocalAutonomousAttack ? ArcherRange : Ability->GetRange();
	if (FVector::DistSquared(Companion->GetActorLocation(), Target->GetActorLocation()) > FMath::Square(Range)) { Failure = TEXT("TARGET_OUT_OF_RANGE"); return false; }
	if (!HasClearCombatSight(*World, *Companion, Companion->GetActorLocation(), *Target))
	{
		Failure = TEXT("TARGET_OCCLUDED"); return false;
	}
	return true;
}

bool UAesirCompanionCombatComponent::CanActivateCapturedAbility(const FString& AbilityId, FString& Failure) const
{
	return ValidateCapturedAbility(AbilityId, Failure, true);
}

bool UAesirCompanionCombatComponent::ValidateCapturedAbility(const FString& AbilityId, FString& Failure, bool bRequireReach) const
{
	if (!PendingDirective.IsSet() || PendingDirective->AbilityId != AbilityId || bAbilityStarted || bResetting) { Failure = TEXT("COMPANION_BUSY"); return false; }
	if (!ValidateOwnerAndTarget(PendingDirective.GetValue(), Failure, bRequireReach)) { return false; }
	if (PendingDirective->bLocalPoiseBurst)
	{
		const AAesirEnemyCharacter* Boss = Cast<AAesirEnemyCharacter>(GetCombatTarget());
		const UAesirPoiseComponent* Poise = Boss ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
		if (!Poise || !Poise->IsBroken() || !Boss->IsStunned())
		{
			Failure = TEXT("POISE_WINDOW_CLOSED"); return false;
		}
	}
	const UAesirCompanionCombatAbility* Ability = GetAbility(AbilityId);
	const UAbilitySystemComponent* ASC = GetASC();
	const double* ReadyAt = Cooldowns.Find(AbilityId);
	if (ReadyAt && GetWorld()->GetTimeSeconds() < *ReadyAt) { Failure = TEXT("ABILITY_COOLDOWN"); return false; }
	if (!Ability || !ASC || ASC->GetNumericAttribute(UAesirCompanionAttributeSet::GetResourceAttribute()) < Ability->GetResourceCost()) { Failure = TEXT("INSUFFICIENT_RESOURCE"); return false; }
	const UAesirCombatStateComponent* State = GetOwner()->FindComponentByClass<UAesirCombatStateComponent>();
	const UAesirCombatComponent* Combat = GetOwner()->FindComponentByClass<UAesirCombatComponent>();
	if ((State && State->GetCombatState() == EAesirCombatState::Attacking) || (Combat && Combat->IsAttacking())) { Failure = TEXT("COMPANION_BUSY"); return false; }
	return true;
}

bool UAesirCompanionCombatComponent::ExecutePoiseBurst(AActor* Target, const FString& DirectiveId)
{
	return ExecuteLocalBattleDirective(Target, DirectiveId, true);
}

bool UAesirCompanionCombatComponent::ExecuteAutonomousBasicAttack(AActor* Target, const FString& DirectiveId)
{
	return ExecuteLocalBattleDirective(Target, DirectiveId, false);
}

static CompanionCombat::FDirective MakeAliceBattleDirective(const AAesirCompanionCharacter& Companion,
	AActor* Target, const FString& DirectiveId, bool bPoiseBurst)
{
	CompanionCombat::FDirective Directive;
	Directive.RequestId = DirectiveId;
	Directive.DirectiveId = DirectiveId;
	Directive.AgentId = Companion.GetCompanionId().ToString();
	Directive.Domain = TEXT("combat");
	Directive.ActionType = bPoiseBurst ? TEXT("burst") : TEXT("basic_attack");
	Directive.AbilityId = bPoiseBurst ? TEXT("ability.alice.explosion") : TEXT("ability.alice.basic_attack");
	Directive.TargetId = TEXT("encounter.primary_hostile");
	Directive.Source = bPoiseBurst ? LocalPoiseBurstSource : LocalAutonomousAttackSource;
	Directive.ValidUntilSeconds = FPlatformTime::Seconds() + LocalExecutionWindowSeconds;
	Directive.LocalTarget = Target;
	Directive.bLocalPoiseBurst = bPoiseBurst;
	Directive.bLocalAutonomousAttack = !bPoiseBurst;
	return Directive;
}

bool UAesirCompanionCombatComponent::CanShootRescue(AActor* Target) const
{
	const auto* Alice = Cast<AAesirCompanionCharacter>(GetOwner());
	if (!Alice || !IsValid(Target) || bResetting || PendingDirective.IsSet()) return false;
	FString Failure;
	return ValidateOwnerAndTarget(MakeAliceBattleDirective(*Alice, Target, TEXT("rescue"), true), Failure);
}

bool UAesirCompanionCombatComponent::TryInterruptForRescue(AActor* Target)
{
	if (!CanShootRescue(Target)) return false;
	auto* Combat = Target->FindComponentByClass<UAesirCombatComponent>();
	EAesirAttackType AttackType;
	EAesirGuardInteraction Interaction;
	if (!Combat || !Combat->GetActiveTelegraph(AttackType, Interaction)) return false;

	// Use the same encounter, state, range and line-of-sight gates as the ranged
	// burst. This passive interrupt neither casts nor spends the player's burst.
	Combat->ApplyCounterStagger(1.15f);
	if (auto* VFX = GetWorld()->GetSubsystem<UAesirCombatVFXSubsystem>())
	{
		const FVector Contact = Target->GetActorLocation() + FVector(0, 0, 45);
		VFX->SpawnAliceArrow(GetOwner(), Contact, true);
		VFX->SpawnAliceExplosion(Contact);
	}
	if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->PlayCue(EAesirAudioCue::AliceRescue, Target->GetActorLocation());
	if (ExplosionImpactSound)
		UGameplayStatics::PlaySoundAtLocation(this, ExplosionImpactSound, Target->GetActorLocation(), 0.52f);
	if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		Feedback->OnAliceSpeech.Broadcast(NSLOCTEXT("AliceSupport", "Rescue", "我拦住他了，快退！"), 1.8f);
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_RESCUE: interrupted=%s recoil=1.15"), *GetNameSafe(Target));
	return true;
}

bool UAesirCompanionCombatComponent::ExecuteLocalBattleDirective(AActor* Target, const FString& DirectiveId, bool bPoiseBurst)
{
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetOwner());
	if (!IsValid(Companion) || !IsValid(Target) || DirectiveId.IsEmpty()) { return false; }
	if (const FRecord* Existing = LocalDirectiveRecords.Find(DirectiveId))
	{
		return Existing->Directive.LocalTarget.Get() == Target && Existing->Directive.bLocalPoiseBurst == bPoiseBurst &&
			(Existing->Result == TEXT("accepted") || Existing->Result == TEXT("executed"));
	}

	return ExecuteDirective(MakeAliceBattleDirective(*Companion, Target, DirectiveId, bPoiseBurst));
}

bool UAesirCompanionCombatComponent::ExecuteDirective(const CompanionCombat::FDirective& Directive)
{
	if (bResetting) { return false; }
	const TMap<FString, FRecord>& DirectiveRecords = Directive.IsLocalBattleDirective() ? LocalDirectiveRecords : Records;
	if (const FRecord* Existing = DirectiveRecords.Find(Directive.DirectiveId))
	{
		if (SameDirective(Existing->Directive, Directive)) { return true; }
		UE_LOG(LogAesirWarden, Warning, TEXT("Companion combat duplicate conflict: directive=%s"), *Directive.DirectiveId);
		return false;
	}
	if (DirectiveRecords.Num() >= MaxDirectiveRecords) { OnExecutionReported.Broadcast(Directive, TEXT("rejected"), TEXT("DIRECTIVE_CAPACITY")); return false; }
	const TMap<FString, FString> Catalog = GetAbilityActionCatalog();
	const FString* Action = Catalog.Find(Directive.AbilityId);
	FString Failure;
	const bool bKnownSource = (Directive.bLocalPoiseBurst && !Directive.bLocalAutonomousAttack &&
		Directive.Source == LocalPoiseBurstSource && Directive.AbilityId == TEXT("ability.alice.explosion")) ||
		(Directive.bLocalAutonomousAttack && !Directive.bLocalPoiseBurst &&
		Directive.Source == LocalAutonomousAttackSource && Directive.AbilityId == TEXT("ability.alice.basic_attack")) ||
		(!Directive.IsLocalBattleDirective() && (Directive.Source == TEXT("player_command") ||
		Directive.Source == TEXT("autonomy") || Directive.Source == TEXT("event") || Directive.Source == TEXT("fallback")));
	if (Directive.DirectiveId.IsEmpty() || Directive.RequestId.IsEmpty() || !bKnownSource ||
		Directive.Domain != TEXT("combat") || !Action || *Action != Directive.ActionType)
	{
		Report(Directive, TEXT("rejected"), TEXT("ABILITY_NOT_SUPPORTED")); return false;
	}
	if (!ValidateOwnerAndTarget(Directive, Failure, false)) { Report(Directive, Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure); return false; }
	if (Directive.bLocalPoiseBurst || Directive.Source == TEXT("player_command"))
	{
		YieldAutonomousBasicAttack();
	}
	if (PendingDirective.IsSet()) { Report(Directive, TEXT("rejected"), TEXT("COMPANION_BUSY")); return false; }
	StopArcherStep();
	StopPoiseBurstPosition();
	if (PendingDirective.IsSet() || !IsContextCurrent(Directive)) { return false; }
	InitializeAbilities();
	PendingDirective = Directive;
	if (!ValidateCapturedAbility(Directive.AbilityId, Failure, false))
	{
		PendingDirective.Reset();
		Report(Directive, Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure);
		return false;
	}
	const bool bCanReach = ValidateOwnerAndTarget(Directive, Failure);
	const bool bNeedsApproach = !bCanReach && CanApproachForBasicAttack(Directive, Failure);
	if (!bCanReach && !bNeedsApproach)
	{
		PendingDirective.Reset();
		Report(Directive, Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure);
		return false;
	}
	const bool bRouteViaBehaviorTree = bBehaviorTreeRoutingEnabled;
	// Mark ownership before accepted listeners can synchronously retire the route.
	bWaitingForBehaviorTree = bRouteViaBehaviorTree;
	Report(Directive, TEXT("accepted"), TEXT("DIRECTIVE_RECEIVED"));
	// Delegates may synchronously end the encounter. Never activate after that reset.
	if (!PendingDirective.IsSet() || PendingDirective->DirectiveId != Directive.DirectiveId ||
		!IsContextCurrent(Directive)) { return false; }
	if (bRouteViaBehaviorTree)
	{
		if (!bBehaviorTreeRoutingEnabled)
		{
			FinishPendingDirective(TEXT("cancelled"), TEXT("BT_ROUTE_DISABLED")); return false;
		}
		if (bBehaviorTreeExecution) { return true; }
		GetWorld()->GetTimerManager().SetTimer(QueuedDirectiveTimer, this,
			&UAesirCompanionCombatComponent::UpdateQueuedDirective, 0.05f, true);
		UE_LOG(LogAesirWarden, Display, TEXT("Companion combat queued for BT: request=%s directive=%s ability=%s"),
			*Directive.RequestId, *Directive.DirectiveId, *Directive.AbilityId);
		OnPendingDirectiveChanged.Broadcast();
		return true;
	}
	return StartPendingExecution();
}

bool UAesirCompanionCombatComponent::StartPendingExecution()
{
	if (!PendingDirective.IsSet()) { return false; }
	FString Failure;
	if (!ValidateCapturedAbility(PendingDirective->AbilityId, Failure, false))
	{
		FinishPendingDirective(Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure); return false;
	}
	const bool bCanReach = ValidateOwnerAndTarget(PendingDirective.GetValue(), Failure);
	const bool bNeedsApproach = !bCanReach && CanApproachForBasicAttack(PendingDirective.GetValue(), Failure);
	if (!bCanReach && !bNeedsApproach)
	{
		FinishPendingDirective(Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure); return false;
	}
	if (bNeedsApproach)
	{
		if (BeginApproach(Failure)) { return true; }
		if (PendingDirective.IsSet())
		{
			FinishPendingDirective(Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure);
		}
		return false;
	}
	return ActivatePendingAbility();
}

bool UAesirCompanionCombatComponent::ActivatePendingAbility()
{
	if (!PendingDirective.IsSet()) { return false; }
	FString Failure;
	if (!CanActivateCapturedAbility(PendingDirective->AbilityId, Failure))
	{
		FinishPendingDirective(Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected"), Failure);
		return false;
	}
	const CompanionCombat::FDirective Directive = PendingDirective.GetValue();
	UAbilitySystemComponent* ASC = GetASC();
	const FGameplayAbilitySpecHandle* Handle = AbilityHandles.Find(Directive.AbilityId);
	if (!ASC || !Handle || !ASC->TryActivateAbility(*Handle))
	{
		FinishPendingDirective(TEXT("rejected"), TEXT("GAS_ACTIVATION_REJECTED")); return false;
	}
	return true;
}

void UAesirCompanionCombatComponent::PauseDefaultBehavior()
{
	// The active BT task owns this execution; pausing that tree would deadlock it.
	if (bBehaviorTreeExecution) { return; }
	const APawn* Pawn = Cast<APawn>(GetOwner());
	AAIController* Controller = Pawn ? Cast<AAIController>(Pawn->GetController()) : nullptr;
	if (Controller)
	{
		if (UBrainComponent* Brain = Controller->GetBrainComponent(); Brain && Brain->IsRunning() && !Brain->IsPaused())
		{
			Brain->PauseLogic(TEXT("Scoped companion combat directive"));
			PausedBrain = Brain;
			bOwnsBrainPause = true;
		}
	}
}

bool UAesirCompanionCombatComponent::BeginApproach(FString& Failure)
{
	AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetOwner());
	AAIController* Controller = Companion ? Cast<AAIController>(Companion->GetController()) : nullptr;
	UPathFollowingComponent* Following = Controller ? Controller->GetPathFollowingComponent() : nullptr;
	const UCharacterMovementComponent* Movement = Companion ? Companion->GetCharacterMovement() : nullptr;
	if (!Controller || !Following) { Failure = TEXT("APPROACH_CONTROLLER_UNAVAILABLE"); return false; }
	if (!Movement || Movement->MovementMode == MOVE_None || Movement->MaxWalkSpeed <= 0.0f)
	{
		Failure = TEXT("APPROACH_MOVEMENT_UNAVAILABLE"); return false;
	}
	if (!PendingDirective.IsSet() || !ValidateCapturedAbility(PendingDirective->AbilityId, Failure, false)) { return false; }
	const UAesirCompanionCombatAbility* Ability = GetAbility(PendingDirective->AbilityId);
	AActor* Target = GetCombatTarget();
	const bool bAutonomous = PendingDirective->bLocalAutonomousAttack;
	FAIMoveRequest Move;
	if (bAutonomous)
	{
		FVector Goal;
		if (!Target || !FindFiringPosition(*Companion, *Target, ArcherRange, Goal))
		{
			Failure = TEXT("APPROACH_NO_FIRING_POSITION");
			return false;
		}
		Move.SetGoalLocation(Goal);
		Move.SetProjectGoalLocation(false);
		Move.SetAcceptanceRadius(FiringPositionAcceptanceRadius);
		UE_LOG(LogAesirWarden, Display, TEXT("Companion autonomous firing position: directive=%s goal=%s"),
			*PendingDirective->DirectiveId, *Goal.ToCompactString());
	}
	else
	{
		Move.SetGoalActor(Target);
		Move.SetAcceptanceRadius(FMath::Max(50.0f, Ability->GetRange() - 40.0f));
	}
	Move.SetUsePathfinding(true);
	Move.SetAllowPartialPath(false);
	Move.SetReachTestIncludesAgentRadius(false);
	Move.SetReachTestIncludesGoalRadius(false);
	const FString DirectiveId = PendingDirective->DirectiveId;
	PauseDefaultBehavior();
	Controller->StopMovement();
	if (!PendingDirective.IsSet() || PendingDirective->DirectiveId != DirectiveId ||
		!IsContextCurrent(PendingDirective.GetValue())) { return false; }
	ApproachController = Controller;
	ApproachPathFollowing = Following;
	ApproachStartedAt = FPlatformTime::Seconds();
	bApproachingTarget = true;
	const FPathFollowingRequestResult Requested = Controller->MoveTo(Move);
	// MoveTo can synchronously notify other listeners and invalidate this context.
	if (!bApproachingTarget || !PendingDirective.IsSet() || Controller->GetPawn() != Companion)
	{
		if (Requested.MoveId.IsValid() && Following->GetCurrentRequestId() == Requested.MoveId)
		{
			Following->AbortMove(*this, FPathFollowingResultFlags::ForcedScript, Requested.MoveId);
		}
		Failure = TEXT("CONTEXT_STALE"); return false;
	}
	if (Requested.Code == EPathFollowingRequestResult::Failed)
	{
		Failure = TEXT("APPROACH_NO_PATH"); StopApproach(); return false;
	}
	if (Requested.Code == EPathFollowingRequestResult::AlreadyAtGoal)
	{
		StopApproach();
		return ActivatePendingAbility();
	}
	ApproachRequestId = Requested.MoveId;
	ApproachFinishedHandle = Following->OnRequestFinished.AddUObject(this, &UAesirCompanionCombatComponent::HandleApproachFinished);
	GetWorld()->GetTimerManager().SetTimer(ApproachTimer, this, &UAesirCompanionCombatComponent::UpdateApproach, 0.05f, true);
	UE_LOG(LogAesirWarden, Display, TEXT("Companion combat approach started: request=%s directive=%s target=%s move=%u remaining_ms=%.1f"),
		*PendingDirective->RequestId, *PendingDirective->DirectiveId, *GetNameSafe(GetCombatTarget()),
		static_cast<uint32>(ApproachRequestId), (PendingDirective->ValidUntilSeconds - FPlatformTime::Seconds()) * 1000.0);
	return true;
}

bool UAesirCompanionCombatComponent::FindFiringPosition(const AAesirCompanionCharacter& Companion,
	const AActor& Target, float Range, FVector& OutGoal) const
{
	UWorld* World = GetWorld();
	const auto* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	const FVector Start = Companion.GetNavAgentLocation();
	const ANavigationData* NavData = Navigation ? Navigation->GetNavDataForProps(Companion.GetNavAgentPropertiesRef(), Start) : nullptr;
	if (!NavData) { return false; }

	const FVector TargetLocation = Target.GetActorLocation();
	FVector NearSide = (Companion.GetActorLocation() - TargetLocation).GetSafeNormal2D();
	if (NearSide.IsNearlyZero()) { NearSide = FVector::ForwardVector; }
	// When following directly behind the player, take the open shoulder first.
	// Preserve an existing flank and keep V standby on its shortest route.
	if (HasPendingAutonomousBasicAttack())
	{
		if (const auto* Player = UGameplayStatics::GetPlayerPawn(World, 0))
		{
			const FVector PlayerSide = (Player->GetActorLocation() - TargetLocation).GetSafeNormal2D();
			if (FVector::DotProduct(PlayerSide, NearSide) > 0.78)
				NearSide = PlayerSide.RotateAngleAxis(-42.0, FVector::UpVector);
		}
	}
	const FVector CapsuleOffset(0.0, 0.0, Companion.GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2.0);
	// Leave room for the path follower's arrival tolerance and minor changes in target position.
	const float MaxShotDistance = Range - FiringPositionAcceptanceRadius - 25.0f;
	for (const float Radius : {Range * 0.68f, Range * 0.55f})
	{
		for (const float Yaw : {0.0f, 30.0f, -30.0f, 60.0f, -60.0f, 90.0f, -90.0f})
		{
			const FVector Desired = TargetLocation + Radius * NearSide.RotateAngleAxis(Yaw, FVector::UpVector);
			FNavLocation Projected;
			if (!Navigation->ProjectPointToNavigation(Desired, Projected, FVector(60.0, 60.0, 250.0), NavData))
			{
				continue;
			}

			const FVector CandidateCenter = Projected.Location + CapsuleOffset;
			if (FVector::DistSquared(CandidateCenter, TargetLocation) > FMath::Square(MaxShotDistance) ||
				!HasClearCombatSight(*World, Companion, CandidateCenter, Target))
			{
				continue;
			}

			FPathFindingQuery Query(&Companion, *NavData, Start, Projected.Location);
			Query.SetAllowPartialPaths(false);
			if (Navigation->TestPathSync(Query))
			{
				OutGoal = Projected.Location;
				return true;
			}
		}
	}
	return false;
}

void UAesirCompanionCombatComponent::UpdateApproach()
{
	if (!bApproachingTarget || !PendingDirective.IsSet()) { return; }
	const APawn* Pawn = Cast<APawn>(GetOwner());
	AAIController* Controller = ApproachController.Get();
	UPathFollowingComponent* Following = ApproachPathFollowing.Get();
	if (!Pawn || !Controller || Pawn->GetController() != Controller || !Following ||
		Following->GetCurrentRequestId() != ApproachRequestId)
	{
		FinishPendingDirective(TEXT("cancelled"), TEXT("APPROACH_REPLACED")); return;
	}
	FString Failure;
	if (!ValidateCapturedAbility(PendingDirective->AbilityId, Failure, false))
	{
		const FString Result = Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") :
			(Failure == TEXT("TARGET_UNAVAILABLE") || Failure == TEXT("CONTEXT_STALE") || Failure == TEXT("ENCOUNTER_NOT_ACTIVE") ? TEXT("cancelled") : TEXT("rejected"));
		FinishPendingDirective(Result, Failure); return;
	}
	if (FPlatformTime::Seconds() - ApproachStartedAt >= MaxApproachDuration)
	{
		FinishPendingDirective(TEXT("rejected"), TEXT("APPROACH_TIMEOUT")); return;
	}
	if (ValidateOwnerAndTarget(PendingDirective.GetValue(), Failure))
	{
		// Don't stop on the edge of bow range while still crossing the player's lane.
		// Leave enough room for a moving target between the two releases.
		if (PendingDirective->bLocalAutonomousAttack &&
			FVector::DistSquared2D(Pawn->GetActorLocation(), Following->GetCurrentTargetLocation()) > FMath::Square(90.) &&
			FVector::DistSquared2D(Pawn->GetActorLocation(), PendingDirective->LocalTarget->GetActorLocation()) > FMath::Square(ArcherRange * 0.78f))
			return;
		UE_LOG(LogAesirWarden, Display, TEXT("Companion combat approach reached: request=%s directive=%s"),
			*PendingDirective->RequestId, *PendingDirective->DirectiveId);
		StopApproach();
		ActivatePendingAbility();
	}
}

void UAesirCompanionCombatComponent::HandleApproachFinished(FAIRequestID RequestId, const FPathFollowingResult& Result)
{
	if (!bApproachingTarget || !PendingDirective.IsSet() || RequestId != ApproachRequestId) { return; }
	const APawn* Pawn = Cast<APawn>(GetOwner());
	const UPathFollowingComponent* Following = ApproachPathFollowing.Get();
	if (!Pawn || !ApproachController.IsValid() || Pawn->GetController() != ApproachController.Get() || !Following ||
		(Following->GetCurrentRequestId().IsValid() && Following->GetCurrentRequestId() != ApproachRequestId))
	{
		FinishPendingDirective(TEXT("cancelled"), TEXT("APPROACH_REPLACED")); return;
	}
	if (FPlatformTime::Seconds() >= PendingDirective->ValidUntilSeconds)
	{
		FinishPendingDirective(TEXT("expired"), TEXT("DIRECTIVE_EXPIRED")); return;
	}
	if (FPlatformTime::Seconds() - ApproachStartedAt >= MaxApproachDuration)
	{
		FinishPendingDirective(TEXT("rejected"), TEXT("APPROACH_TIMEOUT")); return;
	}
	StopApproach();
	if (Result.Code == EPathFollowingResult::Success) { ActivatePendingAbility(); }
	else
	{
		const TCHAR* Reason = Result.Code == EPathFollowingResult::Aborted ? TEXT("APPROACH_REPLACED") :
			(Result.Code == EPathFollowingResult::Blocked ? TEXT("APPROACH_BLOCKED") :
				(Result.Code == EPathFollowingResult::OffPath ? TEXT("APPROACH_OFF_PATH") : TEXT("APPROACH_NO_PATH")));
		FinishPendingDirective(Result.Code == EPathFollowingResult::Aborted ? TEXT("cancelled") : TEXT("rejected"), Reason);
	}
}

void UAesirCompanionCombatComponent::StopApproach()
{
	if (UWorld* World = GetWorld()) { World->GetTimerManager().ClearTimer(ApproachTimer); }
	UPathFollowingComponent* Following = ApproachPathFollowing.Get();
	const FAIRequestID CapturedId = ApproachRequestId;
	if (Following) { Following->OnRequestFinished.Remove(ApproachFinishedHandle); }
	ApproachFinishedHandle.Reset();
	ApproachRequestId = FAIRequestID::InvalidRequest;
	ApproachController.Reset();
	ApproachPathFollowing.Reset();
	bApproachingTarget = false;
	if (Following && CapturedId.IsValid() && Following->GetCurrentRequestId() == CapturedId)
	{
		Following->AbortMove(*this, FPathFollowingResultFlags::ForcedScript, CapturedId);
	}
}

void UAesirCompanionCombatComponent::FinishPendingDirective(const FString& Result, const FString& Reason)
{
	if (!PendingDirective.IsSet()) { return; }
	const CompanionCombat::FDirective Directive = PendingDirective.GetValue();
	PendingDirective.Reset();
	ClearBehaviorTreeExecution();
	StopApproach();
	RestoreBehavior();
	Report(Directive, Result, Reason);
	OnPendingDirectiveChanged.Broadcast();
}

bool UAesirCompanionCombatComponent::BeginCapturedAbility(UAesirCompanionCombatAbility* Ability, FString& Failure)
{
	if (!Ability || !CanActivateCapturedAbility(Ability->GetServiceAbilityId(), Failure)) { return false; }
	UAbilitySystemComponent* ASC = GetASC();
	ASC->ApplyModToAttribute(UAesirCompanionAttributeSet::GetResourceAttribute(), EGameplayModOp::Additive, -Ability->GetResourceCost());
	Cooldowns.Add(Ability->GetServiceAbilityId(), GetWorld()->GetTimeSeconds() + Ability->GetCooldownSeconds());
	ActiveAbility = Ability;
	bAbilityStarted = true;
	PauseDefaultBehavior();
	if (APawn* Pawn = Cast<APawn>(GetOwner()))
	{
		if (AAIController* Controller = Cast<AAIController>(Pawn->GetController()))
		{
			Controller->StopMovement();
		}
	}
	// Movement completion listeners can synchronously cancel this GAS activation.
	if (!PendingDirective.IsSet() || ActiveAbility.Get() != Ability || !bAbilityStarted)
	{
		Failure = TEXT("CONTEXT_STALE"); return false;
	}
	if (UAesirCombatStateComponent* State = GetOwner()->FindComponentByClass<UAesirCombatStateComponent>())
	{
		PreviousCombatState = static_cast<uint8>(State->GetCombatState());
		bOwnsAttackState = State->SetCombatState(EAesirCombatState::Attacking);
	}
	UE_LOG(LogAesirWarden, Display, TEXT("Companion combat GAS started: request=%s directive=%s ability=%s target=%s"),
		*PendingDirective->RequestId, *PendingDirective->DirectiveId, *Ability->GetServiceAbilityId(), *GetNameSafe(GetCombatTarget()));
	return true;
}

void UAesirCompanionCombatComponent::PlayAttackWindupSound(const UAesirCompanionCombatAbility& Ability) const
{
	AActor* Owner = GetOwner();
	UWorld* World = GetWorld();
	if (!IsValid(Owner) || !World || World->bIsTearingDown)
	{
		return;
	}

	const bool bExplosion = Ability.IsA<UAesirCompanionExplosionAbility>();
	if (bExplosion)
	{
		if (UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
		{
			VFX->SpawnAliceWarmup(Owner);
		}
	}
	if (auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->PlayCue(EAesirAudioCue::AliceDraw, Owner->GetActorLocation());
	if (USoundBase* Sound = bExplosion ? ExplosionWindupSound.Get() : BasicAttackWindupSound.Get(); IsValid(Sound))
	{
		UGameplayStatics::PlaySoundAtLocation(this, Sound, Owner->GetActorLocation(), bExplosion ? .52f : .34f);
	}
}

void UAesirCompanionCombatComponent::PlayAttackImpactFeedback(
	const UAesirCompanionCombatAbility& Ability, AActor& Target, float Damage) const
{
	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown)
	{
		return;
	}

	const bool bExplosion = Ability.IsA<UAesirCompanionExplosionAbility>();
	const FVector Location = Target.GetActorLocation() + FVector(0.0f, 0.0f, 45.0f);
	if (auto* Alice = Cast<AAesirCompanionCharacter>(GetOwner())) Alice->AdvanceShot(bExplosion);
	if (UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
	{
		if (bExplosion) VFX->StopAliceWarmup(GetOwner());
		VFX->SpawnAliceArrow(GetOwner(), Location, bExplosion);
	}
	// This is a hitscan attack. Release follows the confirmed arrow trail, never a cancelled draw.
	if (auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->PlayCue(bExplosion ? EAesirAudioCue::AliceBurst : EAesirAudioCue::AliceLoose, GetOwner()->GetActorLocation());
	USoundBase* Sound = bExplosion ? ExplosionImpactSound.Get() : BasicAttackImpactSound.Get();
	if (IsValid(Sound))
	{
		UGameplayStatics::PlaySoundAtLocation(this, Sound, Location, bExplosion ? .66f : .47f);
	}

	if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		FAesirCombatImpactEvent Event;
		Event.ImpactType = bExplosion ? EAesirCombatImpactType::CompanionExplosionHit : EAesirCombatImpactType::CompanionBasicHit;
		Event.Attacker = GetOwner();
		Event.Target = &Target;
		Event.ImpactLocation = Location;
		Event.Damage = Damage;
		Feedback->TriggerCombatImpact(Event);
	}
}

bool UAesirCompanionCombatComponent::ApplyCapturedDamage(UAesirCompanionCombatAbility* Ability, float Damage, FString& Failure)
{
	if (!PendingDirective.IsSet() || ActiveAbility.Get() != Ability || !ValidateOwnerAndTarget(PendingDirective.GetValue(), Failure)) { return false; }
	UAbilitySystemComponent* ASC = GetASC();
	const TWeakObjectPtr<AActor> CapturedTarget = GetCombatTarget();
	UAbilitySystemComponent* TargetASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(CapturedTarget.Get());
	if (!ASC || !TargetASC || Damage <= 0.0f) { Failure = TEXT("DAMAGE_UNAVAILABLE"); return false; }
	if (PendingDirective->bLocalAutonomousAttack)
	{
		// Recheck on the montage release too: the sword may have pushed
		// the boss into execution range while this arrow was being drawn.
		auto* Support = UGameInstance::GetSubsystem<UCompanionCombatSubsystem>(GetWorld()->GetGameInstance());
		if (Support && Support->YieldToPlayerExecution(CapturedTarget.Get()))
		{
			Failure = TEXT("PLAYER_EXECUTION_WINDOW");
			return false;
		}
		Damage *= (Support ? Support->AutonomousArrowScale(GetWorld()->GetTimeSeconds()) : 1.f / 3.f);
	}
	const float Before = TargetASC->GetNumericAttribute(UAesirAttributeSet::GetHealthAttribute());
	FGameplayEffectContextHandle Context = ASC->MakeEffectContext();
	Context.AddSourceObject(GetOwner());
	const FGameplayEffectSpecHandle Spec = ASC->MakeOutgoingSpec(UAesirCompanionDamageEffect::StaticClass(), 1.0f, Context);
	if (!Spec.IsValid()) { Failure = TEXT("DAMAGE_SPEC_REJECTED"); return false; }
	Spec.Data->SetSetByCallerMagnitude(AesirGameplayTags::Data_Damage, Damage);
	const CompanionCombat::FDirective CapturedDirective = PendingDirective.GetValue();
	bApplyingDamage = true;
	ASC->ApplyGameplayEffectSpecToTarget(*Spec.Data.Get(), TargetASC);
	bApplyingDamage = false;
	const float Applied = Before - TargetASC->GetNumericAttribute(UAesirAttributeSet::GetHealthAttribute());
	if (Applied <= 0.0f) { Failure = TEXT("DAMAGE_NOT_APPLIED"); }
	else
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Companion combat GAS hit: request=%s directive=%s ability=%s target=%s damage=%.1f"),
			*CapturedDirective.RequestId, *CapturedDirective.DirectiveId, *Ability->GetServiceAbilityId(), *GetNameSafe(CapturedTarget.Get()), Applied);
		if (AActor* Target = CapturedTarget.Get())
		{
			PlayAttackImpactFeedback(*Ability, *Target, Applied);
			if (CapturedDirective.bLocalAutonomousAttack)
				OnArrowLanded.Broadcast(CapturedDirective.DirectiveId, Target);
		}
	}
	if (!DeferredResetReason.IsEmpty() || !DeferredDirectiveCancellationReason.IsEmpty())
	{
		const bool bResetContext = !DeferredResetReason.IsEmpty();
		const FString Reason = bResetContext ? MoveTemp(DeferredResetReason) : MoveTemp(DeferredDirectiveCancellationReason);
		DeferredResetReason.Empty();
		DeferredDirectiveCancellationReason.Empty();
		FinishCapturedAbility(Ability, Applied > 0.0f, false, Failure);
		if (bResetContext) { ResetCombatContext(Reason); }
	}
	return Applied > 0.0f;
}

void UAesirCompanionCombatComponent::FinishCapturedAbility(UAesirCompanionCombatAbility* Ability,
	bool bExecuted, bool bWasCancelled, const FString& Failure)
{
	if (!PendingDirective.IsSet() || (ActiveAbility.IsValid() && ActiveAbility.Get() != Ability)) { return; }
	if (UWorld* World = GetWorld(); World && Ability && Ability->IsA<UAesirCompanionExplosionAbility>())
	{
		if (UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
		{
			VFX->StopAliceWarmup(GetOwner());
		}
	}
	const CompanionCombat::FDirective Directive = PendingDirective.GetValue();
	PendingDirective.Reset();
	ActiveAbility.Reset();
	bAbilityStarted = false;
	ClearBehaviorTreeExecution();
	RestoreBehavior();
	const FString Reason = bExecuted ? TEXT("GAS_DAMAGE_APPLIED") :
		(bWasCancelled ? (CancellationReason.IsEmpty() ? TEXT("GAS_CANCELLED") : CancellationReason) : Failure);
	const FString Result = bExecuted ? TEXT("executed") :
		(bWasCancelled ? TEXT("cancelled") : (Failure == TEXT("DIRECTIVE_EXPIRED") ? TEXT("expired") : TEXT("rejected")));
	Report(Directive, Result, Reason.IsEmpty() ? TEXT("GAS_EXECUTION_FAILED") : Reason);
	OnPendingDirectiveChanged.Broadcast();
	CancellationReason.Empty();
}

void UAesirCompanionCombatComponent::Report(const CompanionCombat::FDirective& Directive,
	const FString& Result, const FString& Reason)
{
	TMap<FString, FRecord>& DirectiveRecords = Directive.IsLocalBattleDirective() ? LocalDirectiveRecords : Records;
	FRecord* Existing = DirectiveRecords.Find(Directive.DirectiveId);
	if (Existing && IsTerminalResult(Existing->Result)) { return; }
	if (!Existing) { Existing = &DirectiveRecords.Add(Directive.DirectiveId, FRecord{Directive, {}, {}}); }
	Existing->Result = Result;
	Existing->Reason = Reason;
	UE_LOG(LogAesirWarden, Display, TEXT("Companion combat execution: request=%s directive=%s ability=%s result=%s reason=%s source=%s"),
		*Directive.RequestId, *Directive.DirectiveId, *Directive.AbilityId, *Result, *Reason, *Directive.Source);
	OnExecutionReported.Broadcast(Directive, Result, Reason);
}

void UAesirCompanionCombatComponent::RestoreBehavior()
{
	const AAesirCompanionCharacter* Companion = Cast<AAesirCompanionCharacter>(GetOwner());
	const AAIController* Controller = Companion ? Cast<AAIController>(Companion->GetController()) : nullptr;
	const UAesirHealthComponent* Health = Companion ? Companion->FindComponentByClass<UAesirHealthComponent>() : nullptr;
	UWorld* World = GetWorld();
	bool bCanResume = World && !World->bIsTearingDown && Controller && Health && !Health->IsDead();
	if (const AAesirCombatPrototypeGameMode* Mode = World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
		Mode && Mode->GetMatchResult() != EAesirMatchResult::None) { bCanResume = false; }
	if (World)
	{
		for (TActorIterator<AAesirLevelFlowDirector> It(World); It; ++It)
		{
			bCanResume &= It->GetFlowState() == EAesirLevelFlowState::Exploration || It->GetFlowState() == EAesirLevelFlowState::BossCombat;
		}
	}
	const UBehaviorTreeComponent* BehaviorTree = Cast<UBehaviorTreeComponent>(PausedBrain.Get());
	// A paused behavior tree deliberately reports IsRunning()==false.
	const bool bTreeStillStarted = !BehaviorTree || BehaviorTree->TreeHasBeenStarted();
	if (bOwnsBrainPause && bCanResume && bTreeStillStarted && PausedBrain.IsValid() &&
		Controller->GetBrainComponent() == PausedBrain.Get() && PausedBrain->IsPaused())
	{
		PausedBrain->ResumeLogic(TEXT("Scoped companion combat ability ended"));
	}
	bOwnsBrainPause = false;
	PausedBrain.Reset();
	if (bOwnsAttackState)
	{
		if (UAesirCombatStateComponent* State = GetOwner()->FindComponentByClass<UAesirCombatStateComponent>();
			State && State->GetCombatState() == EAesirCombatState::Attacking)
		{
			State->SetCombatState(static_cast<EAesirCombatState>(PreviousCombatState));
		}
	}
	bOwnsAttackState = false;
}

void UAesirCompanionCombatComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	StopPoiseBurstPosition();
	ResetCombatContext(TEXT("WORLD_ENDED"));
	Super::EndPlay(EndPlayReason);
}
