// Copyright © 2026 YYchainsAw. All Rights Reserved.

#include "AI/Boss/AesirBossAdaptationSubsystem.h"

#include "AI/Boss/AesirBossAIController.h"
#include "AesirWarden.h"
#include "Abilities/Boss/AesirBossAttackTiming.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Combat/AesirCombatComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Tags/AesirGameplayTags.h"

namespace
{
constexpr float PlayerProfileSampleInterval = 0.25f;
constexpr const TCHAR* BossPolicyStyles[] = {TEXT("balanced"), TEXT("aggressive"), TEXT("defensive")};

bool HasMeaningfulBossPlayerProfile(const FAesirBossPlayerProfile& Profile)
{
	return (Profile.Result == EAesirBossEpisodeResult::BossVictory ||
		Profile.Result == EAesirBossEpisodeResult::BossDefeat) &&
		Profile.SampleCount >= 8 &&
		(Profile.AttackRate > 0.0f || Profile.GuardFraction > 0.0f || Profile.EvadeRate > 0.0f);
}
}

void UAesirBossAdaptationSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	ConfigureStyleSelection(FCommandLine::Get());
}

FAesirBossPresetTuning UAesirBossAdaptationSubsystem::GetTuning() const
{
	switch (Preset)
	{
	case EAesirBossPreset::Relaxed:
		return { TEXT("Relaxed"), TEXT("defensive"), 0.75f, 10.f };
	case EAesirBossPreset::Challenge:
		return { TEXT("Challenge"), TEXT("aggressive"), 1.2f, 5.f };
	default:
		return { TEXT("Standard"), nullptr, 1.f, AesirBossAttackTiming::ComboCooldown };
	}
}

void UAesirBossAdaptationSubsystem::CyclePreset()
{
	if (EncounterBoss.IsValid()) return;
	switch (Preset)
	{
	case EAesirBossPreset::Standard: Preset = EAesirBossPreset::Relaxed; break;
	case EAesirBossPreset::Relaxed: Preset = EAesirBossPreset::Challenge; break;
	default: Preset = EAesirBossPreset::Standard; break;
	}
	UE_LOG(LogAesirWarden, Display, TEXT("BOSS_PRESET_SELECTED preset=%s"), GetTuning().Name);
}

void UAesirBossAdaptationSubsystem::ConfigureStyleSelection(const TCHAR* CommandLine)
{
	Preset = EAesirBossPreset::Standard;
	FString Requested;
	if (FParse::Value(CommandLine, TEXT("AesirBossPreset="), Requested))
	{
		if (Requested.Equals(TEXT("Relaxed"), ESearchCase::IgnoreCase))
			Preset = EAesirBossPreset::Relaxed;
		else if (Requested.Equals(TEXT("Challenge"), ESearchCase::IgnoreCase))
			Preset = EAesirBossPreset::Challenge;
	}
	StyleSelectionMode = EStyleSelectionMode::RuleAdaptive;
	FString Mode;
	if (FParse::Value(CommandLine, TEXT("AesirBossStyleSelection="), Mode))
	{
		Mode.TrimStartAndEndInline();
		if (Mode.Equals(TEXT("FixedBalanced"), ESearchCase::IgnoreCase))
			StyleSelectionMode = EStyleSelectionMode::FixedBalanced;
		else if (Mode.Equals(TEXT("RandomStyle"), ESearchCase::IgnoreCase))
			StyleSelectionMode = EStyleSelectionMode::RandomStyle;
		else if (!Mode.Equals(TEXT("RuleAdaptive"), ESearchCase::IgnoreCase))
			UE_LOG(LogAesirWarden, Warning, TEXT("Unknown Boss style selection '%s'; using RuleAdaptive."), *Mode);
	}

	int32 Seed = 0;
	bStyleOverride = FParse::Value(CommandLine, TEXT("AesirBossStyleSeed="), Seed) || !Mode.IsEmpty();
	StyleRandom.Initialize(Seed);
}

FAesirBossStyleSelection UAesirBossAdaptationSubsystem::SelectStyleForEncounter()
{
	const auto Tuning = GetTuning();
	if (!bStyleOverride && Tuning.Style)
		return { Tuning.Style, TEXT("boss_preset") };
	if (StyleSelectionMode == EStyleSelectionMode::FixedBalanced)
		return {TEXT("balanced"), TEXT("fixed_balanced")};
	if (StyleSelectionMode == EStyleSelectionMode::RandomStyle)
		return {BossPolicyStyles[StyleRandom.RandRange(0, UE_ARRAY_COUNT(BossPolicyStyles) - 1)], TEXT("random_style")};
	return LatestProfile.IsSet() ? SelectStyle(LatestProfile.GetValue()) : FAesirBossStyleSelection{};
}

FAesirBossStyleSelection UAesirBossAdaptationSubsystem::SelectStyle(const FAesirBossPlayerProfile& Profile)
{
	if (!HasMeaningfulBossPlayerProfile(Profile))
		return {};
	if ((Profile.GuardFraction >= 0.35f && Profile.AttackRate < 0.35f) ||
		(Profile.GuardFraction >= 0.10f && Profile.AttackRate < 0.20f))
		return {TEXT("aggressive"), TEXT("guard_pressure")};
	if (Profile.MeanDistanceCm >= 300.0f && Profile.EvadeRate >= 0.22f && Profile.AttackRate < 0.20f)
		return {TEXT("aggressive"), TEXT("evasive_spacing")};
	if (Profile.AttackRate >= 0.25f && Profile.GuardFraction < 0.10f && Profile.MeanDistanceCm <= 560.0f)
		return {TEXT("defensive"), TEXT("attack_pressure")};
	return {TEXT("balanced"), TEXT("mixed_profile")};
}

