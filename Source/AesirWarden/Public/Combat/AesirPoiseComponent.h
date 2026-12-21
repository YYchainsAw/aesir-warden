// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AesirPoiseComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(
	FOnAesirPoiseChanged,
	float, CurrentPoise,
	float, MaxPoise,
	float, PoiseDelta);

DECLARE_DYNAMIC_MULTICAST_DELEGATE(
	FOnAesirPoiseBroken);

UCLASS( ClassGroup=(Custom), meta=(BlueprintSpawnableComponent) )
class AESIRWARDEN_API UAesirPoiseComponent : public UActorComponent
{
	GENERATED_BODY()

public:	
	// Sets default values for this component's properties
	UAesirPoiseComponent();
	
protected:
	virtual void BeginPlay() override;
	
public:
	UFUNCTION(BlueprintCallable, Category = "Aesir|Poise")
	bool ApplyPoiseDamage(float PoiseDamage);

	UFUNCTION(BlueprintCallable, Category = "Aesir|Poise")
	void ResetPoise();

	// Expose the next positive poise hit only. A break or reset also clears it.
	bool OpenCounterWindow(float Duration);
	// The opening outlasts the forced recovery. Landing a punish releases both.
	bool IsInCounterRecovery() const;
	bool IsCounterWindowOpen() const;
	float GetCounterWindowRemaining() const;

	UFUNCTION(BlueprintPure, Category = "Aesir|Poise")
	bool IsBroken() const
	{
		return bIsBroken;
	}

	UFUNCTION(BlueprintPure, Category = "Aesir|Poise")
	float GetCurrentPoise() const { return CurrentPoise; }

	UFUNCTION(BlueprintPure, Category = "Aesir|Poise")
	float GetMaxPoise() const { return MaxPoise; }

	UPROPERTY(BlueprintAssignable, Category = "Aesir|Poise")
	FOnAesirPoiseChanged OnPoiseChanged;

	UPROPERTY(BlueprintAssignable, Category = "Aesir|Poise")
	FOnAesirPoiseBroken OnPoiseBroken;
	
private:
	double RecoveryEnd = 0.0;
	double CounterWindowEnd = 0.0;

	UPROPERTY(EditAnywhere, BlueprintReadOnly,
	Category = "Aesir|Poise",
	meta = (AllowPrivateAccess = "true"))
	float MaxPoise = 100.0f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly,
		Category = "Aesir|Poise",
		meta = (AllowPrivateAccess = "true"))
	float CurrentPoise = 100.0f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly,
		Category = "Aesir|Poise",
		meta = (AllowPrivateAccess = "true"))
	bool bIsBroken = false;
		
};
