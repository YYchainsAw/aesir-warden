// Copyright (c) 2026 YYchainsaw. All rights reserved.

#include "Audio/AesirEncounterAudioSubsystem.h"

#include "AesirWarden.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"

namespace
{
constexpr float BedFadeOutSeconds = 0.5f;
constexpr float BedFadeInSeconds = 0.7f;
constexpr float ExplorationPollSeconds = 0.25f;
constexpr double CampExitRadius = 800.0;
constexpr double CampReturnRadius = 725.0;
constexpr float CueDebounceSeconds = 0.12f;
const FName LightSwingCue(TEXT("Combat/Alice/S_Alice_Basic_Windup"));
const FName HeavySwingCue(TEXT("Combat/Boss/S_Boss_Heavy_Windup"));
const FName LightHitCue(TEXT("Combat/Alice/S_Alice_Basic_Impact"));
const FName HeavyHitCue(TEXT("Combat/Boss/S_Boss_Heavy_Impact"));
const FName GuardCue(TEXT("S_Encounter_PerfectGuard"));
const FName BreakCue(TEXT("S_Encounter_PoiseBreak"));

float NextPitchScale(int32& Variant)
{
	// Cycle locally so combat audio never advances the gameplay random stream.
	static constexpr float Scales[] = {1.0f, 0.96f, 1.04f};
	const float Scale = Scales[Variant];
	Variant = (Variant + 1) % UE_ARRAY_COUNT(Scales);
	return Scale;
}
}

void UAesirEncounterAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (CanPlayInWorld() && InWorld.AllowAudioPlayback())
	{
		// Keep synchronous asset loads out of the first contact frame.
		for (FName Cue : {LightSwingCue, HeavySwingCue, LightHitCue, HeavyHitCue, GuardCue, BreakCue})
		{
			FindSound(Cue);
		}
	}
	if (AAesirCombatPrototypeGameMode* Mode = InWorld.GetAuthGameMode<AAesirCombatPrototypeGameMode>())
	{
		ObservedMode = Mode;
		MatchFinishedHandle = Mode->OnMatchFinished.AddUObject(this, &ThisClass::PlayMatchResult);
	}
}

void UAesirEncounterAudioSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ExplorationBedTimer);
	}
	if (AAesirCombatPrototypeGameMode* Mode = ObservedMode.Get())
	{
		Mode->OnMatchFinished.Remove(MatchFinishedHandle);
	}
	MatchFinishedHandle.Reset();
	ObservedMode.Reset();
	for (UAudioComponent* Component : {ActiveBed.Get(), FadingBed.Get(), ResultCue.Get()})
	{
		if (IsValid(Component)) { Component->Stop(); }
	}
	ActiveBed = nullptr;
	FadingBed = nullptr;
	ResultCue = nullptr;
	Sounds.Reset();
	Super::Deinitialize();
}

bool UAesirEncounterAudioSubsystem::CanPlayInWorld() const
{
	const UWorld* World = GetWorld();
	return World && World->IsGameWorld() && !World->bIsTearingDown && World->GetNetMode() != NM_DedicatedServer;
}

void UAesirEncounterAudioSubsystem::SetEncounterPhase(EAesirLevelFlowState Phase)
{
	if (!CanPlayInWorld()) { return; }
	FTimerManager& Timers = GetWorld()->GetTimerManager();
	Timers.ClearTimer(ExplorationBedTimer);
	switch (Phase)
	{
	case EAesirLevelFlowState::MainMenu:
		if (IsValid(ResultCue)) { ResultCue->Stop(); }
		bPlayedResult = false;
		SwitchBed(EBed::Silent);
		break;
	case EAesirLevelFlowState::OpeningCinematic:
		SwitchBed(EBed::Campfire);
		break;
	case EAesirLevelFlowState::Exploration:
		if (IsValid(ResultCue)) { ResultCue->Stop(); }
		bPlayedResult = false;
		Timers.SetTimer(ExplorationBedTimer, this, &ThisClass::UpdateExplorationBed, ExplorationPollSeconds, true);
		UpdateExplorationBed();
		break;
	case EAesirLevelFlowState::BossIntro:
		// The falling wind owns the gap before the arena reveal.
		SwitchBed(EBed::Silent);
		break;
	case EAesirLevelFlowState::BossCombat:
		SwitchBed(EBed::Combat);
		break;
	default:
		SwitchBed(EBed::Silent);
		break;
	}
}

