// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AesirCombatComponent.generated.h"

struct FBranchingPointNotifyPayload;
class UAudioComponent;
class UAnimMontage;
class UAnimInstance;
class UMeshComponent;
class AActor;
class UGameplayEffect;
class USoundBase;
enum class EAesirCombatImpactType : uint8;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
	FAesirAttackStateChangedSignature,
	bool,
	bIsAttacking);

DECLARE_DYNAMIC_MULTICAST_DELEGATE(
	FAesirAttackWindowStartedSignature);

enum class EAesirAttackType : uint8
{
	None,
	Light,
	Heavy,
	GapCloser,
	UnblockableArea
};

DECLARE_MULTICAST_DELEGATE_TwoParams(FAesirComboStepStartedSignature, EAesirAttackType, int32);

UENUM(BlueprintType)
enum class EAesirGuardInteraction : uint8
{
	Blockable UMETA(DisplayName = "Blockable"),
	PerfectGuardRequired UMETA(DisplayName = "Perfect Guard Required"),
	Unblockable UMETA(DisplayName = "Unblockable")
};

DECLARE_MULTICAST_DELEGATE_TwoParams(
	FAesirAttackTelegraphStartedSignature,
	EAesirAttackType,
	EAesirGuardInteraction);

DECLARE_MULTICAST_DELEGATE(
	FAesirAttackTelegraphEndedSignature);

UENUM(BlueprintType)
enum class EAesirPerfectGuardReaction : uint8
{
	StaggerAttacker UMETA(DisplayName = "Stagger Attacker"),
	ContinueCombo UMETA(DisplayName = "Continue Combo")
};

UCLASS(ClassGroup=(Aesir), meta=(BlueprintSpawnableComponent))
class AESIRWARDEN_API UAesirCombatComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UAesirCombatComponent();

	/** Restrict weapon sweeps to the participant during a training duel. */
	void SetDuelTarget(AActor* Target) { DuelTarget = Target; }
	bool CanTraceDuelTarget(const AActor* Target) const { return DuelTarget.IsExplicitlyNull() || DuelTarget.Get() == Target; }

	/** Heavy contact can defeat a weakened boss. The prompt waits for the kneel. */
	static bool IsExecutionTarget(const AActor* Target);
	/** Only called after the player confirms the finisher. */
	UAnimMontage* PlayConfirmedExecution();
	void TryLightAttack();
	void TryHeavyAttack();
	UAnimMontage* GetPlayerMove(FName Name) const;
	bool IsPlayerMove(FName Name) const { return ActiveAttackVariant && ActiveAttackVariant == GetPlayerMove(Name); }
	bool GetBladeFocusPoint(FVector& OutPoint) const;
	void SetPlayerChargeFX(bool bActive);
	const UAnimMontage* GetAttackOpener(EAesirAttackType Type) const;
	bool TryAttackVariant(EAesirAttackType Type, UAnimMontage* Montage);
	void TryGapCloserSkill();
	void TryUnblockableAreaSkill();
	bool CanStartAttack(EAesirAttackType AttackType) const;
	
	bool IsAttacking() const;
	bool IsDamageWindowActive() const;
	void SetAllowCrossTypeComboBranching(bool bAllow) { bAllowCrossTypeComboBranching = bAllow; }
	bool IsComboWindowOpen() const { return bComboWindowOpen; }
	bool CanCancelRecovery() const;
	void ClearBufferedAttack();
	int32 GetCurrentComboIndex() const { return CurrentComboIndex; }
	EAesirAttackType GetCurrentAttackType() const { return CurrentAttackType; }
	EAesirGuardInteraction GetGuardInteractionForAttack(EAesirAttackType AttackType) const;

	/** Populates both outputs when an attack telegraph is active. */
	bool GetActiveTelegraph(EAesirAttackType& OutAttackType, EAesirGuardInteraction& OutGuardInteraction) const;

	/** Reopen the cue for a later swing of the same multi-hit montage. */
	bool ResumeAttackTelegraph(const UAnimMontage* Montage);

	void CancelAttack(float BlendOutTime = 0.1f);

	UFUNCTION(BlueprintCallable, Category = "Aesir|Combat|Guard Counter")
	void ApplyCounterStagger(float Duration = 0.8f);

	UFUNCTION(BlueprintCallable, Category = "Aesir|Combat|Guard Counter")
	bool ApplyGuardCounterHit(
		AActor* TargetActor,
		float Damage = 20.0f,
		float StaggerDuration = 0.8f);
	
	UPROPERTY(BlueprintAssignable, Category="Aesir|Combat")
	FAesirAttackStateChangedSignature OnAttackStateChanged;

	UPROPERTY(BlueprintAssignable, Category="Aesir|Combat")
	FAesirAttackWindowStartedSignature OnAttackWindowStarted;

	FAesirAttackTelegraphStartedSignature OnAttackTelegraphStarted;
	FAesirAttackTelegraphEndedSignature OnAttackTelegraphEnded;
	FSimpleMulticastDelegate OnRecoveryCancelWindowOpened;
	FAesirComboStepStartedSignature OnComboStepStarted;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	virtual void TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
