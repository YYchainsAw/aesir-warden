// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/AesirCombatPrototypeGameMode.h"
#include "AesirWarden.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/SkeletalMeshComponent.h"
#include "AIController.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Components/PointLightComponent.h"
#include "Framework/AesirVictoryShot.h"
#include "HAL/IConsoleManager.h"
#include "BrainComponent.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirExecutionCamera.h"
#include "Combat/AesirHealthComponent.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirBossEntrance.h"
#include "Framework/Flow/AesirBossDropGate.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "Abilities/AesirAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/PackageName.h"
#include "TimerManager.h"

AAesirCombatPrototypeGameMode::AAesirCombatPrototypeGameMode() {}

void AAesirCombatPrototypeGameMode::BeginPlay()
{
	Super::BeginPlay();
	RegisterMatchPlayer(UGameplayStatics::GetPlayerPawn(this, 0));
	if (UGameplayStatics::GetCurrentLevelName(this) == TEXT("Main"))
		GetWorldTimerManager().SetTimer(BridgeTimer, this, &ThisClass::CheckBridgeFall, 1.f / 60.f, true);
	DiscoverTaggedBoss();
	GetWorldTimerManager().SetTimer(BossEncounterTimer, this,
		&AAesirCombatPrototypeGameMode::MonitorBossEncounter, 0.2f, true);
}

bool AAesirCombatPrototypeGameMode::RegisterMatchPlayer(APawn* Player)
{
	if (MatchResult != EAesirMatchResult::None || bResultResolutionQueued || !IsValid(Player) || Player->GetWorld() != GetWorld()) return false;
	auto* Health = Player->FindComponentByClass<UAesirHealthComponent>();
	if (!IsValid(Health)) return false;
	if (MatchPlayer.Get() == Player && PlayerHealth.Get() == Health) return true;
	if (auto* Old = PlayerHealth.Get()) Old->OnDeath.RemoveDynamic(this, &ThisClass::HandlePlayerDeath);
	MatchPlayer = Player;
	PlayerHealth = Health;
	Health->OnDeath.AddUniqueDynamic(this, &ThisClass::HandlePlayerDeath);
	return true;
}

bool AAesirCombatPrototypeGameMode::RegisterMatchBoss(AActor* Boss)
{
	if (MatchResult != EAesirMatchResult::None || bResultResolutionQueued ||
		!IsValid(Cast<AAesirEnemyCharacter>(Boss)) || Boss->GetWorld() != GetWorld()) return false;
	auto* Health = Boss->FindComponentByClass<UAesirHealthComponent>();
	if (!IsValid(Health) || Health->IsDead()) return false;
	if (MatchBoss.Get() == Boss && BossHealth.Get() == Health) return true;
	if (MatchBoss.IsValid()) return false;
	MatchBoss = Boss;
	BossHealth = Health;
	Health->OnDeath.AddUniqueDynamic(this, &ThisClass::HandleEnemyDeath);
	LastBossHealth = Health->GetCurrentHealth();
	RemainingEnemies = 1; // Retained for existing Blueprint diagnostics, never an enemy counter.
	UE_LOG(LogAesirWarden, Display, TEXT("Match objective registered: boss=%s"), *Boss->GetPathName());
	return true;
}

bool AAesirCombatPrototypeGameMode::UnregisterMatchBoss(AActor* Boss)
{
	if (MatchResult != EAesirMatchResult::None || bResultResolutionQueued || !Boss || MatchBoss.Get() != Boss) return false;
	if (auto* Health = BossHealth.Get()) Health->OnDeath.RemoveDynamic(this, &ThisClass::HandleEnemyDeath);
	MatchBoss.Reset(); BossHealth.Reset(); RemainingEnemies = 0;
	return true;
}

