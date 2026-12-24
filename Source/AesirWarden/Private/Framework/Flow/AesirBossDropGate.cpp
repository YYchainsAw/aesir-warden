// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirBossDropGate.h"

#include "AesirWarden.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequenceBase.h"
#include "Camera/CameraActor.h"
#include "Components/AudioComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundWaveProcedural.h"
#include "Camera/CameraComponent.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "Components/PointLightComponent.h"
#include "Framework/Flow/AesirBossReveal.h"
#include "HAL/IConsoleManager.h"
#include "Camera/PlayerCameraManager.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "NavigationSystem.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Tags/AesirGameplayTags.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
constexpr double DescentDuration = 4.2;
constexpr double DarkenAt = 3.2;
constexpr float DropSpeed = 50.0f;
constexpr float FadeOutSeconds = 0.22f;
constexpr float FadeInSeconds = 0.35f;
constexpr float StreamTimeoutSeconds = 10.0f;
ACharacter* FindLivingAlice(UWorld* World)
{
	for (TActorIterator<AAesirCompanionCharacter> It(World); It; ++It)
	{
		if (It->GetCompanionId() == TEXT("companion.alice"))
		{
			const UAesirHealthComponent* Health = It->FindComponentByClass<UAesirHealthComponent>();
			if (Health && !Health->IsDead()) return *It;
		}
	}
	return nullptr;
}

UAesirHealthComponent* FindHealth(const AActor* Actor)
{
	return IsValid(Actor) ? Actor->FindComponentByClass<UAesirHealthComponent>() : nullptr;
}

bool IsAlive(const AActor* Actor)
{
	const UAesirHealthComponent* Health = FindHealth(Actor);
	return IsValid(Health) && !Health->IsDead();
}
}

AAesirBossDropGate::AAesirBossDropGate()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.04f;
#if WITH_EDITOR
	SetIsSpatiallyLoaded(false);
#endif

	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("DropTrigger"));
	SetRootComponent(Trigger);
	Trigger->InitBoxExtent(TriggerHalfExtents);
	Trigger->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Trigger->SetCollisionResponseToAllChannels(ECR_Ignore);
	Trigger->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Trigger->SetGenerateOverlapEvents(true);
	Trigger->SetCanEverAffectNavigation(false);

	static ConstructorHelpers::FObjectFinder<UAnimSequenceBase> Recall(
		TEXT("/Game/ThirdParty/Epic/ParagonKwang/Characters/Heroes/Kwang/Animations/Recall.Recall"));
	IntroAnimation = Recall.Object;
}

void AAesirBossDropGate::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	Trigger->SetBoxExtent(TriggerHalfExtents.ComponentMax(FVector(1.0)), false);
}

bool AAesirBossDropGate::IsConfigured() const
{
	return IntroAnimation && !PlayerArrival.IsNull() && !AliceArrival.IsNull() && !ReturnPoint.IsNull();
}

void AAesirBossDropGate::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (Stage == ETransferStage::WaitingForDrop)
	{
		DetectDrop();
	}
	else if (Stage == ETransferStage::StreamingArena || Stage == ETransferStage::PlayingIntro)
	{
		AdvanceTransfer();
	}
}

