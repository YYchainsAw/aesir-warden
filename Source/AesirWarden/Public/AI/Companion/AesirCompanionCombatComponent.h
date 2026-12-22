#pragma once

#include "CoreMinimal.h"
#include "AITypes.h"
#include "Components/ActorComponent.h"
#include "GameplayAbilitySpecHandle.h"
#include "TimerManager.h"
#include "Services/Companion/CompanionCombatProtocol.h"
#include "AesirCompanionCombatComponent.generated.h"

class UAbilitySystemComponent;
class AAesirCompanionCharacter;
class UGameplayAbility;
class UBrainComponent;
class UBehaviorTreeComponent;
class UAesirCompanionCombatAbility;
class UAesirCombatStateComponent;
class AAIController;
class UPathFollowingComponent;
class USoundBase;
struct FPathFollowingResult;

DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnCompanionCombatExecution,
	const CompanionCombat::FDirective&, const FString&, const FString&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnAliceArrowLanded, const FString&, AActor*);
DECLARE_MULTICAST_DELEGATE(FOnCompanionCombatPendingChanged);

enum class EAesirExplosionHUDState : uint8
{
	Unavailable,
	Ready,
	Casting,
	Cooldown,
	InsufficientResource,
	Blocked
};

enum class EAesirPoiseBurstPosition : uint8
{
	Holding,
	Moving,
	Unavailable
};

struct FAesirExplosionHUDStatus
{
	EAesirExplosionHUDState State = EAesirExplosionHUDState::Unavailable;
	float Resource = 0.0f;
	float MaxResource = 0.0f;
	float CooldownRemaining = 0.0f;
};