void AAesirCombatPrototypeGameMode::DiscoverTaggedBoss()
{
	if (MatchBoss.IsValid() || MatchResult != EAesirMatchResult::None) return;
	AAesirEnemyCharacter* Candidate = nullptr;
	for (TActorIterator<AAesirEnemyCharacter> It(GetWorld()); It; ++It)
	{
		if (!It->ActorHasTag(TEXT("Aesir.MatchBoss"))) continue;
		if (Candidate) return; // Ambiguous authoring must not select an arbitrary actor.
		Candidate = *It;
	}
	if (Candidate) RegisterMatchBoss(Candidate);
}

bool AAesirCombatPrototypeGameMode::HasBossEntrance() const
{
	return BossEntrance.IsValid();
}

bool AAesirCombatPrototypeGameMode::RegisterBossEntrance(AAesirBossEntrance& Entrance)
{
	if (BossEntrance.IsValid() && BossEntrance.Get() != &Entrance)
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Ignoring duplicate boss entrance: %s"), *Entrance.GetPathName());
		return false;
	}
	BossEntrance = &Entrance;
	return true;
}

void AAesirCombatPrototypeGameMode::UnregisterBossEntrance(const AAesirBossEntrance& Entrance)
{
	if (BossEntrance.Get() == &Entrance)
	{
		BossEntrance.Reset();
	}
}

void AAesirCombatPrototypeGameMode::HandleBossEntranceOverlap(const AAesirBossEntrance& Entrance, const APawn& Player)
{
	if (BossEntrance.Get() == &Entrance && UGameplayStatics::GetPlayerPawn(this, 0) == &Player)
	{
		MonitorBossEncounter();
	}
}

void AAesirCombatPrototypeGameMode::CheckBridgeFall()
{
	// Check at movement cadence, independently of the much slower Boss monitor.
	APawn* Player = MatchPlayer.Get();
	if (!Player || !AesirEncounter::BelowBridge(Player->GetActorLocation()) ||
		!PlayerHealth.IsValid() || PlayerHealth->IsDead() || MatchResult != EAesirMatchResult::None) return;
	for (TActorIterator<AAesirLevelFlowDirector> Flow(GetWorld()); Flow; ++Flow)
	{
		if (Flow->GetFlowState() != EAesirLevelFlowState::Exploration) return;
		if (auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player))
		{
			for (TActorIterator<AAesirCombatTutorial> Lesson(GetWorld()); Lesson; ++Lesson)
				if (Lesson->IsComplete()) { RetryBridgeLesson = Lesson->GetFName(); break; }
			UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_FALL: %s"), *Player->GetActorLocation().ToCompactString());
			ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 0.f);
		}
		break;
	}
}

void AAesirCombatPrototypeGameMode::MonitorBossEncounter()
{
	if (MatchResult != EAesirMatchResult::None) return;
	APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
	if (Player && MatchPlayer.Get() != Player) RegisterMatchPlayer(Player);
	DiscoverTaggedBoss();
	AAesirLevelFlowDirector* Flow = nullptr;
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It) { Flow = *It; break; }
	if (!Flow) return;
	AActor* Boss = MatchBoss.Get();
	const auto* TargetHealth = BossHealth.Get();
	if (!Boss || !TargetHealth || TargetHealth->IsDead()) return;
	const bool bBossDamaged = TargetHealth->GetCurrentHealth() < LastBossHealth;
	LastBossHealth = TargetHealth->GetCurrentHealth();
	if (Flow->GetFlowState() != EAesirLevelFlowState::Exploration) return;

	for (TActorIterator<AAesirBossDropGate> It(GetWorld()); It; ++It)
	{
		if (It->IsConfigured()) return;
	}

	if (AAesirBossEntrance* Entrance = BossEntrance.Get())
	{
		// The monitor also catches a player already inside when Exploration or the objective becomes ready.
		// Authored encounters always wait for the registered player's body to cross the entrance.
		const UAesirHealthComponent* CurrentPlayerHealth = PlayerHealth.Get();
		if (IsMatchPlayer(Player) && CurrentPlayerHealth && !CurrentPlayerHealth->IsDead())
		{
			Entrance->TryOpen(*Flow, *Player, *Boss);
		}
	}
	else if (bBossDamaged)
	{
		Flow->BeginBossCombat(Boss);
	}
}

