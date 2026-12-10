// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirBossEntrance.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "UObject/Package.h"

namespace AesirBossEntranceSmoke
{
class FRun final : public TSharedFromThis<FRun>
{
public:
	explicit FRun(UWorld* InWorld) : World(InWorld), StartedAt(FPlatformTime::Seconds()) {}

	void Begin()
	{
		UE_LOG(LogAesirWarden, Display, TEXT("BOSS_ENTRANCE_SMOKE_BEGIN: walking the Main approach."));
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(AsShared(), &FRun::Tick));
	}

private:
	enum class EStage : uint8 { Menu, Camp, Approach, Cross, Retreat, Reenter };

	bool Finish(const TCHAR* Error = nullptr) const
	{
		const FString Location = Player.IsValid() ? Player->GetActorLocation().ToCompactString() : TEXT("unavailable");
		if (Error)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("BOSS_ENTRANCE_SMOKE_FAIL: fixture=%s stage=%d player=%s waypoint=%d/%d detail=%s"),
				Fixture, static_cast<int32>(Stage), *Location, Waypoint, Waypoints.Num(), Error);
		}
		else
		{
			UE_LOG(LogAesirWarden, Display,
				TEXT("BOSS_ENTRANCE_SMOKE_PASS: fixture=%s navigated from camp; first crossing started the matched Boss at full health; reentry stayed in Exploration."),
				Fixture);
		}
		FPlatformMisc::RequestExitWithStatus(false, Error ? 1 : 0);
		return false;
	}

	bool PlanWalk(const FVector& Destination)
	{
		UNavigationPath* Path = UNavigationSystemV1::FindPathToLocationSynchronously(
			World.Get(), Player->GetActorLocation(), Destination, Player.Get());
		if (!Path || !Path->IsValid() || Path->IsPartial() || Path->PathPoints.IsEmpty())
		{
			return false;
		}
		Waypoints = Path->PathPoints;
		Waypoint = 0;
		return true;
	}

	bool Walk()
	{
		constexpr double WaypointRadius = 50.0;
		const FVector Position = Player->GetActorLocation();
		while (Waypoint < Waypoints.Num() &&
			FVector::DistSquared2D(Position, Waypoints[Waypoint]) <= FMath::Square(WaypointRadius))
		{
			++Waypoint;
		}
		if (Waypoint == Waypoints.Num())
		{
			Player->GetCharacterMovement()->StopMovementImmediately();
			return true;
		}
		Player->AddMovementInput((Waypoints[Waypoint] - Position).GetSafeNormal2D());
		return false;
	}

	bool ResolveEntrance()
	{
		for (TActorIterator<AAesirBossEntrance> It(World.Get()); It; ++It)
		{
			if (It->IsRouteMarkerOnly()) continue;
			if (Entrance.IsValid()) return false;
			Entrance = *It;
		}
		if (Entrance.IsValid())
		{
			Fixture = TEXT("authored");
		}
		else
		{
			// This point and heading were measured on Main's camp-to-Boss nav route.
			// Only the smoke uses this transform. The live match never places an entrance.
			const FVector TestLocation(-916.0, -147.0, 43.08);
			const FRotator TestRotation(0.0, 30.0, 0.0);
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transient;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Entrance = World->SpawnActor<AAesirBossEntrance>(AAesirBossEntrance::StaticClass(),
				TestLocation, TestRotation, Params);
			Fixture = TEXT("transient");
		}
		Trigger = Entrance.IsValid() ? Entrance->FindComponentByClass<UBoxComponent>() : nullptr;
		if (Trigger.IsValid())
		{
			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_ENTRANCE_SMOKE_FIXTURE: fixture=%s location=%s"),
				Fixture, *Entrance->GetActorLocation().ToCompactString());
		}
		return Trigger.IsValid();
	}

	bool PlanApproach()
	{
		UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World.Get());
		if (!Navigation) return false;

		const double Extent = Trigger->GetScaledBoxExtent().X;
		const FVector Forward = Trigger->GetForwardVector();
		const FVector FloorOrigin = Entrance->GetActorLocation();
		const double OutsideDistance = Extent + Player->GetCapsuleComponent()->GetScaledCapsuleRadius() + 160.0;
		FNavLocation Approach, Inside;
		const FVector ExtentForProjection(100.0, 100.0, 290.0);
		if (!Navigation->ProjectPointToNavigation(FloorOrigin - Forward * OutsideDistance, Approach, ExtentForProjection) ||
			!Navigation->ProjectPointToNavigation(FloorOrigin, Inside, ExtentForProjection))
		{
			return false;
		}

		const FVector LocalInside = Trigger->GetComponentTransform().InverseTransformPosition(Inside.Location);
		const FVector LocalExtents = Trigger->GetUnscaledBoxExtent();
		if (FMath::Abs(LocalInside.X) >= LocalExtents.X || FMath::Abs(LocalInside.Y) >= LocalExtents.Y)
		{
			return false;
		}
		ApproachPoint = Approach.Location;
		InsidePoint = Inside.Location;
		return PlanWalk(ApproachPoint);
	}

	bool Tick(float)
	{
		if (!World.IsValid() || FPlatformTime::Seconds() - StartedAt > 75.0)
		{
			return Finish(TEXT("Timed out waiting for the saved Main flow, objective or walkable approach."));
		}
		if (!Flow.IsValid())
		{
			for (TActorIterator<AAesirCampfireStart> It(World.Get()); It; ++It) { Flow = *It; break; }
			if (!Flow.IsValid()) return true;
		}

		const EAesirLevelFlowState Phase = Flow->GetFlowState();
		if (Stage == EStage::Menu)
		{
			if (Phase == EAesirLevelFlowState::Uninitialized) return true;
			if (Phase != EAesirLevelFlowState::MainMenu) return Finish(TEXT("Main bypassed the campfire menu."));
			if (!Trigger.IsValid() && !ResolveEntrance())
			{
				return Finish(TEXT("Expected a single authored entrance or one transient smoke fixture."));
			}
			if (Flow->RequestStartGame()) Stage = EStage::Camp;
			return true;
		}

		if (Stage == EStage::Camp)
		{
			if (Phase == EAesirLevelFlowState::MainMenu || Phase == EAesirLevelFlowState::OpeningCinematic) return true;
			if (Phase != EAesirLevelFlowState::Exploration) return Finish(TEXT("Main started combat at the campfire."));
			APlayerController* Controller = World->GetFirstPlayerController();
			Player = Controller ? Cast<ACharacter>(Controller->GetPawn()) : nullptr;
			if (!Player.IsValid() || Controller->IsMoveInputIgnored()) return true;
			if (!Entrance.IsValid() || !Trigger.IsValid()) return Finish(TEXT("The entrance disappeared during the opening."));
			if (Entrance->HasOpened() || Trigger->IsOverlappingComponent(Player->GetCapsuleComponent()))
			{
				return Finish(TEXT("The entrance already touches the campfire player."));
			}
			const AAesirCombatPrototypeGameMode* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
			Boss = Mode ? Mode->GetMatchBoss() : nullptr;
			if (!Boss.IsValid()) return true;
			if (CampReadyAt < 0.0) CampReadyAt = FPlatformTime::Seconds();
			if (FPlatformTime::Seconds() - CampReadyAt < 0.45 || !PlanApproach()) return true;

			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_ENTRANCE_SMOKE_ROUTE: fixture=%s camp=%s approach=%s inside=%s"),
				Fixture, *Player->GetActorLocation().ToCompactString(), *ApproachPoint.ToCompactString(), *InsidePoint.ToCompactString());
			Stage = EStage::Approach;
			return true;
		}

		if (!Entrance.IsValid() || !Trigger.IsValid() || !Player.IsValid() || !Boss.IsValid())
		{
			return Finish(TEXT("Lost the real entrance, player or registered Boss."));
		}
		if (Stage == EStage::Cross && Phase == EAesirLevelFlowState::BossCombat)
		{
			const UAesirHealthComponent* Health = Boss->FindComponentByClass<UAesirHealthComponent>();
			if (!Entrance->HasOpened() || Trigger->GetCollisionEnabled() != ECollisionEnabled::NoCollision ||
				Flow->GetActiveEncounterBoss() != Boss.Get() || !Health || Health->IsDead() ||
				!FMath::IsNearlyEqual(Health->GetCurrentHealth(), Health->GetMaxHealth()))
			{
				return Finish(TEXT("The crossing did not start the same, undamaged Boss through the entrance."));
			}

			Player->GetCharacterMovement()->StopMovementImmediately();
			Flow->EndBossCombat(true);
			if (!PlanWalk(ApproachPoint)) return Finish(TEXT("No walkable return to the outside of the gate."));
			Stage = EStage::Retreat;
			return true;
		}

		if (Phase != EAesirLevelFlowState::Exploration)
		{
			return Finish(TEXT("Combat started before entering the gate or started twice."));
		}
		if (!Walk()) return true;
		switch (Stage)
		{
		case EStage::Approach:
			if (Entrance->HasOpened() || Trigger->IsOverlappingComponent(Player->GetCapsuleComponent()))
			{
				return Finish(TEXT("The approach endpoint is already inside the entrance."));
			}
			if (!PlanWalk(InsidePoint)) return Finish(TEXT("No walkable path across the entrance."));
			Stage = EStage::Cross;
			return true;
		case EStage::Cross:
			return Finish(TEXT("The player arrived inside the entrance without starting combat."));
		case EStage::Retreat:
			if (!PlanWalk(InsidePoint)) return Finish(TEXT("No walkable path for the second crossing."));
			Stage = EStage::Reenter;
			return true;
		case EStage::Reenter:
			if (ReenteredAt < 0.0) ReenteredAt = FPlatformTime::Seconds();
			return FPlatformTime::Seconds() - ReenteredAt < 0.45 || Finish();
		default:
			return Finish(TEXT("Invalid entrance smoke stage."));
		}
	}

	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AAesirCampfireStart> Flow;
	TWeakObjectPtr<AAesirBossEntrance> Entrance;
	TWeakObjectPtr<UBoxComponent> Trigger;
	TWeakObjectPtr<ACharacter> Player;
	TWeakObjectPtr<AActor> Boss;
	TArray<FVector> Waypoints;
	FVector ApproachPoint = FVector::ZeroVector;
	FVector InsidePoint = FVector::ZeroVector;
	const double StartedAt;
	const TCHAR* Fixture = TEXT("unresolved");
	double CampReadyAt = -1.0;
	double ReenteredAt = -1.0;
	int32 Waypoint = 0;
	EStage Stage = EStage::Menu;
};

TSharedPtr<FRun> ActiveRun;
FAutoConsoleCommandWithWorld RunCommand(
	TEXT("Aesir.BossEntrance.Smoke"),
	TEXT("Walk through an authored or transient Boss entrance twice in standalone Main, then exit."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main"))
		{
			UE_LOG(LogAesirWarden, Error, TEXT("BOSS_ENTRANCE_SMOKE_FAIL: run Aesir.BossEntrance.Smoke in standalone /Game/Main."));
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