#if WITH_DEV_AUTOMATION_TESTS
	friend class FAesirCrossComboAndBufferTTLTest;
	friend class FAesirHeavyOpenerBufferTest;
	friend class FAesirRecoveryCancelGatingTest;
	friend class FAesirGuardCounterTest;
	friend class FAesirPerfectEvadeTest;
	friend class FAesirEvadeFollowUpTest;
	friend class FAesirExecutionTest;
#endif

	static bool IsInExecutionRange(float Health, float MaxHealth);
	UAnimInstance* GetOwnerAnimInstance() const;
	UAnimMontage* GetCurrentMontage() const;
	void BuildPlayerMoves();
	UAnimMontage* SelectPlayerMove(EAesirAttackType Type, int32 Index) const;
	void ConfigurePlayerMove(UAnimMontage* Montage);

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UAnimMontage>> PlayerMoves;
	float StrikeScale = 1.f;
	bool bSecondStrikePending = false;
	bool bFireStrike = false;

	void TryComboAttack(EAesirAttackType RequestedType);
	void PlayAttack(EAesirAttackType AttackType, int32 ComboIndex, UAnimMontage* Variant = nullptr);

	// Scoped to one attack. Never replace the configured combo array or its assets.
	UPROPERTY(Transient)
	TObjectPtr<UAnimMontage> ActiveAttackVariant;
	const TArray<TObjectPtr<UAnimMontage>>* GetAttackMontages(
		EAesirAttackType AttackType) const;
	void AdvanceCombo();
	void ResetCombo();
	void CacheWeaponMesh();
	void BeginAttackTrace();
	void EndAttackTrace();
	void BeginAttackTelegraph(EAesirAttackType AttackType);
	void EndAttackTelegraph();
	void EndAttackRecoil();
	EAesirPerfectGuardReaction GetCurrentPerfectGuardReaction() const;
	float GetCurrentPerfectGuardRecoilDuration() const;
	void EmitCombatImpactFeedback(
		EAesirCombatImpactType ImpactType,
		AActor* TargetActor,
		const FVector& ImpactLocation,
		const FVector& ImpactNormal,
		float Damage) const;
	void PerformAttackTrace(
		const FVector& CurrentTraceStart,
		const FVector& CurrentTraceEnd);
	
	bool TryApplyGameplayDamage(
		AActor* TargetActor,
		float Damage,
		float GuardPressure,
		EAesirGuardInteraction GuardInteraction,
		const FVector& ImpactLocation,
		const FVector& ImpactNormal,
		bool& bOutHitNegated);

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Combo")
	bool bAllowCrossTypeComboBranching = false;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Combo",
		meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float ComboInputBufferDuration = 0.25f;

	/** Montage seconds, so a heavy hit stop does not consume the follow-up buffer. */
	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Combo",
		meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float HeavyOpenerBufferSeconds = 0.40f;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Combo",
		meta = (ClampMin = "0.0", ClampMax = "0.30"))
	float RecoveryCancelPostAttackWindowDelay = 0.08f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Damage")
	TSubclassOf<UGameplayEffect> GameplayDamageEffect;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Feedback")
	TObjectPtr<USoundBase> HeavyAttackImpactSound;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard",
		meta=(ClampMin="0.0"))
	float LightAttackGuardPressure = 40.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard",
		meta=(ClampMin="0.0"))
	float HeavyAttackGuardPressure = 60.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard")
	EAesirGuardInteraction LightAttackGuardInteraction =
		EAesirGuardInteraction::Blockable;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard")
	EAesirGuardInteraction HeavyAttackGuardInteraction =
		EAesirGuardInteraction::PerfectGuardRequired;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard",
		meta=(ClampMin="0.0"))
	float GapCloserGuardPressure = 70.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard")
	EAesirGuardInteraction GapCloserGuardInteraction =
		EAesirGuardInteraction::PerfectGuardRequired;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard",
		meta=(ClampMin="0.0"))
	float UnblockableAreaGuardPressure = 120.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Guard")
	EAesirGuardInteraction UnblockableAreaGuardInteraction =
		EAesirGuardInteraction::Unblockable;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Perfect Guard")
	TArray<EAesirPerfectGuardReaction>
		LightAttackPerfectGuardReactions;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Perfect Guard")
	TArray<EAesirPerfectGuardReaction>
		HeavyAttackPerfectGuardReactions;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Perfect Guard")
	TArray<EAesirPerfectGuardReaction>
		GapCloserPerfectGuardReactions;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Perfect Guard",
		meta=(ClampMin="0.0"))
	float LightAttackPerfectGuardRecoilDuration = 0.4f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Perfect Guard",
		meta=(ClampMin="0.0"))
	float HeavyAttackPerfectGuardRecoilDuration = 0.7f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Perfect Guard",
		meta=(ClampMin="0.0"))
	float GapCloserPerfectGuardRecoilDuration = 0.8f;

	UFUNCTION()
	void HandleMontageNotifyBegin(
		FName NotifyName,
		const FBranchingPointNotifyPayload& BranchingPointPayload);

	UFUNCTION()
	void HandleMontageNotifyEnd(
		FName NotifyName,
		const FBranchingPointNotifyPayload& BranchingPointPayload);

	UFUNCTION()
	void HandleMontageEnded(UAnimMontage* Montage, bool bInterrupted);

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly,
		Category="Aesir|Combat|Animation",
		meta=(AllowPrivateAccess="true"))
	TArray<TObjectPtr<UAnimMontage>> LightAttackMontages;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly,
		Category="Aesir|Combat|Animation",
		meta=(AllowPrivateAccess="true"))
	TArray<TObjectPtr<UAnimMontage>> HeavyAttackMontages;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly,
		Category="Aesir|Combat|Animation",
		meta=(AllowPrivateAccess="true"))
	TArray<TObjectPtr<UAnimMontage>> GapCloserSkillMontages;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly,
		Category="Aesir|Combat|Animation",
		meta=(AllowPrivateAccess="true"))
	TArray<TObjectPtr<UAnimMontage>> UnblockableAreaSkillMontages;

	UPROPERTY(Transient)
	TObjectPtr<UMeshComponent> WeaponMesh;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Damage",
	meta=(ClampMin="0.0"))
	float LightAttackDamage = 10.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Poise",
	meta = (ClampMin = "0.0"))
	float LightAttackPoiseDamage = 30.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Damage",
	meta=(ClampMin="0.0"))
	float HeavyAttackDamage = 15.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Poise",
	meta = (ClampMin = "0.0"))
	float HeavyAttackPoiseDamage = 45.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Damage",
		meta=(ClampMin="0.0"))
	float GapCloserDamage = 18.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Poise",
		meta=(ClampMin="0.0"))
	float GapCloserPoiseDamage = 50.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Damage",
		meta=(ClampMin="0.0"))
	float UnblockableAreaDamage = 22.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Poise",
		meta=(ClampMin="0.0"))
	float UnblockableAreaPoiseDamage = 60.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Weapon")
	FName WeaponComponentTag = TEXT("Weapon");

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Weapon")
	FName TraceStartSocketName = TEXT("TraceStart");

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|Combat|Weapon")
	FName TraceEndSocketName = TEXT("TraceEnd");

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Weapon Trace",
	meta=(ClampMin="1.0"))
	float TraceRadius = 10.0f;

	UPROPERTY(EditDefaultsOnly, Category="Aesir|Combat|Weapon Trace",
		meta=(ClampMin="2", ClampMax="8"))
	int32 TraceSampleCount = 4;

	bool bDrawDebugWeaponTrace = false;

	TSet<TWeakObjectPtr<AActor>> HitActorsThisAttack;
	TWeakObjectPtr<AActor> DuelTarget;
	TWeakObjectPtr<AActor> PendingCounterTarget;
	bool bPendingEvadeCounter = false;

	FVector PreviousTraceStart = FVector::ZeroVector;
	FVector PreviousTraceEnd = FVector::ZeroVector;
	EAesirAttackType CurrentAttackType = EAesirAttackType::None;
	int32 CurrentComboIndex = INDEX_NONE;
	int32 BossPlayerHitsThisMove = 0;
	int32 CurrentAttackWindowIndex = INDEX_NONE;
	EAesirAttackType BufferedAttackType = EAesirAttackType::None;
	double BufferedAttackExpireTime = -1.0;
	float BufferedOpenerEndPosition = -1.0f;
	bool bAttackInputBuffered = false;
	bool bFollowUpPendingTraceEnd = false;
	bool bLandedPlayerHit = false;
	double LateComboUntil = -1.0;
	float RecoveryDelay() const;
	bool bComboWindowOpen = false;
	bool bHasCompletedAttackWindowThisStep = false;
	double AttackWindowEndedTime = -1.0;
	bool bAttackTraceActive = false;
	bool bBossImpactPending = false;
	void SampleBossImpact(const FVector& BladeTip, bool bLastSample);
	bool bResolvingWeaponSweep = false;
	TWeakObjectPtr<UAudioComponent> AttackWarningSound;
	bool bTelegraphActive = false;
	FTimerHandle RecoveryCancelTimerHandle;
	FTimerHandle AttackRecoilTimerHandle;
};