void AAesirCombatPrototypeGameMode::HandlePlayerDeath(AController*, AActor*)
{
	if (!PlayerHealth.IsValid() || !PlayerHealth->IsDead()) return;
	// Capture the current encounter before deferred resolution clears its actors.
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It)
	{
		if (It->GetActiveEncounterBoss() && It->GetActiveEncounterBoss() == MatchBoss.Get())
		{
			RetryGate = It->GetEncounterGateName();
		}
		else if (It->GetFlowState() == EAesirLevelFlowState::Exploration)
		{
			for (TActorIterator<AAesirCombatTutorial> Lesson(GetWorld()); Lesson; ++Lesson)
			{
				if (Lesson->IsActive())
				{
					RetryTutorial = Lesson->GetFName();
					break;
				}
			}
		}
		break;
	}
	QueueMatchResult(true);
}

void AAesirCombatPrototypeGameMode::HandleEnemyDeath(AController*, AActor*)
{
	if (BossHealth.IsValid() && BossHealth->IsDead()) QueueMatchResult(false);
}

void AAesirCombatPrototypeGameMode::QueueMatchResult(bool bPlayerDied)
{
	if (MatchResult != EAesirMatchResult::None || (bResultResolutionQueued && GFrameCounter != PendingResultFrame)) return;
	if (bPlayerDied) bPendingPlayerDeath = true; else bPendingBossDeath = true;
	if (bResultResolutionQueued) return;
	bResultResolutionQueued = true;
	PendingResultFrame = GFrameCounter;
	ResultResolutionTimer = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::ResolvePendingMatchResult);
}

void AAesirCombatPrototypeGameMode::ResolvePendingMatchResult()
{
	if (!bResultResolutionQueued || MatchResult != EAesirMatchResult::None) return;
	// TimerManager can still tick later in the death frame. Wait until all
	// callbacks from that frame have arrived, regardless of their order.
	if (GFrameCounter <= PendingResultFrame)
	{
		ResultResolutionTimer = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::ResolvePendingMatchResult);
		return;
	}
	bResultResolutionQueued = false;
	if (bPendingPlayerDeath)
	{
		FinishCombat(EAesirMatchResult::Defeat);
	}
	else if (bPendingBossDeath)
	{
		FinishCombat(EAesirMatchResult::Victory);
	}
}

void AAesirCombatPrototypeGameMode::StopMatchCombat()
{
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		APawn* Pawn = *It;
		if (auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Pawn)) ASC->CancelAllAbilities();
		if (auto* Combat = Pawn->FindComponentByClass<UAesirCombatComponent>()) Combat->CancelAttack();
		if (auto* Health = Pawn->FindComponentByClass<UAesirHealthComponent>()) Health->SetInvulnerable(true);
		if (auto* Character = Cast<ACharacter>(Pawn))
		{
			Character->GetCharacterMovement()->StopMovementImmediately();
			Character->GetCharacterMovement()->DisableMovement();
		}
		if (auto* Boss = Cast<AAesirBossAIController>(Pawn->GetController()))
		{
			const auto Result = Pawn == MatchBoss.Get()
				? (MatchResult == EAesirMatchResult::Victory ? EAesirBossEpisodeResult::BossDefeat : EAesirBossEpisodeResult::BossVictory)
				: EAesirBossEpisodeResult::Aborted;
			Boss->StopBossForMatchResult(Result);
		}
		else if (auto* AI = Cast<AAIController>(Pawn->GetController()))
		{
			AI->StopMovement();
			if (AI->GetBrainComponent()) AI->GetBrainComponent()->StopLogic(TEXT("Match ended"));
		}
	}
}

