// Copyright (c) 2026 YYchainsaw. All rights reserved.

#include "Audio/AesirEncounterAudioSubsystem.h"

#include "AesirWarden.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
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
}

void UAesirEncounterAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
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

void UAesirEncounterAudioSubsystem::PlayPerfectGuard(const FVector& Location)
{
	if (!CanPlayInWorld()) { return; }
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastPerfectGuardAt < CueDebounceSeconds) { return; }
	LastPerfectGuardAt = Now;
	PlaySpatialCue(TEXT("S_Encounter_PerfectGuard"), Location, 0.56f);
}

void UAesirEncounterAudioSubsystem::PlayPoiseBreak(const FVector& Location)
{
	if (!CanPlayInWorld()) { return; }
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastPoiseBreakAt < CueDebounceSeconds) { return; }
	LastPoiseBreakAt = Now;
	PlaySpatialCue(TEXT("S_Encounter_PoiseBreak"), Location, 0.65f);
}

void UAesirEncounterAudioSubsystem::PlaySpatialCue(FName Name, const FVector& Location, float Volume)
{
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
		Volume, 1.0f, 0.0f, SpatialAttenuation))
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Encounter audio cue: cue=%s location=%s"), *Name.ToString(), *Location.ToCompactString());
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
	const FString Path = FString::Printf(TEXT("/Game/Aesir/Audio/Encounter/%s.%s"), *Name.ToString(), *Name.ToString());
	USoundBase* Sound = LoadObject<USoundBase>(nullptr, *Path);
	Sounds.Add(Name, Sound);
	return Sound;
}