FAesirBossStyleSelection UAesirBossAdaptationSubsystem::BeginEncounter(
	AAesirBossAIController* Boss, APawn* Player, bool bUseRL)
{
	if (!IsValid(Boss) || !IsValid(Player) || !Boss->GetWorld() || Boss->GetWorld() != Player->GetWorld())
		return {};
	if (EncounterBoss.Get() == Boss)
		return EncounterStyle;

	ClearEncounter();
	if (bUseRL)
		EncounterStyle = SelectStyleForEncounter();
	const auto Tuning = GetTuning();
	UE_LOG(LogAesirWarden, Display, TEXT("BOSS_PRESET_APPLIED preset=%s damage=%.2f combo=%.1f requested=%s"),
		Tuning.Name, Tuning.DamageMultiplier, Tuning.ComboCooldown, bUseRL ? *EncounterStyle.StyleId : TEXT("BT"));
	UWorld* World = Boss->GetWorld();
	EncounterBoss = Boss;
	EncounterPlayer = Player;
	EncounterWorld = World;
	StartedAt = World->GetTimeSeconds();

	if (auto* Combat = Player->FindComponentByClass<UAesirCombatComponent>())
	{
		PlayerCombat = Combat;
		Combat->OnAttackStateChanged.AddUniqueDynamic(this, &ThisClass::OnAttackStateChanged);
	}
	if (auto* AbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player))
	{
		PlayerAbilitySystem = AbilitySystem;
		EvadeDelegate = AbilitySystem->RegisterGameplayTagEvent(AesirGameplayTags::State_Dodging)
			.AddUObject(this, &ThisClass::OnEvadeStateChanged);
	}
	World->GetTimerManager().SetTimer(
		SampleTimer, this, &ThisClass::SampleEncounter, PlayerProfileSampleInterval, true);
	return EncounterStyle;
}

TOptional<FAesirBossPlayerProfile> UAesirBossAdaptationSubsystem::EndEncounter(
	const AAesirBossAIController* Boss, EAesirBossEpisodeResult Result)
{
	const UWorld* World = EncounterWorld.Get();
	if (Boss != EncounterBoss.Get() || !World)
		return {};

	FAesirBossPlayerProfile Profile;
	Profile.Result = Result;
	Profile.SampleCount = SampleCount;
	Profile.DurationSeconds = FMath::Max(World->GetTimeSeconds() - StartedAt, 0.0);
	if (Profile.DurationSeconds > 0.0f)
	{
		Profile.AttackRate = AttackCount / Profile.DurationSeconds;
		Profile.EvadeRate = EvadeCount / Profile.DurationSeconds;
	}
	if (SampleCount > 0)
	{
		Profile.GuardFraction = static_cast<float>(GuardSamples) / SampleCount;
		Profile.MeanDistanceCm = DistanceSumCm / SampleCount;
	}
	if (HasMeaningfulBossPlayerProfile(Profile))
		LatestProfile = Profile;
	ClearEncounter();
	return Profile;
}

void UAesirBossAdaptationSubsystem::SampleEncounter()
{
	const auto* Boss = EncounterBoss.Get();
	const APawn* BossPawn = Boss ? Boss->GetPawn() : nullptr;
	const APawn* Player = EncounterPlayer.Get();
	if (!IsValid(BossPawn) || !IsValid(Player))
		return;

	const auto* AbilitySystem = PlayerAbilitySystem.Get();
	GuardSamples += AbilitySystem && AbilitySystem->HasMatchingGameplayTag(AesirGameplayTags::State_Blocking);
	DistanceSumCm += FVector::Dist2D(BossPawn->GetActorLocation(), Player->GetActorLocation());
	++SampleCount;
}

void UAesirBossAdaptationSubsystem::OnAttackStateChanged(bool bIsAttacking)
{
	AttackCount += bIsAttacking;
}

void UAesirBossAdaptationSubsystem::OnEvadeStateChanged(const FGameplayTag, int32 NewCount)
{
	EvadeCount += NewCount > 0;
}

void UAesirBossAdaptationSubsystem::ClearEncounter()
{
	if (UWorld* World = EncounterWorld.Get())
		World->GetTimerManager().ClearTimer(SampleTimer);
	if (auto* Combat = PlayerCombat.Get())
		Combat->OnAttackStateChanged.RemoveDynamic(this, &ThisClass::OnAttackStateChanged);
	if (auto* AbilitySystem = PlayerAbilitySystem.Get(); AbilitySystem && EvadeDelegate.IsValid())
		AbilitySystem->UnregisterGameplayTagEvent(EvadeDelegate, AesirGameplayTags::State_Dodging);

	EncounterBoss.Reset();
	EncounterStyle = {};
	EncounterPlayer.Reset();
	EncounterWorld.Reset();
	PlayerAbilitySystem.Reset();
	PlayerCombat.Reset();
	EvadeDelegate.Reset();
	SampleTimer.Invalidate();
	SampleCount = GuardSamples = AttackCount = EvadeCount = 0;
	DistanceSumCm = 0.0;
}

void UAesirBossAdaptationSubsystem::Deinitialize()
{
	ClearEncounter();
	LatestProfile.Reset();
	Super::Deinitialize();
}