void AAesirCombatPrototypeGameMode::FinishCombat(EAesirMatchResult NewResult)
{
	if (MatchResult != EAesirMatchResult::None || NewResult == EAesirMatchResult::None) return;
	MatchResult = NewResult; // Set the terminal guard before cancellation can dispatch callbacks.
	GetWorldTimerManager().ClearTimer(BossEncounterTimer);
	GetWorldTimerManager().ClearTimer(BridgeTimer);
	UnbindMatchDeaths();
	StopMatchCombat();

	// Combat, input and telemetry must stop before the cosmetic sequence.
	// Only defer presentation, never the terminal result or the boss shutdown.
	if (MatchResult == EAesirMatchResult::Victory && MatchPlayer.IsValid())
	{
		auto* Combat = MatchPlayer->FindComponentByClass<UAesirCombatComponent>();
		int32 Variant = 0;
		if (UAnimMontage* Montage = Combat ? Combat->PlayConfirmedExecution(Variant) : nullptr)
		{
			bPresentingExecution = true;
			for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It)
			{
				It->HideGameplayHUD();
				break;
			}
			ExecutionMontage = Montage;
			if (auto* PC = Cast<APlayerController>(MatchPlayer->GetController()))
				MatchPlayer->DisableInput(PC);

			// Even teardown of the mesh or an interrupted montage cannot strand the result.
			const float Duration = FMath::Clamp(Montage->GetPlayLength() + 0.1f, 0.25f, 3.5f);
			ACharacter* Player = Cast<ACharacter>(MatchPlayer.Get());
			// The lethal hit applies per-actor hit stop. Release its remaining
			// frames so the two montages share one timeline from frame zero.
			if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
				Feedback->ClearActorHitStop(Player);
			if (auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get()))
				Boss->BeginExecutionReaction(Player, Variant, Montage->GetPlayLength());
			FAesirExecutionCamera::Begin(Player, MatchBoss.Get(), Duration);
			if (Player && Player->GetMesh())
			{
				if (auto* Anim = Player->GetMesh()->GetAnimInstance())
				{
					FOnMontageEnded End;
					End.BindUObject(this, &ThisClass::HandleExecutionEnded);
					Anim->Montage_SetEndDelegate(End, Montage);
				}
			}
			GetWorldTimerManager().SetTimer(ExecutionSampleTimer, this, &ThisClass::SampleExecution, Duration * 0.5f, false);
			GetWorldTimerManager().SetTimer(ResultResolutionTimer, this, &ThisClass::FinishBossFall, Duration, false);
			return;
		}

		// A basic strike or an arrow can finish the encounter without a paired execution.
		auto* PC = Cast<APlayerController>(MatchPlayer->GetController());
		auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get());
		if (PC && PC->IsLocalPlayerController() && Boss &&
			AesirVictory::InArena(MatchPlayer->GetActorLocation(), Boss->GetActorLocation()) &&
			Boss->BeginUnpairedFall(AesirVictory::FallTime))
		{
			bPresentingFall = true;
			// A falling opponent at sword range disappears behind the player's shoulders.
			if (FVector::DistSquared2D(MatchPlayer->GetActorLocation(), Boss->GetActorLocation()) < FMath::Square(560.))
				FAesirExecutionCamera::Begin(Cast<ACharacter>(MatchPlayer.Get()), Boss, AesirVictory::FallTime + .15f);
			for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It)
			{
				It->HideGameplayHUD();
				break;
			}
			MatchPlayer->DisableInput(PC);
			GetWorldTimerManager().SetTimer(ResultResolutionTimer, this, &ThisClass::FinishBossFall,
				AesirVictory::FallTime + .05f, false);
			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_VICTORY_FALL"));
			return;
		}
	}
	FinishBossFall();
}

