// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "InputCoreTypes.h"
#include "TimerManager.h"
#include "AesirCombatTutorial.generated.h"

class AAesirEnemyCharacter;
class AAesirLevelFlowDirector;
class AAesirPlayerCharacter;
class AController;
class UAbilitySystemComponent;
class UBoxComponent;
struct FGameplayEventData;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FAesirCombatTutorialCompleted);

/** Starts the introductory fight when the local player enters the teaching area. */
UCLASS(meta = (DisplayName = "Aesir Combat Tutorial"))
class AESIRWARDEN_API AAesirCombatTutorial : public AActor
{
	GENERATED_BODY()

public:
	AAesirCombatTutorial();
	void RestoreCompletedLesson();

	UFUNCTION(BlueprintPure, Category = "Aesir|Combat Tutorial")
	bool IsComplete() const { return bComplete; }

	bool IsReadyForRetry() const { return !bComplete && Opponent.IsValid(); }

	UFUNCTION(BlueprintPure, Category = "Aesir|Combat Tutorial")
	bool IsActive() const { return !bComplete && LessonPlayer.IsValid() && Opponent.IsValid(); }

	/** The HUD may be closed indefinitely. Never depend on it for lesson progression. */
	enum class EFocus : uint8 { None, Strike, Defend, Finish, Incoming, Duel };
	EFocus GetGuideFocus() const;
	FKey GetRetryKey() const { return RetryKey; }
	FKey GetSkipKey() const { return SkipKey; }
	FKey GetGuardChallengeKey() const { return ChallengeKey; }
	bool IsGuardChallengeQueued() const { return Challenge == EChallenge::Queued; }
	/** Multiple placed guards can share the tutorial tag. Only this one advances the lesson. */
	AAesirEnemyCharacter* GetActiveOpponent() const;
	AAesirEnemyCharacter* GetChallengeOpponent() const;

	UPROPERTY(BlueprintAssignable, Category = "Aesir|Combat Tutorial")
	FAesirCombatTutorialCompleted OnTutorialCompleted;

protected:
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
#if WITH_DEV_AUTOMATION_TESTS
	friend class FAesirCombatTutorialDefenseTest;
#endif

	void UpdateVolumes();
	void CheckForPlayer();
	AAesirEnemyCharacter* FindTrainingOpponent() const;
	bool PrepareOpponent();
	enum class EChallenge : uint8 { Off, Queued, Incoming, Fighting };
	bool ConfigureOpponent(AAesirEnemyCharacter* Enemy);
	void SpawnGuard();
	float GetRoundHealth() const;
	void ReleaseOpponentProtection();
	void StartLesson(AAesirPlayerCharacter& Player);
	void UnbindLesson();
	void ResetPractice();
	bool UpdateShortcuts(bool bInArena);
	bool ApplyShortcut(bool bSkip);
	void FinishLesson(bool bSkipped);
	void UpdateOpponent(float DeltaSeconds);
	void HandleGuard(const FGameplayEventData* Event);
	void ObserveEvade(bool bAttacking, bool bDamageWindow, bool bEvadingWithImmunity, float PlayerHealth);
	void RefreshShortcutKeys();

	UFUNCTION()
	void HandleOpponentHealthChanged(float CurrentHealth, float MaxHealth, float HealthDelta);

	UFUNCTION()
	void HandleOpponentDefeated(AController* InstigatedBy, AActor* DamageCauser);

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Combat Tutorial")
	TObjectPtr<UBoxComponent> EntryTrigger;

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Combat Tutorial")
	TObjectPtr<UBoxComponent> ExitBlocker;

	/** A placed non-objective enemy. The Aesir.TutorialOpponent tag is also supported. */
	UPROPERTY(EditInstanceOnly, Category = "Aesir|Combat Tutorial")
	TSoftObjectPtr<AAesirEnemyCharacter> TrainingOpponent;

	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (Units = "cm"))
	FVector TriggerHalfExtents = FVector(300.0, 350.0, 180.0);

	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (Units = "cm"))
	FVector ExitBlockerOffset = FVector::ZeroVector;

	/** Leave at zero to disable the optional physical barrier at the exit. */
	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (Units = "cm"))
	FVector ExitBlockerHalfExtents = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (ClampMin = "1.0"))
	float OpponentHealth = 65.0f;

	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (ClampMin = "1.0", Units = "cm/s"))
	float OpponentWalkSpeed = 175.0f;

	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (ClampMin = "50.0", Units = "cm"))
	float AttackRange = 165.0f;

	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (ClampMin = "0.5", Units = "s"))
	float AttackInterval = 2.8f;

	UPROPERTY(EditAnywhere, Category = "Aesir|Combat Tutorial", meta = (ClampMin = "250.0", Units = "cm"))
	float OpponentLeashRadius = 850.0f;

	TWeakObjectPtr<AAesirEnemyCharacter> Opponent;
	TWeakObjectPtr<AAesirLevelFlowDirector> Flow;
	TWeakObjectPtr<AAesirPlayerCharacter> LessonPlayer;
	TWeakObjectPtr<UAbilitySystemComponent> ProtectedOpponentASC;
	FTimerHandle AwaitPlayerTimer;
	FVector OpponentHome = FVector::ZeroVector;
	FKey RetryKey;
	FKey SkipKey;
	FKey ChallengeKey;
	EChallenge Challenge = EChallenge::Off;
	double GuardArrivalAt = 0.0;
	bool bChallengeKeyHeld = false;
	bool bWaitForRelease = true;
	double NextAttackAt = 0.0;
	double NextShortcutRefresh = 0.0;
	bool bInLessonArea = false;
	float HealthAtSwingStart = 0.0f;
	bool bEvadedDuringSwing = false;
	bool bLoggedUnavailable = false;
	bool bLandedHit = false;
	bool bPracticedDefense = false;
	bool bComplete = false;
};
