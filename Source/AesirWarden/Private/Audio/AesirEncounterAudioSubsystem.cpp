// Copyright (c) 2026 YYchainsaw. All rights reserved.

#include "Audio/AesirEncounterAudioSubsystem.h"

#include "AesirWarden.h"
#include "Components/AudioComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Sound/SoundWave.h"
#endif

namespace
{
const FName ShoreLoop(TEXT("Atmosphere/S_Shore"));
const FName RuinsLoop(TEXT("Atmosphere/S_Ruins"));
const FName BridgeLoop(TEXT("Atmosphere/S_Bridge"));
const FName VaultLoop(TEXT("Atmosphere/S_Vault"));
const FName ApproachBed(TEXT("S_Encounter_Approach"));
const FName CombatBed(TEXT("S_Encounter_Combat"));
const FName VictoryCue(TEXT("S_Encounter_Victory"));
const FName DefeatCue(TEXT("S_Encounter_Defeat"));
constexpr float LandscapeFadeSeconds = 1.25f;
constexpr float BedFadeOutSeconds = 0.5f;
constexpr float BedFadeInSeconds = 0.7f;
constexpr float CombatBedGain = .26f;
constexpr float VaultGain = .095f;

// Use separate headroom for the quiet gear details and the main impact.
float ReactionInterval(EAesirAudioCue Cue)
{
	switch (Cue)
	{
	case EAesirAudioCue::GuardWound:
	case EAesirAudioCue::BossWound:
	case EAesirAudioCue::AliceWound:
	case EAesirAudioCue::ArmorHit: return .085f;
	case EAesirAudioCue::GuardAsh:
	case EAesirAudioCue::GuardFall: return .14f;
	default: return 0.f;
	}
}
constexpr float SwordContactInterval = .045f;

float CombatDuckTime(EAesirAudioCue Cue)
{
	switch (Cue)
	{
	case EAesirAudioCue::AliceRescue: return .90f;
	case EAesirAudioCue::PlayerFall:
	case EAesirAudioCue::BossFall: return 1.25f;
	case EAesirAudioCue::BossAreaTell: return 1.45f;
	case EAesirAudioCue::BossWarning: return .65f;
	case EAesirAudioCue::FinisherKnee: return 6.f;
	case EAesirAudioCue::FinisherThrust: return 4.6f;
	default: return 0.f;
	}
}
constexpr float ExplorationPollSeconds = 0.25f;
constexpr double CampExitRadius = 800.0;
constexpr double CampReturnRadius = 725.0;
constexpr float CueDebounceSeconds = 0.12f;
const FName GuardCue(TEXT("S_Encounter_PerfectGuard"));
const FName BreakCue(TEXT("S_Encounter_PoiseBreak"));

struct FEncounterSound
{
	FEncounterSound(const TCHAR* Stem, float InGain, int32 Count = 1) : Gain(InGain)
	{
		const FString Base(Stem);
		for (int32 i = 1; i <= Count; ++i)
		{
			const FString Name = Count == 1 ? Base : FString::Printf(TEXT("%s_%02d"), *Base, i);
			Variants.Emplace(*Name);
		}
	}

