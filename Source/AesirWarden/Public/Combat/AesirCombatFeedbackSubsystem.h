// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraShakeBase.h"
#include "Subsystems/WorldSubsystem.h"
#include "TimerManager.h"
#include "AesirCombatFeedbackSubsystem.generated.h"

class AActor;
class UPointLightComponent;

UENUM(BlueprintType)
enum class EAesirCombatImpactType : uint8
{
	NormalHit,
	HeavyHit,
	UnblockableHit,
	Blocked,
	PerfectGuard,
	GuardBroken,
	PoiseBroken,
	CompanionBasicHit,
	CompanionExplosionHit,
	PerfectEvade,
	Execution,
	CounterHit
};

USTRUCT(BlueprintType)
struct AESIRWARDEN_API FAesirCombatImpactEvent
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aesir|Combat|Feedback")
	EAesirCombatImpactType ImpactType = EAesirCombatImpactType::NormalHit;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aesir|Combat|Feedback")
	TWeakObjectPtr<AActor> Attacker;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aesir|Combat|Feedback")
	TWeakObjectPtr<AActor> Target;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aesir|Combat|Feedback")
	FVector ImpactLocation = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aesir|Combat|Feedback")
	FVector ImpactNormal = FVector::UpVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aesir|Combat|Feedback")
	float Damage = 0.0f;
};

/** Pure C++ damped oscillator camera shake pattern for combat impacts. */
UCLASS()
class AESIRWARDEN_API UAesirCombatCameraShakePattern : public UCameraShakePattern
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "CameraShake")
	float Duration = 0.16f;

	UPROPERTY(EditAnywhere, Category = "CameraShake")
	float PitchAmplitude = 1.0f;

	UPROPERTY(EditAnywhere, Category = "CameraShake")
	float YawAmplitude = 0.65f;

	UPROPERTY(EditAnywhere, Category = "CameraShake")
	float RollAmplitude = 0.45f;

	UPROPERTY(EditAnywhere, Category = "CameraShake")
	float LocationAmplitude = 3.0f;

	UPROPERTY(EditAnywhere, Category = "CameraShake")
	float Frequency = 34.0f;

	UPROPERTY(EditAnywhere, Category = "CameraShake")
	float FOVPull = 0.0f;

protected:
	virtual void GetShakePatternInfoImpl(FCameraShakeInfo& OutInfo) const override;
	virtual void StartShakePatternImpl(const FCameraShakePatternStartParams& Params) override;
	virtual void UpdateShakePatternImpl(
		const FCameraShakePatternUpdateParams& Params, FCameraShakePatternUpdateResult& OutResult) override;
	virtual bool IsFinishedImpl() const override;
	virtual void StopShakePatternImpl(const FCameraShakePatternStopParams& Params) override;

private:
	float ElapsedTime = 0.0f;
	float ActiveDuration = 0.16f;
	bool bActive = false;
};

UCLASS()
class AESIRWARDEN_API UAesirLightHitCameraShake : public UCameraShakeBase
{
	GENERATED_BODY()

public:
	explicit UAesirLightHitCameraShake(const FObjectInitializer& ObjectInitializer);
};

UCLASS()
class AESIRWARDEN_API UAesirHeavyHitCameraShake : public UCameraShakeBase
{
	GENERATED_BODY()

public:
	explicit UAesirHeavyHitCameraShake(const FObjectInitializer& ObjectInitializer);
};

UCLASS()
class AESIRWARDEN_API UAesirPerfectGuardCameraShake : public UCameraShakeBase
{
	GENERATED_BODY()

public:
	explicit UAesirPerfectGuardCameraShake(const FObjectInitializer& ObjectInitializer);
};

DECLARE_MULTICAST_DELEGATE_ThreeParams(
	FAesirCombatCalloutSignature,
	const FText& /*CalloutText*/,
	FLinearColor /*Color*/,
	float /*Duration*/);

/** Coordinates per-actor hitstop, camera shakes, impact light flashes, and HUD callouts. */
UCLASS()
class AESIRWARDEN_API UAesirCombatFeedbackSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;

	void TriggerCombatImpact(const FAesirCombatImpactEvent& Event);
	void TriggerExecutionContact(AActor* Player, AActor* Target, const FVector& Location);
	void TriggerPoiseBreakFeedback(AActor* BrokenActor, AActor* Instigator);
	void ClearActorHitStop(AActor* Actor);
	void TriggerStormFlash(const FVector& Location, float Strength);

	// Only authored navigation / tutorial messages use the text strip.
	FAesirCombatCalloutSignature OnCombatCallout;
	// Reserve a quiet interval for an impact without also creating a HUD notification.
	DECLARE_MULTICAST_DELEGATE_OneParam(FCombatReaction, float);
	FCombatReaction OnCombatReaction;
	DECLARE_MULTICAST_DELEGATE_TwoParams(FAliceSpeech, const FText&, float);
	FAliceSpeech OnAliceSpeech;

private:
	void ApplyActorHitStop(AActor* Actor, float TimeDilation, float RealDurationSeconds);
	void RestoreActorHitStop(TWeakObjectPtr<AActor> WeakActor);
	void PlayPlayerImpactShake(const FAesirCombatImpactEvent& Event);
	void SpawnImpactFlash(
		const FVector& Location, const FLinearColor& Color, float Intensity, float Radius, float Duration);
	void ReleaseFlashLight(TWeakObjectPtr<UPointLightComponent> WeakLight);
	bool IsPlayerActor(const AActor* Actor) const;

	TMap<TWeakObjectPtr<AActor>, FTimerHandle> ActiveHitStopTimers;
	TWeakObjectPtr<AActor> FlashHostActor;
	TMap<TWeakObjectPtr<UPointLightComponent>, FTimerHandle> ActiveFlashTimers;
	TArray<TWeakObjectPtr<UPointLightComponent>> CachedFlashLights;
};
