// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AI/Boss/AesirBossTelemetryComponent.h"
#include "AIController.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "BrainComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/Button.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirBossDropGate.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "Tags/AesirGameplayTags.h"
#include "UI/AesirCombatResultWidget.h"
#include "UObject/Package.h"
#include "UnrealClient.h"

namespace AesirMainRouteSmoke
{
namespace
{
const FVector StartArea(-2230.0, -1600.0, 164.0);
const FVector StairFoot(-900.0, 185.0, 75.0);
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
		: World(InWorld), GameInstance(InWorld->GetGameInstance()), StartedAt(FPlatformTime::Seconds()),
		  bFollowCommand(FParse::Param(FCommandLine::Get(), TEXT("AesirFollowCommand"))),
		  bFollowWalk(bFollowCommand || FParse::Param(FCommandLine::Get(), TEXT("AesirFollowWalk"))),
		  bWalkRoute(bFollowWalk || FParse::Param(FCommandLine::Get(), TEXT("AesirMainRouteWalk"))),
		  bCheckpoints(FParse::Param(FCommandLine::Get(), TEXT("AesirCheckpointSmoke"))),
		  bFromBeginning(FParse::Param(FCommandLine::Get(), TEXT("AesirCheckpointFromBeginning"))) {}

	void Begin()
	{
		if (bFollowWalk)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("FOLLOW_WALK_BEGIN: campfire to tutorial, no assisted movement."));
		}
		else
		{
			UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_BEGIN: authored Main; route=%s, physical cliff crossing."),
				bWalkRoute ? TEXT("full-walk") : TEXT("checkpoint-assisted"));
		}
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
		BossIntro,
		Result,
		Travel,
		RetryLesson,
		RetryBoss,
		Restart
	};

	bool Finish(const TCHAR* Error = nullptr) const
	{
		if (AActor* Host = StreamingHost.Get())
		{
			Host->Destroy();
		}
		const FString Position = Player.IsValid() ? Player->GetActorLocation().ToCompactString() : TEXT("unavailable");
		if (bFollowWalk)
		{
			const FString Follower = Alice.IsValid() ? Alice->GetActorLocation().ToCompactString() : TEXT("unavailable");
			if (Error)
			{
				UE_LOG(LogAesirWarden, Error, TEXT("FOLLOW_WALK_FAIL: stage=%d waits=%d player=%s alice=%s detail=%s"),
					int32(Stage), FollowStops, *Position, *Follower, Error);
			}
			else
			{
				UE_LOG(LogAesirWarden, Display,
					TEXT("FOLLOW_WALK_PASS: waits=%d player=%s alice=%s max_gap_cm=%.1f max_stall_s=%.2f max_step_cm=%.1f"),
					FollowStops, *Position.Replace(TEXT(" "), TEXT("")), *Follower.Replace(TEXT(" "), TEXT("")),
					MaxGap, MaxStall, MaxStep);
			}
		}
		else if (Error)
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
			if (bCheckpoints)
			{
				UE_LOG(LogAesirWarden, Display, TEXT("CHECKPOINT_SMOKE_PASS: tutorial_retries=1 boss_retries=%d episodes=%d final=%s campfire=%s"),
					Episodes.Num() - 1, Episodes.Num(), bFromBeginning ? TEXT("from_beginning") : TEXT("menu"), *Position);
			}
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
			Destinations.Add(StairFoot);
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

	// Sample the real controller each frame. An end-position check alone would also pass
	// when an out-of-view recovery moved Alice past the stairs.
	bool CheckFollow(bool& bHold)
	{
		if (!Alice.IsValid() || !Tutorial.IsValid()) return Finish(TEXT("Lost Alice or tutorial."));
		const AAIController* AI = Cast<AAIController>(Alice->GetController());
		const UPathFollowingComponent* Path = AI ? AI->GetPathFollowingComponent() : nullptr;
		const UCharacterMovementComponent* Move = Alice->GetCharacterMovement();
		if (!Path || !Move) return Finish(TEXT("Alice has no path follower or movement component."));
		const FVector Here = Alice->GetActorLocation();
		const FVector Lead = Player->GetActorLocation();
		const FVector Offset = Lead - Here;
		const double Gap = Offset.Size();
		const double Time = World->GetTimeSeconds();
		if (PreviousSampleAt < 0.0)
		{
			if (FVector::DistSquared(Here, StartArea) > FMath::Square(680.0))
				return Finish(TEXT("Alice did not start near the campfire."));
			PreviousPlayer = Lead;
			LastProgressPosition = PreviousAlice = Here;
			LastProgressAt = PreviousSampleAt = Time;
		}
		const double Step = FVector::Dist(Here, PreviousAlice);
		MaxStep = FMath::Max(MaxStep, Step);
		MaxGap = FMath::Max(MaxGap, Gap);
		const double Delta = Time - PreviousSampleAt;
		const auto Jumped = [Delta](const TCHAR* Name, const UCharacterMovementComponent& Movement,
			const FVector& Previous, const FVector& Current)
		{
			const double Speed = FMath::Max(double(Movement.GetMaxSpeed()), Movement.Velocity.Size());
			const double Distance = FVector::Dist(Previous, Current);
			if (Distance <= 95.0 + Delta * (Speed + 160.0)) return false;
			UE_LOG(LogAesirWarden, Error, TEXT("FOLLOW_WALK_JUMP: actor=%s previous=%s now=%s dt=%.4f step=%.1f speed=%.1f"),
				Name, *Previous.ToCompactString(), *Current.ToCompactString(), Delta, Distance, Speed);
			return true;
		};
		if (Jumped(TEXT("player"), *Player->GetCharacterMovement(), PreviousPlayer, Lead) ||
			Jumped(TEXT("alice"), *Move, PreviousAlice, Here))
			return Finish(TEXT("A character moved discontinuously during the walk."));
		PreviousPlayer = Lead;
		PreviousAlice = Here;
		PreviousSampleAt = Time;
		const bool bNear = Gap <= 400.0 && FMath::Abs(Offset.Z) <= 120.0;
		if (bNear || FVector::DistSquared(Here, LastProgressPosition) > FMath::Square(32.0))
		{
			LastProgressAt = Time;
			LastProgressPosition = Here;
		}
		const double Stall = Time - LastProgressAt;
		MaxStall = FMath::Max(MaxStall, Stall);
		if (Time >= NextTraceAt)
		{
			NextTraceAt = Time + 0.5;
			const FVector Target = Path->GetCurrentTargetLocation();
			FHitResult Hit;
			if (Stall > 0.5)
			{
				const UCapsuleComponent* Cap = Alice->GetCapsuleComponent();
				const FCollisionQueryParams Query(SCENE_QUERY_STAT(FollowWalkBlocker), false, Alice.Get());
				World->SweepSingleByChannel(Hit, Here, Here + (Target - Here).GetSafeNormal2D() * 100.0,
					FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(Cap->GetScaledCapsuleRadius() - 2.0f,
						Cap->GetScaledCapsuleHalfHeight() - 2.0f), Query);
			}
			UE_LOG(LogAesirWarden, Display,
				TEXT("FOLLOW_WALK_TRACE: t=%.2f player=%s alice=%s gap=%.1f dz=%.1f stall=%.2f speed=%.1f mode=%d status=%d segment=%u partial=%d target=%s blocker=%s normal=%s"),
				Time, *Lead.ToCompactString(), *Here.ToCompactString(), Gap, Offset.Z, Stall, Move->Velocity.Size(),
				int32(Move->MovementMode), int32(Path->GetStatus()), Path->GetCurrentPathIndex(), int32(Path->HasPartialPath()),
				*Target.ToCompactString(), *GetNameSafe(Hit.GetActor()), *Hit.ImpactNormal.ToCompactString());
		}
		if (Stall > 5.0) return Finish(TEXT("Alice made no progress while separated for five seconds."));

		// Pause at the top landing, then at the cave approach, then at the lesson trigger.
		const bool bLesson = Tutorial->IsActive();
		if (bLesson && FollowStops < 2) return Finish(TEXT("Skipped a required walking checkpoint."));
		bHold = (FollowStops == 0 && Lead.Z > 2550.0 && Lead.X > 2100.0) ||
			(FollowStops == 1 && Lead.X > 5150.0 && Lead.Y < -450.0) || bLesson;
		if (!bHold) return true;
		Player->GetCharacterMovement()->StopMovementImmediately();
		if (FollowWaitAt < 0.0) FollowWaitAt = Time;
		if (Time - FollowWaitAt > 8.0) return Finish(TEXT("Alice failed to catch up at the same elevation."));
		if (!bNear || !Move->IsMovingOnGround() || Time - FollowWaitAt < 0.4) return true;
		++FollowStops;
		UE_LOG(LogAesirWarden, Display, TEXT("FOLLOW_WALK_READY: stop=%d waited=%.2f player=%s alice=%s gap=%.1f dz=%.1f"),
			FollowStops, Time - FollowWaitAt, *Lead.ToCompactString(), *Here.ToCompactString(), Gap, Offset.Z);
		FollowWaitAt = -1.0;
		LastWalkProgressAt = FPlatformTime::Seconds();
		return bLesson ? Finish() : true;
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

	const UAesirBossTelemetryComponent* GetTelemetry() const
	{
		const auto* Pawn = Cast<APawn>(Boss.Get());
		const auto* AI = Pawn ? Cast<AAesirBossAIController>(Pawn->GetController()) : nullptr;
		return AI ? AI->GetBossTelemetryComponent() : nullptr;
	}

	bool SetPracticeDamage() const
	{
		UAbilitySystemComponent* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player.Get());
		if (!ASC) { return false; }
		const auto HP = UAesirAttributeSet::GetHealthAttribute();
		const auto Pressure = UAesirPlayerAttributeSet::GetGuardPressureAttribute();
		const float Before = ASC->GetNumericAttribute(HP);
		ASC->SetNumericAttributeBase(HP, Before * 0.65f);
		ASC->SetNumericAttributeBase(Pressure, 35.0f);
		return ASC->GetNumericAttribute(HP) > 0.0f && ASC->GetNumericAttribute(HP) < Before &&
			ASC->GetNumericAttribute(Pressure) > 0.0f;
	}

	bool HasRecovered() const
	{
		const auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player.Get());
		const auto* Health = Player->FindComponentByClass<UAesirHealthComponent>();
		return ASC && Health && !Health->IsDead() && !Health->IsInvulnerable() &&
			!ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable) &&
			FMath::IsNearlyEqual(Health->GetCurrentHealth(), Health->GetMaxHealth()) &&
			FMath::IsNearlyEqual(ASC->GetNumericAttribute(UAesirAttributeSet::GetHealthAttribute()), Health->GetMaxHealth()) &&
			FMath::IsNearlyZero(ASC->GetNumericAttribute(UAesirPlayerAttributeSet::GetGuardPressureAttribute()));
	}

	bool CanPlay() const
	{
		const auto* PC = Cast<AAesirCombatPrototypePlayerController>(Player->GetController());
		return PC && !PC->GetCombatResultWidget() && !PC->IsMoveInputIgnored() && !PC->IsLookInputIgnored() &&
			!PC->bShowMouseCursor && Player->GetCharacterMovement()->MovementMode != MOVE_None;
	}

	bool DefeatPlayer()
	{
		auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Player.Get());
		const auto* Health = Player->FindComponentByClass<UAesirHealthComponent>();
		if (!ASC || !Health || !SetPracticeDamage()) { return Finish(TEXT("Could not prepare a checkpoint defeat.")); }
		ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 0.0f);
		if (!Health->IsDead()) { return Finish(TEXT("The player's lethal GAS change did not trigger death.")); }
		Stage = EStage::Result;
		ResultReadyAt = ScreenshotAt = 0.0;
		return true;
	}

	bool CheckArena()
	{
		const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		const auto* Health = Boss.IsValid() ? Boss->FindComponentByClass<UAesirHealthComponent>() : nullptr;
		const auto* Telemetry = GetTelemetry();
		if (!Mode || Mode->GetMatchResult() != EAesirMatchResult::None || !Boss.IsValid() ||
			Mode->GetMatchBoss() != Boss.Get() || Flow->GetActiveEncounterBoss() != Boss.Get() ||
			!Health || Health->IsDead() || Health->IsInvulnerable() ||
			!FMath::IsNearlyEqual(Health->GetCurrentHealth(), Health->GetMaxHealth()) ||
			!CanPlay() || !HasRecovered() || !Alice.IsValid() || !Alice->GetController() ||
			!IsAtArena(*Player.Get()) || !IsAtArena(*Alice.Get()) || !IsAtArena(*Boss.Get()))
		{
			return Finish(TEXT("Arena handoff left stale health, pressure, input, Alice or Boss state."));
		}
		int32 ActiveEpisodes = 0;
		for (TActorIterator<AAesirBossAIController> It(World.Get()); It; ++It)
		{
			const auto* Other = It->GetBossTelemetryComponent();
			if (Other && Other->IsEpisodeActive()) { ++ActiveEpisodes; }
		}
		if (!Telemetry || !Telemetry->IsEpisodeActive() || ActiveEpisodes != 1)
		{
			return Finish(TEXT("Expected exactly one active Boss telemetry episode."));
		}
		const auto Summary = Telemetry->GetEpisodeSummary();
		if (Summary.Result != EAesirBossEpisodeResult::InProgress || Summary.EpisodeId.IsEmpty() ||
			Episodes.Contains(Summary.EpisodeId)) { return Finish(TEXT("Missing or reused Boss episode.")); }
		CurrentEpisode = Summary.EpisodeId;
		Episodes.Add(CurrentEpisode);
		UE_LOG(LogAesirWarden, Display, TEXT("CHECKPOINT_SMOKE_READY: target=boss retry=%d click_to_control_s=%.3f episode=%s player=%s alice=%s"),
			Episodes.Num() - 1, Episodes.Num() == 1 ? 0.0 : FPlatformTime::Seconds() - ClickedAt, *CurrentEpisode,
			*Player->GetActorLocation().ToCompactString(), *Alice->GetActorLocation().ToCompactString());
		// Make a stale Boss distinguishable even if its actor has been moved back to the arena.
		auto* BossASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Boss.Get());
		if (!BossASC) { return Finish(TEXT("No ability system for the match Boss.")); }
		BossASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), Health->GetMaxHealth() * 0.8f);
		return DefeatPlayer();
	}

	bool ClickResult()
	{
		auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		const auto* PC = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
		if (!Mode || !PC) { return Finish(TEXT("Lost game mode or controller before the result.")); }
		if (Mode->GetMatchResult() == EAesirMatchResult::None) { return true; }
		const bool bLesson = Episodes.IsEmpty();
		const bool bFinal = Episodes.Num() == 4;
		auto* Widget = PC->GetCombatResultWidget();
		if (Mode->GetMatchResult() != EAesirMatchResult::Defeat || Flow->GetFlowState() != EAesirLevelFlowState::Results ||
			Mode->CanRetryTutorial() != bLesson || Mode->CanRetryBoss() == bLesson ||
			!Widget || !Widget->IsInViewport() || Widget->GetDisplayedResult() != EAesirMatchResult::Defeat)
		{
			return Finish(TEXT("Defeat did not present the expected checkpoint result."));
		}
		const auto* Telemetry = GetTelemetry();
		if (!Telemetry || Telemetry->IsEpisodeActive() || (!bLesson &&
			(Telemetry->GetEpisodeSummary().EpisodeId != CurrentEpisode ||
			 Telemetry->GetEpisodeSummary().Result != EAesirBossEpisodeResult::BossVictory)))
		{
			return Finish(TEXT("Defeat did not finalize the current Boss episode."));
		}
		const double Now = FPlatformTime::Seconds();
		if (Episodes.Num() <= 1)
		{
			if (ResultReadyAt == 0.0) { ResultReadyAt = Now; }
			if (Now - ResultReadyAt < 0.4) { return true; }
			if (ScreenshotAt == 0.0)
			{
				FScreenshotRequest::RequestScreenshot(bLesson ? TEXT("LessonResult") : TEXT("BossResult"), true, false);
				ScreenshotAt = Now;
				return true;
			}
			if (Now - ScreenshotAt < 0.2) { return true; }
		}
		const TCHAR* Action = !bFinal ? TEXT("BTN_Restart") :
			bFromBeginning ? TEXT("BTN_RestartFromBeginning") : TEXT("BTN_ReturnToMenu");
		UButton* Button = Cast<UButton>(Widget->GetWidgetFromName(FName(Action)));
		if (!Button || !Button->IsVisible() || !Button->GetIsEnabled())
		{
			return Finish(TEXT("The required checkpoint action is unavailable."));
		}
		UE_LOG(LogAesirWarden, Display, TEXT("CHECKPOINT_SMOKE_CLICK: episodes=%d action=%s"), Episodes.Num(), Action);
		ClickedAt = FPlatformTime::Seconds();
		Button->OnClicked.Broadcast();
		Stage = EStage::Travel;
		return true;
	}

	bool AwaitTravel()
	{
		UWorld* NextWorld = GameInstance.IsValid() ? GameInstance->GetWorld() : nullptr;
		if (!NextWorld || NextWorld == World.Get() || !NextWorld->HasBegunPlay()) { return true; }
		const auto* Mode = NextWorld->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		if (NextWorld->WorldType != EWorldType::Game || NextWorld->GetOutermost()->GetName() != TEXT("/Game/Main") ||
			!Mode || Mode->GetMatchResult() != EAesirMatchResult::None || (Boss.IsValid() && Mode->GetMatchBoss() == Boss.Get()))
		{
			return Finish(TEXT("The checkpoint action did not produce a fresh Main world."));
		}
		World = NextWorld;
		Flow.Reset();
		Tutorial.Reset();
		Gate.Reset();
		Player.Reset();
		Boss.Reset();
		Alice.Reset();
		StreamingHost.Reset();
		StreamingSource.Reset();
		Stage = Episodes.IsEmpty() ? EStage::RetryLesson : Episodes.Num() < 4 ? EStage::RetryBoss :
			bFromBeginning ? EStage::Restart : EStage::Menu;
		return true;
	}

	bool Tick(float)
	{
		const double Now = FPlatformTime::Seconds();
		if (bFollowWalk && (bCheckpoints || bFromBeginning || Now - StartedAt > 130.0))
		{
			return Finish(TEXT("Follow walk timed out or used incompatible checkpoint options."));
		}
		if (Now - StartedAt > (bWalkRoute ? 205.0 : 95.0) + (bCheckpoints ? 240.0 : 0.0))
		{
			return Finish(TEXT("Timed out waiting for the authored route."));
		}
		if (Stage == EStage::Travel)
		{
			return Now - ClickedAt > 60.0 ? Finish(TEXT("Checkpoint travel timed out.")) : AwaitTravel();
		}
		if (!World.IsValid()) { return Finish(TEXT("The Main world was lost outside result travel.")); }
		if (Stage == EStage::Result) { return ClickResult(); }
		if (!Flow.IsValid())
		{
			for (TActorIterator<AAesirCampfireStart> It(World.Get()); It; ++It) { Flow = *It; break; }
			if (!Flow.IsValid()) { return true; }
		}

		const EAesirLevelFlowState Phase = Flow->GetFlowState();
		APlayerController* Controller = World->GetFirstPlayerController();
		switch (Stage)
		{
		case EStage::RetryLesson:
		case EStage::RetryBoss:
		case EStage::Restart:
			if (Now - ClickedAt > 60.0) { return Finish(TEXT("Timed out restoring checkpoint control.")); }
			if (Phase == EAesirLevelFlowState::MainMenu || Phase == EAesirLevelFlowState::OpeningCinematic)
			{
				return Finish(TEXT("A direct retry displayed the menu or opening."));
			}
			if (Phase == EAesirLevelFlowState::Uninitialized || !Controller) { return true; }
			Player = Cast<ACharacter>(Controller->GetPawn());
			if (!Player.IsValid() || !ResolveActors()) { return true; }
			if (Stage == EStage::RetryBoss)
			{
				if (Phase == EAesirLevelFlowState::BossIntro)
				{
					const auto* Telemetry = GetTelemetry();
					if (!Controller->IsMoveInputIgnored() || Flow->GetActiveEncounterBoss() || IsBossBrainRunning() ||
						(Telemetry && Telemetry->IsEpisodeActive()))
					{
						return Finish(TEXT("A retry started fighting before arena streaming completed."));
					}
					return true;
				}
				return Phase == EAesirLevelFlowState::BossCombat ? CheckArena() :
					Finish(TEXT("The Boss checkpoint fell back to the wrong phase."));
			}
			if (Phase != EAesirLevelFlowState::Exploration) { return Finish(TEXT("Expected exploration after reload.")); }
			if (Stage == EStage::RetryLesson)
			{
				if (!Tutorial->IsActive()) { return true; }
				if (!CanPlay() || !HasRecovered() || Flow->GetActiveEncounterBoss() || IsBossBrainRunning() ||
					FVector::DistSquared(Player->GetActorLocation(), TutorialFloor) > FMath::Square(900.0))
				{
					return Finish(TEXT("The lesson retry did not restore the real player at the tutorial."));
				}
				bRetriedLesson = true;
				Stage = EStage::Tutorial;
				UE_LOG(LogAesirWarden, Display, TEXT("CHECKPOINT_SMOKE_READY: target=lesson retry=1 click_to_control_s=%.3f player=%s"),
					Now - ClickedAt, *Player->GetActorLocation().ToCompactString());
				return true;
			}
			// A direct restart and a new run from the menu share the campfire assertions.
			Stage = EStage::Opening;
			return true;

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
				FVector::DistSquared(Player->GetActorLocation(), StartArea) > FMath::Square(65.0))
			{
				return Finish(TEXT("The gameplay handoff did not keep the player at the campfire."));
			}
			if (bCheckpoints && Episodes.Num() == 4)
			{
				if (!ResolveActors()) { return true; }
				const auto* Telemetry = GetTelemetry();
				if (!bRetriedLesson || !CanPlay() || !HasRecovered() || !Telemetry || Telemetry->IsEpisodeActive() ||
					IsBossBrainRunning() || Flow->GetActiveEncounterBoss() || Tutorial->IsActive() || Tutorial->IsComplete())
				{
					return Finish(TEXT("The final campfire retained the previous checkpoint, input lock or episode."));
				}
				return Finish();
			}
			if (bFollowWalk)
			{
				if (!ResolveActors()) return true;
				bool bHold = false;
				if (!CheckFollow(bHold)) return false;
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
			return bCheckpoints ? CheckArena() : Finish();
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
			if (bFollowWalk)
			{
				bool bHold = false;
				if (!CheckFollow(bHold)) return false;
				if (bFollowCommand)
				{
					UCompanionChatSubsystem* Chat = GameInstance->GetSubsystem<UCompanionChatSubsystem>();
					const auto* AI = Cast<AAesirCompanionAIController>(Alice->GetController());
					if (!Chat || !AI) return Finish(TEXT("Missing companion command context."));
					if (!bSentWait)
					{
						bSentWait = Chat->SendChatMessage(TEXT("艾莉，原地等待"));
						return true;
					}
					if (!bSentFollow)
					{
						if (!AI->IsWaitingForPlayerCommand()) return true;
						if (WaitStartedAt < 0.0)
						{
							WaitStartedAt = World->GetTimeSeconds();
							WaitPosition = Alice->GetActorLocation();
						}
						if (FVector::Dist(WaitPosition, Alice->GetActorLocation()) > 10.0)
							return Finish(TEXT("Alice moved while instructed to wait."));
						if (World->GetTimeSeconds() - WaitStartedAt < 1.25)
						{
							Player->AddMovementInput(FVector(0.24, 0.97, 0.0).GetSafeNormal());
							return true;
						}
						bSentFollow = Chat->SendChatMessage(TEXT("艾莉，跟紧我"));
						return true;
					}
					if (!AI->IsFollowingPlayerCommand()) return true;
					UE_LOG(LogAesirWarden, Display, TEXT("FOLLOW_WALK_COMMAND: wait_then_follow=true"));
				}
			}
			if (FVector::DistSquared2D(Player->GetActorLocation(), InitialPawnPosition) < FMath::Square(100.0))
			{
				Player->AddMovementInput(FVector(0.24, 0.97, 0.0).GetSafeNormal());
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
			if (bFollowWalk)
			{
				const auto* AI = Alice.IsValid() ? Cast<AAesirCompanionAIController>(Alice->GetController()) : nullptr;
				if (bFollowCommand && (!AI || !AI->IsFollowingPlayerCommand()))
					return Finish(TEXT("Explicit follow stopped during the stair climb."));
				bool bHold = false;
				if (!CheckFollow(bHold)) return false;
				if (bHold) return true;
			}
			const EWalkStatus Status = FollowWalk();
			if (Status == EWalkStatus::Stalled) { return Finish(TEXT("The player stalled during the walk to the tutorial.")); }
			if (bFollowWalk && Status == EWalkStatus::Arrived)
				return Finish(TEXT("Reached the lesson floor without activating the tutorial."));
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
				if (bCheckpoints && bFromBeginning)
				{
					Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::K, IE_Released, 0));
					if (!bSkipPressed) { return Finish(TEXT("The lesson ended without the skip shortcut.")); }
				}
				if (bCheckpoints && (!bRetriedLesson || !bTutorialDamageApplied || !HasRecovered()))
				{
					return Finish(TEXT("Defeating the practice opponent did not restore HP and guard pressure."));
				}
				UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_TUTORIAL: lesson completed via %s."),
					bSkipPressed ? TEXT("practice restart and skip") : TEXT("opponent defeat"));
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
			if (bCheckpoints && bFromBeginning && bTutorialDamageApplied && !bSkipPressed)
			{
				// Require a neutral frame between the two long presses.
				if (World->GetTimeSeconds() - PracticeInputAt < 0.1) { return true; }
				PracticeInputAt = World->GetTimeSeconds();
				bSkipPressed = true;
				Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::K, IE_Pressed, 0));
				return true;
			}
			if (bSkipPressed && World->GetTimeSeconds() - PracticeInputAt > 2.0)
			{
				return Finish(TEXT("Holding the default skip key did not open the exit."));
			}
			if (!Tutorial->IsActive() || bTutorialDamageApplied) { return true; }
			if (bCheckpoints && !bRetriedLesson) { return DefeatPlayer(); }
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
					PracticeInputAt = World->GetTimeSeconds();
					ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), TutorialHealthBeforeHit * 0.8f);
					return true;
				}
				if (bCheckpoints && !bPracticeCaptured)
				{
					// Capture the defense prompt once the retry camera has faded back in.
					if (World->GetTimeSeconds() - PracticeInputAt < 0.45) { return true; }
					FScreenshotRequest::RequestScreenshot(TEXT("LessonPractice"), true, false);
					bPracticeCaptured = true;
					return true;
				}
				if (bCheckpoints && bFromBeginning && bRehearsePressed)
				{
					if (Health->GetCurrentHealth() < TutorialHealthBeforeHit)
					{
						return World->GetTimeSeconds() - PracticeInputAt < 2.0 ? true :
							Finish(TEXT("Holding the default retry key did not reset the opponent."));
					}
					Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::R, IE_Released, 0));
					if (!HasRecovered() || !SetPracticeDamage()) { return Finish(TEXT("Practice retry did not restore the player.")); }
					PracticeInputAt = World->GetTimeSeconds();
					bTutorialDamageApplied = true;
					return true;
				}
				if (Health->GetCurrentHealth() >= TutorialHealthBeforeHit)
				{
					return Finish(TEXT("The tutorial opponent did not register a nonfatal practice hit."));
				}
				if (bCheckpoints && !SetPracticeDamage()) { return Finish(TEXT("Could not lower HP and raise guard pressure.")); }
				if (bCheckpoints && bFromBeginning)
				{
					bRehearsePressed = true;
					PracticeInputAt = World->GetTimeSeconds();
					Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::R, IE_Pressed, 0));
					return true;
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
				if (bCheckpoints && !SetPracticeDamage()) { return Finish(TEXT("Could not prepare the arena recovery check.")); }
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
	TWeakObjectPtr<UGameInstance> GameInstance;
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
	const bool bFollowCommand;
	const bool bFollowWalk;
	bool bSentWait = false;
	bool bSentFollow = false;
	double WaitStartedAt = -1.0;
	FVector WaitPosition = FVector::ZeroVector;
	const bool bWalkRoute;
	FVector PreviousPlayer = FVector::ZeroVector;
	FVector PreviousAlice = FVector::ZeroVector;
	FVector LastProgressPosition = FVector::ZeroVector;
	double PreviousSampleAt = -1.0;
	double LastProgressAt = 0.0;
	double NextTraceAt = 0.0;
	double MaxGap = 0.0;
	double MaxStall = 0.0;
	double MaxStep = 0.0;
	double FollowWaitAt = -1.0;
	int32 FollowStops = 0;
	const bool bCheckpoints;
	const bool bFromBeginning;
	TSet<FString> Episodes;
	FString CurrentEpisode;
	double ResultReadyAt = 0.0;
	double ScreenshotAt = 0.0;
	double ClickedAt = 0.0;
	bool bRetriedLesson = false;
	bool bPracticeCaptured = false;
	bool bRehearsePressed = false;
	bool bSkipPressed = false;
	double PracticeInputAt = 0.0;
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
	TEXT("Verify Main tutorial and falling-only transfer. Add -AesirMainRouteWalk for the full walk, ")
	TEXT("-AesirFollowWalk to check Alice through the tutorial entrance, ")
	TEXT("-AesirCheckpointSmoke for checkpoint retries and optionally -AesirCheckpointFromBeginning to finish via restart."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main"))
		{
			UE_LOG(LogAesirWarden, Error, TEXT("MAIN_ROUTE_SMOKE_FAIL: run Aesir.MainRoute.Smoke in standalone /Game/Main."));
			if (!GIsEditor) FPlatformMisc::RequestExitWithStatus(false, 1);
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
