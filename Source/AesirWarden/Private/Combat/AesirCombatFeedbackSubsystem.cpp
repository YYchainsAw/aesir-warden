// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Combat/AesirCombatFeedbackSubsystem.h"

#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "Components/PointLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Tags/AesirGameplayTags.h"


namespace
{
	constexpr int32 MaxCachedFlashLights = 4;

	TAutoConsoleVariable<float> CVarAesirImpactShake(
		TEXT("aesir.Combat.ImpactShake"), 1.0f,
		TEXT("Combat camera shake multiplier (0 disables, 1 default, 2 maximum)."));

	void ConfigureCombatShakePattern(
		UAesirCombatCameraShakePattern* Pattern,
		float Duration,
		float Pitch,
		float Yaw,
		float Roll,
		float Location,
		float Frequency)
	{
		if (!Pattern)
		{
			return;
		}
		Pattern->Duration = Duration;
		Pattern->PitchAmplitude = Pitch;
		Pattern->YawAmplitude = Yaw;
		Pattern->RollAmplitude = Roll;
		Pattern->LocationAmplitude = Location;
		Pattern->Frequency = Frequency;
	}
}

void UAesirCombatCameraShakePattern::GetShakePatternInfoImpl(FCameraShakeInfo& OutInfo) const
{
	OutInfo.Duration = FCameraShakeDuration(Duration);
	OutInfo.BlendIn = 0.0f;
	OutInfo.BlendOut = Duration * 0.55f;
}

void UAesirCombatCameraShakePattern::StartShakePatternImpl(const FCameraShakePatternStartParams& Params)
{
	ElapsedTime = 0.0f;
	ActiveDuration = Params.bOverrideDuration ? FMath::Max(Params.DurationOverride, 0.01f) : FMath::Max(Duration, 0.01f);
	bActive = true;
}

void UAesirCombatCameraShakePattern::UpdateShakePatternImpl(
	const FCameraShakePatternUpdateParams& Params, FCameraShakePatternUpdateResult& OutResult)
{
	if (!bActive)
	{
		return;
	}

	ElapsedTime += Params.DeltaTime;
	if (ElapsedTime >= ActiveDuration)
	{
		bActive = false;
		return;
	}

	const float Progress = FMath::Clamp(ElapsedTime / ActiveDuration, 0.0f, 1.0f);
	const float Decay = FMath::Pow(1.0f - Progress, 2.0f);
	const float Omega = Frequency;
	const float WaveA = FMath::Sin(ElapsedTime * Omega);
	const float WaveB = FMath::Cos(ElapsedTime * Omega * 1.37f);
	const float WaveC = FMath::Sin(ElapsedTime * Omega * 0.73f);

	// Push in on contact and ease back without changing the gameplay camera or lock-on.
	OutResult.FOV = -FOVPull * Decay;
	OutResult.Rotation = FRotator(
		PitchAmplitude * WaveA * Decay,
		YawAmplitude * WaveB * Decay,
		RollAmplitude * WaveC * Decay);
	OutResult.Location = FVector(
		LocationAmplitude * 0.5f * WaveB * Decay,
		LocationAmplitude * WaveA * Decay,
		LocationAmplitude * 0.65f * WaveC * Decay);
}

bool UAesirCombatCameraShakePattern::IsFinishedImpl() const
{
	return !bActive;
}

void UAesirCombatCameraShakePattern::StopShakePatternImpl(const FCameraShakePatternStopParams& Params)
{
	bActive = false;
}

UAesirLightHitCameraShake::UAesirLightHitCameraShake(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	bSingleInstance = true;
	UAesirCombatCameraShakePattern* Pattern =
		CreateDefaultSubobject<UAesirCombatCameraShakePattern>(TEXT("LightHitShakePattern"));
	ConfigureCombatShakePattern(Pattern, 0.12f, 0.85f, 0.42f, 0.16f, 2.2f, 38.0f);
	SetRootShakePattern(Pattern);
}

UAesirHeavyHitCameraShake::UAesirHeavyHitCameraShake(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	bSingleInstance = true;
	UAesirCombatCameraShakePattern* Pattern =
		CreateDefaultSubobject<UAesirCombatCameraShakePattern>(TEXT("HeavyHitShakePattern"));
	ConfigureCombatShakePattern(Pattern, 0.22f, 2.4f, 1.1f, 0.45f, 6.5f, 29.0f);
	Pattern->FOVPull = 1.65f;
	SetRootShakePattern(Pattern);
}