void AAesirBossDropGate::DetectDrop()
{
	UWorld* World = GetWorld();
	if (!IsConfigured() || !World || !World->IsGameWorld())
	{
		return;
	}

	APlayerController* Controller = World->GetFirstPlayerController();
	ACharacter* Player = Controller ? Cast<ACharacter>(Controller->GetPawn()) : nullptr;
	if (!IsValid(Player) || !Controller->IsLocalPlayerController() || !Player->GetCharacterMovement()->IsFalling() ||
		Player->GetVelocity().Z >= -DropSpeed || !Trigger->IsOverlappingComponent(Player->GetCapsuleComponent()) || !IsAlive(Player))
	{
		return;
	}

	AAesirLevelFlowDirector* Flow = nullptr;
	for (TActorIterator<AAesirLevelFlowDirector> It(World); It; ++It)
	{
		if (It->GetFlowState() == EAesirLevelFlowState::Exploration)
		{
			Flow = *It;
			break;
		}
	}
	if (!Flow)
	{
		return;
	}

	const AAesirCombatTutorial* Tutorial = RequiredTutorial.Get();
	if (!RequiredTutorial.IsNull() && (!IsValid(Tutorial) || !Tutorial->IsComplete()))
	{
		if (ReturnToCliff(*Player))
		{
			if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
			{
				Feedback->OnCombatCallout.Broadcast(
					NSLOCTEXT("AesirBossDropGate", "CompleteTutorialFirst", "先完成前方的战斗教学"),
					FLinearColor(1.0f, 0.84f, 0.58f), 3.0f);
			}
		}
		return;
	}

	if (!BeginTransfer(*Flow, *Controller, *Player, false) && ReturnToCliff(*Player))
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Boss drop gate %s could not start transfer."), *GetName());
	}
}

bool AAesirBossDropGate::IsRetryReady() const
{
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	const auto* Boss = Mode ? Cast<AAesirEnemyCharacter>(Mode->GetMatchBoss()) : nullptr;
	const ACharacter* Alice = FindLivingAlice(GetWorld());
	return Stage == ETransferStage::WaitingForDrop && IsAlive(Boss) && Boss->GetController() &&
		PlayerArrival.IsValid() && AliceArrival.IsValid() && Alice && Alice->GetController();
}

bool AAesirBossDropGate::BeginTransfer(AAesirLevelFlowDirector& Flow, APlayerController& LocalController,
	ACharacter& LocalPlayer, bool bRetry)
{
	UWorld* World = GetWorld();
	auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	auto* Boss = Mode ? Cast<AAesirEnemyCharacter>(Mode->GetMatchBoss()) : nullptr;
	ACharacter* Alice = FindLivingAlice(World);
	if (Stage != ETransferStage::WaitingForDrop || !Mode || Mode->GetMatchResult() != EAesirMatchResult::None ||
		!IsAlive(Boss) || !IsAlive(&LocalPlayer) || !PlayerArrival.IsValid() || !AliceArrival.IsValid() ||
		(bRetry ? !Alice : !ReturnPoint.IsValid()) || !Flow.BeginBossIntro(*this))
	{
		return false;
	}

	bFastRetry = bRetry;
	ACharacter* Player = &LocalPlayer;
	PlayerBeforeTransfer = Player->GetActorTransform();
	ViewBeforeTransfer = LocalController.GetControlRotation();
	ActiveFlow = &Flow;
	ActiveController = &LocalController;
	ActivePlayer = Player;
	ActiveAlice = Alice;
	ActiveBoss = Boss;
	Stage = ETransferStage::StreamingArena;
	StageStartedAt = World->GetTimeSeconds();

	UAesirHealthComponent* PlayerHealth = FindHealth(Player);
	UAesirHealthComponent* BossHealth = FindHealth(Boss);
	bPlayerInitiallyInvulnerable = PlayerHealth->IsInvulnerable();
	bBossInitiallyInvulnerable = BossHealth->IsInvulnerable();
	PlayerHealth->SetInvulnerable(true);
	BossHealth->SetInvulnerable(true);
	ProtectedPlayerAbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player);
	ProtectedBossAbilitySystem = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Boss);
	for (UAbilitySystemComponent* AbilitySystem : {ProtectedPlayerAbilitySystem.Get(), ProtectedBossAbilitySystem.Get()})
	{
		if (AbilitySystem)
		{
			AbilitySystem->AddLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
		}
	}
	for (AActor* Actor : {static_cast<AActor*>(Player), static_cast<AActor*>(Boss)})
	{
		if (UAesirCombatComponent* Combat = Actor->FindComponentByClass<UAesirCombatComponent>())
		{
			Combat->CancelAttack();
		}
	}

	if (!bFastRetry && LocalController.PlayerCameraManager)
		StartDescent(*Player, LocalController);
	if (!bDescending)
	{
		Player->GetCharacterMovement()->StopMovementImmediately();
		Player->GetCharacterMovement()->DisableMovement();
		ApplyPlayerFade(bFastRetry ? 1.0f : 0.0f, 1.0f, FadeOutSeconds, true);
	}

	if (World->GetWorldPartition())
	{
		AActor* Destination = PlayerArrival.Get();
		auto* Source = NewObject<UWorldPartitionStreamingSourceComponent>(Destination, NAME_None, RF_Transient);
		Source->Priority = EStreamingSourcePriority::High;
		Source->RegisterComponent();
		Source->EnableStreamingSource();
		ArenaStreamingSource = Source;
	}

	UE_LOG(LogAesirWarden, Display, TEXT("Boss drop triggered: gate=%s player=%s boss=%s"), *GetName(), *Player->GetName(), *Boss->GetName());
	return true;
}

