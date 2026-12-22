// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AesirBossDropGate.generated.h"

class AAesirCombatTutorial;
class AAesirEnemyCharacter;
class AAesirLevelFlowDirector;
class ACharacter;
class APlayerController;
enum class EVisibilityBasedAnimTickOption : uint8;
class UAbilitySystemComponent;
class UAnimInstance;
class UAnimMontage;
class UAnimSequenceBase;
class UBoxComponent;
class UPointLightComponent;
class USkeletalMeshComponent;
class UWorldPartitionStreamingSourceComponent;

/** Transfers a descending player from the authored cliff into the arena and owns the Boss reveal. */
UCLASS(meta = (DisplayName = "Aesir Boss Drop Gate"))
class AESIRWARDEN_API AAesirBossDropGate : public AActor
{
	GENERATED_BODY()

public:
	AAesirBossDropGate();

	bool IsConfigured() const;

protected:
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	enum class ETransferStage : uint8 { WaitingForDrop, StreamingArena, PlayingIntro, Finished };

	friend class AAesirLevelFlowDirector;
	void DetectDrop();
	bool IsRetryReady() const;
	bool BeginTransfer(AAesirLevelFlowDirector& Flow, APlayerController& Controller, ACharacter& Player, bool bRetry);
	void RollbackTransfer();
	void AdvanceTransfer();
	void StartDescent(ACharacter& Player, APlayerController& Controller);
	void UpdateDescent(ACharacter& Player, double Elapsed);
	void ReleaseDescent();

	TWeakObjectPtr<class ACameraActor> DescentCamera;
	TWeakObjectPtr<class UAudioComponent> DescentWind;
	FVector EyeAtEdge = FVector::ZeroVector;
	FRotator LookAtEdge = FRotator::ZeroRotator;
	float EdgeFOV = 90.f;
	bool bDescending = false;
	bool bMovementTickWasEnabled = false;
	void HandleMontageEnded(UAnimMontage* Montage, bool bInterrupted);
	void EndTransfer(bool bCompleted);
	void ReleaseTransferResources(bool bStopAnimation);
	void RestorePlayerInputCamera();
	void ApplyPlayerFade(float From, float To, float Seconds, bool bHold) const;
	bool ReturnToCliff(ACharacter& Player) const;
	AActor* CreateIntroCamera();
	void UpdateReveal(float Progress);
	float RevealProgress = 0.f;
	float RevealMotion = 0.f;
	float RevealSide = 1.f;
	TWeakObjectPtr<UPointLightComponent> RevealLight;

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Boss Drop")
	TObjectPtr<UBoxComponent> Trigger;

	UPROPERTY(EditInstanceOnly, Category = "Aesir|Boss Drop", meta = (ClampMin = "1.0", Units = "cm"))
	FVector TriggerHalfExtents = FVector(240.0, 240.0, 180.0);

	/** Marker origin at the desired floor. Its +X is the player's arrival facing. */
	UPROPERTY(EditInstanceOnly, Category = "Aesir|Boss Drop")
	TSoftObjectPtr<AActor> PlayerArrival;

	/** Marker origin at the floor, with sufficient clearance from the player capsule. */
	UPROPERTY(EditInstanceOnly, Category = "Aesir|Boss Drop")
	TSoftObjectPtr<AActor> AliceArrival;

	/** Walkable point back from the cliff, for incomplete tutorial or a failed transfer. */
	UPROPERTY(EditInstanceOnly, Category = "Aesir|Boss Drop")
	TSoftObjectPtr<AActor> ReturnPoint;

	UPROPERTY(EditInstanceOnly, Category = "Aesir|Boss Drop")
	TSoftObjectPtr<AAesirCombatTutorial> RequiredTutorial;

	/** Optional authored camera. Without one, the gate frames the Boss from the arrival side. */
	UPROPERTY(EditInstanceOnly, Category = "Aesir|Boss Intro")
	TSoftObjectPtr<AActor> IntroCamera;

	/** Accepts a Boss montage or a compatible sequence that plays in DefaultSlot. */
	UPROPERTY(EditAnywhere, Category = "Aesir|Boss Intro")
	TObjectPtr<UAnimSequenceBase> IntroAnimation;

	UPROPERTY(EditAnywhere, Category = "Aesir|Boss Intro", meta = (ClampMin = "0.1"))
	float IntroPlayRate = 1.35f;

	TWeakObjectPtr<AAesirLevelFlowDirector> ActiveFlow;
	TWeakObjectPtr<APlayerController> ActiveController;
	TWeakObjectPtr<ACharacter> ActivePlayer;
	TWeakObjectPtr<ACharacter> ActiveAlice;
	TWeakObjectPtr<AAesirEnemyCharacter> ActiveBoss;
	TWeakObjectPtr<UAnimInstance> ActiveAnimInstance;
	TWeakObjectPtr<USkeletalMeshComponent> ActiveBossMesh;
	TWeakObjectPtr<UAbilitySystemComponent> ProtectedPlayerAbilitySystem;
	TWeakObjectPtr<UAbilitySystemComponent> ProtectedBossAbilitySystem;
	TWeakObjectPtr<UAnimMontage> ActiveMontage;
	TWeakObjectPtr<AActor> TransientCamera;
	TWeakObjectPtr<UWorldPartitionStreamingSourceComponent> ArenaStreamingSource;
	FTransform AliceBeforeTransfer;
	FTransform PlayerBeforeTransfer;
	FRotator ViewBeforeTransfer = FRotator::ZeroRotator;
	bool bFastRetry = false;
	EVisibilityBasedAnimTickOption PreviousMeshTickOption{};
	ETransferStage Stage = ETransferStage::WaitingForDrop;
	double StageStartedAt = 0.0;
	double IntroDeadline = 0.0;
	bool bPlayerInitiallyInvulnerable = false;
	bool bBossInitiallyInvulnerable = false;
	bool bMovedAlice = false;
};
