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
#include "Camera/PlayerCameraManager.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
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
constexpr float DropSpeed = 50.0f;
constexpr float FadeOutSeconds = 0.22f;
constexpr float FadeInSeconds = 0.35f;
constexpr float StreamTimeoutSeconds = 10.0f;
constexpr float FloorMargin = 3.0f;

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

	auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	auto* Boss = Mode ? Cast<AAesirEnemyCharacter>(Mode->GetMatchBoss()) : nullptr;
	if (!Mode || Mode->GetMatchResult() != EAesirMatchResult::None || !IsAlive(Boss) ||
		!PlayerArrival.IsValid() || !AliceArrival.IsValid() || !ReturnPoint.IsValid())
	{
		if (ReturnToCliff(*Player))
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Boss drop gate %s could not resolve its arena markers or Boss."), *GetName());
		}
		return;
	}

	ACharacter* Alice = nullptr;
	for (TActorIterator<AAesirCompanionCharacter> It(World); It; ++It)
	{
		if (It->GetCompanionId() == TEXT("companion.alice") && IsAlive(*It))
		{
			Alice = *It;
			break;
		}
	}
	if (!Flow->BeginBossIntro(*this))
	{
		return;
	}

	ActiveFlow = Flow;
	ActiveController = Controller;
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

	Player->GetCharacterMovement()->StopMovementImmediately();
	Player->GetCharacterMovement()->DisableMovement();
	ApplyPlayerFade(0.0f, 1.0f, FadeOutSeconds, true);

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

	if (Stage == ETransferStage::PlayingIntro)
	{
		if (Now >= IntroDeadline)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Boss intro did not report montage completion for %s."), *GetName());
			EndTransfer(false);
		}
		return;
	}

	const UWorldPartitionStreamingSourceComponent* Source = ArenaStreamingSource.Get();
	if (Now - StageStartedAt < FadeOutSeconds || (Source && !Source->IsStreamingCompleted()))
	{
		if (Now - StageStartedAt >= StreamTimeoutSeconds)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Boss arena streaming timed out for %s."), *GetName());
			EndTransfer(false);
		}
		return;
	}

	AActor* Arrival = PlayerArrival.Get();
	AActor* CompanionArrival = AliceArrival.Get();
	if (!Arrival || !CompanionArrival || !MoveToFloorMarker(*Player, *Arrival))
	{
		EndTransfer(false);
		return;
	}

	USkeletalMeshComponent* BossMesh = Boss->GetMesh();
	UAnimInstance* Anim = BossMesh ? BossMesh->GetAnimInstance() : nullptr;
	if (!Anim || !IntroAnimation)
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
		bMovedAlice = MoveToFloorMarker(*Alice, *CompanionArrival);
		if (!bMovedAlice)
		{
			EndTransfer(false);
			return;
		}
	}

	Player->GetCharacterMovement()->DisableMovement();
	ActiveController->SetControlRotation(Arrival->GetActorRotation());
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
	IntroDeadline = Now + Duration + 2.0f;
	FOnMontageEnded MontageEnded;
	MontageEnded.BindUObject(this, &ThisClass::HandleMontageEnded);
	Anim->Montage_SetEndDelegate(MontageEnded, Montage);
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
		RestorePlayerInputCamera();
		if (Flow->CompleteBossIntro(*this, ActiveBoss.Get()))
		{
			Trigger->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			SetActorTickEnabled(false);
			UE_LOG(LogAesirWarden, Display, TEXT("Boss intro finished: gate=%s"), *GetName());
			return;
		}
	}

	Stage = ETransferStage::WaitingForDrop;
	if (ACharacter* Player = ActivePlayer.Get())
	{
		ReturnToCliff(*Player);
	}
	if (bMovedAlice && ActiveAlice.IsValid())
	{
		ActiveAlice->TeleportTo(AliceBeforeTransfer.GetLocation(), AliceBeforeTransfer.Rotator());
	}
	bMovedAlice = false;
	RestorePlayerInputCamera();
	Flow->CancelBossIntro(*this);
	UE_LOG(LogAesirWarden, Warning, TEXT("Boss intro cancelled: gate=%s"), *GetName());
}

void AAesirBossDropGate::ReleaseTransferResources(bool bStopAnimation)
{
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
	return IsValid(Marker) && MoveToFloorMarker(Player, *Marker);
}

bool AAesirBossDropGate::MoveToFloorMarker(ACharacter& Character, const AActor& Marker) const
{
	UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
	const FVector MarkerLocation = Marker.GetActorLocation();
	FHitResult Floor;
	FCollisionQueryParams Trace(SCENE_QUERY_STAT(AesirBossDropFloor), false, &Character);
	Trace.AddIgnoredActor(&Marker);
	if (AActor* Alice = ActiveAlice.Get()) Trace.AddIgnoredActor(Alice);
	if (AActor* Player = ActivePlayer.Get()) Trace.AddIgnoredActor(Player);
	if (AActor* Boss = ActiveBoss.Get()) Trace.AddIgnoredActor(Boss);
	if (!GetWorld()->LineTraceSingleByChannel(Floor, MarkerLocation + FVector::UpVector * 160.0,
		MarkerLocation - FVector::UpVector * 240.0, ECC_Pawn, Trace) || !Movement->IsWalkable(Floor))
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Boss drop marker %s has no walkable floor."), *Marker.GetName());
		return false;
	}

	const FVector Position = Floor.ImpactPoint + FVector::UpVector *
		(Character.GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + FloorMargin);
	const FRotator Facing(0.0, Marker.GetActorRotation().Yaw, 0.0);
	Movement->StopMovementImmediately();
	if (!Character.TeleportTo(Position, Facing))
	{
		return false;
	}
	Movement->SetMovementMode(MOVE_Walking);
	return true;
}

AActor* AAesirBossDropGate::CreateIntroCamera()
{
	if (AActor* Camera = IntroCamera.Get())
	{
		return Camera;
	}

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
	TransientCamera = Camera;
	return Camera;
}

void AAesirBossDropGate::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Stage == ETransferStage::StreamingArena || Stage == ETransferStage::PlayingIntro)
	{
		Stage = ETransferStage::Finished;
		ReleaseTransferResources(true);
		if (EndPlayReason == EEndPlayReason::Destroyed)
		{
			if (ACharacter* Player = ActivePlayer.Get()) ReturnToCliff(*Player);
			RestorePlayerInputCamera();
			if (AAesirLevelFlowDirector* Flow = ActiveFlow.Get()) Flow->CancelBossIntro(*this);
		}
	}
	Super::EndPlay(EndPlayReason);
}