UAesirPerfectGuardCameraShake::UAesirPerfectGuardCameraShake(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	bSingleInstance = false;
	UAesirCombatCameraShakePattern* Pattern =
		CreateDefaultSubobject<UAesirCombatCameraShakePattern>(TEXT("PerfectGuardShakePattern"));
	ConfigureCombatShakePattern(Pattern, 0.18f, 1.5f, 1.1f, 0.9f, 4.0f, 44.0f);
	SetRootShakePattern(Pattern);
}

void UAesirCombatFeedbackSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld())
	{
		FTimerManager& TimerManager = World->GetTimerManager();
		for (TPair<TWeakObjectPtr<AActor>, FTimerHandle>& Entry : ActiveHitStopTimers)
		{
			TimerManager.ClearTimer(Entry.Value);
			if (AActor* Actor = Entry.Key.Get())
			{
				Actor->CustomTimeDilation = 1.0f;
			}
		}
		for (TPair<TWeakObjectPtr<UPointLightComponent>, FTimerHandle>& Entry : ActiveFlashTimers)
		{
			TimerManager.ClearTimer(Entry.Value);
		}
	}

	ActiveHitStopTimers.Reset();
	ActiveFlashTimers.Reset();
	CachedFlashLights.Reset();

	if (AActor* Host = FlashHostActor.Get())
	{
		Host->Destroy();
	}
	FlashHostActor.Reset();

	Super::Deinitialize();
}

