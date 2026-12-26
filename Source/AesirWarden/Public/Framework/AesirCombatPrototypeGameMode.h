// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "Engine/EngineBaseTypes.h"
#include "TimerManager.h"
#include "AesirCombatPrototypeGameMode.generated.h"

UENUM(BlueprintType)
enum class EAesirMatchResult : uint8
{
	None,
	Victory,
	Defeat
};

DECLARE_MULTICAST_DELEGATE_OneParam(FAesirMatchFinished, EAesirMatchResult);

class UAesirHealthComponent;
class UAnimMontage;
class AAesirBossEntrance;

UCLASS(abstract)
class AAesirCombatPrototypeGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	
	/** Constructor */
	AAesirCombatPrototypeGameMode();

	UFUNCTION(BlueprintPure, Category="Aesir|Match")
	EAesirMatchResult GetMatchResult() const { return MatchResult; }
	bool IsPresentingExecution() const { return bPresentingExecution; }
	bool IsPresentingVictory() const { return bAwaitingExecution || bPresentingExecution || bPresentingFall || bFadingVictory; }
	bool IsAwaitingExecution() const { return bAwaitingExecution; }
	bool IsExecutionReady() const { return bExecutionReady; }
	bool ConfirmExecution();

	/** Explicitly select the single objective; ordinary enemy deaths are irrelevant. */
	UFUNCTION(BlueprintCallable, Category="Aesir|Match")
	bool RegisterMatchBoss(AActor* Boss);
	UFUNCTION(BlueprintCallable, Category="Aesir|Match")
	bool UnregisterMatchBoss(AActor* Boss);
	UFUNCTION(BlueprintPure, Category="Aesir|Match")
	AActor* GetMatchBoss() const { return MatchBoss.Get(); }
	bool HasBossEntrance() const;
	bool IsMatchPlayer(const AActor* Actor) const { return Actor && MatchPlayer.Get() == Actor; }
	bool RegisterMatchPlayer(APawn* Player);
	UFUNCTION(BlueprintCallable, Category="Aesir|Match")
	bool RequestRetryMatch();
	bool CanRetryBoss() const { return MatchResult == EAesirMatchResult::Defeat && !RetryGate.IsNone(); }
	bool CanRetryBridge() const { return MatchResult == EAesirMatchResult::Defeat && !RetryBridgeLesson.IsNone(); }
	bool CanRetryTutorial() const { return MatchResult == EAesirMatchResult::Defeat && !RetryTutorial.IsNone(); }
	bool RequestRestartFromBeginning();
	UFUNCTION(BlueprintCallable, Category="Aesir|Match")
	bool RequestReturnToMenu();
	UFUNCTION(BlueprintCallable, Category="Aesir|Match")
	bool RequestQuitMatch();
	FAesirMatchFinished OnMatchFinished;
	
protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UFUNCTION()
	void HandlePlayerDeath(
		AController* InstigatedBy,
		AActor* DamageCauser);

	UFUNCTION()
	void HandleEnemyDeath(
		AController* InstigatedBy,
		AActor* DamageCauser);

	void FinishCombat(EAesirMatchResult NewResult);

	UFUNCTION(BlueprintImplementableEvent, Category="Aesir|Match")
	void OnCombatEnded(EAesirMatchResult Result);
	
private:
	friend class AAesirBossEntrance;

	bool RegisterBossEntrance(AAesirBossEntrance& Entrance);
	void UnregisterBossEntrance(const AAesirBossEntrance& Entrance);
	void HandleBossEntranceOverlap(const AAesirBossEntrance& Entrance, const APawn& Player);
	void QueueMatchResult(bool bPlayerDied);
	void ResolvePendingMatchResult();
	void StopMatchCombat();
	void AdvanceVictory();
	void ShowExecutionPrompt(bool bInReach);
	void RemoveExecutionPrompt();
	void BeginFallbackFall();
	void FadeVictory();
	void FinishBossFall();
	void PresentMatchResult();
	bool CanLeaveFromPause() const;
	bool RequestReload(const FString& Options, bool bRetry = false);
	FName RetryGate;
	FName RetryTutorial;
	FName RetryBridgeLesson;
	void HandleMatchTravelFailure(UWorld* FailedWorld, ETravelFailure::Type FailureType, const FString& Error);
	void DiscoverTaggedBoss();
	void UnbindMatchDeaths();
	void ClearMatchBindings();
	TWeakObjectPtr<AAesirBossEntrance> BossEntrance;
	TWeakObjectPtr<AActor> MatchBoss;
	TWeakObjectPtr<UAesirHealthComponent> BossHealth;
	TWeakObjectPtr<APawn> MatchPlayer;
	TWeakObjectPtr<UAesirHealthComponent> PlayerHealth;
	FTimerHandle ResultResolutionTimer;
	FTimerHandle VictoryTick;
	TSharedPtr<class SWidget> ExecutionPrompt;
	double StageStarted = 0.;
	bool bAwaitingExecution = false;
	bool bExecutionReady = false;
	bool bFramedKneel = false;
	bool bFadingVictory = false;
	bool bSampledExecution = false;
	TWeakObjectPtr<UAnimMontage> ExecutionMontage;
	bool bPresentingExecution = false;
	bool bPresentingFall = false;
	FDelegateHandle TravelFailureHandle;
	uint64 PendingResultFrame = 0;
	bool bPendingPlayerDeath = false;
	bool bPendingBossDeath = false;
	bool bResultResolutionQueued = false;
	bool bTravelRequested = false;
	void MonitorBossEncounter();
	FTimerHandle BossEncounterTimer;
	FTimerHandle BridgeTimer;
	void CheckBridgeFall();
	float LastBossHealth = 0.0f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly,
	Category="Aesir|Match",
	meta=(AllowPrivateAccess="true"))
	int32 RemainingEnemies = 0;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly,
		Category="Aesir|Match",
		meta=(AllowPrivateAccess="true"))
	EAesirMatchResult MatchResult = EAesirMatchResult::None;
};