void AAesirBossDropGate::StartDescent(ACharacter& Player, APlayerController& Controller)
{
	const auto& View = Controller.PlayerCameraManager->GetCameraCacheView();
	EyeAtEdge = View.Location;
	LookAtEdge = View.Rotation;
	EdgeFOV = View.FOV;

	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto* Camera = GetWorld()->SpawnActor<ACameraActor>(EyeAtEdge, LookAtEdge, Params);
	if (!Camera) return;
	DescentCamera = Camera;
	Camera->GetCameraComponent()->SetConstraintAspectRatio(false);
	Camera->GetCameraComponent()->SetFieldOfView(EdgeFOV);
	Controller.SetViewTarget(Camera);

	// Keep MOVE_Falling for the player's descending pose while the shot controls travel.
	auto* Movement = Player.GetCharacterMovement();
	bMovementTickWasEnabled = Movement->IsComponentTickEnabled();
	Movement->SetComponentTickEnabled(false);
	bDescending = true;
	SetActorTickInterval(0.f);

	if (GetWorld()->GetAudioDeviceRaw())
	{
		// Two bands of filtered noise swell then die away with the camera fade.
		constexpr int32 Rate = 24000;
		auto* Wave = NewObject<USoundWaveProcedural>(this);
		Wave->SetSampleRate(Rate);
		Wave->NumChannels = 1;
		Wave->Duration = float(DescentDuration);
		TArray<int16> Samples;
		Samples.SetNumUninitialized(int32(DescentDuration * Rate));
		FRandomStream Random(487);
		float Low = 0.f, Mid = 0.f;
		for (int32 I = 0; I < Samples.Num(); ++I)
		{
			const float T = float(I) / Rate;
			const float Noise = Random.FRandRange(-1.f, 1.f);
			Low += .022f * (Noise - Low);
			Mid += .16f * (Noise - Mid);
			const float Envelope = FMath::SmoothStep(0.f, 2.7f, T) * (1.f - FMath::SmoothStep(3.f, 4.1f, T));
			Samples[I] = int16(Envelope * (Low * 15000.f + Mid * 2800.f));
		}
		Wave->QueueAudio(reinterpret_cast<const uint8*>(Samples.GetData()), Samples.Num() * sizeof(int16));
		DescentWind = UGameplayStatics::SpawnSound2D(this, Wave);
	}
}