void UAesirCombatFeedbackSubsystem::TriggerCombatImpact(const FAesirCombatImpactEvent& Event)
{
	AActor* Attacker = Event.Attacker.Get();
	AActor* Target = Event.Target.Get();
	FVector FlashLocation = Event.ImpactLocation;
	if (FlashLocation.IsNearlyZero() && IsValid(Target))
	{
		FlashLocation = Target->GetActorLocation() + FVector(0.0f, 0.0f, 85.0f);
	}

	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown)
	{
		return;
	}
	UAesirCombatVFXSubsystem* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>();
	UAesirEncounterAudioSubsystem* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>();

	const bool bPlayerAttacked = IsPlayerActor(Attacker);
	const bool bPlayerDefended = IsPlayerActor(Target);
	if (Audio && bPlayerDefended && Event.Damage > 0.f &&
		(Event.ImpactType == EAesirCombatImpactType::NormalHit ||
		 Event.ImpactType == EAesirCombatImpactType::HeavyHit ||
		 Event.ImpactType == EAesirCombatImpactType::UnblockableHit))
	{
		const auto* Health = Target ? Target->FindComponentByClass<UAesirHealthComponent>() : nullptr;
		if (!Health || !Health->IsDead()) Audio->PlayCue(EAesirAudioCue::ArmorHit, FlashLocation);
	}
	const bool bPerfectGuard = Event.ImpactType == EAesirCombatImpactType::PerfectGuard;
	if (VFX && (bPerfectGuard || Event.ImpactType == EAesirCombatImpactType::Blocked)
		&& (bPlayerAttacked || bPlayerDefended) && IsValid(Target))
	{
		FVector GuardLocation = FlashLocation;
		if (const ACharacter* Defender = Cast<ACharacter>(Target); Defender && bPlayerDefended)
		{
			static const FName ShieldOuter(TEXT("shield_outer"));
			if (const USkeletalMeshComponent* Mesh = Defender->GetMesh(); Mesh && Mesh->DoesSocketExist(ShieldOuter))
			{
				GuardLocation = Mesh->GetSocketLocation(ShieldOuter);
			}
		}
		const FVector FacingAttack = IsValid(Attacker)
			? (Attacker->GetActorLocation() - GuardLocation).GetSafeNormal() : FVector::ZeroVector;
		const FVector GuardNormal = FacingAttack.IsNearlyZero() ? Event.ImpactNormal : FacingAttack;
		VFX->SpawnGuardImpact(GuardLocation, GuardNormal, bPerfectGuard);
		if (bPerfectGuard) FlashLocation = GuardLocation;
	}
	const bool bHeavyHit = Event.ImpactType == EAesirCombatImpactType::HeavyHit ||
		Event.ImpactType == EAesirCombatImpactType::Execution;
	if (VFX && bPlayerAttacked && Event.Damage > 0.0f &&
		(bHeavyHit || Event.ImpactType == EAesirCombatImpactType::NormalHit))
	{
		VFX->SpawnPlayerWeaponHit(FlashLocation, Event.ImpactNormal, bHeavyHit);
	}

	switch (Event.ImpactType)
	{
	case EAesirCombatImpactType::CounterHit:
		if (VFX) VFX->SpawnPlayerWeaponHit(FlashLocation, Event.ImpactNormal, true);
		if (Audio) Audio->PlayCounterHit(FlashLocation);
		ApplyActorHitStop(Attacker, 0.12f, 0.075f);
		ApplyActorHitStop(Target, 0.10f, 0.09f);
		SpawnImpactFlash(FlashLocation, FLinearColor(1.f, .51f, .15f), 13000.f, 340.f, .10f);
		UE_LOG(LogTemp, Verbose, TEXT("COUNTER_IMPACT damage=%.1f"), Event.Damage);
		break;

	case EAesirCombatImpactType::PerfectEvade:
		if (Audio && bPlayerDefended) Audio->PlayCue(EAesirAudioCue::EvadePerfect, FlashLocation);
		// Do not freeze the player mid-dodge or cancel the enemy's swing.
		SpawnImpactFlash(FlashLocation, FLinearColor(0.28f, 0.83f, 1.0f), 6200.0f, 300.0f, 0.10f);
		break;

	case EAesirCombatImpactType::Execution:
		ApplyActorHitStop(Attacker, 0.10f, 0.10f);
		SpawnImpactFlash(FlashLocation, FLinearColor(1.0f, 0.52f, 0.18f), 18000.0f, 420.0f, 0.13f);
		break;

	case EAesirCombatImpactType::CompanionBasicHit:
		SpawnImpactFlash(FlashLocation, FLinearColor(0.30f, 0.66f, 1.0f), 5200.0f, 240.0f, 0.085f);
		return;

	case EAesirCombatImpactType::CompanionExplosionHit:
		if (VFX && Event.Damage > 0.0f)
		{
			VFX->SpawnAliceExplosion(FlashLocation);
		}
		SpawnImpactFlash(FlashLocation, FLinearColor(0.60f, 0.38f, 1.0f), 11500.0f, 420.0f, 0.14f);
		return;

	case EAesirCombatImpactType::PerfectGuard:
		if (Audio && (bPlayerAttacked || bPlayerDefended))
		{
			Audio->PlayPerfectGuard(FlashLocation);
		}
		ApplyActorHitStop(Attacker, 0.08f, 0.085f);
		ApplyActorHitStop(Target, 0.15f, 0.07f);
		SpawnImpactFlash(FlashLocation, FLinearColor(0.48f, 0.86f, 1.f), 15500.f, 320.f, .105f);
		break;

	case EAesirCombatImpactType::GuardBroken:
		if (Audio && (bPlayerAttacked || bPlayerDefended))
		{
			Audio->PlayGuardContact(FlashLocation, true);
		}
		ApplyActorHitStop(Attacker, 0.12f, 0.09f);
		ApplyActorHitStop(Target, 0.08f, 0.10f);
		SpawnImpactFlash(FlashLocation, FLinearColor(1.0f, 0.22f, 0.15f), 16000.0f, 400.0f, 0.14f);
		break;

	case EAesirCombatImpactType::PoiseBroken:
		if (VFX && IsValid(Target))
		{
			VFX->SpawnPoiseBreak(Target, FlashLocation);
		}
		if (Audio && IsValid(Target))
		{
			Audio->PlayPoiseBreak(FlashLocation);
		}
		ApplyActorHitStop(Target, 0.08f, 0.11f);
		SpawnImpactFlash(FlashLocation, FLinearColor(1.0f, 0.80f, 0.22f), 18000.0f, 480.0f, 0.16f);
		break;

	case EAesirCombatImpactType::UnblockableHit:
		ApplyActorHitStop(Attacker, 0.12f, 0.075f);
		ApplyActorHitStop(Target, 0.12f, 0.075f);
		SpawnImpactFlash(FlashLocation, FLinearColor(1.0f, 0.18f, 0.10f), 15000.0f, 420.0f, 0.12f);
		break;

	case EAesirCombatImpactType::HeavyHit:
		ApplyActorHitStop(Attacker, 0.14f, bPlayerAttacked ? 0.072f : 0.065f);
		ApplyActorHitStop(Target, 0.14f, 0.065f);
		SpawnImpactFlash(FlashLocation, FLinearColor(1.0f, 0.72f, 0.38f), 10000.0f, 320.0f, 0.09f);
		break;

	case EAesirCombatImpactType::Blocked:
		if (Audio && (bPlayerAttacked || bPlayerDefended))
		{
			Audio->PlayGuardContact(FlashLocation, false);
		}
		ApplyActorHitStop(Attacker, 0.25f, 0.04f);
		SpawnImpactFlash(FlashLocation, FLinearColor(0.75f, 0.88f, 1.0f), 7500.0f, 260.0f, 0.08f);
		break;

	case EAesirCombatImpactType::NormalHit:
	default:
		ApplyActorHitStop(Attacker, 0.22f, bPlayerAttacked ? 0.033f : 0.04f);
		ApplyActorHitStop(Target, 0.22f, 0.04f);
		SpawnImpactFlash(FlashLocation, FLinearColor(1.0f, 0.82f, 0.55f), 6500.0f, 240.0f, 0.07f);
		break;
	}

	PlayPlayerImpactShake(Event);
	// Preserve the companion's speech pacing while VFX and the bars carry combat feedback.
	float QuietTime = 0.f;
	switch (Event.ImpactType)
	{
	case EAesirCombatImpactType::PerfectEvade: QuietTime = bPlayerDefended ? 1.25f : 0.f; break;
	case EAesirCombatImpactType::Execution: QuietTime = 1.f; break;
	case EAesirCombatImpactType::PerfectGuard:
		if (bPlayerDefended || bPlayerAttacked)
		{
			const auto* Player = Cast<AAesirPlayerCharacter>(Target);
			QuietTime = Player && Player->HasGuardCounterWindow() ? 1.f : .85f;
		}
		break;
	case EAesirCombatImpactType::GuardBroken: QuietTime = bPlayerDefended ? 1.1f : 0.f; break;
	case EAesirCombatImpactType::PoiseBroken: QuietTime = 1.2f; break;
	case EAesirCombatImpactType::Blocked: QuietTime = bPlayerDefended ? .55f : 0.f; break;
	default: break;
	}
	if (Event.Damage > 0.f && UAesirCombatComponent::IsExecutionTarget(Target)) QuietTime = 2.2f;
	if (QuietTime > 0.f) OnCombatReaction.Broadcast(QuietTime);
}

