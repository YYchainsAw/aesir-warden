#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AI/Boss/AesirBossDecisionTypes.h"
#include "AesirBossActionComponent.generated.h"

struct FStreamableHandle;
class UAnimSequence;
class UAbilitySystemComponent;
class UGameplayAbility;
class APawn;
struct FOnAttributeChangeData;
struct FAesirBossComboSample;

UCLASS(ClassGroup = (Aesir), meta = (BlueprintSpawnableComponent))
class AESIRWARDEN_API UAesirBossActionComponent
	: public UActorComponent
{
	GENERATED_BODY()

public:
	UAesirBossActionComponent();

	void InitializeForAvatar(APawn* InAvatar);
	void BeginEncounter();
	void EndEncounter();
	bool IsPhaseTwo() const { return bPhaseTwo; }
	bool UseAlternateOpener(EAesirBossAction Action) const;
	void RecordBladeOpener(EAesirBossAction Action);
	bool IsStartingFollowThrough() const { return bStartingFollowThrough; }
	void SetFollowThroughVariant(const FString& Name)
	{
		if (bStartingFollowThrough) FollowThroughVariant = Name;
	}
	bool PrepareFollowThrough(EAesirBossAction Opener, double OpenerAt, FAesirBossComboSample& Sample) const;
	bool StartFollowThrough(EAesirBossAction Opener, double OpenerAt, FAesirBossComboSample& Sample);

	UFUNCTION(BlueprintCallable, Category = "Aesir|AI|Boss")
	FAesirBossActionOutcome TryExecuteAction(
		EAesirBossAction Action,
		AActor* Target);

	bool CancelAction(EAesirBossAction Action);

	/** Performs the same legality checks as execution without activating an ability. */
	UFUNCTION(BlueprintPure, Category = "Aesir|AI|Boss")
	bool CanExecuteAction(
		EAesirBossAction Action,
		AActor* Target) const;

	/** Current rejection reason, shared by the mask, execution and decision debounce. */
	EAesirBossActionResult ValidateAction(
		EAesirBossAction Action,
		AActor* Target) const;

	static bool IsDefeatedTarget(AActor* Target);

	UFUNCTION(BlueprintPure, Category = "Aesir|AI|Boss")
	bool IsActionActive(EAesirBossAction Action) const;

	UFUNCTION(BlueprintPure, Category = "Aesir|AI|Boss")
	AActor* GetCurrentActionTarget() const;

	UFUNCTION(BlueprintPure, Category = "Aesir|AI|Boss")
	APawn* GetAvatar() const;

	UPROPERTY(BlueprintAssignable, Category = "Aesir|AI|Boss")
	FOnAesirBossActionResolved OnActionResolved;

private:
	void HandlePhaseHealth(const FOnAttributeChangeData& Change);
	void RefreshPhase();
	void PlayPhaseBrace();
	FTimerHandle PhaseBraceTimer;
	TSharedPtr<FStreamableHandle> BladeClips;
	double PhaseResumeAt = 0.;
	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> PhaseBrace;
	FDelegateHandle PhaseHealthHandle;
	bool bPhaseTwo = false;
	bool bAlternateLight = false;
	bool bAlternateHeavy = false;
	bool bStartingFollowThrough = false;
	FString FollowThroughVariant;
	double ComboReadyAt = 0.0;
	UAbilitySystemComponent* ResolveAbilitySystem() const;
	bool ActionRequiresTarget(EAesirBossAction Action) const;
	void GrantConfiguredAbilities();
	FAesirBossActionOutcome MakeOutcome(
		EAesirBossAction Action,
		EAesirBossActionResult Result,
		AActor* Target) const;
	void PublishOutcome(const FAesirBossActionOutcome& Outcome);

	UPROPERTY(EditDefaultsOnly, Category = "Aesir|AI|Boss|Actions")
	TMap<EAesirBossAction, TSubclassOf<UGameplayAbility>> ActionAbilities;

	UPROPERTY(Transient)
	TObjectPtr<APawn> Avatar;

	UPROPERTY(Transient)
	TObjectPtr<AActor> CurrentActionTarget;
};