void AAesirBossDropGate::UpdateDescent(ACharacter& Player, double Elapsed)
{
	auto* Camera = DescentCamera.Get();
	auto* PC = ActiveController.Get();
	if (!Camera || !PC || !PC->PlayerCameraManager || !ReturnPoint.IsValid())
	{
		EndTransfer(false);
		return;
	}

	const FVector Start = PlayerBeforeTransfer.GetLocation();
	const FVector Forward = (GetActorLocation() - ReturnPoint->GetActorLocation()).GetSafeNormal2D();
	const double T = FMath::Clamp(Elapsed / DescentDuration, 0., 1.);
	const FVector Position = Start + Forward * (175. * (2. - T) * T) - FVector::UpVector * (760. * T * (.6 + .4*T));
	Player.SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);

	const FVector EndEye = GetActorLocation() - Forward * 80. + FVector::UpVector * 745.;
	const double Ease = FMath::SmoothStep(0., 2.65, Elapsed);
	const double Turn = FMath::SmoothStep(.12, 2.42, Elapsed);
	const FVector Eye = FMath::Lerp(EyeAtEdge, EndEye, Ease);
	const FRotator Target(-75., Forward.Rotation().Yaw, 0.);
	FRotator Look = FQuat::Slerp(LookAtEdge.Quaternion(), Target.Quaternion(), Turn).Rotator();
	const auto* Shake = IConsoleManager::Get().FindConsoleVariable(TEXT("aesir.Combat.ImpactShake"));
	const double Motion = Shake ? FMath::Clamp(Shake->GetFloat(), 0.f, 1.f) : 1.;
	Look.Pitch += .15 * Motion * FMath::Sin(Elapsed * 9.) * FMath::Sin(T * UE_PI);
	Camera->SetActorLocationAndRotation(Eye, Look);
	Camera->GetCameraComponent()->SetFieldOfView(FMath::Lerp(EdgeFOV, 77.f, float(Ease)));
	const float Black = FMath::SmoothStep(DarkenAt, DescentDuration, Elapsed);
	PC->PlayerCameraManager->SetManualCameraFade(Black, FLinearColor::Black, false);
	if (Elapsed < DescentDuration) return;

	UE_LOG(LogAesirWarden, Display, TEXT("CLIFF_DESCENT: distance=%.0f pitch=%.1f duration=%.2f"),
		Start.Z - Player.GetActorLocation().Z, Look.Pitch, Elapsed);
	ReleaseDescent();
	Player.GetCharacterMovement()->StopMovementImmediately();
	Player.GetCharacterMovement()->DisableMovement();
	StageStartedAt = GetWorld()->GetTimeSeconds();
}

void AAesirBossDropGate::ReleaseDescent()
{
	if (!bDescending) return;
	bDescending = false;
	if (auto* Player = ActivePlayer.Get())
		Player->GetCharacterMovement()->SetComponentTickEnabled(bMovementTickWasEnabled);
	if (auto* Sound = DescentWind.Get()) Sound->Stop();
	DescentWind.Reset();
	if (auto* Camera = DescentCamera.Get()) Camera->Destroy();
	DescentCamera.Reset();
}