void UAesirCombatFeedbackSubsystem::TriggerExecutionContact(AActor* Player, AActor* Target, const FVector& Location)
{
	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || !IsPlayerActor(Player) || !IsValid(Target))
		return;

	// The lethal hit is already resolved. Never apply hit stop to just one
	// participant here, or repeat combat callouts during the paired animation.
	if (auto* Audio = World->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->PlayCue(EAesirAudioCue::FinisherThrust, Location);
	if (auto* VFX = World->GetSubsystem<UAesirCombatVFXSubsystem>())
		VFX->SpawnPlayerWeaponHit(Location, (Player->GetActorLocation() - Location).GetSafeNormal(), true);
	SpawnImpactFlash(Location, FLinearColor(1.f, 0.56f, 0.24f), 14000.f, 340.f, 0.09f);

	FAesirCombatImpactEvent Contact;
	Contact.Attacker = Player;
	Contact.Target = Target;
	Contact.ImpactType = EAesirCombatImpactType::Execution;
	PlayPlayerImpactShake(Contact);
}

void UAesirCombatFeedbackSubsystem::TriggerPoiseBreakFeedback(AActor* BrokenActor, AActor* Instigator)
{
	if (!IsValid(BrokenActor))
	{
		return;
	}

	FAesirCombatImpactEvent Event;
	Event.ImpactType = EAesirCombatImpactType::PoiseBroken;
	Event.Attacker = Instigator;
	Event.Target = BrokenActor;
	Event.ImpactLocation = BrokenActor->GetActorLocation() + FVector(0.0f, 0.0f, 90.0f);
	TriggerCombatImpact(Event);
}