void UAesirEncounterAudioSubsystem::UpdateExplorationBed()
{
	if (!CanPlayInWorld()) { return; }
	const APlayerController* Controller = UGameplayStatics::GetPlayerController(this, 0);
	const APawn* Pawn = IsValid(Controller) && Controller->IsLocalController() ? Controller->GetPawn() : nullptr;
	if (!IsValid(Pawn)) { return; }

	const FVector PlayerLocation = Pawn->GetActorLocation();
	if (!CampAnchor.IsSet()) { CampAnchor = PlayerLocation; }
	const double CampRadius = CurrentBed == EBed::Approach ? CampReturnRadius : CampExitRadius;
	const bool bAtCamp = FVector::DistSquared2D(PlayerLocation, CampAnchor.GetValue()) <= FMath::Square(CampRadius);
	SwitchBed(bAtCamp ? EBed::Campfire : EBed::Approach);
}

void UAesirEncounterAudioSubsystem::SwitchBed(EBed Desired)
{
	if (CurrentBed == Desired) { return; }
	CurrentBed = Desired;
	if (IsValid(FadingBed)) { FadingBed->Stop(); }
	FadingBed = ActiveBed;
	ActiveBed = nullptr;
	if (IsValid(FadingBed)) { FadingBed->FadeOut(BedFadeOutSeconds, 0.0f); }

	FName Name;
	float Gain = 0.0f;
	switch (Desired)
	{
	case EBed::Campfire:
		Name = TEXT("S_Encounter_Campfire");
		Gain = 0.46f;
		break;
	case EBed::Approach:
		Name = TEXT("S_Encounter_Approach");
		Gain = 0.35f;
		break;
	case EBed::Combat:
		Name = TEXT("S_Encounter_Combat");
		Gain = 0.32f;
		break;
	default:
		return;
	}

	if (USoundBase* Sound = FindSound(Name))
	{
		ActiveBed = UGameplayStatics::CreateSound2D(this, Sound);
		if (IsValid(ActiveBed))
		{
			ActiveBed->FadeIn(BedFadeInSeconds, Gain);
			UE_LOG(LogAesirWarden, Display, TEXT("Encounter audio bed: cue=%s"), *Name.ToString());
		}
	}
}

void UAesirEncounterAudioSubsystem::PlayPlayerSwing(const FVector& Location, bool bHeavy)
{
	if (!CanPlayInWorld()) { return; }
	// Skip the boss anticipation so both swishes peak near the attack window.
	const float Pitch = NextPitchScale(SwingVariant) * (bHeavy ? 1.15f : 0.93f);
	PlaySpatialCue(bHeavy ? HeavySwingCue : LightSwingCue, Location, bHeavy ? 0.40f : 0.32f,
		Pitch, bHeavy ? 0.24f : 0.0f);
}

void UAesirEncounterAudioSubsystem::PlayPlayerHit(const FVector& Location, bool bHeavy)
{
	if (!CanPlayInWorld()) { return; }
	const float Pitch = NextPitchScale(ImpactVariant) * (bHeavy ? 1.12f : 0.90f);
	PlaySpatialCue(bHeavy ? HeavyHitCue : LightHitCue, Location, bHeavy ? 0.58f : 0.46f, Pitch);
}

void UAesirEncounterAudioSubsystem::PlayGuardContact(const FVector& Location, bool bBroken)
{
	if (!CanPlayInWorld()) { return; }
	PlaySpatialCue(bBroken ? BreakCue : GuardCue, Location, bBroken ? 0.53f : 0.32f, bBroken ? 1.23f : 0.72f);
}