	float Gain;
	TArray<FName> Variants;
};

const TMap<EAesirAudioCue, FEncounterSound>& EncounterSounds()
{
	using ECue = EAesirAudioCue;
	static const TMap<ECue, FEncounterSound> Cues = {
		{ECue::BladeLight, {TEXT("Combat/Melee/S_Blade_Light"), 0.35f, 3}},
		{ECue::BladeHeavy, {TEXT("Combat/Melee/S_Blade_Heavy"), 0.46f, 2}},
		{ECue::HitLight, {TEXT("Combat/Melee/S_Hit_Light"), 0.48f, 2}},
		{ECue::HitHeavy, {TEXT("Combat/Melee/S_Hit_Heavy"), 0.60f, 2}},
		{ECue::ShieldBlock, {TEXT("Combat/Melee/S_Shield_Block"), 0.48f, 2}},
		{ECue::ShieldCrack, {TEXT("Combat/Melee/S_Shield_Crack"), 0.60f}},
		{ECue::EvadeDash, {TEXT("Combat/Melee/S_Evade_Dash"), 0.32f, 2}},
		{ECue::EvadeRoll, {TEXT("Combat/Melee/S_Evade_Roll"), 0.39f, 2}},
		{ECue::EvadePerfect, {TEXT("Combat/Melee/S_Evade_Perfect"), 0.54f}},
		{ECue::Polearm, {TEXT("Combat/Melee/S_Polearm"), 0.43f, 2}},
		{ECue::BossSweep, {TEXT("Combat/Melee/S_Boss_Sweep"), 0.50f, 2}},
		{ECue::BossLunge, {TEXT("Combat/Melee/S_Boss_Lunge"), 0.52f}},
		{ECue::BossWarning, {TEXT("Combat/Melee/S_Boss_Warning"), 0.54f}},
		{ECue::BossAreaTell, {TEXT("Combat/Melee/S_Boss_AreaTell"), 0.62f}},
		{ECue::BossHit, {TEXT("Combat/Melee/S_Boss_Hit"), 0.56f}},
		{ECue::BossSlam, {TEXT("Combat/Melee/S_Boss_Slam"), 0.62f}},
		{ECue::BossRubble, {TEXT("Combat/Melee/S_Boss_Rubble"), 0.38f}},
		{ECue::BossPhase, {TEXT("Combat/Melee/S_Boss_Phase"), 0.60f}},
		{ECue::BladeDrop, {TEXT("Combat/Melee/S_Blade_Drop"), 0.52f}},
		{ECue::FinisherKnee, {TEXT("Combat/Melee/S_Finisher_Knee"), 0.41f}},
		{ECue::FinisherThrust, {TEXT("Combat/Melee/S_Finisher_Thrust"), 0.70f}},
		{ECue::FinisherLift, {TEXT("Combat/Melee/S_Finisher_Lift"), 0.45f}},
		{ECue::FinisherPull, {TEXT("Combat/Melee/S_Finisher_Pull"), 0.59f}},
		{ECue::FinisherFall, {TEXT("Combat/Melee/S_Finisher_Fall"), 0.53f}},
		{ECue::StepStone, {TEXT("Combat/Melee/S_Step_Stone"), 0.18f, 4}},
		{ECue::StepWood, {TEXT("Combat/Melee/S_Step_Wood"), 0.18f, 4}},
		{ECue::JumpStart, {TEXT("Combat/Melee/S_Jump_Start"), 0.29f}},
		{ECue::JumpLand, {TEXT("Combat/Melee/S_Jump_Land"), 0.32f}},
		{ECue::ChargeRise, {TEXT("Combat/Melee/S_Charge_Rise"), 0.35f}},
		{ECue::ChargeReady, {TEXT("Combat/Melee/S_Charge_Ready"), 0.32f}},
		{ECue::ChargeRelease, {TEXT("Combat/Melee/S_Charge_Release"), 0.38f}},
		{ECue::ArmorHit, {TEXT("Combat/Melee/S_Armor_Hit"), 0.28f, 2}},
		{ECue::PolearmHeavy, {TEXT("Combat/Melee/S_Polearm_Heavy"), 0.48f}},
		{ECue::AliceDraw, {TEXT("Archery/S_Draw"), 0.21f, 3}},
		{ECue::AliceLoose, {TEXT("Archery/S_Loose"), 0.30f, 3}},
		{ECue::AliceBurst, {TEXT("Archery/S_Burst"), 0.35f}},
		{ECue::AliceTeam, {TEXT("Archery/S_Team"), 0.37f}},
		{ECue::AliceRescue, {TEXT("Archery/S_Rescue"), 0.54f}},
		{ECue::AliceStep, {TEXT("Archery/S_Sidestep"), 0.20f}},
		{ECue::Rune, {TEXT("Exploration/S_Rune"), 0.37f}},
		{ECue::Chest, {TEXT("Exploration/S_Chest"), 0.40f}},
		{ECue::RavenCoin, {TEXT("Exploration/S_Raven"), 0.44f}},
		{ECue::CoinSpent, {TEXT("Exploration/S_Spend"), 0.27f}},
		{ECue::BoardCreak, {TEXT("Exploration/S_Creak"), 0.19f}},
		{ECue::Chasm, {TEXT("Exploration/S_Depth"), 0.30f}},
		{ECue::UIFocus, {TEXT("Interface/S_Focus"), 0.16f}},
		{ECue::UIConfirm, {TEXT("Interface/S_Confirm"), 0.32f}},
		{ECue::UIBack, {TEXT("Interface/S_Back"), 0.23f}},
		{ECue::UIAdjust, {TEXT("Interface/S_Adjust"), 0.18f}},
		{ECue::UIReady, {TEXT("Interface/S_Ready"), 0.33f}},
		{ECue::GuardWound, {TEXT("Reactions/S_GuardWound"), .22f, 2}},
		{ECue::AliceWound, {TEXT("Reactions/S_AliceWound"), .30f, 2}},
		{ECue::BossWound, {TEXT("Reactions/S_BossWound"), .23f, 2}},
		{ECue::GuardFall, {TEXT("Reactions/S_GuardFall"), .40f}},
		{ECue::GuardAsh, {TEXT("Reactions/S_GuardAsh"), .22f}},
		{ECue::AliceFall, {TEXT("Reactions/S_AliceFall"), .49f}},
		{ECue::PlayerFall, {TEXT("Reactions/S_PlayerFall"), .57f}},
		{ECue::BossFall, {TEXT("Reactions/S_BossFall"), .55f}},
	};
	return Cues;
}

FString AudioPath(FName Name)
{
	const FString Cue = Name.ToString();
	const FString Relative = Cue.Contains(TEXT("/")) ? Cue : TEXT("Encounter/") + Cue;
	return FString::Printf(TEXT("/Game/Aesir/Audio/%s.%s"), *Relative, *FPaths::GetCleanFilename(Relative));
}
}

void UAesirEncounterAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (CanPlayInWorld())
	{
		// The menu starts immediately. Stream the later beds and stingers while
		// the level starts and retain them for direct boss transfers and retries.
		TArray<FSoftObjectPath> Paths;
		for (FName Name : {RuinsLoop, BridgeLoop, VaultLoop, ApproachBed, CombatBed, VictoryCue, DefeatCue})
			Paths.Emplace(AudioPath(Name));
		PhaseSounds = UAssetManager::GetStreamableManager().RequestAsyncLoad(MoveTemp(Paths),
			FStreamableDelegate::CreateWeakLambda(this, [this]()
			{
				if (bPendingCombatBed && CanPlayInWorld()) SwitchBed(EBed::Combat);
			}));

		// Keep synchronous asset loads out of the first contact frame.
		for (const auto& Entry : EncounterSounds())
		{
			for (FName Name : Entry.Value.Variants) { FindSound(Name); }
		}
		for (FName Cue : {GuardCue, BreakCue})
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
		World->GetTimerManager().ClearTimer(CombatBedTimer);
	}
	if (AAesirCombatPrototypeGameMode* Mode = ObservedMode.Get())
	{
		Mode->OnMatchFinished.Remove(MatchFinishedHandle);
	}
	MatchFinishedHandle.Reset();
	ObservedMode.Reset();
	for (UAudioComponent* Component : {ActiveBed.Get(), FadingBed.Get(), ResultCue.Get(), Atmosphere.Get(), OutgoingAtmosphere.Get()})
	{
		if (IsValid(Component)) { Component->Stop(); }
	}
	Atmosphere = nullptr;
	OutgoingAtmosphere = nullptr;
	ActiveBed = nullptr;
	FadingBed = nullptr;
	ResultCue = nullptr;
	Sounds.Reset();
	bPendingCombatBed = false;
	PhaseSounds.Reset();
	Super::Deinitialize();
}