void AAesirBossDropGate::AdvanceTransfer()
{
	AAesirLevelFlowDirector* Flow = ActiveFlow.Get();
	ACharacter* Player = ActivePlayer.Get();
	AAesirEnemyCharacter* Boss = ActiveBoss.Get();
	const double Now = GetWorld()->GetTimeSeconds();
	if (!Flow || Flow->GetFlowState() != EAesirLevelFlowState::BossIntro || !IsAlive(Player) || !IsAlive(Boss) ||
		!ActiveController.IsValid() || ActiveController->GetPawn() != Player)
	{
		EndTransfer(false);
		return;
	}

	if (bDescending)
	{
		UpdateDescent(*Player, Now - StageStartedAt);
		return;
	}

	if (Stage == ETransferStage::PlayingIntro)
	{
		if (UAnimInstance* Anim = ActiveAnimInstance.Get(); Anim && ActiveMontage.IsValid())
		{
			// A blending-out montage can disappear from the active list before the end delegate.
			const float Length = ActiveMontage->GetPlayLength();
			if (Length > 0.f)
				UpdateReveal(Anim->Montage_GetPosition(ActiveMontage.Get()) / Length);
		}
		if (Now >= IntroDeadline)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Boss intro did not report montage completion for %s."), *GetName());
			EndTransfer(false);
		}
		return;
	}

	const UWorldPartitionStreamingSourceComponent* Source = ArenaStreamingSource.Get();
	bool bReady = !Source || Source->IsStreamingCompleted();
	if (bReady && bFastRetry)
	{
		const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
		FNavLocation Projected;
		const FVector Extent(120.0, 120.0, 260.0);
		bReady = IsAlive(ActiveAlice.Get()) && AliceArrival.IsValid() && PlayerArrival.IsValid() && Nav &&
			Nav->ProjectPointToNavigation(AliceArrival->GetActorLocation(), Projected, Extent) &&
			Nav->ProjectPointToNavigation(Boss->GetActorLocation(), Projected, Extent);
	}
	if (Now - StageStartedAt < FadeOutSeconds || !bReady)
	{
		if (Now - StageStartedAt >= StreamTimeoutSeconds)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Boss arena streaming or navigation timed out for %s."), *GetName());
			EndTransfer(false);
		}
		return;
	}

	AActor* Arrival = PlayerArrival.Get();
	AActor* CompanionArrival = AliceArrival.Get();
	if (!Arrival || !CompanionArrival || !AesirEncounter::MoveToMarker(*Player, *Arrival, ActiveAlice.Get(), Boss))
	{
		EndTransfer(false);
		return;
	}

	USkeletalMeshComponent* BossMesh = Boss->GetMesh();
	UAnimInstance* Anim = BossMesh ? BossMesh->GetAnimInstance() : nullptr;
	if (!bFastRetry && (!Anim || !IntroAnimation))
	{
		EndTransfer(false);
		return;
	}

	if (ACharacter* Alice = ActiveAlice.Get())
	{
		if (auto* AI = Cast<AAIController>(Alice->GetController()))
		{
			AI->StopMovement();
		}
		AliceBeforeTransfer = Alice->GetActorTransform();
		bMovedAlice = AesirEncounter::MoveToMarker(*Alice, *CompanionArrival, Player, Boss);
		if (!bMovedAlice)
		{
			EndTransfer(false);
			return;
		}
	}

	Player->GetCharacterMovement()->DisableMovement();
	ActiveController->SetControlRotation(Arrival->GetActorRotation());
	if (bFastRetry)
	{
		// Preserve the normal encounter handoff (including telemetry and Alice), skip only the reveal.
		EndTransfer(true);
		return;
	}
	if (AActor* Camera = CreateIntroCamera())
	{
		ActiveController->SetViewTargetWithBlend(Camera, 0.0f);
	}

	ActiveBossMesh = BossMesh;
	PreviousMeshTickOption = BossMesh->VisibilityBasedAnimTickOption;
	BossMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;

	const float PlayRate = FMath::Max(0.1f, IntroPlayRate);
	UAnimMontage* Montage = Cast<UAnimMontage>(IntroAnimation);
	float Duration = 0.0f;
	if (Montage)
	{
		Duration = Anim->Montage_Play(Montage, PlayRate, EMontagePlayReturnType::Duration);
	}
	else
	{
		Montage = Anim->PlaySlotAnimationAsDynamicMontage(IntroAnimation, TEXT("DefaultSlot"), 0.12f, 0.2f, PlayRate);
		Duration = Montage ? Montage->GetPlayLength() / PlayRate : 0.0f;
	}
	if (!Montage || Duration <= 0.0f)
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Boss intro animation could not play for %s."), *GetName());
		EndTransfer(false);
		return;
	}

	ActiveAnimInstance = Anim;
	ActiveMontage = Montage;
	Stage = ETransferStage::PlayingIntro;
	SetActorTickInterval(0.f);
	RevealProgress = 0.f;
	UpdateReveal(0.f);
	IntroDeadline = Now + Duration + 2.0f;
	FOnMontageEnded MontageEnded;
	MontageEnded.BindUObject(this, &ThisClass::HandleMontageEnded);
	Anim->Montage_SetEndDelegate(MontageEnded, Montage);
	if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->SetEncounterPhase(EAesirLevelFlowState::BossCombat);
	ApplyPlayerFade(1.0f, 0.0f, FadeInSeconds, false);
	UE_LOG(LogAesirWarden, Display, TEXT("Boss intro started: gate=%s asset=%s duration=%.2f"),
		*GetName(), *IntroAnimation->GetName(), Duration);
}

void AAesirBossDropGate::HandleMontageEnded(UAnimMontage* Montage, bool bInterrupted)
{
	if (Stage == ETransferStage::PlayingIntro && ActiveMontage.Get() == Montage)
	{
		EndTransfer(!bInterrupted);
	}
}

