// Fill out your copyright notice in the Description page of Project Settings.


#include "Combat/AesirPoiseComponent.h"
#include "AesirWarden.h"
#include "Engine/World.h"

// Sets default values for this component's properties
UAesirPoiseComponent::UAesirPoiseComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UAesirPoiseComponent::BeginPlay()
{
	Super::BeginPlay();
	
	MaxPoise = FMath::Max(MaxPoise,0.0f);
	CurrentPoise = MaxPoise;
	bIsBroken = false;
}

bool UAesirPoiseComponent::OpenCounterWindow(float Duration)
{
	const UWorld* World = GetWorld();
	if (!World || Duration <= 0.f || bIsBroken || CurrentPoise <= 0.f)
		return false;

	// Hold the last cut a little longer after a follow-through. The first
	// landed punish consumes the opening and releases this lock immediately.
	RecoveryEnd = World->GetTimeSeconds() + FMath::Min(Duration >= 2.f ? 1.85f : 1.1f, Duration);
	CounterWindowEnd = World->GetTimeSeconds() + Duration;
	return true;
}

bool UAesirPoiseComponent::IsInCounterRecovery() const
{
	return IsCounterWindowOpen() && GetWorld()->GetTimeSeconds() < RecoveryEnd;
}

bool UAesirPoiseComponent::IsCounterWindowOpen() const
{
	return CounterWindowEnd > 0.0 && GetWorld() && GetWorld()->GetTimeSeconds() < CounterWindowEnd;
}

float UAesirPoiseComponent::GetCounterWindowRemaining() const
{
	return IsCounterWindowOpen() ? static_cast<float>(CounterWindowEnd - GetWorld()->GetTimeSeconds()) : 0.f;
}

bool UAesirPoiseComponent::ApplyPoiseDamage(float PoiseDamage)
{
	if (PoiseDamage <= 0.0f || bIsBroken)
		return false;

	const float PreviousPoise = CurrentPoise;

	if (IsCounterWindowOpen())
	{
		CounterWindowEnd = 0.0;
		UE_LOG(LogAesirWarden, Display, TEXT("BOSS_BLADE_PUNISH base=%.1f boosted=%.1f"),
			PoiseDamage, PoiseDamage * 2.f);
		PoiseDamage *= 2.f;
	}

	CurrentPoise = FMath::Clamp(
		CurrentPoise - PoiseDamage,
		0.0f,
		MaxPoise);

	OnPoiseChanged.Broadcast(
		CurrentPoise,
		MaxPoise,
		CurrentPoise - PreviousPoise);

	if (CurrentPoise > 0.0f)
		return false;

	bIsBroken = true;
	OnPoiseBroken.Broadcast();

	return true;
}

void UAesirPoiseComponent::ResetPoise()
{
	RecoveryEnd = CounterWindowEnd = 0.0;
	const float PreviousPoise = CurrentPoise;

	CurrentPoise = MaxPoise;
	bIsBroken = false;

	OnPoiseChanged.Broadcast(
		CurrentPoise,
		MaxPoise,
		CurrentPoise - PreviousPoise);
}