bool UAesirEncounterAudioSubsystem::CanPlayInWorld() const
{
	const UWorld* World = GetWorld();
	return FApp::CanEverRenderAudio() && World && World->AllowAudioPlayback() && World->IsGameWorld()
		&& !World->bIsTearingDown && World->GetNetMode() != NM_DedicatedServer;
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
		bHeardChasm = false;
		CampAnchor.Reset();
		SwitchBed(EBed::Campfire);
		break;
	case EAesirLevelFlowState::OpeningCinematic:
		SwitchBed(EBed::Campfire);
		break;
	case EAesirLevelFlowState::Exploration:
		if (IsValid(ResultCue)) { ResultCue->Stop(); }
		bPlayedResult = false;
		// Retry moves the pawn immediately after entering exploration. Sample on the next
		// timer tick, giving a direct boss transfer time to cancel this poll altogether.
		Timers.SetTimer(ExplorationBedTimer, this, &ThisClass::UpdateExplorationBed, ExplorationPollSeconds, true, 0.f);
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
	if (!bHeardChasm && AesirEncounter::InBridgeArea(PlayerLocation) && PlayerLocation.X > 8000.)
	{
		bHeardChasm = true;
		PlayCue(EAesirAudioCue::Chasm, PlayerLocation - FVector(0., 0., 320.));
	}
	// A retry can begin on the bridge instead of the beach.
	if (!CampAnchor.IsSet() && PlayerLocation.X < 0.) { CampAnchor = PlayerLocation; }
	const double CampRadius = CurrentBed == EBed::Approach ? CampReturnRadius : CampExitRadius;
	const bool bAtCamp = CampAnchor.IsSet() && FVector::DistSquared2D(PlayerLocation, CampAnchor.GetValue()) <= FMath::Square(CampRadius);
	SwitchBed(bAtCamp ? EBed::Campfire : EBed::Approach);
	if (!bAtCamp)
	{
		const bool bOnBridge = AesirEncounter::InBridgeArea(PlayerLocation);
		SetAtmosphere(bOnBridge ? BridgeLoop : RuinsLoop, bOnBridge ? .15f : .29f);
	}
}

void UAesirEncounterAudioSubsystem::SetAtmosphere(FName Name, float Gain)
{
	if (Name == AtmosphereName) return;
	if (IsValid(OutgoingAtmosphere)) OutgoingAtmosphere->Stop();
	OutgoingAtmosphere = Atmosphere;
	Atmosphere = nullptr;
	if (IsValid(OutgoingAtmosphere))
		OutgoingAtmosphere->FadeOut(Name.IsNone() ? .45f : LandscapeFadeSeconds, 0.f);
	AtmosphereName = Name;
	if (Name.IsNone()) return;
	if (auto* Wave = FindSound(Name))
	{
		Atmosphere = UGameplayStatics::CreateSound2D(this, Wave);
		if (IsValid(Atmosphere))
		{
			Atmosphere->FadeIn(LandscapeFadeSeconds, Gain);
			UE_LOG(LogAesirWarden, Display, TEXT("Atmosphere loop: %s"), *Name.ToString());
		}
	}
}

