// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "Abilities/AesirAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "BrainComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirBossDropGate.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "Tags/AesirGameplayTags.h"
#include "UObject/Package.h"

namespace AesirMainRouteSmoke
{
namespace
{
const FVector StartArea(-900.0, 185.0, 153.0);
const FVector TutorialFloor(6250.0, -1030.0, 2538.0);
const FVector CliffFloor(16845.0, 12020.0, 4180.0);
const FVector ArenaCenter(16940.0, 12715.0, 9215.0);
const FVector CliffTravelDirection(0.0, 1.0, 0.0);
const FName TutorialOpponentTag(TEXT("Aesir.TutorialOpponent"));
// Downward sweeps of the player capsule put the safe turn on the outer side of the arch.
const FVector FirstSwitchbackWalkPoints[] =
{
	FVector(286.0, 868.0, 432.0), FVector(286.0, 916.0, 454.0),
	FVector(322.0, 952.0, 461.0), FVector(358.0, 988.0, 464.0),
	FVector(394.0, 1024.0, 459.0), FVector(418.0, 1036.0, 455.0),
	FVector(454.0, 1012.0, 461.0), FVector(478.0, 976.0, 460.0),
	FVector(478.0, 928.0, 457.0), FVector(478.0, 868.0, 478.0)
};
// The Player capsule needs the left side of this stair approach. The Recast centerline
// can pass closer to the rubble than the wider player capsule can comfortably follow.
const FVector UpperStairWalkPoints[] =
{
	FVector(1030.0, 875.0, 1278.0), FVector(970.0, 755.0, 1320.0),
	FVector(970.0, 635.0, 1359.0), FVector(990.0, 515.0, 1423.0),
	FVector(990.0, 395.0, 1485.0), FVector(990.0, 275.0, 1525.0),
	FVector(990.0, 155.0, 1570.0), FVector(990.0, 75.0, 1603.0)
};
}

class FRun final : public TSharedFromThis<FRun>
{
public:
	explicit FRun(UWorld* InWorld)
		: World(InWorld), StartedAt(FPlatformTime::Seconds()),
		  bWalkRoute(FParse::Param(FCommandLine::Get(), TEXT("AesirMainRouteWalk"))) {}

	void Begin()
	{
		UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_BEGIN: authored Main; route=%s, physical cliff crossing."),
			bWalkRoute ? TEXT("full-walk") : TEXT("checkpoint-assisted"));
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(AsShared(), &FRun::Tick));
	}