void AAesirBossDropGate::EndTransfer(bool bCompleted)
{
	Stage = bCompleted ? ETransferStage::Finished : ETransferStage::WaitingForDrop;
	AAesirLevelFlowDirector* Flow = ActiveFlow.Get();
	ReleaseTransferResources(!bCompleted);

	if (!Flow || Flow->GetFlowState() != EAesirLevelFlowState::BossIntro)
	{
		return;
	}

	if (bCompleted)
	{
		if (AAesirPlayerCharacter* Player = Cast<AAesirPlayerCharacter>(ActivePlayer.Get()))
		{
			AesirEncounter::RestorePlayer(*Player);
		}
		RestorePlayerInputCamera();
		if (Flow->CompleteBossIntro(*this, ActiveBoss.Get()))
		{
			Trigger->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			SetActorTickEnabled(false);
			UE_LOG(LogAesirWarden, Display, TEXT("Boss intro finished: gate=%s retry=%d"), *GetName(), bFastRetry);
			return;
		}
	}

	Stage = ETransferStage::WaitingForDrop;
	RollbackTransfer();
	Flow->CancelBossIntro(*this);
	UE_LOG(LogAesirWarden, Warning, TEXT("Boss intro cancelled: gate=%s"), *GetName());
}

void AAesirBossDropGate::RollbackTransfer()
{
	if (ACharacter* Player = ActivePlayer.Get())
	{
		if (bFastRetry)
		{
			Player->TeleportTo(PlayerBeforeTransfer.GetLocation(), PlayerBeforeTransfer.Rotator());
			if (ActiveController.IsValid()) ActiveController->SetControlRotation(ViewBeforeTransfer);
		}
		else
		{
			ReturnToCliff(*Player);
		}
	}
	if (bMovedAlice && ActiveAlice.IsValid())
	{
		ActiveAlice->TeleportTo(AliceBeforeTransfer.GetLocation(), AliceBeforeTransfer.Rotator());
	}
	bMovedAlice = false;
	bFastRetry = false;
	RestorePlayerInputCamera();
}

void AAesirBossDropGate::ReleaseTransferResources(bool bStopAnimation)
{
	ReleaseDescent();
	SetActorTickInterval(0.04f);
	if (auto* Light = RevealLight.Get()) Light->DestroyComponent();
	RevealLight.Reset();
	for (UAbilitySystemComponent* AbilitySystem : {ProtectedPlayerAbilitySystem.Get(), ProtectedBossAbilitySystem.Get()})
	{
		if (AbilitySystem)
		{
			AbilitySystem->RemoveLooseGameplayTag(AesirGameplayTags::State_Invulnerable);
		}
	}
	ProtectedPlayerAbilitySystem.Reset();
	ProtectedBossAbilitySystem.Reset();

	if (UAesirHealthComponent* Health = FindHealth(ActivePlayer.Get()); Health && !Health->IsDead())
	{
		Health->SetInvulnerable(bPlayerInitiallyInvulnerable);
	}
	if (UAesirHealthComponent* Health = FindHealth(ActiveBoss.Get()); Health && !Health->IsDead())
	{
		Health->SetInvulnerable(bBossInitiallyInvulnerable);
	}
	if (UAnimInstance* Anim = ActiveAnimInstance.Get(); bStopAnimation && Anim && ActiveMontage.IsValid())
	{
		FOnMontageEnded NoDelegate;
		Anim->Montage_SetEndDelegate(NoDelegate, ActiveMontage.Get());
		Anim->Montage_Stop(0.1f, ActiveMontage.Get());
	}
	ActiveAnimInstance.Reset();
	ActiveMontage.Reset();
	if (USkeletalMeshComponent* BossMesh = ActiveBossMesh.Get())
	{
		BossMesh->VisibilityBasedAnimTickOption = PreviousMeshTickOption;
	}
	ActiveBossMesh.Reset();
	if (UWorldPartitionStreamingSourceComponent* Source = ArenaStreamingSource.Get())
	{
		Source->DisableStreamingSource();
		Source->DestroyComponent();
	}
	ArenaStreamingSource.Reset();
}