/** Authoritative, bounded execution boundary for scoped companion combat directives. */
UCLASS(ClassGroup=(Aesir), meta=(BlueprintSpawnableComponent))
class AESIRWARDEN_API UAesirCompanionCombatComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UAesirCompanionCombatComponent();
	void InitializeAbilities();
	void SetCombatContext(const CompanionScoped::FBinding& Binding, AActor* PrimaryHostile, int64 LocalGeneration = 0);
	void ConfigureEncounter(const CompanionScoped::FBinding& Binding, AActor* PrimaryHostile, int64 LocalGeneration)
	{
		SetCombatContext(Binding, PrimaryHostile, LocalGeneration);
	}
	void ResetCombatContext(const FString& Reason = TEXT("CONTEXT_ENDED"), bool bPreserveLocalDirective = false);
	void EndEncounter(const FString& Reason = TEXT("ENCOUNTER_ENDED")) { ResetCombatContext(Reason); }
	bool ExecuteDirective(const CompanionCombat::FDirective& Directive);
	bool ExecutePoiseBurst(AActor* Target, const FString& DirectiveId);
	void CancelPoiseBurst(const FString& DirectiveId, const FString& Reason);
	EAesirPoiseBurstPosition UpdatePoiseBurstPosition(AActor* Target);
	void StopPoiseBurstPosition();
	bool IsMovingToPoiseBurstPosition() const;
	// Wait for the evade to finish without spending a volley or a player assist.
	static bool ShouldHoldArrow(AActor* Target);
	bool CanFollowUp(const AActor* Target) const;
	bool StartArcherStep(AActor* Target, bool bEvade);
	void StopArcherStep();
	AActor* GetStepTarget() const { return StepTarget.Get(); }
	bool ExecuteAutonomousBasicAttack(AActor* Target, const FString& DirectiveId);
	void YieldAutonomousBasicAttack(bool bCancelActiveCast = false);
	TMap<FString, FString> GetAbilityActionCatalog() const;
	TMap<FString, FString> GetAbilityStates() const;
	float GetResourcePercent() const;
	FAesirExplosionHUDStatus GetExplosionHUDStatus() const;
	bool IsExecutingCombatAbility() const { return bAbilityStarted; }
	bool IsApproachingTarget() const { return bApproachingTarget; }
	FOnAliceArrowLanded OnArrowLanded;
	FOnCompanionCombatExecution OnExecutionReported;
	FOnCompanionCombatPendingChanged OnPendingDirectiveChanged;
	void SetBehaviorTreeRoutingEnabled(bool bEnabled);
	bool IsBehaviorTreeRoutingEnabled() const { return bBehaviorTreeRoutingEnabled; }
	bool HasPendingCombatDirective() const { return PendingDirective.IsSet(); }
	bool HasPendingAutonomousBasicAttack() const { return PendingDirective.IsSet() && PendingDirective->bLocalAutonomousAttack; }
	FString GetPendingCombatDirectiveId() const { return PendingDirective.IsSet() ? PendingDirective->DirectiveId : FString(); }
	AActor* GetCombatTarget() const;
	bool StartPendingDirectiveFromBehaviorTree(const FString& DirectiveId);
	void AbortBehaviorTreeDirective(const FString& DirectiveId, const FString& Reason);
	bool GetCombatDirectiveResult(const FString& DirectiveId, FString& OutResult) const;

	// Called by the native GAS abilities, never by a remote payload or Blueprint event.
	bool CanActivateCapturedAbility(const FString& AbilityId, FString& Failure) const;
	bool BeginCapturedAbility(UAesirCompanionCombatAbility* Ability, FString& Failure);
	void PlayAttackWindupSound(const UAesirCompanionCombatAbility& Ability) const;
	bool ApplyCapturedDamage(UAesirCompanionCombatAbility* Ability, float Damage, FString& Failure);
	void FinishCapturedAbility(UAesirCompanionCombatAbility* Ability, bool bExecuted, bool bWasCancelled, const FString& Failure);

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	friend class FCompanionCombatApproachTest;
	friend class UCompanionCombatSubsystem;
	bool CanShootRescue(AActor* Target) const;
	bool TryInterruptForRescue(AActor* Target);
	friend class FCompanionCombatBehaviorTreeTest;
	struct FRecord
	{
		CompanionCombat::FDirective Directive;
		FString Result;
		FString Reason;
	};
	UAbilitySystemComponent* GetASC() const;
	const UAesirCompanionCombatAbility* GetAbility(const FString& AbilityId) const;
	AActor* GetDirectiveTarget(const CompanionCombat::FDirective& Directive) const;
	bool ExecuteLocalBattleDirective(AActor* Target, const FString& DirectiveId, bool bPoiseBurst);
	bool IsContextCurrent(const CompanionCombat::FDirective& Directive) const;
	bool ValidateOwnerAndTarget(const CompanionCombat::FDirective& Directive, FString& Failure, bool bRequireReach = true) const;
	bool ValidateCapturedAbility(const FString& AbilityId, FString& Failure, bool bRequireReach) const;
	bool ActivatePendingAbility();
	bool StartPendingExecution();
	void UpdateQueuedDirective();
	void ClearBehaviorTreeExecution();
	void ClearScopedCombatContext();
	void CancelPendingDirective(const FString& DirectiveId, const FString& Reason);
	bool BeginApproach(FString& Failure);
	bool FindFiringPosition(const AAesirCompanionCharacter& Companion, const AActor& Target,
		float Range, FVector& OutGoal) const;
	void StopPoiseBurstMove();
	void UpdateApproach();
	void HandleApproachFinished(FAIRequestID RequestId, const FPathFollowingResult& Result);
	void StopApproach();
	void PlayAttackImpactFeedback(const UAesirCompanionCombatAbility& Ability, AActor& Target, float Damage) const;
	void FinishPendingDirective(const FString& Result, const FString& Reason);
	void PauseDefaultBehavior();
	void Report(const CompanionCombat::FDirective& Directive, const FString& Result, const FString& Reason);
	void RestoreBehavior();
	static bool SameDirective(const CompanionCombat::FDirective& Left, const CompanionCombat::FDirective& Right);

	CompanionScoped::FBinding CurrentBinding;
	TWeakObjectPtr<AActor> Hostile;
	int64 Generation = 0;
	bool bHasContext = false;
	bool bResetting = false;
	bool bAbilityStarted = false;
	bool bApplyingDamage = false;
	FString DeferredResetReason;
	FString DeferredDirectiveCancellationReason;
	bool bBehaviorTreeRoutingEnabled = false;
	bool bWaitingForBehaviorTree = false;
	bool bBehaviorTreeExecution = false;
	FTimerHandle QueuedDirectiveTimer;
	TOptional<CompanionCombat::FDirective> PendingDirective;
	TWeakObjectPtr<UAesirCompanionCombatAbility> ActiveAbility;
	TMap<FString, FGameplayAbilitySpecHandle> AbilityHandles;
	TMap<FString, double> Cooldowns;
	TMap<FString, FRecord> Records;
	TMap<FString, FRecord> LocalDirectiveRecords;
	TWeakObjectPtr<UBrainComponent> PausedBrain;
	bool bOwnsBrainPause = false;
	bool bOwnsAttackState = false;
	uint8 PreviousCombatState = 0;
	FString CancellationReason;
	TWeakObjectPtr<AActor> StepTarget;
	FTimerHandle StepTimer;
	uint16 StepSource = 0;
	bool bStepRight = true;
	bool bRestoreOrientToMovement = false;
	TWeakObjectPtr<AAIController> PoiseBurstPositionController;
	TWeakObjectPtr<UBehaviorTreeComponent> PoiseBurstPositionTree;
	TWeakObjectPtr<UPathFollowingComponent> PoiseBurstPositionPath;
	FAIRequestID PoiseBurstPositionMoveId = FAIRequestID::InvalidRequest;
	FVector PoiseBurstPositionGoal = FVector::ZeroVector;
	double PoiseBurstPositionMoveStartedAt = 0.0;
	double PoiseBurstPositionNextPlanAt = 0.0;
	TWeakObjectPtr<AAIController> ApproachController;
	TWeakObjectPtr<UPathFollowingComponent> ApproachPathFollowing;
	FAIRequestID ApproachRequestId = FAIRequestID::InvalidRequest;
	FDelegateHandle ApproachFinishedHandle;
	FTimerHandle ApproachTimer;
	double ApproachStartedAt = 0.0;
	bool bApproachingTarget = false;
	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat", meta = (ClampMin = "0.1", Units = "s"))
	float MaxApproachDuration = 4.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat|Feedback")
	TObjectPtr<USoundBase> BasicAttackWindupSound;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat|Feedback")
	TObjectPtr<USoundBase> BasicAttackImpactSound;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat|Feedback")
	TObjectPtr<USoundBase> ExplosionWindupSound;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Companion|Combat|Feedback")
	TObjectPtr<USoundBase> ExplosionImpactSound;
};
