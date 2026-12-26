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
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "UI/AesirCombatHUDWidget.h"
#include "BrainComponent.h"
#include "Combat/AesirCombatComponent.h"
#include "AI/Boss/AesirBossActionComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Enemy/AesirFengMaoGuard.h"
#include "Characters/Player/AesirPlayerCharacter.h"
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
#include "Framework/Flow/AesirBossArenaPlatform.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Components/PostProcessComponent.h"
#include "UObject/UObjectIterator.h"
#include "Framework/Flow/AesirBossReveal.h"
#include "Framework/Flow/AesirBossEntrance.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "InputKeyEventArgs.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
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
const FVector DiscoveryStops[] = { FVector(3450, 355, 2535), FVector(5290, -1240, 2640) };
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
		  bWalkRoute(bFollowWalk || bDiscoverySmoke || FParse::Param(FCommandLine::Get(), TEXT("AesirMainRouteWalk"))),
		  bCheckpoints(FParse::Param(FCommandLine::Get(), TEXT("AesirCheckpointSmoke"))),
		  bFromBeginning(FParse::Param(FCommandLine::Get(), TEXT("AesirCheckpointFromBeginning"))) {}

	void Begin()
	{
		if (bJourneyProbe && (bFollowWalk || bAudioProbe || bCheckpoints ||
			FParse::Param(FCommandLine::Get(), TEXT("AesirFallProbe"))))
		{
			Finish(TEXT("Journey requires a continuous camp-to-arena run without short routes or staged deaths."));
			return;
		}
		if (bFollowWalk)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("FOLLOW_WALK_BEGIN: campfire to tutorial, no assisted movement."));
		}
		else
		{
			UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_BEGIN: authored Main; route=%s, physical cliff crossing."),
				bAudioProbe ? TEXT("audio-checkpoint") : bWalkRoute ? TEXT("full-walk") : TEXT("checkpoint-assisted"));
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
		FallProbe,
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
				*Position, bAudioProbe ? TEXT("audio-checkpoint") : bWalkRoute ? TEXT("full-walk") : TEXT("checkpoint-assisted"), IntroTicks, *GetNameSafe(Boss.Get()),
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

	bool StageAliceAtRune()
	{
		// Keep the player out of the approach path. The prop's authored inspection
		// point is a navigation target, not necessarily a capsule-safe spawn.
		const FVector Rune(3377., 24., 2535.);
		auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World.Get());
		if (!Nav || !Alice.IsValid()) return false;
		const auto* Capsule = Alice->GetCapsuleComponent();
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(AudioProbeFloor), false, Alice.Get());
		for (double Radius : {165., 210., 260.})
		{
			for (double Yaw : {45., 65., 25., 90., 5., 120., 145.})
			{
				FNavLocation Goal;
				const FVector At = Rune + FRotator(0., Yaw, 0.).Vector() * Radius;
				if (!Nav->ProjectPointToNavigation(At, Goal, FVector(60., 60., 110.))) continue;
				FHitResult Floor;
				if (!World->LineTraceSingleByChannel(Floor, Goal.Location + FVector(0.,0.,65.),
					Goal.Location - FVector(0.,0.,100.), ECC_Pawn, Query) ||
					!Alice->GetCharacterMovement()->IsWalkable(Floor)) continue;
				const FVector Center = Floor.ImpactPoint + FVector(0.,0., Capsule->GetScaledCapsuleHalfHeight() + 3.);
				if (FVector::Dist2D(Center, Rune) > 315. || FVector::Dist2D(Center, Player->GetActorLocation()) < 120. ||
					World->OverlapBlockingTestByProfile(Center, FQuat::Identity, Capsule->GetCollisionProfileName(),
						Capsule->GetCollisionShape(), Query)) continue;
				if (!Alice->TeleportTo(Center, (Rune - Center).GetSafeNormal2D().Rotation(), false, true)) continue;
				if (auto* AI = Alice->GetController()) AI->StopMovement();
				Alice->GetCharacterMovement()->StopMovementImmediately();
				Alice->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
				return true;
			}
		}
		return false;
	}

	bool PlanWalk(const FVector& Destination, bool bApproachingTutorial)
	{
		UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World.Get());
		if (!Navigation) { return false; }

		TArray<FVector> Destinations;
		if (bApproachingTutorial && bAudioProbe)
		{
			// Audio coverage begins on the rune floor. The normal discovery test still walks all stairs.
			Destinations.Add(DiscoveryStops[1]);
		}
		else if (bApproachingTutorial)
		{
			Destinations.Add(StairFoot);
			Destinations.Append(FirstSwitchbackWalkPoints, UE_ARRAY_COUNT(FirstSwitchbackWalkPoints));
			Destinations.Append(UpperStairWalkPoints, UE_ARRAY_COUNT(UpperStairWalkPoints));
			if (bDiscoverySmoke) Destinations.Append(DiscoveryStops, UE_ARRAY_COUNT(DiscoveryStops));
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
				if (bDiscoverySmoke && DiscoveryStop < UE_ARRAY_COUNT(DiscoveryStops) &&
					FVector::DistSquared2D(Waypoint, DiscoveryStops[DiscoveryStop]) < FMath::Square(40.0))
				{
					Movement->StopMovementImmediately();
					DiscoveryStarted = World->GetTimeSeconds();
					++WalkIndex;
					return EWalkStatus::Moving;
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
			if (bDiscoverySmoke)
			{
				AController* PC = Player->GetController();
				const FVector Look = WalkPoints[FMath::Min(WalkIndex + 1, WalkPoints.Num() - 1)] - Feet;
				PC->SetControlRotation(FMath::RInterpTo(PC->GetControlRotation(), FRotator(-10, Look.Rotation().Yaw, 0),
					World->GetDeltaSeconds(), 3.f));
			}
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
		if (bJourneyProbe && !bBridgeCrossed && AesirEncounter::InBridgeArea(Lead) &&
			AesirEncounter::InBridgeArea(Here) && Player->GetCharacterMovement()->IsMovingOnGround() && Move->IsMovingOnGround())
		{
			bBridgeCrossed = true;
			UE_LOG(LogAesirWarden, Display, TEXT("JOURNEY_BRIDGE: player=%s alice=%s gap_cm=%.1f"),
				*Lead.ToCompactString(), *Here.ToCompactString(), Gap);
		}
		if (PreviousSampleAt < 0.0)
		{
			if (FVector::DistSquared(Here, StartArea) > FMath::Square(680.0))
				return Finish(TEXT("Alice did not start near the campfire."));
			PreviousPlayer = Lead;
			LastProgressPosition = PreviousAlice = Here;
			LastProgressAt = PreviousSampleAt = Time;
		}
		if (bGestureSmoke && Move->IsMovingOnGround())
		{
			const bool bWalking = Alice->IsPlayingExplorationClip(TEXT("walk"));
			const bool bJogging = Alice->IsPlayingExplorationClip(TEXT("jog"));
			if (bWalking) ++WalkSamples;
			if (bJogging) ++JogSamples;
			if (FollowCamera.IsValid() && Time < FollowCameraUntil)
			{
				const FVector Eye = Here + Alice->GetActorForwardVector() * 210.0
					+ Alice->GetActorRightVector() * 185.0 + FVector(0, 0, 36);
				FollowCamera->SetActorLocationAndRotation(Eye, (Here - Eye).Rotation());
				if (bWalking && ++WalkFrames == 12)
					FScreenshotRequest::RequestScreenshot(TEXT("AliceWalk"), false, false);
				if (bJogging && ++JogFrames == 12)
					FScreenshotRequest::RequestScreenshot(TEXT("AliceJog"), false, false);
				if (!bWalking && WalkFrames < 12) WalkFrames = 0;
				if (!bJogging && JogFrames < 12) JogFrames = 0;
			}
			else if (FollowCamera.IsValid())
			{
				World->GetFirstPlayerController()->SetViewTarget(Player.Get());
				FollowCamera->Destroy();
				FollowCamera.Reset();
			}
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
		// Only the dedicated follow test forbids Alice's built-in catch-up teleport.
		if (Jumped(TEXT("player"), *Player->GetCharacterMovement(), PreviousPlayer, Lead) ||
			(!bJourneyProbe && Jumped(TEXT("alice"), *Move, PreviousAlice, Here)))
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
		if (!bJourneyProbe && Stall > 5.0) return Finish(TEXT("Alice made no progress while separated for five seconds."));

		// Full routes continue into the bridge and cliff section without the three scheduled stops.
		if (!bFollowWalk) return true;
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
		if (bLesson && bGestureSmoke)
		{
			if (WalkSamples < 10 || JogSamples < 10 || Alice->IsPlayingExplorationGesture())
				return Finish(TEXT("Missing exploration gait or stale animation during the tutorial."));
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_GAITS_PASS: walk=%d jog=%d"), WalkSamples, JogSamples);
		}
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

	bool CheckExplorationProgress(bool bNewRun) const
	{
		if (!FParse::Param(FCommandLine::Get(), TEXT("AesirStoryRetryProbe"))) return true;
		const auto* AI = Alice.IsValid() ? Cast<AAesirCompanionAIController>(Alice->GetController()) : nullptr;
		if (!AI) return false;
		const int32 ExpectedClues = !bNewRun && bDiscoverySmoke ? UE_ARRAY_COUNT(DiscoveryStops) : 0;
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_PROGRESS_PROBE: fresh=%d heard=%d clues=%d"),
			bNewRun, AI->HeardCampStory(), AI->GetDiscoveryCount());
		return AI->HeardCampStory() == !bNewRun && AI->GetDiscoveryCount() == ExpectedClues;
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
		if (!CheckExplorationProgress(false)) return Finish(TEXT("Alice lost exploration progress at the arena."));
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
		if (bJourneyProbe)
		{
			const auto* AliceAI = Cast<AAesirCompanionAIController>(Alice->GetController());
			if (!bBridgeCrossed || !AliceAI || AliceAI->GetDiscoveryCount() != UE_ARRAY_COUNT(DiscoveryStops))
				return Finish(TEXT("The party missed the bridge or lost a discovery on arena entry."));
			UE_LOG(LogAesirWarden, Display,
				TEXT("JOURNEY_PASS: discoveries=%d duel=%d road_kills=%d bridge=1 max_gap_cm=%.1f max_stall_s=%.2f overhead=%d fade=%d episode=%s"),
				AliceAI->GetDiscoveryCount(), bHitGuard, RoadKills, MaxGap, MaxStall, bOverhead, bDarkened, *CurrentEpisode);
			return Finish();
		}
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
		if (!Widget->IsDefeatReady()) return true;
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
			// The death camera may finish several seconds after checkpoint actions first appear.
			TArray<UUserWidget*> Pages;
			UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World.Get(), Pages, UAesirCombatResultWidget::StaticClass(), true);
			if (Pages.Num() != 1 || Pages[0] != Widget)
				return Finish(TEXT("Checkpoint defeat must keep exactly one result page."));
			const bool bHoldForDeathCamera = !bLesson && FParse::Param(FCommandLine::Get(), TEXT("AesirResultCapture"));
			if (Now - ResultReadyAt < (bHoldForDeathCamera ? 6.0 : 0.4)) { return true; }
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

	bool CheckCampFarewell(APlayerController* PC)
	{
		const double Now = World->GetTimeSeconds();
		if (CampProbeStart < 0.0) CampProbeStart = Now;
		if (Now - CampProbeStart > 18.0) return Finish(TEXT("Camp departure prompt or gesture timed out."));
		if (!Alice.IsValid() && !ResolveActors()) return true;
		auto* AI = Alice.IsValid() ? Cast<AAesirCompanionAIController>(Alice->GetController()) : nullptr;
		if (!AI) return Finish(TEXT("Missing Alice at camp."));
		const FVector Focus = Alice->GetActorLocation() - Player->GetActorLocation();
		PC->SetControlRotation(FMath::RInterpTo(PC->GetControlRotation(), Focus.Rotation(), World->GetDeltaSeconds(), 5.f));
		if (CampPressed < 0.0)
		{
			if (!AI->CanInspectDiscovery()) return true;
			if (CampReady < 0.0) CampReady = Now;
			if (Now - CampReady < 1.0) return true;
			FScreenshotRequest::RequestScreenshot(TEXT("CampPrompt"), true, false);
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Pressed, 0));
			CampPressed = Now;
			return true;
		}
		if (!bReleasedCamp)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Released, 0));
			bReleasedCamp = true;
		}
		if (Now - CampPressed < 0.25) return true;
		if (bSawCampLook)
		{
			if (StoryPressed < 0.0)
			{
				if (!AI->CanInspectDiscovery()) return true;
				if (StoryReady < 0.0) StoryReady = Now;
				if (!bCapturedStoryPrompt && Now - StoryReady >= 0.5)
				{
					FScreenshotRequest::RequestScreenshot(TEXT("CampStoryPrompt"), true, false);
					bCapturedStoryPrompt = true;
				}
				if (Now - StoryReady < 1.0) return true;
				PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Pressed, 0));
				StoryPressed = Now;
				return true;
			}
			if (!bReleasedStory)
			{
				PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Released, 0));
				bReleasedStory = true;
			}
			if (Now - StoryPressed < 1.2) return true;
			if (!AI->HeardCampStory() || AI->CanInspectDiscovery() || AI->GetDiscoveryCount() != 0 || AI->GetDiscoveryHint().IsEmpty())
				return Finish(TEXT("The camp story did not play independently of the clues."));
			if (!bCapturedStory)
			{
				FScreenshotRequest::RequestScreenshot(TEXT("CampStory"), true, false);
				bCapturedStory = true;
			}
			if (Now - StoryPressed < 3.1) return true;
			bCampProbeDone = true;
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_STORY_PROBE_PASS: heard=1 clues=0"));
			return true;
		}
		if (AI->GetDiscoveryCount() != 0 || AI->CanInspectDiscovery()) return Finish(TEXT("Camp dialogue advanced a clue or repeated."));
		if (!bSawCampNod)
		{
			if (!Alice->IsPlayingExplorationClip(TEXT("gesture.enthusiastic_nod")) || AI->GetDiscoveryHint().IsEmpty())
				return Finish(TEXT("Missing Alice departure nod or dialogue."));
			bSawCampNod = true;
			FScreenshotRequest::RequestScreenshot(TEXT("CampFarewell"), true, false);
		}
		if (Now - CampPressed < 1.2 || !Alice->IsPlayingExplorationGesture(false) ||
			Alice->IsPlayingExplorationClip(TEXT("gesture.enthusiastic_nod"))) return true;
		bSawCampLook = FParse::Param(FCommandLine::Get(), TEXT("AesirCampStoryProbe"));
		bCampProbeDone = !bSawCampLook;
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CAMP_PROBE_PASS: nodded=1 looked=1 clues=0"));
		return true;
	}

	bool ProbeGuide(APlayerController* PC)
	{
		auto* AI = Alice.IsValid() ? Cast<AAesirCompanionAIController>(Alice->GetController()) : nullptr;
		if (!AI || AI->GetDiscoveryCount() != 1) return Finish(TEXT("Guide requires a single previous discovery."));
		const double Now = World->GetTimeSeconds();
		LastWalkProgressAt = FPlatformTime::Seconds();
		if (GuideWaitAt < 0.)
		{
			Player->GetCharacterMovement()->StopMovementImmediately();
			GuideWaitAt = Now;
		}
		if (GuidePressedAt < 0.)
		{
			if (Now - GuideWaitAt > 16.) return Finish(TEXT("No second clue invitation during rest."));
			if (!AI->CanInspectDiscovery()) return true;
			if (GuideReadyAt < 0.)
			{
				GuideReadyAt = Now;
			}
			if (Now - GuideReadyAt < .8) return true;
			FScreenshotRequest::RequestScreenshot(TEXT("GuideOffer"), true, false);
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Pressed, 0));
			GuidePressedAt = Now;
			return true;
		}
		if (!bReleasedGuide)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Released, 0));
			bReleasedGuide = true;
		}
		if (Now - GuidePressedAt < 1.5) return true;
		if (!AI->IsGuidingToClue()) return Finish(TEXT("Alice did not accept the guide request."));
		bGuideAccepted = true;
		FScreenshotRequest::RequestScreenshot(TEXT("GuideStart"), true, false);
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_GUIDE_ACCEPTED: progress=1"));
		return true;
	}

	bool CheckDiscovery(APlayerController* PC)
	{
		auto* AI = Alice.IsValid() ? Cast<AAesirCompanionAIController>(Alice->GetController()) : nullptr;
		if (!AI) return Finish(TEXT("Missing exploration controller."));
		const double Now = World->GetTimeSeconds();
		const FVector Target = DiscoveryStop == 0 ? FVector(3377,24,2719) : FVector(5515,-1426,2660);
		const FRotator Look = (Target - Player->GetActorLocation() - FVector(0,0,65)).Rotation();
		PC->SetControlRotation(FMath::RInterpTo(PC->GetControlRotation(), Look, World->GetDeltaSeconds(), 5.f));
		LastWalkProgressAt = FPlatformTime::Seconds();
		if (bCheckDiscoveryInterruption && DiscoveryStop == 0 && !bInterruptionDone)
		{
			auto* ChatPC = Cast<AAesirCombatPrototypePlayerController>(PC);
			if (!ChatPC) return Finish(TEXT("Missing chat controller."));
			if (InterruptionStart < 0.0 && AI->CanInspectDiscovery())
			{
				InterruptionStart = Now;
				PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::Enter, IE_Pressed, 0));
				return true;
			}
			if (InterruptionStart >= 0.0)
			{
				if (Now - InterruptionStart < 0.35) return true;
				PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::Enter, IE_Released, 0));
				if (!ChatPC->IsCompanionChatOpen() || !AI->GetDiscoveryHint().IsEmpty() ||
					AI->InspectDiscovery() || AI->GetDiscoveryCount() != 0 ||
					(AI->GetBrainComponent() && AI->GetBrainComponent()->IsPaused()))
					return Finish(TEXT("Chat did not release the investigation or advanced an unexamined clue."));
				ChatPC->CloseCompanionChat();
				DiscoveryStarted = Now;
				bInterruptionDone = true;
				UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_INTERRUPT_PASS: chat=1 inspected=0"));
				return true;
			}
		}
		if (Now - DiscoveryStarted > (bJourneyProbe ? 35.0 : 14.0))
		{
			UE_LOG(LogAesirWarden, Error, TEXT("ALICE_DISCOVERY_TIMEOUT: stop=%d player=%s alice=%s hint=%s"),
				DiscoveryStop, *Player->GetActorLocation().ToCompactString(), *Alice->GetActorLocation().ToCompactString(),
				*AI->GetDiscoveryHint().ToString());
			return Finish(TEXT("Alice did not investigate the nearby prop."));
		}
		if (DiscoveryPressed < 0.0)
		{
			if (!AI->CanInspectDiscovery()) return true;
			if (DiscoveryReady < 0.0) DiscoveryReady = Now;
			if (Now - DiscoveryReady < 1.0) return true;
			if (!bCapturedPrompt)
			{
				if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(DiscoveryStop == 0 ? TEXT("RunePrompt") : TEXT("ChestPrompt"), true, false);
				bCapturedPrompt = true;
			}
			if (Now - DiscoveryReady < 3.5) return true;
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Pressed, 0));
			DiscoveryPressed = Now;
			return true;
		}
		if (!bReleasedInspect)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::F, IE_Released, 0));
			bReleasedInspect = true;
		}
		if (Now - DiscoveryPressed < 0.6) return true;
		if (AI->GetDiscoveryCount() != DiscoveryStop + 1 || AI->InspectDiscovery())
			return Finish(TEXT("Inspection did not register exactly once."));
		if (!bCapturedFinding)
		{
			if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(DiscoveryStop == 0 ? TEXT("RuneRead") : TEXT("ChestRead"), true, false);
			bCapturedFinding = true;
		}
		if (!bCapturedReaction && Now - DiscoveryPressed >= 3.0)
		{
			if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(DiscoveryStop == 0 ? TEXT("RuneReaction") : TEXT("ChestReaction"), true, false);
			bCapturedReaction = true;
		}
		if (Now - DiscoveryPressed < 3.8) return true;
		DiscoveryStarted = DiscoveryPressed = DiscoveryReady = -1.0;
		bReleasedInspect = bCapturedPrompt = bCapturedFinding = bCapturedReaction = false;
		if (++DiscoveryStop == UE_ARRAY_COUNT(DiscoveryStops))
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_PASS: inspected=2 duplicate=0"));
		return true;
	}

	bool CheckPresence(APlayerController* Controller)
	{
		auto* PC = Cast<AAesirCombatPrototypePlayerController>(Controller);
		if (!PC || !Player.IsValid() || !ResolveActors()) return Finish(TEXT("Missing interaction context."));
		const double Now = World->GetTimeSeconds();
		if (PresenceStart < 0.0) PresenceStart = Now;
		const double T = Now - PresenceStart;
		const FVector Offset = Player->GetActorLocation() - Alice->GetActorLocation();
		const double Gap = Offset.Size2D();
		const double Facing = FVector::DotProduct(Offset.GetSafeNormal2D(), Alice->GetActorForwardVector());
		if (T > 12.0) return Finish(TEXT("Alice did not approach and maintain conversation facing."));
		if (T < 1.8) return true;
		if (!bChatStarted)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::Enter, IE_Pressed, 0));
			bChatStarted = true;
			ChatStart = Now;
			return true;
		}
		if (!bChatKeyReleased)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::Enter, IE_Released, 0));
			bChatKeyReleased = true;
		}
		if (!PC->IsCompanionChatOpen() && Now - ChatStart < 0.5)
		{
			return true;
		}
		if (!PC->IsCompanionChatOpen()) return Finish(TEXT("Chat closed unexpectedly."));
		if (Now >= NextPresenceLog)
		{
			NextPresenceLog = Now + .5;
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CONVERSATION: gap=%.1f facing=%.3f speed=%.1f"),
				Gap, Facing, Alice->GetVelocity().Size2D());
		}
		if (Gap < 90.0) return Finish(TEXT("Companion crowded the player."));
		if (Gap > 161.0 || Facing < .94 || Alice->GetVelocity().Size2D() > 5.0)
		{
			FocusSince = -1.0;
			return true;
		}
		if (FocusSince < 0) FocusSince = Now;
		if (!bCapturedChat && Now - FocusSince > 0.9)
		{
			FScreenshotRequest::RequestScreenshot(TEXT("AliceChat"), true, false);
			bCapturedChat = true;
		}
		if (Now - FocusSince < 1.6 || Now - ChatStart < 3.0) return true;
		FScreenshotRequest::RequestScreenshot(TEXT("AliceApproach"), false, false);
		PC->CloseCompanionChat();
		if (PC->IsCompanionChatOpen() || PC->IsMoveInputIgnored())
			return Finish(TEXT("Conversation did not release control."));
		bPresenceDone = true;
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_PRESENCE_PASS: distance=%.1f facing=%.3f sustained=%.2f"),
			Gap, Facing, Now - FocusSince);
		return true;
	}

	bool CheckGestures(APlayerController* Controller)
	{
		if (!Alice.IsValid() || !GameInstance.IsValid()) return Finish(TEXT("Alice gesture context lost."));
		auto* Chat = GameInstance->GetSubsystem<UCompanionChatSubsystem>();
		auto* Anim = Alice->GetMesh()->GetAnimInstance();
		if (!Chat || !Anim) return Finish(TEXT("Missing chat subsystem or animation instance."));
		const double Now = World->GetTimeSeconds();
		if (GestureStep == 0)
		{
			if (!Alice->IsPlayingExplorationGesture(false)) return true;
			const FVector Focus = Alice->GetActorLocation() + FVector(0, 0, 36);
			const FVector CameraPosition = Focus + Alice->GetActorForwardVector() * 190.0
				+ Alice->GetActorRightVector() * 45.0 + FVector(0, 0, 9);
			auto* Camera = World->SpawnActor<ACameraActor>(CameraPosition, (Focus - CameraPosition).Rotation());
			if (!Camera) return Finish(TEXT("Preview camera spawn failed."));
			Camera->GetCameraComponent()->SetFieldOfView(58.0f);
			Controller->SetViewTarget(Camera);
			GestureStart = Now;
			++GestureStep;
		}
		const double Time = Now - GestureStart;
		if (Time > 0.26 && Time < 4.0 && GestureStep <= 5)
		{
			const USkeletalMeshComponent* Mesh = Alice->GetMesh();
			const double Shoulder = Mesh->GetSocketLocation(TEXT("clavicle_l")).Z;
			if (Mesh->GetSocketLocation(TEXT("hand_l")).Z > Shoulder - 15.0 ||
				Mesh->GetSocketLocation(TEXT("hand_r")).Z > Shoulder - 15.0)
				return Finish(TEXT("Alice returned to the aiming pose during a conversation."));
		}
		if (Time > 0.28 && GestureStep == 1)
		{
			FScreenshotRequest::RequestScreenshot(TEXT("AliceIdle"), false, false);
			++GestureStep;
		}
		if (Time > 1.15 && GestureStep == 2)
		{
			FScreenshotRequest::RequestScreenshot(TEXT("AliceScan"), false, false);
			FCompanionChatReply Reply;
			Reply.GestureId = TEXT("gesture.nod");
			Reply.CompanionId = TEXT("companion.other");
			UAnimMontage* Before = Anim->GetCurrentActiveMontage();
			Chat->OnReplyReceived.Broadcast(Reply);
			if (!Before || Anim->GetCurrentActiveMontage() != Before)
				return Finish(TEXT("Another agent changed Alice's gesture."));
			Reply.CompanionId = Alice->GetCompanionId().ToString();
			Chat->OnReplyReceived.Broadcast(Reply);
			if (!Alice->IsPlayingExplorationGesture() || Anim->GetCurrentActiveMontage() == Before)
				return Finish(TEXT("Alice did not transition to a nod."));
			++GestureStep;
		}
		if (Time > 1.67 && GestureStep == 3)
		{
			FScreenshotRequest::RequestScreenshot(TEXT("AliceNod"), false, false);
			++GestureStep;
		}
		if (Time > 2.65 && GestureStep == 4)
		{
			FCompanionChatReply Reply;
			Reply.CompanionId = Alice->GetCompanionId().ToString();
			Reply.GestureId = TEXT("gesture.think");
			Reply.bInterruptible = false;
			Chat->OnReplyReceived.Broadcast(Reply);
			UAnimMontage* Thought = Anim->GetCurrentActiveMontage();
			Reply.GestureId = TEXT("gesture.look_away");
			Chat->OnReplyReceived.Broadcast(Reply);
			if (!Thought || Anim->GetCurrentActiveMontage() != Thought)
				return Finish(TEXT("Conversation interrupted a protected gesture."));
			++GestureStep;
		}
		if (Time > 3.99 && GestureStep == 5)
		{
			FScreenshotRequest::RequestScreenshot(TEXT("AliceThink"), false, false);
			++GestureStep;
		}
		if (Time > 4.11 && GestureStep == 6)
		{
			Alice->StopCosmeticAnimationForAttack();
			if (Alice->IsPlayingExplorationGesture() || Anim->GetCurrentActiveMontage())
				return Finish(TEXT("Attack preparation left a gesture blocking the slot."));
			++GestureStep;
		}
		if (Time > 4.44 && GestureStep == 7)
		{
			if (!Alice->PlayExplorationGesture(TEXT("gesture.look_away")) ||
				!Alice->PlayExplorationGesture(TEXT("gesture.enthusiastic_nod"), true))
				return Finish(TEXT("Waiting and agreement clips are missing."));
			if (bFollowWalk)
			{
				FollowCamera = Cast<ACameraActor>(Controller->GetViewTarget());
				FollowCameraUntil = Now + 8.0;
			}
			else Controller->SetViewTarget(Player.Get());
			++GestureStep;
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_GESTURES_PASS: sit=1 rise=1 idle=1 lowered_hands=1 reply=1 interruption=1 attack_priority=1"));
		}
		return true;
	}

	// Keep walking until in blade reach, even between input samples. If the
	// approach is blocked on stairs, step around the obstruction and reacquire.
	void ApproachGuard(AAesirPlayerCharacter& Hero, const FVector& Delta, double Now)
	{
		const FVector Direction = Delta.GetSafeNormal2D();
		if (Delta.Size2D() > 105.) Hero.AddMovementInput(Direction);
		if (Delta.Size2D() > 125. && Hero.GetVelocity().Size2D() < 10.)
		{
			if (BlockedSince < 0.) BlockedSince = Now;
			if (Now - BlockedSince > .65)
			{
				StepAsideUntil = Now + .38;
				BlockedSince = -1.;
			}
		}
		else BlockedSince = -1.;
		if (Now < StepAsideUntil) Hero.AddMovementInput(FVector(-Direction.Y, Direction.X, 0.));
	}

	bool FightRoadGuard(APlayerController* PC)
	{
		auto* Hero = CastChecked<AAesirPlayerCharacter>(Player.Get());
		auto* Guard = RoadGuard.Get();
		if (Guard && !Guard->IsDead())
		{
			if (World->GetTimeSeconds() - RoadFightAt > 20.)
				return Finish(TEXT("A road guard failed to close or could not be defeated."));
			const FVector Delta = Guard->GetActorLocation() - Hero->GetActorLocation();
			PC->SetControlRotation(FMath::RInterpTo(PC->GetControlRotation(),
				FRotator(-8., Delta.Rotation().Yaw, 0.), World->GetDeltaSeconds(), 8.f));
			ApproachGuard(*Hero, Delta, World->GetTimeSeconds());
			if (Delta.Size2D() < 160. && World->GetTimeSeconds() >= NextSwing)
			{
				Hero->DoLightAttack();
				NextSwing = World->GetTimeSeconds() + .42;
			}
			return true;
		}
		if (!Guard) return Finish(TEXT("A road guard unloaded mid-fight."));
		RoadGuard.Reset();
		UE_LOG(LogAesirWarden, Display, TEXT("ROAD_GUARD_DEFEATED count=%d hp=%.0f"), ++RoadKills, Hero->GetGASHealth());
		if (!PlanWalk(CliffFloor, false)) return Finish(TEXT("Cannot resume walk after guard."));
		return true;
	}

	bool FightGuard(APlayerController* PC)
	{
		const double Now = World->GetTimeSeconds();
		if (Now - FMath::Max(PracticeTargetAt, GuardQueuedAt) > 32.0) return Finish(TEXT("Timed out fighting the second guard."));
		const auto* Enemy = Tutorial->GetChallengeOpponent();
		if (!IsValid(Enemy)) return true;
		const auto* HP = Enemy->FindComponentByClass<UAesirHealthComponent>();
		const auto* HeroHP = Player->FindComponentByClass<UAesirHealthComponent>();
		auto* Hero = Cast<AAesirPlayerCharacter>(Player.Get());
		if (!Hero || !HP || !HeroHP || Enemy == Boss.Get()) return Finish(TEXT("Invalid challenge participants."));
		if (HP->IsDead()) return true;
		const FVector Offset = Enemy->GetActorLocation() - Hero->GetActorLocation();
		PC->SetControlRotation(FMath::RInterpTo(PC->GetControlRotation(), FRotator(-8.0, Offset.Rotation().Yaw, 0.0), World->GetDeltaSeconds(), 8.f));
		if (GuardStartingHP < 0.f)
		{
			GuardStartingHP = HP->GetCurrentHealth();
			HeroStartingHP = HeroHP->GetCurrentHealth();
			UE_LOG(LogAesirWarden, Display, TEXT("GUARD_PROBE_START enemy=%.1f player=%.1f"), GuardStartingHP, HeroStartingHP);
		}
		// Observe the actual slot montages on the live guard before returning fire.
		if (bGuardComboProbe && GuardStep < 5)
		{
			static const FName Sequence[] = { TEXT("AM_FengMao_Primary_A"), TEXT("AM_FengMao_Primary_B"),
				TEXT("AM_FengMao_Primary_C"), TEXT("AM_FengMao_Primary_D"), TEXT("AM_FengMao_Ultimate_V2") };
			const auto* Anim = Enemy->GetMesh()->GetAnimInstance();
			const auto* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr;
			if (!Montage) return true;
			if (GuardStep > 0 && Montage->GetFName() == Sequence[GuardStep - 1]) return true;
			if (Montage->GetFName() != Sequence[GuardStep] ||
				!FMath::IsNearlyEqual(Montage->RateScale * Anim->Montage_GetPlayRate(Montage), .5f))
				return Finish(TEXT("Unexpected Feng Mao attack order or speed."));
			UE_LOG(LogAesirWarden, Display, TEXT("GUARD_COMBO_STEP %s half-speed hp=%.1f"), *Montage->GetName(), HeroHP->GetCurrentHealth());
			++GuardStep;
			if (GuardStep == 5) UltimateStartHP = HeroHP->GetCurrentHealth();
			return true;
		}
		if (bGuardComboProbe && HeroHP->GetCurrentHealth() >= UltimateStartHP) return true;
		// Wait for a real incoming hit. Attack only through normal player inputs.
		if (HeroHP->GetCurrentHealth() >= HeroStartingHP)
		{
			if (Now - GuardQueuedAt > 6.0 && !bCapturedApproach)
			{
				bCapturedApproach = true;
				if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(TEXT("GuardApproach"), true, false);
				UE_LOG(LogAesirWarden, Display, TEXT("GUARD_PROBE_APPROACH offset=%s mode=%d attacking=%d stunned=%d"),
					*Offset.ToCompactString(), int32(Enemy->GetCharacterMovement()->MovementMode),
					Enemy->IsAttacking(), Enemy->IsStunned());
			}
			return true;
		}
		if (GuardHitAt < 0.0)
		{
			GuardHitAt = Now;
			if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(TEXT("GuardAttack"), true, false);
		}
		ApproachGuard(*Hero, Offset, Now);
		if (!bHitGuard && HP->GetCurrentHealth() < GuardStartingHP && GuardSwings > 0)
		{
			bHitGuard = true;
			if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(TEXT("GuardFight"), true, false);
			UE_LOG(LogAesirWarden, Display, TEXT("GUARD_PROBE_HIT enemy=%.1f player=%.1f"),
				HP->GetCurrentHealth(), HeroHP->GetCurrentHealth());
		}
		if (Now - GuardHitAt >= 0.5 && Now >= NextSwing && Offset.Size2D() < 185.0)
		{
			Hero->DoLightAttack();
			++GuardSwings;
			NextSwing = Now + 0.38;
		}
		return true;
	}

	bool Tick(float)
	{
		const double Now = FPlatformTime::Seconds();
		if (bFollowWalk && (bCheckpoints || bFromBeginning || Now - StartedAt > 130.0))
		{
			return Finish(TEXT("Follow walk timed out or used incompatible checkpoint options."));
		}
		if (Now - StartedAt > ((bWalkRoute || bRoadProbe) ? 275.0 : 95.0) + (bCheckpoints ? 240.0 : 0.0))
		{
			return Finish(TEXT("Timed out waiting for the authored route."));
		}
		if (Stage == EStage::Travel)
		{
			return Now - ClickedAt > 60.0 ? Finish(TEXT("Checkpoint travel timed out.")) : AwaitTravel();
		}
		if (!World.IsValid()) { return Finish(TEXT("The Main world was lost outside result travel.")); }
		if (Stage == EStage::Result) { return ClickResult(); }
		if (Stage == EStage::FallProbe)
		{
			auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
			auto* PC = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
			const double Age = World->GetTimeSeconds() - FallStarted;
			if (!Mode || !PC || Age > (bVaultProbe ? 24. : 18.)) return Finish(TEXT("Lost unpaired victory sequence."));
			if (!bQueuedDeath)
			{
				if (Age < (bVaultProbe ? 6. : 2.))
				{
					if (bVaultProbe && Age > .87 && !bVaultFramed)
					{
						bVaultFramed = true;
						const FVector Here = Boss->GetActorLocation() + FVector(-165.,-430.,0.);
						if (!Player->TeleportTo(Here, FRotator(0.,70.,0.))) return Finish(TEXT("Unable to frame strike."));
						PC->SetControlRotation(FRotator(-13.,61.,0.));
					}
					// Optionally exercise the actual bound command before the first windup.
					if (bVaultProbe && bHUDProbe && bVaultFramed && OrderStep < 4)
					{
						if (OrderStep == 0 || (OrderStep == 2 && OrderIcon.IsValid() && Age > 1.38))
						{
							PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, PC->GetCompanionPoiseBurstKey(), IE_Pressed, 1.f));
							++OrderStep;
						}
						else if (OrderStep == 1 || OrderStep == 3)
						{
							PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, PC->GetCompanionPoiseBurstKey(), IE_Released, 0));
							++OrderStep;
						}
						else if (Age > 1.18 && !OrderIcon.IsValid())
						{
							TArray<UUserWidget*> Widgets;
							UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World.Get(), Widgets, UAesirCombatHUDWidget::StaticClass(), true);
							auto* Icon = Widgets.Num() == 1 ? Widgets[0]->GetWidgetFromName(TEXT("Img_AliceOrder")) : nullptr;
							if (!Icon || !Icon->IsVisible()) return Finish(TEXT("Arming Alice did not show the order icon."));
							FScreenshotRequest::RequestScreenshot(TEXT("VaultOrder"), true, false);
							OrderIcon = Icon;
						}
					}
					if (bVaultProbe && Age > 1.65)
					{
						auto* Attack = Boss->FindComponentByClass<UAesirCombatComponent>();
						auto* Enemy = Cast<APawn>(Boss.Get());
						auto* AI = Enemy ? Cast<AAesirBossAIController>(Enemy->GetController()) : nullptr;
						auto* Actions = AI ? AI->GetBossActionComponent() : nullptr;
						if (!Attack || !Actions) return Finish(TEXT("Missing arena action components."));
						if (!bVaultCast && !Attack->IsAttacking())
						{
							if (bHUDProbe)
							{
								auto* Support = PC->GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>();
								if (!OrderIcon.IsValid() || OrderIcon->IsVisible() || !Support || Support->IsPoiseBurstPending())
									return Finish(TEXT("Standby command did not clear on second press."));
							}
							Actions->TryExecuteAction(EAesirBossAction::UnblockableAreaSkill, Player.Get());
							bVaultCast = Attack->IsAttacking();
							CastAt = Age;
							if (bVaultCast) UE_LOG(LogAesirWarden, Display, TEXT("VAULT_PROBE: cast distance=%.0f"), Boss->GetDistanceTo(Player.Get()));
						}
						// Only inspect active, world-local systems at the sampled frames. An open
						// damage window alone does not prove that an effect made it onto the deck.
						auto HasEffect = [this](FName System)
						{
							for (TObjectIterator<UNiagaraComponent> It; It; ++It)
								if (It->GetWorld() == World.Get() && It->IsActive() && It->GetAsset() &&
									It->GetAsset()->GetFName() == System) return true;
							return false;
						};
						if (bVaultCast && VaultFrame == 0 && Age-CastAt > .42)
						{
							if (!HasEffect(TEXT("NS_Boundary_Cylinder")) || !HasEffect(TEXT("NS_Sword_Lightning")))
								return Finish(TEXT("Area windup missing ring or sword charge."));
							FScreenshotRequest::RequestScreenshot(TEXT("VaultCharge"), true, false);
							++VaultFrame;
						}
						if (bVaultCast && ContactAt == 0. && Attack->IsDamageWindowActive()) ContactAt = Age;
						if (ContactAt > 0. && VaultFrame == 1 && Age-ContactAt > .18)
						{
							FScreenshotRequest::RequestScreenshot(TEXT("VaultImpact"), true, false);
							++VaultFrame;
						}
						else if (VaultFrame == 2 && Age-ContactAt > .29)
						{
							if (!HasEffect(TEXT("NS_Sword_Lightning")) || !HasEffect(TEXT("NS_Dirt_Explosion_Medium")) ||
								!HasEffect(TEXT("NS_Hit_Ice_Once")))
								return Finish(TEXT("Missing lightning, ground impact or ice on the deck."));
							FScreenshotRequest::RequestScreenshot(TEXT("VaultAfter"), true, false);
							++VaultFrame;
						}
						else if (VaultFrame == 3 && Age-ContactAt > 1.5)
						{
							if (auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Boss.Get()))
								ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 70.f);
							++VaultFrame;
						}
						else if (VaultFrame == 4 && Age-ContactAt > 1.67)
						{
							if (!HasEffect(TEXT("NS_Sword_Lightning")) || !HasEffect(TEXT("NS_AuraFX_Lightning")) ||
								!HasEffect(TEXT("NS_Spark_Burst")))
								return Finish(TEXT("Phase transition missing its aura, arcs or sparks."));
							FScreenshotRequest::RequestScreenshot(TEXT("VaultPhase"), true, false);
							++VaultFrame;
						}
						else if (VaultFrame == 5 && Age-ContactAt > 2.05)
						{
							if (auto* FX = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
								FX->OnAliceSpeech.Broadcast(FText::FromString(TEXT("我拦住他了，快退！")), .8f);
							++VaultFrame;
						}
						else if (VaultFrame == 6 && Age-ContactAt > 2.4)
						{
							FScreenshotRequest::RequestScreenshot(TEXT("VaultCaption"), true, false);
							++VaultFrame;
						}
					}
					if (!bCapturedArena && Age >= .65)
					{
						int32 Fires = 0;
						for (TActorIterator<AAesirBossArenaPlatform> It(World.Get()); It; ++It)
						{
							if (bVaultProbe)
							{
								auto* Grade = It->FindComponentByClass<UPostProcessComponent>();
								float Distance = 0.f;
								if (!Grade || !PC->PlayerCameraManager || !Grade->GetProperties().bIsEnabled ||
									!Grade->EncompassesPoint(PC->PlayerCameraManager->GetCameraLocation(), 0.f, &Distance))
									return Finish(TEXT("Local arena grade missing at gameplay camera."));
							}
							for (const auto* Hearth : TInlineComponentArray<UNiagaraComponent*>(*It))
								if (Hearth->IsActive() && Hearth->GetAsset())
								{
									++Fires;
								}
						}
						if (Fires != 4) return Finish(TEXT("Expected all four arena fires on arrival."));
						UE_LOG(LogAesirWarden, Display, TEXT("ARENA_HEARTHS_READY: active=%d"), Fires);
						FScreenshotRequest::RequestScreenshot(TEXT("ArenaArrival"), false, false);
						bCapturedArena = true;
					}
					return true;
				}
				if (bVaultProbe && VaultFrame < 7) return Finish(TEXT("Vault presentation missed an attack window."));
				// Simulate a fatal hit without a heavy execution after a real arena handoff.
				auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Boss.Get());
				if (!ASC) return Finish(TEXT("Missing Boss ability system."));
				bQueuedDeath = true;
				ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), 0.f);
				return true;
			}
			const auto* Widget = PC->GetCombatResultWidget();
			if (Mode->IsPresentingVictory())
			{
				if (Widget && Widget->IsInViewport()) return Finish(TEXT("Result obscured victory shot."));
				if (Mode->IsAwaitingExecution())
				{
					const FVector Delta = Boss->GetActorLocation() - Player->GetActorLocation();
					if (Delta.Size2D() > 165.) Player->AddMovementInput(Delta.GetSafeNormal2D(), 1.f, true);
					if (Mode->IsExecutionReady()) bSawPrompt = Mode->ConfirmExecution();
				}
				if (Mode->IsPresentingExecution()) bSawFall = true;
				return true;
			}
			if (!Widget || !Widget->IsInViewport()) return true;
			if (!bSawFall || !bSawPrompt || Widget->GetDisplayedResult() != EAesirMatchResult::Victory)
				return Finish(TEXT("Missing prompt, paired execution or victory result."));
			UE_LOG(LogAesirWarden, Display, TEXT("UNPAIRED_VICTORY_PASS: prompt=1 execution=1 victory=1"));
			return Finish();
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
				if (!CheckExplorationProgress(false)) return Finish(TEXT("Alice lost exploration progress during lesson retry."));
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
			if (bGestureSmoke)
			{
				if (!ResolveActors() || !Controller || !Alice->IsPlayingExplorationClip(TEXT("rest")))
					return World->GetTimeSeconds() < 12.0f ? true : Finish(TEXT("No seated camp loop."));
				if (CampStart < 0)
				{
					const FVector Focus = Alice->GetActorLocation() - FVector(0,0,48);
					const FVector Eye = Focus + Alice->GetActorForwardVector() * 190.0
						+ Alice->GetActorRightVector() * 108.0 + FVector(0,0,55);
					auto* Camera = World->SpawnActor<ACameraActor>(Eye, (Focus - Eye).Rotation());
					if (!Camera) return Finish(TEXT("Camp camera spawn failed."));
					Camera->GetCameraComponent()->SetFieldOfView(62.f);
					PreviousView = Controller->GetViewTarget();
					Controller->SetViewTarget(Camera);
					CampStart = World->GetTimeSeconds();
				}
				const double Elapsed = World->GetTimeSeconds() - CampStart;
				if (Elapsed > .45 && !bCampShot)
				{
					FScreenshotRequest::RequestScreenshot(TEXT("AliceRest"), false, false);
					bCampShot = true;
				}
				if (Elapsed < 1.6) return true;
				if (Alice->GetMesh()->GetSocketLocation(TEXT("pelvis")).Z > Alice->GetActorLocation().Z - 35.0)
					return Finish(TEXT("Camp loop failed to lower Alice's hips."));
				if (PreviousView.IsValid()) Controller->SetViewTarget(PreviousView.Get());
			}
			if (Flow->RequestStartGame()) { Stage = EStage::Opening; }
			return true;

		case EStage::Opening:
			if (Phase == EAesirLevelFlowState::OpeningCinematic)
			{
				if (bGestureSmoke && !bSawRise)
				{
					if (!Alice.IsValid() || !Alice->IsPlayingExplorationClip(TEXT("rise")))
						return Finish(TEXT("Alice did not stand up at camp."));
					bSawRise = true;
				}
				if (bGestureSmoke && World->GetTimeSeconds() - CampStart < 2.7) return true;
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
				if (!CheckExplorationProgress(true)) return Finish(TEXT("New run inherited exploration progress."));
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
			if (bGestureSmoke && (!bSawRise || Alice->IsPlayingExplorationClip(TEXT("rest")) || Alice->IsPlayingExplorationClip(TEXT("rise"))))
				return Finish(TEXT("Camp gesture survived gameplay handoff."));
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
				if (const auto* Camera = Cast<ACameraActor>(Controller->GetViewTarget());
					Camera && Player->GetCharacterMovement()->IsFalling())
				{
					const double Drop = EdgeHeight - Player->GetActorLocation().Z;
					if (!bOverhead && Drop > 380. && Camera->GetActorRotation().Pitch < -70. &&
						Camera->GetActorLocation().Z > EdgeHeight + 180.)
					{
						bOverhead = true;
						if (FParse::Param(FCommandLine::Get(), TEXT("AesirDropCapture")))
							FScreenshotRequest::RequestScreenshot(TEXT("CliffOverhead"), true, false);
					}
					if (Drop > 650. && Controller->PlayerCameraManager && Controller->PlayerCameraManager->FadeAmount > .8f)
						bDarkened = true;
				}
				if (!bJourneyProbe && !bCapturedStrike && (bDiscoverySmoke || bVaultProbe))
				{
					auto* Enemy = Cast<ACharacter>(Boss.Get());
					auto* Anim = Enemy && Enemy->GetMesh() ? Enemy->GetMesh()->GetAnimInstance() : nullptr;
					auto* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr;
					// Allow the strike emitters a few frames to become visible.
					if (Montage && Anim->Montage_GetPosition(Montage) >= Montage->GetPlayLength() * (AesirBossReveal::Strike + .014f))
					{
						FScreenshotRequest::RequestScreenshot(TEXT("BossRevealStrike"), false, false);
						bCapturedStrike = true;
					}
				}
				++IntroTicks;
				return true;
			}
			const UAesirHealthComponent* Health = Boss.IsValid() ? Boss->FindComponentByClass<UAesirHealthComponent>() : nullptr;
			const auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
			if (!bOverhead || !bDarkened)
				return Finish(TEXT("Cliff descent did not frame the abyss and fade before transfer."));
			if (Phase != EAesirLevelFlowState::BossCombat || IntroTicks < 2 || !bObservedDescent ||
				Controller->IsMoveInputIgnored() || !Tutorial.IsValid() || !Tutorial->IsComplete() ||
				!Boss.IsValid() || !Mode || Mode->GetMatchBoss() != Boss.Get() ||
				Flow->GetActiveEncounterBoss() != Boss.Get() || !Health || Health->IsDead() ||
				!FMath::IsNearlyEqual(Health->GetCurrentHealth(), Health->GetMaxHealth()) ||
				!Alice.IsValid() || !IsAtArena(*Player.Get()) || !IsAtArena(*Alice.Get()) || !IsAtArena(*Boss.Get()))
			{
				return Finish(TEXT("The introduction did not hand the real player, Alice and undamaged registered Boss into arena combat."));
			}
			if (bDiscoverySmoke || bPresenceSmoke)
			{
				const auto* AI = Cast<AAesirCompanionAIController>(Alice->GetController());
				if (!AI || !AI->GetDiscoveryHint().IsEmpty() || AI->CanInspectDiscovery())
					return Finish(TEXT("Investigation survived arena entry."));
			}
			if (!bCheckpoints && FParse::Param(FCommandLine::Get(), TEXT("AesirFallProbe")))
			{
				FallStarted = World->GetTimeSeconds();
				if (bVaultProbe)
				{
					auto* Pawn = Cast<APawn>(Boss.Get());
					auto* AI = Pawn ? Cast<AAIController>(Pawn->GetController()) : nullptr;
					if (AI && AI->GetBrainComponent()) AI->GetBrainComponent()->StopLogic(TEXT("Vault FX capture"));
				}
				Stage = EStage::FallProbe;
				return true;
			}
			return (bCheckpoints || bJourneyProbe) ? CheckArena() : Finish();
		}
		if (Stage == EStage::Cliff && Phase == EAesirLevelFlowState::BossIntro)
		{
			if (!bObservedDescent)
			{
				return Finish(TEXT("The route entered BossIntro before the character was observed descending."));
			}
			if (!Boss.IsValid() || Boss->IsHidden()) return Finish(TEXT("Boss missing at the reveal."));
			EdgeHeight = Player->GetActorLocation().Z;
			Stage = EStage::BossIntro;
			UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_INTRO: physical cliff descent reached BossIntro."));
			return true;
		}
		if (Phase != EAesirLevelFlowState::Exploration || Flow->GetActiveEncounterBoss() || IsBossBrainRunning())
		{
			return Finish(TEXT("Boss combat started early, or the route changed phase before the cliff."));
		}

		if (bJourneyProbe && (Stage == EStage::TutorialWalking || Stage == EStage::CliffWalking))
		{
			if (!Boss.IsValid() || !Boss->IsHidden()) return Finish(TEXT("Boss missing or exposed before the drop."));
			bool bHold = false;
			if (!CheckFollow(bHold)) return false;
		}

		switch (Stage)
		{
		case EStage::StartWalk:
			if (bCampProbe && !bCampProbeDone) return CheckCampFarewell(Controller);
			if (bPresenceSmoke && !bPresenceDone) return CheckPresence(Controller);
			if (bGestureSmoke && GestureStep < 8) return CheckGestures(Controller);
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
			if (bAudioProbe)
			{
				if (!SetCheckpoint(DiscoveryStops[0])) return Finish(TEXT("Cannot stream the rune checkpoint."));
				Stage = EStage::TutorialStreaming;
				return true;
			}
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
			if (bGuideProbe && DiscoveryStop == 1 && !bGuideAccepted &&
				FVector::Dist2D(Player->GetActorLocation(), DiscoveryStops[1]) < 1180.)
				return ProbeGuide(Controller);
			if (DiscoveryStarted >= 0.0) return CheckDiscovery(Controller);
			if (bPresenceSmoke && RouteCaptureAt < 0.0)
			{
				for (TActorIterator<AAesirBossEntrance> It(World.Get()); It; ++It)
					if (It->IsRouteMarkerOnly() && It->IsOnApproach(Player->GetActorLocation()))
					{
						RouteCaptureAt = World->GetTimeSeconds() + 0.5;
						break;
					}
			}
			if (RouteCaptureAt > 0.0 && World->GetTimeSeconds() >= RouteCaptureAt)
			{
				FScreenshotRequest::RequestScreenshot(TEXT("AliceRoute"), true, false);
				RouteCaptureAt = 0.0;
			}
			if (bFollowWalk || (bPresenceSmoke && !bJourneyProbe))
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
				if (bDiscoverySmoke && DiscoveryStop != UE_ARRAY_COUNT(DiscoveryStops))
					return Finish(TEXT("A discovery was skipped before the tutorial."));
				Stage = EStage::Tutorial;
			}
			return true;
		}

		case EStage::TutorialStreaming:
			if (!StreamingSource->IsStreamingCompleted() || !ResolveActors()) { return true; }
			if (bAudioProbe)
			{
				if (!StagePlayerOnFloor(DiscoveryStops[0], FRotator(0., -100., 0.)) || !PlanWalk(TutorialFloor, true))
					return Finish(TEXT("Cannot start the audio route at the rune checkpoint."));
				if (!StageAliceAtRune()) return Finish(TEXT("Cannot place Alice near the rune."));
				DiscoveryStarted = World->GetTimeSeconds();
				Stage = EStage::TutorialWalking;
				return true;
			}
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
				if (bDiscoverySmoke && FParse::Param(FCommandLine::Get(), TEXT("AesirLessonReactionProbe")))
				{
					if (LessonCompletedAt < 0.0) LessonCompletedAt = World->GetTimeSeconds();
					if (World->GetTimeSeconds() - LessonCompletedAt < 5.5) return true;
				}
				if (bCheckpoints && bFromBeginning)
				{
					Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::K, IE_Released, 0));
					if (!bSkipPressed) { return Finish(TEXT("The lesson ended without the skip shortcut.")); }
				}
				if (bGuardProbe && (!bHitGuard || !HasRecovered() || Tutorial->GetChallengeOpponent()))
					return Finish(TEXT("Guard duel did not complete and restore the player."));
				if (bCheckpoints && (!bRetriedLesson || !bTutorialDamageApplied || !HasRecovered()))
				{
					return Finish(TEXT("Defeating the practice opponent did not restore HP and guard pressure."));
				}
				UE_LOG(LogAesirWarden, Display, TEXT("MAIN_ROUTE_SMOKE_TUTORIAL: lesson completed via %s."),
					bSkipPressed ? TEXT("practice restart and skip") : TEXT("opponent defeat"));
				if (bWalkRoute || bRoadProbe)
				{
					if (!PlanWalk(CliffFloor, false)) { return Finish(TEXT("Could not start the continuous walk to the cliff.")); }
					Stage = EStage::CliffWalking;
					return true;
				}
				if (!SetCheckpoint(CliffFloor)) { return Finish(TEXT("Could not stream the cliff checkpoint.")); }
				Stage = EStage::CliffStreaming;
				return true;
			}
			if (!bGuardProbe && bTutorialDamageApplied && Tutorial->GetChallengeOpponent())
			{
				Tutorial->GetChallengeOpponent()->GetAbilitySystemComponent()->SetNumericAttributeBase(
					UAesirAttributeSet::GetHealthAttribute(), 0.f);
				return true;
			}
			if (bGuardProbe && bGuardReleased && !Tutorial->IsGuardChallengeQueued()) return FightGuard(Controller);
			if (bGuardProbe && Tutorial->IsActive())
			{
				const FKey Key = Tutorial->GetGuardChallengeKey();
				if (GuardQueuedAt < 0.0)
				{
					GuardQueuedAt = World->GetTimeSeconds();
					if (!Tutorial->IsGuardChallengeQueued())
						Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, Key, IE_Pressed, 0));
					return true;
				}
				if (!bGuardReleased)
				{
					if (!Tutorial->IsGuardChallengeQueued())
						return World->GetTimeSeconds() - GuardQueuedAt < 1.0 ? true : Finish(TEXT("Guard key was ignored."));
					Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, Key, IE_Released, 0));
					bGuardReleased = true;
					if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(TEXT("GuardQueued"), true, false);
				}
				if (World->GetTimeSeconds() - GuardQueuedAt < 0.75) return true;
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
			if (FParse::Param(FCommandLine::Get(), TEXT("AesirDropCapture")) && GuideStep < 7)
			{
				const double GuideTime = World->GetTimeSeconds();
				if (GuideStep == 0) { NextGuideStep = GuideTime + .65; ++GuideStep; }
				if (GuideTime < NextGuideStep) return true;
				if (GuideStep == 1 || GuideStep == 4)
				{
					FScreenshotRequest::RequestScreenshot(GuideStep == 1 ? TEXT("SkillsAuto") : TEXT("SkillsHidden"), true, false);
					NextGuideStep = GuideTime + .12;
				}
				else
				{
					const bool bPressed = GuideStep == 2 || GuideStep == 5;
					Controller->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::P, bPressed ? IE_Pressed : IE_Released, 0));
					NextGuideStep = GuideTime + (bPressed ? .1 : .45);
				}
				++GuideStep;
				return true;
			}
			if (GuideStep == 7)
			{
				if (World->GetTimeSeconds() < NextGuideStep) return true;
				FScreenshotRequest::RequestScreenshot(TEXT("SkillsReopened"), true, false);
				++GuideStep;
				return true;
			}
			if (bCheckpoints && !bRetriedLesson) { return DefeatPlayer(); }
			if (AActor* Opponent = Tutorial->GetActiveOpponent())
			{
				// Clear nearby practice guards first, then follow the lesson owner.
				// Cave and Cave2 share a tag even while their corpses dissolve.
				if (bGuardProbe)
				{
					for (TActorIterator<AAesirFengMaoGuard> It(World.Get()); It; ++It)
					{
						if (*It != Opponent && It->ActorHasTag(TutorialOpponentTag) && !It->IsDead() &&
							!It->IsHidden() && It->GetDistanceTo(Opponent) < 850.f)
						{
							Opponent = *It;
							break;
						}
					}
				}
				UAbilitySystemComponent* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Opponent);
				const UAesirHealthComponent* Health = Opponent->FindComponentByClass<UAesirHealthComponent>();
				if (Opponent == Boss.Get() || !ASC || !Health || Health->IsDead() || Health->IsInvulnerable() ||
					ASC->HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable))
				{
					return Finish(TEXT("The tutorial did not activate its own damageable opponent."));
				}
				if (bGuardProbe)
				{
					// Walk up to the trainer and defeat both rounds through player input.
					const double PracticeTime = World->GetTimeSeconds();
					if (PracticeTarget.Get() != Opponent)
					{
						PracticeTarget = Opponent;
						PracticeTargetAt = PracticeTime;
						UE_LOG(LogAesirWarden, Display, TEXT("GUARD_PROBE_TARGET actor=%s trainer=%d health=%.1f"),
							*Opponent->GetName(), Opponent == Tutorial->GetActiveOpponent(), Health->GetCurrentHealth());
					}
					if (PracticeTime - PracticeTargetAt > 16.0) return Finish(TEXT("Could not defeat the trainer with light attacks."));
					auto* Hero = CastChecked<AAesirPlayerCharacter>(Player.Get());
					const FVector Delta = Opponent->GetActorLocation() - Hero->GetActorLocation();
					Controller->SetControlRotation(FMath::RInterpTo(Controller->GetControlRotation(),
						FRotator(-8.0, Delta.Rotation().Yaw, 0.0), World->GetDeltaSeconds(), 6.f));
					ApproachGuard(*Hero, Delta, PracticeTime);
					if (PracticeTime >= NextRangeLog)
					{
						UE_LOG(LogAesirWarden, Display, TEXT("GUARD_PROBE_RANGE offset=%s facing=%.2f health=%.1f"),
							*Delta.ToCompactString(), FVector::DotProduct(Hero->GetActorForwardVector(), Delta.GetSafeNormal2D()), Health->GetCurrentHealth());
						NextRangeLog = PracticeTime + 1.;
					}
					if (Delta.Size2D() < 160.0 && PracticeTime >= NextSwing)
					{
						Hero->DoLightAttack();
						NextSwing = PracticeTime + 0.38;
					}
					return true;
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
			if (Boss.IsValid() && !Boss->IsHidden()) return Finish(TEXT("Boss visible on the exploration route."));
			if (!RoadGuard.IsExplicitlyNull()) return FightRoadGuard(Controller);
			for (TActorIterator<AAesirFengMaoGuard> It(World.Get()); It; ++It)
			{
				if (It->ActorHasTag(TutorialOpponentTag) || It->IsDead() || It->GetDistanceTo(Player.Get()) > 410.f) continue;
				if (!It->IsReady()) return Finish(TEXT("Road guard has no active behavior tree or attacks."));
				RoadGuard = *It;
				RoadFightAt = World->GetTimeSeconds();
				Player->GetCharacterMovement()->StopMovementImmediately();
				UE_LOG(LogAesirWarden, Display, TEXT("ROAD_GUARD_ENGAGE location=%s"), *It->GetActorLocation().ToCompactString());
				if (!bJourneyProbe) FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("RoadGuard%d"), RoadKills + 1), true, false);
				return true;
			}
			bool bHold = false;
			if (bPresenceSmoke && !bJourneyProbe && !CheckFollow(bHold)) return false;
			const EWalkStatus Status = FollowWalk();
			if (Status == EWalkStatus::Stalled) { return Finish(TEXT("The player stalled during the walk to the cliff.")); }
			if (Status == EWalkStatus::Arrived)
			{
				if (bRoadProbe && RoadKills != 3) return Finish(TEXT("Expected three Feng Mao encounters before the cliff."));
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
	const bool bCampProbe = FParse::Param(FCommandLine::Get(), TEXT("AesirCampProbe"));
	bool bCampProbeDone = false;
	bool bReleasedCamp = false;
	bool bSawCampNod = false;
	bool bSawCampLook = false;
	bool bReleasedStory = false;
	bool bCapturedStoryPrompt = false;
	bool bCapturedStory = false;
	double StoryReady = -1.0;
	double StoryPressed = -1.0;
	double CampProbeStart = -1.0;
	double CampReady = -1.0;
	double CampPressed = -1.0;
	const bool bGuideProbe = FParse::Param(FCommandLine::Get(), TEXT("AesirGuideProbe"));
	const bool bAudioProbe = FParse::Param(FCommandLine::Get(), TEXT("AesirAudioProbe"));
	const bool bJourneyProbe = FParse::Param(FCommandLine::Get(), TEXT("AesirJourneyProbe"));
	bool bBridgeCrossed = false;
	const bool bDiscoverySmoke = bJourneyProbe || bAudioProbe || bGuideProbe || FParse::Param(FCommandLine::Get(), TEXT("AesirDiscoverySmoke"));
	double GuideWaitAt = -1., GuideReadyAt = -1., GuidePressedAt = -1.;
	bool bReleasedGuide = false, bGuideAccepted = false;
	const bool bCheckDiscoveryInterruption = FParse::Param(FCommandLine::Get(), TEXT("AesirDiscoveryInterrupt"));
	bool bInterruptionDone = false;
	double InterruptionStart = -1.0;
	int32 DiscoveryStop = 0;
	double DiscoveryStarted = -1.0;
	double DiscoveryReady = -1.0;
	double DiscoveryPressed = -1.0;
	bool bReleasedInspect = false;
	bool bCapturedPrompt = false;
	bool bCapturedFinding = false;
	bool bCapturedReaction = false;
	const bool bGestureSmoke = FParse::Param(FCommandLine::Get(), TEXT("AesirGestureSmoke"));
	const bool bPresenceSmoke = FParse::Param(FCommandLine::Get(), TEXT("AesirPresenceSmoke"));
	bool bChatStarted = false;
	bool bChatKeyReleased = false;
	bool bCapturedChat = false;
	double RouteCaptureAt = -1.0;
	bool bPresenceDone = false;
	double PresenceStart = -1.0;
	double ChatStart = -1.0;
	double NextPresenceLog = 0.0;
	double FocusSince = -1.0;
	int32 GestureStep = 0;
	int32 WalkSamples = 0;
	int32 JogSamples = 0;
	int32 WalkFrames = 0;
	int32 JogFrames = 0;
	double FollowCameraUntil = 0;
	TWeakObjectPtr<ACameraActor> FollowCamera;
	TWeakObjectPtr<AActor> PreviousView;
	double CampStart = -1;
	bool bCampShot = false;
	bool bSawRise = false;
	double GestureStart = 0;
	const bool bFollowCommand;
	const bool bFollowWalk;
	bool bSentWait = false;
	bool bSentFollow = false;
	double WaitStartedAt = -1.0;
	FVector WaitPosition = FVector::ZeroVector;
	const bool bRoadProbe = bJourneyProbe || FParse::Param(FCommandLine::Get(), TEXT("AesirRoadProbe"));
	TWeakObjectPtr<AAesirFengMaoGuard> RoadGuard;
	double RoadFightAt = 0.;
	int32 RoadKills = 0;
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
	int32 GuideStep = 0;
	double NextGuideStep = 0.;
	bool bPracticeCaptured = false;
	bool bRehearsePressed = false;
	bool bSkipPressed = false;
	const bool bGuardComboProbe = FParse::Param(FCommandLine::Get(), TEXT("AesirGuardComboProbe"));
	const bool bGuardProbe = bJourneyProbe || bGuardComboProbe || FParse::Param(FCommandLine::Get(), TEXT("AesirGuardProbe"));
	int32 GuardStep = 0;
	float UltimateStartHP = 0.f;
	double GuardQueuedAt = -1.0, GuardHitAt = -1.0, NextSwing = 0.0;
	float GuardStartingHP = -1.f, HeroStartingHP = -1.f;
	int32 GuardSwings = 0;
	TWeakObjectPtr<AActor> PracticeTarget;
	double PracticeTargetAt = 0., BlockedSince = -1., StepAsideUntil = 0., NextRangeLog = 0.;
	bool bGuardReleased = false, bHitGuard = false, bCapturedApproach = false;
	double PracticeInputAt = 0.0;
	EStage Stage = EStage::Menu;
	double EdgeHeight = 0.;
	bool bOverhead = false;
	bool bDarkened = false;
	int32 IntroTicks = 0;
	double FallStarted = -1.;
	bool bSawFall = false, bSawPrompt = false, bQueuedDeath = false, bCapturedArena = false;
	const bool bVaultProbe = FParse::Param(FCommandLine::Get(), TEXT("AesirVaultProbe"));
	bool bVaultFramed = false;
	const bool bHUDProbe = FParse::Param(FCommandLine::Get(), TEXT("AesirHUDProbe"));
	int32 OrderStep = 0;
	TWeakObjectPtr<UWidget> OrderIcon;
	bool bVaultCast = false;
	double CastAt = 0.;
	double ContactAt = 0.;
	int32 VaultFrame = 0;
	bool bCapturedStrike = false;
	float TutorialHealthBeforeHit = 0.0f;
	double LessonCompletedAt = -1.0;
	bool bTutorialHitApplied = false;
	bool bTutorialDamageApplied = false;
	bool bJumpPressed = false;
	bool bObservedDescent = false;
};

TSharedPtr<FRun> ActiveRun;
FAutoConsoleCommandWithWorld RunCommand(
	TEXT("Aesir.MainRoute.Smoke"),
	TEXT("Verify Main tutorial and falling-only transfer. Add -AesirJourneyProbe to walk with Alice, investigate both clues, ")
	TEXT("fight both lessons and all three road guards, then verify the bridge, drop and fresh Boss episode. ")
	TEXT("Use -AesirMainRouteWalk for the full walk without requiring the investigations or duels, ")
	TEXT("-AesirFollowWalk to check Alice through the tutorial entrance, ")
	TEXT("-AesirCampProbe to check the optional campfire farewell, ")
	TEXT("-AesirAudioProbe to check both discoveries from the rune checkpoint and walk through the bridge, ")
	TEXT("-AesirDiscoverySmoke for both optional investigations and the full walk, ")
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