void AAesirBossDropGate::RestorePlayerInputCamera()
{
	if (ACharacter* Player = ActivePlayer.Get())
	{
		Player->GetCharacterMovement()->StopMovementImmediately();
		Player->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		if (APlayerController* Controller = ActiveController.Get(); Controller && Controller->GetPawn() == Player)
		{
			Controller->SetViewTargetWithBlend(Player, 0.35f);
			ApplyPlayerFade(1.0f, 0.0f, FadeInSeconds, false);
		}
	}
	if (AActor* Camera = TransientCamera.Get())
	{
		// Keep the outgoing camera alive until SetViewTargetWithBlend has replaced it.
		Camera->SetLifeSpan(0.6f);
		TransientCamera.Reset();
	}
}

void AAesirBossDropGate::ApplyPlayerFade(float From, float To, float Seconds, bool bHold) const
{
	if (const APlayerController* Controller = ActiveController.Get(); Controller && Controller->PlayerCameraManager)
	{
		Controller->PlayerCameraManager->StartCameraFade(From, To, Seconds, FLinearColor::Black, false, bHold);
	}
}

bool AAesirBossDropGate::ReturnToCliff(ACharacter& Player) const
{
	const AActor* Marker = ReturnPoint.Get();
	return IsValid(Marker) && AesirEncounter::MoveToMarker(Player, *Marker);
}

AActor* AAesirBossDropGate::CreateIntroCamera()
{
	// Only the shipped Recall has known blade timing. Keep other authored shots intact.
	if (IntroAnimation->GetFName() != TEXT("Recall") && IntroCamera.IsValid())
		return IntroCamera.Get();

	const ACharacter* Player = ActivePlayer.Get();
	const AAesirEnemyCharacter* Boss = ActiveBoss.Get();
	if (!Player || !Boss)
	{
		return nullptr;
	}

	const FVector BossLocation = Boss->GetActorLocation();
	const FVector TowardPlayer = (Player->GetActorLocation() - BossLocation).GetSafeNormal2D();
	const FVector Side = FVector::CrossProduct(FVector::UpVector, TowardPlayer);
	const FVector Focus = BossLocation + FVector::UpVector * 55.0;
	const FVector Position = Focus + TowardPlayer * 550.0 + Side * 150.0 + FVector::UpVector * 120.0;
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACameraActor* Camera = GetWorld()->SpawnActor<ACameraActor>(
		Position, (Focus - Position).Rotation(), Params);
	if (!Camera) return IntroCamera.Get();
	TransientCamera = Camera;
	if (IntroAnimation->GetFName() == TEXT("Recall"))
	{
		const auto* Motion = IConsoleManager::Get().FindConsoleVariable(TEXT("aesir.Combat.ImpactShake"));
		RevealMotion = Motion ? FMath::Clamp(Motion->GetFloat(), 0.f, 1.f) : 1.f;
		Camera->GetCameraComponent()->SetConstraintAspectRatio(false);
		Camera->GetCameraComponent()->SetFieldOfView(AesirBossReveal::HorizontalFOV);
		FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirBossReveal), false, Boss);
		Query.AddIgnoredActor(Player);
		if (ActiveAlice.IsValid()) Query.AddIgnoredActor(ActiveAlice.Get());
		for (float Sign : {1.f, -1.f})
		{
			bool bClear = true;
			for (int32 I = 0; I <= 12; ++I)
			{
				const FVector Local = AesirBossReveal::Sample(I / 12.f, RevealMotion).Offset;
				const FVector Eye = BossLocation + TowardPlayer * Local.X + Side * Sign * Local.Y + FVector::UpVector * Local.Z;
				if (GetWorld()->SweepTestByChannel(Focus, Eye, FQuat::Identity, ECC_Camera,
					FCollisionShape::MakeSphere(16.f), Query))
				{
					bClear = false;
					break;
				}
			}
			if (bClear)
			{
				RevealSide = Sign;
				return Camera;
			}
		}
		// Fall back to the level's camera if neither orbit fits.
		if (IntroCamera.IsValid())
		{
			Camera->Destroy();
			TransientCamera.Reset();
			return IntroCamera.Get();
		}
		RevealSide = 0.f;
	}
	return Camera;
}