void UAesirCombatFeedbackSubsystem::ClearActorHitStop(AActor* Actor)
{
	if (!Actor)
	{
		return;
	}

	const TWeakObjectPtr<AActor> Key(Actor);
	if (FTimerHandle* ExistingHandle = ActiveHitStopTimers.Find(Key))
	{
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().ClearTimer(*ExistingHandle);
		}
		ActiveHitStopTimers.Remove(Key);
	}

	if (IsValid(Actor))
	{
		Actor->CustomTimeDilation = 1.0f;
	}
}

void UAesirCombatFeedbackSubsystem::ApplyActorHitStop(AActor* Actor, float TimeDilation, float RealDurationSeconds)
{
	UWorld* World = GetWorld();
	if (!World || !IsValid(Actor) || Actor->IsActorBeingDestroyed() || RealDurationSeconds <= 0.0f)
	{
		return;
	}

	if (const UAbilitySystemComponent* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Actor))
	{
		if (ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Dead))
		{
			return;
		}
	}

	const TWeakObjectPtr<AActor> Key(Actor);
	if (FTimerHandle* ExistingHandle = ActiveHitStopTimers.Find(Key))
	{
		World->GetTimerManager().ClearTimer(*ExistingHandle);
	}

	Actor->CustomTimeDilation = FMath::Clamp(TimeDilation, 0.02f, 1.0f);

	FTimerHandle& Handle = ActiveHitStopTimers.FindOrAdd(Key);
	const TWeakObjectPtr<UAesirCombatFeedbackSubsystem> WeakSelf(this);
	World->GetTimerManager().SetTimer(
		Handle,
		[WeakSelf, Key]()
		{
			if (UAesirCombatFeedbackSubsystem* Self = WeakSelf.Get())
			{
				Self->RestoreActorHitStop(Key);
			}
		},
		RealDurationSeconds,
		false);
}

void UAesirCombatFeedbackSubsystem::RestoreActorHitStop(TWeakObjectPtr<AActor> WeakActor)
{
	ActiveHitStopTimers.Remove(WeakActor);
	if (AActor* Actor = WeakActor.Get(); IsValid(Actor))
	{
		Actor->CustomTimeDilation = 1.0f;
	}
}

void UAesirCombatFeedbackSubsystem::PlayPlayerImpactShake(const FAesirCombatImpactEvent& Event)
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	APawn* PlayerPawn = PC ? PC->GetPawn() : nullptr;
	if (!IsValid(PC) || !IsValid(PlayerPawn))
	{
		return;
	}

	const bool bInvolvesPlayer = IsPlayerActor(Event.Attacker.Get()) || IsPlayerActor(Event.Target.Get());
	const bool bNearbyPoiseBreak = Event.ImpactType == EAesirCombatImpactType::PoiseBroken &&
		IsValid(Event.Target.Get()) &&
		FVector::DistSquared(PlayerPawn->GetActorLocation(), Event.Target->GetActorLocation()) <= FMath::Square(2500.0f);
	if (!bInvolvesPlayer && !bNearbyPoiseBreak)
	{
		return;
	}

	TSubclassOf<UCameraShakeBase> ShakeClass = UAesirLightHitCameraShake::StaticClass();
	float Scale = 1.0f;

	switch (Event.ImpactType)
	{
	case EAesirCombatImpactType::PerfectEvade:
		ShakeClass = UAesirLightHitCameraShake::StaticClass();
		Scale = 0.50f;
		break;

	case EAesirCombatImpactType::Execution:
		ShakeClass = UAesirHeavyHitCameraShake::StaticClass();
		Scale = 1.35f;
		break;

	case EAesirCombatImpactType::PerfectGuard:
		ShakeClass = UAesirPerfectGuardCameraShake::StaticClass();
		Scale = 1.0f;
		break;

	case EAesirCombatImpactType::GuardBroken:
	case EAesirCombatImpactType::PoiseBroken:
		ShakeClass = UAesirHeavyHitCameraShake::StaticClass();
		Scale = 1.25f;
		break;

	case EAesirCombatImpactType::UnblockableHit:
		ShakeClass = UAesirHeavyHitCameraShake::StaticClass();
		Scale = 1.15f;
		break;

	case EAesirCombatImpactType::CounterHit:
		ShakeClass = UAesirHeavyHitCameraShake::StaticClass();
		Scale = 1.1f;
		break;

	case EAesirCombatImpactType::HeavyHit:
		ShakeClass = UAesirHeavyHitCameraShake::StaticClass();
		Scale = 0.95f;
		break;

	case EAesirCombatImpactType::Blocked:
		ShakeClass = UAesirLightHitCameraShake::StaticClass();
		Scale = 0.7f;
		break;

	case EAesirCombatImpactType::NormalHit:
	default:
		ShakeClass = UAesirLightHitCameraShake::StaticClass();
		Scale = 0.9f;
		break;
	}

	Scale *= FMath::Clamp(CVarAesirImpactShake.GetValueOnGameThread(), 0.0f, 2.0f);
	if (Scale > 0.0f)
	{
		PC->ClientStartCameraShake(ShakeClass, Scale);
	}
}