void AAesirCombatPrototypeGameMode::HandleExecutionEnded(UAnimMontage* Montage, bool bInterrupted)
{
	if (!bInterrupted || !bPresentingExecution || Montage != ExecutionMontage.Get())
		return;

	// Leave the animation update before changing either character's montage.
	FAesirExecutionCamera::End(Cast<ACharacter>(MatchPlayer.Get()));
	GetWorldTimerManager().ClearTimer(ResultResolutionTimer);
	ResultResolutionTimer = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::FinishBossFall);
	UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_EXECUTION_INTERRUPTED"));
}

void AAesirCombatPrototypeGameMode::SampleExecution()
{
	const auto* Player = Cast<ACharacter>(MatchPlayer.Get());
	const auto* Anim = Player && Player->GetMesh() ? Player->GetMesh()->GetAnimInstance() : nullptr;
	const auto* Montage = ExecutionMontage.Get();
	const bool bPlaying = Anim && Montage && Anim->Montage_IsPlaying(Montage);
	UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_EXECUTION_SAMPLE playing=%d position=%.3f"),
		bPlaying ? 1 : 0, bPlaying ? Anim->Montage_GetPosition(Montage) : 0.f);
	const auto* Boss = Cast<ACharacter>(MatchBoss.Get());
	const auto* BossAnim = Boss && Boss->GetMesh() ? Boss->GetMesh()->GetAnimInstance() : nullptr;
	if (const auto* BossMontage = BossAnim ? BossAnim->GetCurrentActiveMontage() : nullptr)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("BOSS_EXECUTION_SAMPLE playing=%d position=%.3f length=%.3f"),
			BossAnim->Montage_IsPlaying(BossMontage) ? 1 : 0, BossAnim->Montage_GetPosition(BossMontage),
			BossMontage->GetPlayLength());
	}
}

void AAesirCombatPrototypeGameMode::FinishBossFall()
{
	const bool bStaged = bPresentingExecution || bPresentingFall;
	if (bPresentingExecution)
	{
		bPresentingExecution = false;
		GetWorldTimerManager().ClearTimer(ExecutionSampleTimer);
		FAesirExecutionCamera::End(Cast<ACharacter>(MatchPlayer.Get()));
		ExecutionMontage.Reset();
		UE_LOG(LogAesirWarden, Display, TEXT("PLAYER_EXECUTION_END"));
	}
	if (bStaged)
	{
		if (bPresentingFall) FAesirExecutionCamera::End(Cast<ACharacter>(MatchPlayer.Get()));
		bPresentingFall = false;
		if (auto* Boss = Cast<AAesirEnemyCharacter>(MatchBoss.Get()))
			Boss->FinishExecutionReaction();
	}
	// Tear down companion combat and clear any outstanding shot before asking Alice to react.
	for (TActorIterator<AAesirLevelFlowDirector> It(GetWorld()); It; ++It) { It->EndBossCombat(false); break; }
	if (bStaged && BeginAliceReaction())
	{
		bPresentingAlice = true;
		GetWorldTimerManager().SetTimer(ResultResolutionTimer, this, &ThisClass::PresentMatchResult,
			AesirVictory::ReactionTime, false);
		return;
	}
	if (bStaged && MatchPlayer.IsValid())
	{
		if (auto* PC = Cast<APlayerController>(MatchPlayer->GetController())) MatchPlayer->EnableInput(PC);
	}
	PresentMatchResult();
}