private:
	enum class EStage : uint8
	{
		Menu,
		Opening,
		StartWalk,
		TutorialStreaming,
		TutorialWalking,
		Tutorial,
		CliffStreaming,
		CliffWalking,
		Cliff,
		BossIntro
	};

	bool Finish(const TCHAR* Error = nullptr) const
	{
		if (AActor* Host = StreamingHost.Get())
		{
			Host->Destroy();
		}
		const FString Position = Player.IsValid() ? Player->GetActorLocation().ToCompactString() : TEXT("unavailable");
		if (Error)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("MAIN_ROUTE_SMOKE_FAIL: stage=%d player=%s detail=%s"),
				static_cast<int32>(Stage), *Position, Error);
		}
		else
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("MAIN_ROUTE_SMOKE_PASS: player=%s route=%s tutorial=cleared cliff=descending intro_ticks=%d boss=%s alice=%s"),
				*Position, bWalkRoute ? TEXT("full-walk") : TEXT("checkpoint-assisted"), IntroTicks, *GetNameSafe(Boss.Get()),
				*Alice->GetActorLocation().ToCompactString());
		}
		FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
		return false;
	}

	bool SetCheckpoint(const FVector& Floor)
	{
		if (!StreamingHost.IsValid())
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transient;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AActor* Host = World->SpawnActor<AActor>(Floor, FRotator::ZeroRotator, Params);
			if (!Host)
			{
				return false;
			}
			USceneComponent* Root = NewObject<USceneComponent>(Host);
			Host->SetRootComponent(Root);
			Root->RegisterComponent();

			UWorldPartitionStreamingSourceComponent* Source = NewObject<UWorldPartitionStreamingSourceComponent>(Host);
			Source->RegisterComponent();
			Source->EnableStreamingSource();
			StreamingHost = Host;
			StreamingSource = Source;
		}
		StreamingHost->SetActorLocation(Floor);
		return true;
	}

	bool StagePlayerOnFloor(const FVector& Reference, const FRotator& Facing)
	{
		FHitResult FloorHit;
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(MainRouteSmokeFloor), false, Player.Get());
		if (!World->LineTraceSingleByChannel(FloorHit, Reference + FVector(0.0, 0.0, 120.0),
			Reference - FVector(0.0, 0.0, 160.0), ECC_Pawn, Query) || FloorHit.ImpactNormal.Z < 0.65)
		{
			return false;
		}
		const double HalfHeight = Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		const FVector Arrival = FloorHit.ImpactPoint + FVector(0.0, 0.0, HalfHeight + 3.0);
		Player->GetCharacterMovement()->StopMovementImmediately();
		if (!Player->TeleportTo(Arrival, Facing) || FVector::DistSquared2D(Player->GetActorLocation(), Arrival) > FMath::Square(80.0))
		{
			return false;
		}
		Player->GetController()->SetControlRotation(Facing);
		return true;
	}

	bool PlanWalk(const FVector& Destination, bool bApproachingTutorial)
	{
		UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World.Get());
		if (!Navigation) { return false; }

		TArray<FVector> Destinations;
		if (bApproachingTutorial)
		{
			Destinations.Append(FirstSwitchbackWalkPoints, UE_ARRAY_COUNT(FirstSwitchbackWalkPoints));
			Destinations.Append(UpperStairWalkPoints, UE_ARRAY_COUNT(UpperStairWalkPoints));
		}
		Destinations.Add(Destination);

		TArray<FVector> NewPath;
		FNavLocation Start;
		if (!Navigation->ProjectPointToNavigation(Player->GetActorLocation(), Start, FVector(130.0, 130.0, 210.0)))
		{
			return false;
		}
		for (const FVector& Target : Destinations)
		{
			FNavLocation End;
			if (!Navigation->ProjectPointToNavigation(Target, End, FVector(90.0, 90.0, 110.0)))
			{
				UE_LOG(LogAesirWarden, Error, TEXT("MAIN_ROUTE_SMOKE_WALK: could not project %s."), *Target.ToCompactString());
				return false;
			}
			const UNavigationPath* Path = UNavigationSystemV1::FindPathToLocationSynchronously(
				World.Get(), Start.Location, End.Location, Player.Get());
			if (!Path || !Path->IsValid() || Path->IsPartial() || Path->PathPoints.IsEmpty())
			{
				UE_LOG(LogAesirWarden, Error, TEXT("MAIN_ROUTE_SMOKE_WALK: no complete nav path from %s to %s."),
					*Start.Location.ToCompactString(), *End.Location.ToCompactString());
				return false;
			}
			for (const FVector& Point : Path->PathPoints)
			{
				if (NewPath.IsEmpty() || !NewPath.Last().Equals(Point, 10.0)) { NewPath.Add(Point); }
			}
			Start = End;
		}
		WalkPoints = MoveTemp(NewPath);
		WalkIndex = WalkPoints.Num() > 1 ? 1 : 0;
		BestWalkDistance = TNumericLimits<double>::Max();
		LastWalkProgressAt = FPlatformTime::Seconds();
		UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_WALK: heading to %s through %d nav waypoints."),
			*Destination.ToCompactString(), WalkPoints.Num());
		return true;
	}

	enum class EWalkStatus : uint8 { Moving, Arrived, Stalled };

	EWalkStatus FollowWalk()
	{
		const UCapsuleComponent* Capsule = Player->GetCapsuleComponent();
		UCharacterMovementComponent* Movement = Player->GetCharacterMovement();
		const FVector Position = Player->GetActorLocation();
		const FVector Feet = Position - FVector(0.0, 0.0, Capsule->GetScaledCapsuleHalfHeight());
		while (WalkPoints.IsValidIndex(WalkIndex))
		{
			const FVector& Waypoint = WalkPoints[WalkIndex];
			const FVector Difference = Waypoint - Feet;
			const double Distance = Difference.Size2D();
			const bool bAtFirstSwitchback = Waypoint.X >= 270.0 && Waypoint.X <= 505.0 &&
				Waypoint.Y >= 850.0 && Waypoint.Y <= 1050.0 && Waypoint.Z >= 400.0 && Waypoint.Z <= 520.0;
			const float ArrivalRadius = bAtFirstSwitchback ? 11.0f : (WalkIndex == WalkPoints.Num() - 1 ? 26.0f : 42.0f);
			if (Distance <= ArrivalRadius && FMath::Abs(Difference.Z) <= 90.0)
			{
				if (bAtFirstSwitchback && Movement->IsMovingOnGround())
				{
					Movement->StopMovementImmediately();
					const FVector& LastSwitchbackPoint = FirstSwitchbackWalkPoints[UE_ARRAY_COUNT(FirstSwitchbackWalkPoints) - 1];
					if (FVector::DistSquared2D(Waypoint, LastSwitchbackPoint) <= FMath::Square(4.0))
					{
						UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_WALK_SWITCHBACK: wide capsule cleared the outer arch turn at %s."),
							*Feet.ToCompactString());
					}
				}
				++WalkIndex;
				BestWalkDistance = TNumericLimits<double>::Max();
				continue;
			}

			const double Now = FPlatformTime::Seconds();
			const double ProgressDistance = Difference.Size();
			if (ProgressDistance < BestWalkDistance - 12.0)
			{
				BestWalkDistance = ProgressDistance;
				LastWalkProgressAt = Now;
			}
			const FVector Direction = Difference.GetSafeNormal2D();
			if (Now - LastWalkProgressAt > 8.0)
			{
				FHitResult Hit;
				const FCollisionQueryParams Params(SCENE_QUERY_STAT(MainRouteSmokeWalk), false, Player.Get());
				const float Radius = Capsule->GetScaledCapsuleRadius();
				const float HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
				World->SweepSingleByChannel(Hit, Position, Position + Direction * 120.0, FQuat::Identity, ECC_Pawn,
					FCollisionShape::MakeCapsule(Radius - 2.0f, HalfHeight - 2.0f), Params);
				UE_LOG(LogAesirWarden, Error,
					TEXT("MAIN_ROUTE_SMOKE_WALK_STALLED: waypoint=%d/%d feet=%s target=%s mode=%d velocity=%s hit=%s normal=%s"),
					WalkIndex, WalkPoints.Num(), *Feet.ToCompactString(), *WalkPoints[WalkIndex].ToCompactString(),
					static_cast<int32>(Movement->MovementMode), *Movement->Velocity.ToCompactString(),
					*GetNameSafe(Hit.GetActor()), *Hit.ImpactNormal.ToCompactString());
				return EWalkStatus::Stalled;
			}

			const float Throttle = bAtFirstSwitchback
				? FMath::Clamp(static_cast<float>(Distance / 118.0), 0.19f, 0.48f)
				: (Distance < 115.0 ? 0.42f : 1.0f);
			Player->AddMovementInput(Direction, Throttle);
			return EWalkStatus::Moving;
		}

		Player->GetCharacterMovement()->StopMovementImmediately();
		return EWalkStatus::Arrived;
	}

	bool ResolveActors()
	{
		for (TActorIterator<AAesirBossDropGate> It(World.Get()); It; ++It)
		{
			if (It->IsConfigured()) { Gate = *It; break; }
		}
		for (TActorIterator<AAesirCombatTutorial> It(World.Get()); It; ++It)
		{
			Tutorial = *It;
			break;
		}
		for (TActorIterator<AAesirCompanionCharacter> It(World.Get()); It; ++It)
		{
			if (It->GetCompanionId() == TEXT("companion.alice")) { Alice = *It; break; }
		}
		if (const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>())
		{
			Boss = Mode->GetMatchBoss();
		}
		return Tutorial.IsValid() && Gate.IsValid() && Alice.IsValid() && Boss.IsValid();
	}

	static bool IsAtArena(const AActor& Actor)
	{
		const FVector Location = Actor.GetActorLocation();
		return FMath::Abs(Location.X - ArenaCenter.X) <= 820.0 &&
			FMath::Abs(Location.Y - ArenaCenter.Y) <= 900.0 &&
			Location.Z >= ArenaCenter.Z && Location.Z <= ArenaCenter.Z + 450.0;
	}

	bool IsBossBrainRunning() const
	{
		const APawn* Pawn = Cast<APawn>(Boss.Get());
		const AAIController* AI = Pawn ? Cast<AAIController>(Pawn->GetController()) : nullptr;
		const UBrainComponent* Brain = AI ? AI->GetBrainComponent() : nullptr;
		return Brain && Brain->IsRunning();
	}

	bool Tick(float)
	{
		if (!World.IsValid() || FPlatformTime::Seconds() - StartedAt > (bWalkRoute ? 205.0 : 95.0))
		{
			return Finish(TEXT("Timed out waiting for the authored route."));
		}
		if (!Flow.IsValid())
		{
			for (TActorIterator<AAesirCampfireStart> It(World.Get()); It; ++It) { Flow = *It; break; }
			if (!Flow.IsValid()) { return true; }
		}

		const EAesirLevelFlowState Phase = Flow->GetFlowState();
		APlayerController* Controller = World->GetFirstPlayerController();
		switch (Stage)
		{
		case EStage::Menu:
			if (Phase == EAesirLevelFlowState::Uninitialized) { return true; }
			if (Phase != EAesirLevelFlowState::MainMenu) { return Finish(TEXT("Main has no startup menu.")); }
			if (Flow->RequestStartGame()) { Stage = EStage::Opening; }
			return true;

		case EStage::Opening:
			if (Phase == EAesirLevelFlowState::OpeningCinematic)
			{
				Flow->SkipOpeningCinematic();
				return true;
			}
			if (!Controller || Controller->IsMoveInputIgnored() || Phase == EAesirLevelFlowState::MainMenu)
			{
				return true;
			}
			Player = Cast<ACharacter>(Controller->GetPawn());
			if (!Player.IsValid()) { return true; }
			if (Phase != EAesirLevelFlowState::Exploration ||
				FVector::DistSquared(Player->GetActorLocation(), StartArea) > FMath::Square(275.0))
			{
				return Finish(TEXT("The gameplay handoff did not land at the foot of the authored stair route."));
			}
			InitialPawnPosition = Player->GetActorLocation();
			Stage = EStage::StartWalk;
			return true;

		default:
			break;
		}

		if (!Player.IsValid() || !Controller || Controller->GetPawn() != Player.Get())
		{
			return Finish(TEXT("The local player pawn was lost during the route."));
		}
		if (Stage == EStage::BossIntro)
		{
			if (Phase == EAesirLevelFlowState::BossIntro)
			{
				if (!Controller->IsMoveInputIgnored() || Flow->GetActiveEncounterBoss() || IsBossBrainRunning())
				{
					return Finish(TEXT("BossIntro did not hold player input and Boss combat."));
				}
				++IntroTicks;
				return true;
			}
			const UAesirHealthComponent* Health = Boss.IsValid() ? Boss->FindComponentByClass<UAesirHealthComponent>() : nullptr;
			const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
			if (Phase != EAesirLevelFlowState::BossCombat || IntroTicks < 2 || !bObservedDescent ||
				Controller->IsMoveInputIgnored() || !Tutorial.IsValid() || !Tutorial->IsComplete() ||
				!Boss.IsValid() || !Mode || Mode->GetMatchBoss() != Boss.Get() ||
				Flow->GetActiveEncounterBoss() != Boss.Get() || !Health || Health->IsDead() ||
				!FMath::IsNearlyEqual(Health->GetCurrentHealth(), Health->GetMaxHealth()) ||
				!Alice.IsValid() || !IsAtArena(*Player.Get()) || !IsAtArena(*Alice.Get()) || !IsAtArena(*Boss.Get()))
			{
				return Finish(TEXT("The introduction did not hand the real player, Alice and undamaged registered Boss into arena combat."));
			}
			return Finish();
		}
		if (Stage == EStage::Cliff && Phase == EAesirLevelFlowState::BossIntro)
		{
			if (!bObservedDescent)
			{
				return Finish(TEXT("The route entered BossIntro before the character was observed descending."));
			}
			Stage = EStage::BossIntro;
			UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_INTRO: physical cliff descent reached BossIntro."));
			return true;
		}
		if (Phase != EAesirLevelFlowState::Exploration || Flow->GetActiveEncounterBoss() || IsBossBrainRunning())
		{
			return Finish(TEXT("Boss combat started early, or the route changed phase before the cliff."));
		}

		switch (Stage)
		{
		case EStage::StartWalk:
			if (Player->GetActorLocation().X - InitialPawnPosition.X < 100.0)
			{
				Player->AddMovementInput(FVector::ForwardVector);
				return true;
			}
			UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_START: start=%s walked=%s"),
				*InitialPawnPosition.ToCompactString(), *Player->GetActorLocation().ToCompactString());
			if (bWalkRoute)
			{
				if (!ResolveActors() || !PlanWalk(TutorialFloor, true))
				{
					return Finish(TEXT("Could not start the continuous walk into the tutorial."));
				}
				Stage = EStage::TutorialWalking;
				return true;
			}
			if (!SetCheckpoint(TutorialFloor)) { return Finish(TEXT("Could not stream the tutorial checkpoint.")); }
			Stage = EStage::TutorialStreaming;
			return true;

		case EStage::TutorialWalking:
		{
			const EWalkStatus Status = FollowWalk();
			if (Status == EWalkStatus::Stalled) { return Finish(TEXT("The player stalled during the walk to the tutorial.")); }
			if (Status == EWalkStatus::Arrived || (Tutorial.IsValid() && Tutorial->IsActive()))
			{
				Player->GetCharacterMovement()->StopMovementImmediately();
				Stage = EStage::Tutorial;
			}
			return true;
		}

		case EStage::TutorialStreaming:
			if (!StreamingSource->IsStreamingCompleted() || !ResolveActors()) { return true; }
			if (!StagePlayerOnFloor(TutorialFloor, FRotator(0.0, 30.0, 0.0)))
			{
				return Finish(TEXT("The streamed tutorial floor does not support the real pawn."));
			}
			Stage = EStage::Tutorial;
			return true;

		case EStage::Tutorial:
			if (!Tutorial.IsValid()) { return Finish(TEXT("The tutorial disappeared during its fight.")); }
			if (Tutorial->IsComplete())
			{
				UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_TUTORIAL: real health defeat completed the authored lesson."));
				if (bWalkRoute)
				{
					if (!PlanWalk(CliffFloor, false)) { return Finish(TEXT("Could not start the continuous walk to the cliff.")); }
					Stage = EStage::CliffWalking;
					return true;
				}
				if (!SetCheckpoint(CliffFloor)) { return Finish(TEXT("Could not stream the cliff checkpoint.")); }
				Stage = EStage::CliffStreaming;
				return true;
			}
			if (!Tutorial->IsActive() || bTutorialDamageApplied) { return true; }
			for (TActorIterator<AActor> It(World.Get()); It; ++It)
			{
				if (!It->ActorHasTag(TutorialOpponentTag)) { continue; }
				AActor* Opponent = *It;
				UAbilitySystemComponent* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Opponent);
				const UAesirHealthComponent* Health = Opponent->FindComponentByClass<UAesirHealthComponent>();
				if (Opponent == Boss.Get() || !ASC || !Health || Health->IsDead() || Health->IsInvulnerable() ||
					ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable))
				{
					return Finish(TEXT("The tutorial did not activate its own damageable opponent."));
				}
				if (!bTutorialHitApplied)
				{
					TutorialHealthBeforeHit = Health->GetCurrentHealth();
					bTutorialHitApplied = true;
					ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), TutorialHealthBeforeHit * 0.8f);
					return true;
				}
				if (Health->GetCurrentHealth() >= TutorialHealthBeforeHit)
				{
					return Finish(TEXT("The tutorial opponent did not register a nonfatal practice hit."));
				}
				bTutorialDamageApplied = true;
				ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 0.0f);
				return true;
			}
			return Finish(TEXT("Could not find the configured tutorial opponent."));

		case EStage::CliffWalking:
		{
			const EWalkStatus Status = FollowWalk();
			if (Status == EWalkStatus::Stalled) { return Finish(TEXT("The player stalled during the walk to the cliff.")); }
			if (Status == EWalkStatus::Arrived)
			{
				Controller->SetControlRotation(FRotator(0.0, 90.0, 0.0));
				Stage = EStage::Cliff;
			}
			return true;
		}

		case EStage::CliffStreaming:
			if (!StreamingSource->IsStreamingCompleted()) { return true; }
			if (!Gate.IsValid() || !Gate->IsConfigured() || !StagePlayerOnFloor(CliffFloor, FRotator(0.0, 90.0, 0.0)))
			{
				return Finish(TEXT("Could not stage the pawn on the authored board approach."));
			}
			Stage = EStage::Cliff;
			return true;

		case EStage::Cliff:
		{
			const UCharacterMovementComponent* Movement = Player->GetCharacterMovement();
			if (!bJumpPressed && Movement->IsMovingOnGround())
			{
				Player->Jump();
				bJumpPressed = true;
			}
			if (Movement->IsFalling())
			{
				if (Movement->Velocity.Z < -50.0) { bObservedDescent = true; }
				if (bJumpPressed) { Player->StopJumping(); }
			}
			Player->AddMovementInput(CliffTravelDirection);
			return true;
		}

		default:
			return Finish(TEXT("Unexpected route smoke stage."));
		}
	}

	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AAesirCampfireStart> Flow;
	TWeakObjectPtr<AAesirBossDropGate> Gate;
	TWeakObjectPtr<AAesirCombatTutorial> Tutorial;
	TWeakObjectPtr<AAesirCompanionCharacter> Alice;
	TWeakObjectPtr<AActor> Boss;
	TWeakObjectPtr<ACharacter> Player;
	TWeakObjectPtr<AActor> StreamingHost;
	TWeakObjectPtr<UWorldPartitionStreamingSourceComponent> StreamingSource;
	FVector InitialPawnPosition = FVector::ZeroVector;
	TArray<FVector> WalkPoints;
	int32 WalkIndex = 0;
	double BestWalkDistance = TNumericLimits<double>::Max();
	double LastWalkProgressAt = 0.0;
	const double StartedAt;
	const bool bWalkRoute;
	EStage Stage = EStage::Menu;
	int32 IntroTicks = 0;
	float TutorialHealthBeforeHit = 0.0f;
	bool bTutorialHitApplied = false;
	bool bTutorialDamageApplied = false;
	bool bJumpPressed = false;
	bool bObservedDescent = false;
};

TSharedPtr<FRun> ActiveRun;
FAutoConsoleCommandWithWorld RunCommand(
	TEXT("Aesir.MainRoute.Smoke"),
	TEXT("Verify the authored Main tutorial and falling-only transfer via BossIntro. Add -AesirMainRouteWalk for the full walk."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main"))
		{
			UE_LOG(LogAesirWarden, Error, TEXT("MAIN_ROUTE_SMOKE_FAIL: run Aesir.MainRoute.Smoke in standalone /Game/Main."));
			FPlatformMisc::RequestExitWithStatus(false, 1);
			return;
		}
		if (!ActiveRun.IsValid())
		{
			ActiveRun = MakeShared<FRun>(World);
			ActiveRun->Begin();
		}
	}));
}

#endif