void UAesirEncounterAudioSubsystem::SwitchBed(EBed Desired)
{
	// Direct arena entry can run before streaming finishes. Keep the transition
	// silent until both loops are ready. Any newer phase cancels the request.
	bPendingCombatBed = Desired == EBed::Combat && PhaseSounds && !PhaseSounds->HasLoadCompleted();
	if (bPendingCombatBed) Desired = EBed::Silent;
	if (CurrentBed == Desired) { return; }
	GetWorld()->GetTimerManager().ClearTimer(CombatBedTimer);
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
		SetAtmosphere(ShoreLoop, .15f);
		Name = TEXT("S_Encounter_Campfire");
		Gain = 0.38f;
		break;
	case EBed::Approach:
		Name = ApproachBed;
		Gain = 0.28f;
		break;
	case EBed::Combat:
		SetAtmosphere(VaultLoop, VaultGain);
		Name = CombatBed;
		Gain = CombatBedGain;
		break;
	default:
		SetAtmosphere(NAME_None, 0.f);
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

void UAesirEncounterAudioSubsystem::DuckCombatBed(float HoldSeconds)
{
	if (!CanPlayInWorld() || CurrentBed != EBed::Combat || !IsValid(ActiveBed)) return;
	FTimerManager& Timers = GetWorld()->GetTimerManager();
	if (Timers.GetTimerRemaining(CombatBedTimer) >= HoldSeconds) return;
	ActiveBed->AdjustVolume(.08f, CombatBedGain * .5f);
	if (IsValid(Atmosphere)) Atmosphere->AdjustVolume(.12f, VaultGain * .42f);
	Timers.SetTimer(CombatBedTimer, this, &ThisClass::RestoreCombatBed, HoldSeconds, false);
}

void UAesirEncounterAudioSubsystem::RestoreCombatBed()
{
	if (CurrentBed != EBed::Combat) return;
	if (IsValid(ActiveBed)) ActiveBed->AdjustVolume(.45f, CombatBedGain);
	if (IsValid(Atmosphere)) Atmosphere->AdjustVolume(.60f, VaultGain);
}

void UAesirEncounterAudioSubsystem::PlayUI(UWorld* World, EAesirAudioCue Cue)
{
	auto* Audio = World ? World->GetSubsystem<UAesirEncounterAudioSubsystem>() : nullptr;
	if (!Audio || !Audio->CanPlayInWorld()) return;
	const FEncounterSound* Entry = EncounterSounds().Find(Cue);
	if (!Entry || Entry->Variants.IsEmpty()) return;

	// Slate navigation also runs while the simulation is paused. A focus change
	// caused by opening a panel must not obscure the confirmation sound.
	const double Now = FPlatformTime::Seconds();
	if ((Cue == EAesirAudioCue::UIFocus || Cue == EAesirAudioCue::UIAdjust) && Now - Audio->LastUIAt < .085)
		return;
	const FName Name = Entry->Variants[0];
	if (auto* Sound = Audio->FindSound(Name))
	{
		Audio->LastUIAt = Now;
		UGameplayStatics::PlaySound2D(World, Sound, Entry->Gain);
		UE_LOG(LogAesirWarden, Verbose, TEXT("Interface audio cue: cue=%s"), *Name.ToString());
	}
}

UAudioComponent* UAesirEncounterAudioSubsystem::PlayCue(EAesirAudioCue Cue, const FVector& Location)
{
	if (!CanPlayInWorld()) { return nullptr; }
	const FEncounterSound* Sound = EncounterSounds().Find(Cue);
	if (!Sound || Sound->Variants.IsEmpty()) { return nullptr; }

	// A single strike can also trigger several actors' wound reactions.
	const float Interval = ReactionInterval(Cue);
	if (Interval > 0.f)
	{
		const double Now = GetWorld()->GetTimeSeconds();
		if (const double* Last = LastReactionTime.Find(Cue); Last && Now - *Last < Interval) return nullptr;
		LastReactionTime.Add(Cue, Now);
	}

	// Independent rotation keeps combat and AI random streams untouched.
	int32& Index = NextVariant.FindOrAdd(Cue);
	const FName Name = Sound->Variants[Index];
	Index = (Index + 1) % Sound->Variants.Num();
	UAudioComponent* Component = PlaySpatialCue(Name, Location, Sound->Gain);
	const float Hold = CombatDuckTime(Cue);
	if (Component && Hold > 0.f) DuckCombatBed(Hold);
	return Component;
}

void UAesirEncounterAudioSubsystem::PlayFootstep(const FVector& Location, bool bWood)
{
	PlayCue(bWood ? EAesirAudioCue::StepWood : EAesirAudioCue::StepStone, Location);
	if (bWood && CanPlayInWorld() && GetWorld()->GetTimeSeconds() >= NextCreakAt)
	{
		NextCreakAt = GetWorld()->GetTimeSeconds() + 5.5;
		PlayCue(EAesirAudioCue::BoardCreak, Location);
	}
}

void UAesirEncounterAudioSubsystem::PlayPlayerSwing(const FVector& Location, bool bHeavy)
{
	PlayCue(bHeavy ? EAesirAudioCue::BladeHeavy : EAesirAudioCue::BladeLight, Location);
}

void UAesirEncounterAudioSubsystem::PlayPlayerHit(const FVector& Location, bool bHeavy)
{
	// A single sweep can damage several guards on the same frame.
	if (!CanPlayInWorld()) return;
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastSwordHitAt < SwordContactInterval) return;
	LastSwordHitAt = Now;
	PlayCue(bHeavy ? EAesirAudioCue::HitHeavy : EAesirAudioCue::HitLight, Location);
}

void UAesirEncounterAudioSubsystem::PlayGuardContact(const FVector& Location, bool bBroken)
{
	PlayCue(bBroken ? EAesirAudioCue::ShieldCrack : EAesirAudioCue::ShieldBlock, Location);
}