void UAesirCombatFeedbackSubsystem::TriggerStormFlash(const FVector& Location, float Strength)
{
	SpawnImpactFlash(Location + FVector(0, 0, 95), FLinearColor(.18f, .57f, 1.f),
		16500.f * Strength * ULocalLightComponent::GetUnitsConversionFactor(ELightUnits::Candelas, ELightUnits::Unitless),
		480.f * Strength, .16f);
}

void UAesirCombatFeedbackSubsystem::SpawnImpactFlash(
	const FVector& Location, const FLinearColor& Color, float Intensity, float Radius, float Duration)
{
	UWorld* World = GetWorld();
	if (!World || !FApp::CanEverRender() || Location.IsNearlyZero() || Duration <= 0.0f)
	{
		return;
	}

	AActor* Host = FlashHostActor.Get();
	if (!IsValid(Host))
	{
		CachedFlashLights.Reset();
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Host = World->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (!IsValid(Host))
		{
			return;
		}
		USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("CombatFeedbackFlashRoot"));
		Root->RegisterComponent();
		Host->SetRootComponent(Root);
		FlashHostActor = Host;
	}

	UPointLightComponent* Light = nullptr;
	while (!Light && !CachedFlashLights.IsEmpty())
	{
		Light = CachedFlashLights.Pop(EAllowShrinking::No).Get();
	}
	if (!Light)
	{
		Light = NewObject<UPointLightComponent>(Host);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetCastShadows(false);
	}
	Light->SetIntensity(Intensity);
	Light->SetAttenuationRadius(Radius);
	Light->SetLightColor(Color);
	Light->SetWorldLocation(Location);
	Light->SetVisibility(true);
	if (!Light->IsRegistered())
	{
		Light->RegisterComponent();
	}

	const TWeakObjectPtr<UPointLightComponent> WeakLight(Light);
	FTimerHandle& Handle = ActiveFlashTimers.Add(WeakLight);
	World->GetTimerManager().SetTimer(
		Handle,
		FTimerDelegate::CreateUObject(this, &UAesirCombatFeedbackSubsystem::ReleaseFlashLight, WeakLight),
		Duration,
		false);
}

void UAesirCombatFeedbackSubsystem::ReleaseFlashLight(TWeakObjectPtr<UPointLightComponent> WeakLight)
{
	if (ActiveFlashTimers.Remove(WeakLight) == 0)
	{
		return;
	}

	UPointLightComponent* Light = WeakLight.Get();
	if (!Light)
	{
		return;
	}
	if (Light->GetOwner() == FlashHostActor.Get() && CachedFlashLights.Num() < MaxCachedFlashLights)
	{
		Light->SetVisibility(false);
		CachedFlashLights.Add(WeakLight);
	}
	else
	{
		Light->DestroyComponent();
	}
}

bool UAesirCombatFeedbackSubsystem::IsPlayerActor(const AActor* Actor) const
{
	const UWorld* World = GetWorld();
	const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	return IsValid(Actor) && PC && Actor == PC->GetPawn();
}
