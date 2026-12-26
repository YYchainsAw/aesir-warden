// Copyright (c) 2026 YYchainsaw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Framework/Flow/AesirLevelFlowTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "TimerManager.h"
#include "AesirEncounterAudioSubsystem.generated.h"

class AAesirCombatPrototypeGameMode;
class UAudioComponent;
class USoundAttenuation;
class USoundBase;
struct FStreamableHandle;

enum class EAesirMatchResult : uint8;

enum class EAesirAudioCue : uint8
{
	BladeLight,
	BladeHeavy,
	HitLight,
	HitHeavy,
	ShieldBlock,
	ShieldCrack,
	EvadeDash,
	EvadeRoll,
	EvadePerfect,
	Polearm,
	BossSweep,
	BossLunge,
	BossWarning,
	BossAreaTell,
	BossHit,
	BossSlam,
	BossRubble,
	BossPhase,
	BladeDrop,
	FinisherKnee,
	FinisherThrust,
	FinisherLift,
	FinisherPull,
	FinisherFall,
	StepStone,
	StepWood,
	JumpStart,
	JumpLand,
	ChargeRise,
	ChargeReady,
	ChargeRelease,
	ArmorHit,
	PolearmHeavy,
	AliceDraw,
	AliceLoose,
	AliceBurst,
	AliceTeam,
	AliceRescue,
	AliceStep,
	Rune,
	Chest,
	RavenCoin,
	CoinSpent,
	BoardCreak,
	Chasm,
	UIFocus,
	UIConfirm,
	UIBack,
	UIAdjust,
	UIReady,
	GuardWound,
	AliceWound,
	BossWound,
	GuardFall,
	GuardAsh,
	AliceFall,
	PlayerFall,
	BossFall,
	Count
};

/** Owns encounter audio within the current world, including crossfades and teardown. */
UCLASS()
class AESIRWARDEN_API UAesirEncounterAudioSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static void PlayUI(UWorld* World, EAesirAudioCue Cue);
	void SetEncounterPhase(EAesirLevelFlowState Phase);
	UAudioComponent* PlayCue(EAesirAudioCue Cue, const FVector& Location);
	void PlayFootstep(const FVector& Location, bool bWood);
	void DuckCombatBed(float HoldSeconds);
	void PlayPlayerSwing(const FVector& Location, bool bHeavy);
	void PlayPlayerHit(const FVector& Location, bool bHeavy);
	void PlayGuardContact(const FVector& Location, bool bBroken);
	void PlayCounterHit(const FVector& Location);
	void PlayPerfectGuard(const FVector& Location);
	void PlayPoiseBreak(const FVector& Location);
	void PlayMatchResult(EAesirMatchResult Result);

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:
	enum class EBed : uint8 { Silent, Campfire, Approach, Combat };

	void UpdateExplorationBed();
	void SetAtmosphere(FName Name, float Gain);
	void SwitchBed(EBed Desired);
	void RestoreCombatBed();
	UAudioComponent* PlaySpatialCue(FName Name, const FVector& Location, float Volume, float Pitch = 1.0f);
	USoundBase* FindSound(FName Name);
	bool CanPlayInWorld() const;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<USoundBase>> Sounds;
	TSharedPtr<FStreamableHandle> PhaseSounds;
	bool bPendingCombatBed = false;

	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> SpatialAttenuation;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> ActiveBed;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> FadingBed;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> ResultCue;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> Atmosphere;
	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> OutgoingAtmosphere;
	FName AtmosphereName;
	TOptional<FVector> CampAnchor;
	FTimerHandle ExplorationBedTimer;
	FTimerHandle CombatBedTimer;
	TMap<EAesirAudioCue, double> LastReactionTime;
	double LastSwordHitAt = -1.;
	EBed CurrentBed = EBed::Silent;
	TMap<EAesirAudioCue, int32> NextVariant;
	bool bHeardChasm = false;
	double LastUIAt = -1.;
	double NextCreakAt = 0.;
	double LastPerfectGuardAt = -1.0;
	double LastPoiseBreakAt = -1.0;
	bool bPlayedResult = false;
	TWeakObjectPtr<AAesirCombatPrototypeGameMode> ObservedMode;
	FDelegateHandle MatchFinishedHandle;
};