void UAesirEncounterAudioSubsystem::PlayCounterHit(const FVector& Location)
{
	if (!CanPlayInWorld()) return;
	// A low blade impact with a short, brighter metallic tail.
	PlayCue(EAesirAudioCue::HitHeavy, Location);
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

UAudioComponent* UAesirEncounterAudioSubsystem::PlaySpatialCue(FName Name, const FVector& Location, float Volume, float Pitch)
{
	USoundBase* Sound = FindSound(Name);
	if (!Sound) { return nullptr; }
	if (!SpatialAttenuation)
	{
		SpatialAttenuation = NewObject<USoundAttenuation>(this);
		SpatialAttenuation->Attenuation.bAttenuate = true;
		SpatialAttenuation->Attenuation.bSpatialize = true;
		SpatialAttenuation->Attenuation.AttenuationShapeExtents = FVector(380.0f, 0.0f, 0.0f);
		SpatialAttenuation->Attenuation.FalloffDistance = 1800.0f;
	}
	UAudioComponent* Component = UGameplayStatics::SpawnSoundAtLocation(this, Sound, Location, FRotator::ZeroRotator,
		Volume, Pitch, 0.0f, SpatialAttenuation);
	if (Component)
	{
		UE_LOG(LogAesirWarden, Verbose, TEXT("Encounter audio cue: cue=%s location=%s pitch=%.3f gain=%.2f"),
			*Name.ToString(), *Location.ToCompactString(), Pitch, Volume);
	}
	return Component;
}

void UAesirEncounterAudioSubsystem::PlayMatchResult(EAesirMatchResult Result)
{
	if (bPlayedResult || Result == EAesirMatchResult::None || !CanPlayInWorld()) { return; }
	bPlayedResult = true;
	GetWorld()->GetTimerManager().ClearTimer(ExplorationBedTimer);
	SwitchBed(EBed::Silent);
	const FName Name = Result == EAesirMatchResult::Victory ? VictoryCue : DefeatCue;
	if (USoundBase* Sound = FindSound(Name))
	{
		const bool bVictory = Result == EAesirMatchResult::Victory;
		ResultCue = UGameplayStatics::CreateSound2D(this, Sound, bVictory ? .54f : .43f);
		if (IsValid(ResultCue))
		{
			// Defeat follows the lethal hit on the next frame. Leave room for the armor impact.
			if (bVictory) ResultCue->Play();
			else ResultCue->FadeIn(.4f);
			UE_LOG(LogAesirWarden, Display, TEXT("Encounter audio cue: cue=%s"), *Name.ToString());
		}
	}
}

USoundBase* UAesirEncounterAudioSubsystem::FindSound(FName Name)
{
	if (const TObjectPtr<USoundBase>* Cached = Sounds.Find(Name)) { return Cached->Get(); }
	const FString Path = AudioPath(Name);
	USoundBase* Sound = Cast<USoundBase>(FSoftObjectPath(Path).ResolveObject());
	if (!Sound || Sound->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad))
		Sound = LoadObject<USoundBase>(nullptr, *Path);
	Sounds.Add(Name, Sound);
	return Sound;
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirEncounterAudioTest, "Aesir.Audio.Encounter.Assets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirEncounterAudioTest::RunTest(const FString& Parameters)
{
	for (FName Name : {ShoreLoop, RuinsLoop, BridgeLoop, VaultLoop})
	{
		const FString Path = AudioPath(Name);
		const auto* Wave = LoadObject<USoundWave>(nullptr, *Path);
		if (TestNotNull(*Path, Wave)) TestTrue(*Path, Wave->IsLooping() && Wave->NumChannels == 1);
	}
	for (FName Name : {ApproachBed, CombatBed, VictoryCue, DefeatCue})
	{
		const FString Path = AudioPath(Name);
		const auto* Wave = LoadObject<USoundWave>(nullptr, *Path);
		if (TestNotNull(*Path, Wave)) TestTrue(*Path, Wave->GetDuration() > 0.f);
	}
	TSet<FName> Seen;
	for (int32 Index = 0; Index < static_cast<int32>(EAesirAudioCue::Count); ++Index)
	{
		const auto* Cue = EncounterSounds().Find(static_cast<EAesirAudioCue>(Index));
		if (!TestNotNull(TEXT("Audio event mapped"), Cue)) continue;
		TestTrue(TEXT("Event has playable variants"), Cue->Gain > 0.f && Cue->Gain <= 1.f && !Cue->Variants.IsEmpty());
		for (FName Name : Cue->Variants)
		{
			const FString Path = AudioPath(Name);
			TestFalse(*Path, Seen.Contains(Name));
			Seen.Add(Name);
			auto* Wave = LoadObject<USoundWave>(nullptr, *Path);
			if (!TestNotNull(*Path, Wave)) continue;
			TestEqual(*Path, Wave->NumChannels, 1);
			TestTrue(*Path, Wave->GetDuration() > 0.f && Wave->GetDuration() < 5.f && !Wave->IsLooping());
		}
	}
	return true;
}
#endif