bool AAesirCombatPrototypeGameMode::BeginAliceReaction()
{
	auto* PC = MatchPlayer.IsValid() ? Cast<APlayerController>(MatchPlayer->GetController()) : nullptr;
	if (!PC || !PC->IsLocalPlayerController() || !PC->PlayerCameraManager || GetWorld()->bIsTearingDown) return false;
	const auto* Motion = IConsoleManager::Get().FindConsoleVariable(TEXT("aesir.Combat.ImpactShake"));
	if (Motion && Motion->GetFloat() <= 0.f) return false;

	for (TActorIterator<AAesirCompanionAIController> It(GetWorld()); It; ++It)
	{
		auto* Alice = Cast<AAesirCompanionCharacter>(It->GetPawn());
		if (!Alice || Alice->IsHidden() || It->GetVictoryExchange().Opening.IsEmpty()) continue;
		const FVector Center = Alice->GetActorLocation();
		const FVector Player = MatchPlayer->GetActorLocation();
		if (!AesirVictory::InArena(Center, Player)) continue;
		const FVector Forward = (Player - Center).GetSafeNormal2D();
		if (Forward.IsNearlyZero()) continue;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirVictory), false, Alice);
		const FVector Focus = Center + FVector(0, 0, 49);
		for (const double Angle : {-32., 32., -58., 58.})
		{
			const FVector Eye = AesirVictory::Eye(Focus, Forward, Angle);
			if (GetWorld()->SweepTestByChannel(Focus, Eye, FQuat::Identity, ECC_Camera,
				FCollisionShape::MakeSphere(18.f), Query) ||
				GetWorld()->LineTraceTestByChannel(Eye, Focus, ECC_Visibility, Query)) continue;

			FActorSpawnParameters Params;
			Params.Owner = PC;
			Params.ObjectFlags |= RF_Transient;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			// The result page retains this portrait behind the buttons until level travel.
			auto* Shot = GetWorld()->SpawnActor<ACameraActor>(Eye, AesirVictory::Aim(Focus, Eye, Angle), Params);
			if (!Shot) return false;
			Shot->GetCameraComponent()->SetFieldOfView(AesirVictory::FOV);
			Shot->GetCameraComponent()->SetConstraintAspectRatio(false);
			auto* Key = NewObject<UPointLightComponent>(Shot);
			Key->SetMobility(EComponentMobility::Movable);
			Key->SetCastShadows(false);
			Key->SetIntensityUnits(ELightUnits::Candelas);
			Key->SetIntensity(2350.f);
			Key->SetAttenuationRadius(270.f);
			Key->SetLightColor(FLinearColor(1.f, .74f, .46f));
			Key->SetWorldLocation(Focus + Forward * 105. + FVector(0, 0, 48));
			Key->RegisterComponent();
			Alice->SetActorRotation(Forward.RotateAngleAxis(Angle * .36, FVector::UpVector).Rotation());
			const bool bNod = Alice->PlayExplorationGesture(TEXT("gesture.enthusiastic_nod"), true) ||
				Alice->PlayExplorationGesture(TEXT("gesture.nod"), true);
			PC->SetViewTarget(Shot);
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_VICTORY_SHOT: nod=%d angle=%.0f"), bNod, Angle);
			return true;
		}
	}
	return false;
}

void AAesirCombatPrototypeGameMode::PresentMatchResult()
{
	if (bPresentingAlice)
	{
		bPresentingAlice = false;
		if (MatchPlayer.IsValid())
		{
			if (auto* PC = Cast<APlayerController>(MatchPlayer->GetController())) MatchPlayer->EnableInput(PC);
		}
	}
	UE_LOG(LogAesirWarden, Display, TEXT("Match ended once: result=%s boss=%s frame=%llu"),
		*UEnum::GetValueAsString(MatchResult), *GetNameSafe(MatchBoss.Get()), GFrameCounter);
	OnCombatEnded(MatchResult); // Existing Blueprint presentation remains the authored owner.
	if (auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0)))
		PC->PresentCombatResult(MatchResult);
	OnMatchFinished.Broadcast(MatchResult);
}

bool AAesirCombatPrototypeGameMode::RequestReload(const FString& Options)
{
	if (MatchResult == EAesirMatchResult::None || bTravelRequested) return false;
	UWorld* World = GetWorld();
	if (!World || !GEngine) return false;
	const FString Level = UWorld::RemovePIEPrefix(World->GetOutermost()->GetName());
	if (!FPackageName::IsValidLongPackageName(Level) || !FPackageName::DoesPackageExist(Level))
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Match reload: current map package %s is unavailable."), *Level);
		return false;
	}
	bTravelRequested = true;
	TravelFailureHandle = GEngine->OnTravelFailure().AddUObject(this, &ThisClass::HandleMatchTravelFailure);
	UGameplayStatics::SetGamePaused(this, false);
	UGameplayStatics::OpenLevel(this, FName(*Level), true, Options);
	return true;
}