void AAesirBossDropGate::UpdateReveal(float Progress)
{
	using namespace AesirBossReveal;
	if (!IntroAnimation || IntroAnimation->GetFName() != TEXT("Recall") || !ActiveBoss.IsValid() ||
		!ActivePlayer.IsValid() || !ActiveBossMesh.IsValid() || Progress < RevealProgress) return;

	auto* Boss = ActiveBoss.Get();
	const FVector Center = Boss->GetActorLocation();
	const FVector Axis = (ActivePlayer->GetActorLocation() - Center).GetSafeNormal2D();
	const auto Frame = Sample(Progress, RevealMotion);
	if (auto* Camera = TransientCamera.Get(); Camera && RevealSide != 0.f)
	{
		const FVector Eye = Center + Axis * Frame.Offset.X + FVector::CrossProduct(FVector::UpVector, Axis)
			* RevealSide * Frame.Offset.Y + FVector::UpVector * Frame.Offset.Z;
		Camera->SetActorLocationAndRotation(Eye, (Center + FVector::UpVector * Frame.AimHeight - Eye).Rotation());
	}
	if (Progress == 0.f && !RevealLight.IsValid() && GetNetMode() != NM_DedicatedServer)
	{
		auto* Light = NewObject<UPointLightComponent>(this);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetCastShadows(false);
		Light->SetLightColor(FLinearColor(.32f, .68f, 1.f));
		Light->SetAttenuationRadius(445.f);
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(0.f);
		Light->RegisterComponent();
		RevealLight = Light;
	}
	const FName TipSocket(TEXT("FX_weapon_tip"));
	const FVector Tip = ActiveBossMesh->DoesSocketExist(TipSocket) ?
		ActiveBossMesh->GetSocketLocation(TipSocket) : Center + FVector::UpVector * 205.;
	if (auto* Light = RevealLight.Get())
	{
		Light->SetWorldLocation(FMath::Lerp(Center, Tip, .57) + Axis * 80.);
		Light->SetIntensity(Frame.Light);
	}
	if (Crossed(RevealProgress, Progress, Draw))
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
			Audio->PlayMelee(EAesirMeleeCue::BossSweep, Center);
	if (Crossed(RevealProgress, Progress, Strike))
	{
		if (auto* FX = GetWorld()->GetSubsystem<UAesirCombatVFXSubsystem>()) FX->SpawnBossReveal(Boss, Tip);
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>()) Audio->PlayMelee(EAesirMeleeCue::BossSlam, Tip);
		UE_LOG(LogAesirWarden, Display, TEXT("BOSS_REVEAL_STRIKE: progress=%.3f tip=%s side=%.0f motion=%.2f"),
			Progress, *(Tip - Center).ToCompactString(), RevealSide, RevealMotion);
	}
	if (Crossed(RevealProgress, Progress, Hold) && ActiveAnimInstance.IsValid() && ActiveMontage.IsValid())
	{
		// Shorten only the long raised-sword hold. End delegate still owns handoff.
		ActiveAnimInstance->Montage_SetPlayRate(ActiveMontage.Get(), FMath::Max(.1f, IntroPlayRate) * TailRate);
	}
	RevealProgress = Progress;
}

void AAesirBossDropGate::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Stage == ETransferStage::StreamingArena || Stage == ETransferStage::PlayingIntro)
	{
		Stage = ETransferStage::Finished;
		ReleaseTransferResources(true);
		if (EndPlayReason == EEndPlayReason::Destroyed)
		{
			RollbackTransfer();
			if (AAesirLevelFlowDirector* Flow = ActiveFlow.Get()) Flow->CancelBossIntro(*this);
		}
	}
	Super::EndPlay(EndPlayReason);
}