void UAesirEncounterAudioSubsystem::PlayCounterHit(const FVector& Location)
{
	if (!CanPlayInWorld()) return;
	// A low blade impact with a short, brighter metallic tail.
	PlaySpatialCue(HeavyHitCue, Location, 0.57f, 0.94f);
	PlaySpatialCue(GuardCue, Location, 0.23f, 1.34f);
}

void UAesirEncounterAudioSubsystem::PlayPerfectGuard(const FVector& Location)
{
	if (!CanPlayInWorld()) { return; }
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastPerfectGuardAt < CueDebounceSeconds) { return; }
	LastPerfectGuardAt = Now;
	PlaySpatialCue(GuardCue, Location, 0.64f, 1.12f);
}

void UAesirEncounterAudioSubsystem::PlayPoiseBreak(const FVector& Location)
{
	if (!CanPlayInWorld()) { return; }
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastPoiseBreakAt < CueDebounceSeconds) { return; }
	LastPoiseBreakAt = Now;
	PlaySpatialCue(BreakCue, Location, 0.69f, 0.88f);
}

void UAesirEncounterAudioSubsystem::PlaySpatialCue(FName Name, const FVector& Location, float Volume, float Pitch, float StartTime)
{
	if (!GetWorld()->AllowAudioPlayback()) { return; }
	USoundBase* Sound = FindSound(Name);
	if (!Sound) { return; }
	if (!SpatialAttenuation)
	{
		SpatialAttenuation = NewObject<USoundAttenuation>(this);
		SpatialAttenuation->Attenuation.bAttenuate = true;
		SpatialAttenuation->Attenuation.bSpatialize = true;
		SpatialAttenuation->Attenuation.AttenuationShapeExtents = FVector(380.0f, 0.0f, 0.0f);
		SpatialAttenuation->Attenuation.FalloffDistance = 1800.0f;
	}
	if (UGameplayStatics::SpawnSoundAtLocation(this, Sound, Location, FRotator::ZeroRotator,
		Volume, Pitch, StartTime, SpatialAttenuation))
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Encounter audio cue: cue=%s location=%s pitch=%.3f gain=%.2f start=%.3f"),
			*Name.ToString(), *Location.ToCompactString(), Pitch, Volume, StartTime);
	}
}

void UAesirEncounterAudioSubsystem::PlayMatchResult(EAesirMatchResult Result)
{
	if (bPlayedResult || Result == EAesirMatchResult::None || !CanPlayInWorld()) { return; }
	bPlayedResult = true;
	GetWorld()->GetTimerManager().ClearTimer(ExplorationBedTimer);
	SwitchBed(EBed::Silent);
	const FName Name(Result == EAesirMatchResult::Victory ? TEXT("S_Encounter_Victory") : TEXT("S_Encounter_Defeat"));
	if (USoundBase* Sound = FindSound(Name))
	{
		ResultCue = UGameplayStatics::SpawnSound2D(this, Sound, 0.63f);
		if (IsValid(ResultCue))
		{
			UE_LOG(LogAesirWarden, Display, TEXT("Encounter audio cue: cue=%s"), *Name.ToString());
		}
	}
}

USoundBase* UAesirEncounterAudioSubsystem::FindSound(FName Name)
{
	if (const TObjectPtr<USoundBase>* Cached = Sounds.Find(Name)) { return Cached->Get(); }
	const FString Cue = Name.ToString();
	const FString Relative = Cue.Contains(TEXT("/")) ? Cue : TEXT("Encounter/") + Cue;
	const FString Path = FString::Printf(TEXT("/Game/Aesir/Audio/%s.%s"), *Relative, *FPaths::GetCleanFilename(Relative));
	USoundBase* Sound = LoadObject<USoundBase>(nullptr, *Path);
	Sounds.Add(Name, Sound);
	return Sound;
}