void AAesirCombatPrototypeGameMode::HandleMatchTravelFailure(
	UWorld* FailedWorld, ETravelFailure::Type FailureType, const FString& Error)
{
	if (FailedWorld != GetWorld() || !bTravelRequested) return;
	bTravelRequested = false;
	GEngine->OnTravelFailure().Remove(TravelFailureHandle);
	TravelFailureHandle.Reset();
	UE_LOG(LogAesirWarden, Warning, TEXT("Match reload failed (%d): %s"), static_cast<int32>(FailureType), *Error);
}

bool AAesirCombatPrototypeGameMode::RequestRetryMatch()
{
	// Absolute travel makes checkpoints single-use. A fresh menu start never inherits them.
	FString Options(TEXT("AesirRetry=1"));
	if (CanRetryBoss()) Options += TEXT("?AesirRetryGate=") + RetryGate.ToString();
	else if (CanRetryBridge()) Options += TEXT("?AesirBridge=1?AesirRetryLesson=") + RetryBridgeLesson.ToString();
	else if (CanRetryTutorial()) Options += TEXT("?AesirRetryLesson=") + RetryTutorial.ToString();
	if (CanRetryBoss() || CanRetryTutorial() || CanRetryBridge())
	{
		for (TActorIterator<AAesirCompanionAIController> It(GetWorld()); It; ++It)
			It->AppendDiscoveryCheckpoint(Options);
	}
	return RequestReload(Options);
}

bool AAesirCombatPrototypeGameMode::RequestRestartFromBeginning() { return RequestReload(TEXT("AesirRetry=1")); }
bool AAesirCombatPrototypeGameMode::RequestReturnToMenu() { return RequestReload(FString()); }
bool AAesirCombatPrototypeGameMode::RequestQuitMatch()
{
	if (MatchResult == EAesirMatchResult::None || bTravelRequested) return false;
	bTravelRequested = true;
	UKismetSystemLibrary::QuitGame(this, UGameplayStatics::GetPlayerController(this, 0), EQuitPreference::Quit, false);
	return true;
}

void AAesirCombatPrototypeGameMode::UnbindMatchDeaths()
{
	if (auto* Health = PlayerHealth.Get(true)) Health->OnDeath.RemoveDynamic(this, &ThisClass::HandlePlayerDeath);
	if (auto* Health = BossHealth.Get(true)) Health->OnDeath.RemoveDynamic(this, &ThisClass::HandleEnemyDeath);
}

void AAesirCombatPrototypeGameMode::ClearMatchBindings()
{
	UnbindMatchDeaths();
	PlayerHealth.Reset(); BossHealth.Reset(); MatchPlayer.Reset(); MatchBoss.Reset();
}

void AAesirCombatPrototypeGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (GEngine && TravelFailureHandle.IsValid())
	{
		GEngine->OnTravelFailure().Remove(TravelFailureHandle);
		TravelFailureHandle.Reset();
	}
	GetWorldTimerManager().ClearTimer(BossEncounterTimer);
	GetWorldTimerManager().ClearTimer(BridgeTimer);
	GetWorldTimerManager().ClearTimer(ResultResolutionTimer);
	GetWorldTimerManager().ClearTimer(ExecutionSampleTimer);
	if (bPresentingExecution)
	{
		bPresentingExecution = false;
		FAesirExecutionCamera::End(Cast<ACharacter>(MatchPlayer.Get()));
	}
	ClearMatchBindings();
	OnMatchFinished.Clear();
	Super::EndPlay(EndPlayReason);
}
