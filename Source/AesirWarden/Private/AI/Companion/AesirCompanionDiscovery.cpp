// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "AI/Companion/AesirCompanionAIController.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "AI/Companion/TacticalOrderComponent.h"
#include "AesirWarden.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "BrainComponent.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Components/PointLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationSystem.h"
#include "NavigationData.h"

#define LOCTEXT_NAMESPACE "AesirCompanionDiscovery"

namespace
{
	// Authored in Main. Use the placed components, never editor-only labels or generated instance names.
	struct FClue
	{
		FVector Anchor;
		FVector Stand;
		FVector LightOffset;
		float LightRadius;
		float LightCandelas;
		const TCHAR* ActorClass;
		FText Notice;
		FText Prompt;
		FText Finding;
	};
	constexpr float RavenPoiseBonus = 8.f;
	const FClue Clues[] = {
		{ {3377, 24, 2719}, {3490, 123, 2535}, {0, 115, 12}, 210.f, 4800.f, TEXT("DecalActor"),
			LOCTEXT("WallNotice", "等等，墙上有字。"),
			LOCTEXT("WallPrompt", "[F]　和艾莉辨认墙上的符文"),
			LOCTEXT("WallRead", "“过桥，留银币一枚。”下面还刻着渡鸦。") },
		// Share the chest's warm light with Alice as she turns back to the player.
		{ {5515, -1426, 2636}, {5390, -1180, 2630}, {-55, 85, 125}, 390.f, 3150.f, TEXT("BPP_Treasure_Chest_00_N1_C"),
			LOCTEXT("ChestNotice", "这边，石堆上有只旧箱子。"),
			LOCTEXT("ChestPrompt", "[F]　和艾莉查看旧箱子"),
			LOCTEXT("ChestRead", "箱扣上有只渡鸦。谁把这些钱留在这儿了？") }
	};

	AActor* FindClueActor(UWorld* World, const FClue& Clue)
	{
		for (TActorIterator<AActor> It(World); It; ++It)
			if (FVector::DistSquared(It->GetActorLocation(), Clue.Anchor) <= FMath::Square(12.0) &&
				It->GetClass()->GetFName() == Clue.ActorClass) return *It;
		return nullptr;
	}

	bool InReach(const ACharacter& Player, const AActor& Target, double Radius)
	{
		const FVector Delta = Player.GetActorLocation() - Target.GetActorLocation();
		return Delta.SizeSquared2D() <= FMath::Square(Radius) && FMath::Abs(Delta.Z) < 175.0;
	}

	bool TurnTo(ACharacter& Alice, const FVector& Point)
	{
		const double Yaw = Alice.GetActorRotation().Yaw;
		const double Angle = FMath::FindDeltaAngleDegrees(Yaw, (Point - Alice.GetActorLocation()).Rotation().Yaw);
		if (FMath::Abs(Angle) <= 7.0) return true;
		Alice.SetActorRotation(FRotator(0, Yaw + FMath::Clamp(Angle, -7.5, 7.5), 0));
		return false;
	}
}

bool AAesirCompanionAIController::HasRavenCoin() const
{
	return !bRavenCoinSpent && Discovered.Contains(0) && Discovered.Contains(1);
}

float AAesirCompanionAIController::SpendRavenCoin(float RemainingPoise)
{
	// If the sword and arrow can already break the guard, keep the coin for another hit.
	if (!HasRavenCoin() || RemainingPoise <= 0.f) return 0.f;
	bRavenCoinSpent = true;
	const float Bonus = FMath::Min(RavenPoiseBonus, RemainingPoise);
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_RAVEN_COIN_SPENT: bonus=%.1f"), Bonus);
	return Bonus;
}

void AAesirCompanionAIController::AppendDiscoveryCheckpoint(FString& Options) const
{
	const auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	if (!Alice || Alice->GetCompanionId() != TEXT("companion.alice")) return;

	// Preserve the identity of a lone clue, not just the count.
	if (Discovered.Contains(0)) Options += TEXT("?AesirRavenWall=1");
	if (Discovered.Contains(1)) Options += TEXT("?AesirRavenChest=1");
	if (bRavenCoinSpent) Options += TEXT("?AesirRavenSpent=1");
	if (bHeardCampStory) Options += TEXT("?AesirCampStory=1");
}

void AAesirCompanionAIController::RestoreDiscoveryCheckpoint(const FString& Options)
{
	const auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	if (!Alice || Alice->GetCompanionId() != TEXT("companion.alice")) return;

	EndDiscovery();
	LastNoticedClue = INDEX_NONE;
	NextDiscoveryAt = 0.0;
	bSuggestedMissingClue = false;
	bCampPromptExpired = false;
	Discovered.Reset();
	if (UGameplayStatics::ParseOption(Options, TEXT("AesirRavenWall")) == TEXT("1")) Discovered.Add(0);
	if (UGameplayStatics::ParseOption(Options, TEXT("AesirRavenChest")) == TEXT("1")) Discovered.Add(1);
	bRavenCoinSpent = Discovered.Num() == UE_ARRAY_COUNT(Clues) &&
		UGameplayStatics::ParseOption(Options, TEXT("AesirRavenSpent")) == TEXT("1");
	bHeardCampStory = UGameplayStatics::ParseOption(Options, TEXT("AesirCampStory")) == TEXT("1");
	bCampFarewell = bHeardCampStory;
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CHECKPOINT_RESTORED story=%d clues=%d"), bHeardCampStory, Discovered.Num());
}

void AAesirCompanionAIController::EndDiscovery()
{
	if (Discovery == EDiscovery::None) return;
	// Release only the clue gesture, never a locomotion or combat montage.
	if (Discovery == EDiscovery::CampDepart || Discovery == EDiscovery::CampLook ||
		Discovery == EDiscovery::CampStoryReady || Discovery == EDiscovery::CampStory ||
		Discovery == EDiscovery::Read || Discovery == EDiscovery::Reacting ||
		Discovery == EDiscovery::Suggesting || Discovery == EDiscovery::Waiting)
	{
		if (auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn()); Alice && Alice->IsPlayingExplorationGesture(false))
			Alice->StopExplorationGesture();
	}
	UE_LOG(LogAesirWarden, Verbose, TEXT("ALICE_DISCOVERY_END: clue=%d inspected=%d"),
		DiscoveryIndex, Discovered.Contains(DiscoveryIndex));
	auto* Path = GetPathFollowingComponent();
	if (DiscoveryMove.IsValid() && Path && Path->GetCurrentRequestId() == DiscoveryMove)
		Path->AbortMove(*this, FPathFollowingResultFlags::ForcedScript, DiscoveryMove);
	DiscoveryMove = FAIRequestID::InvalidRequest;
	if (DiscoverySeal.IsValid()) DiscoverySeal->DestroyComponent();
	DiscoverySeal.Reset();
	SealMaterial.Reset();
	if (DiscoveryLight.IsValid()) DiscoveryLight->DestroyComponent();
	DiscoveryLight.Reset();
	DiscoveryTarget.Reset();
	SetDiscoveryCue();
	Discovery = EDiscovery::None;
	DiscoveryIndex = INDEX_NONE;
	if (bOwnsExplorationBrainPause && !bWaitingForPlayerCommand && !bFollowingPlayerCommand)
	{
		bOwnsExplorationBrainPause = false;
		if (auto* Brain = GetBrainComponent(); Brain && Brain->IsPaused())
			Brain->ResumeLogic(TEXT("Companion investigation ended"));
	}
}

void AAesirCompanionAIController::LightClue(AAesirCompanionCharacter& Alice)
{
	const FClue& Clue = Clues[DiscoveryIndex];
	auto* Light = NewObject<UPointLightComponent>(&Alice);
	Light->SetMobility(EComponentMobility::Movable);
	Light->SetCastShadows(false);
	Light->SetLightColor(FLinearColor(1.f, 0.56f, 0.2f));
	Light->SetAttenuationRadius(Clue.LightRadius);
	Light->SetIntensityUnits(ELightUnits::Candelas);
	Light->SetIntensity(Clue.LightCandelas);
	Light->SetWorldLocation(DiscoveryTarget->GetActorLocation() + Clue.LightOffset);
	Light->RegisterComponent();
	DiscoveryLight = Light;
}

// The wall holds the central rune, the hoard its coin rim. The second discovery
// completes the wings regardless of the order in which the two sites were read.
namespace
{
	void DrawRavenSeal(TArray<FTransform>& Lines, bool bWall, bool bComplete, double Age)
	{
		Lines.Reset(48);
		auto Stroke = [&Lines](FVector2D A, FVector2D B, double Width)
		{
			const FVector Mid(0., (A.X + B.X) * .5, (A.Y + B.Y) * .5);
			const FVector Span(0., B.X - A.X, B.Y - A.Y);
			Lines.Emplace(Span.Rotation(), Mid, FVector(Span.Size() + .35, Width, Width) * .01);
		};
		if (bWall || bComplete)
		{
			Stroke({0, -18}, {0, 19}, 1.8);
			Stroke({0, 19}, {9, 13}, 1.8);
			Stroke({9, 13}, {0, 7}, 1.8);
			for (double S : {-1., 1.})
			{
				Stroke({S * 8, 1}, {0, -8}, 1.6);
				Stroke({0, -8}, {S * 6, -17}, 1.5);
			}
		}
		if (!bWall || bComplete)
		{
			constexpr int32 Sides = 24;
			auto Rim = [](int32 I)
			{
				const double Angle = I * UE_DOUBLE_TWO_PI / Sides;
				return FVector2D(23. * FMath::Cos(Angle), 23. * FMath::Sin(Angle));
			};
			for (int32 I = 0; I < Sides; ++I) Stroke(Rim(I), Rim(I + 1), 1.1);
			if (!bComplete)
				for (double S : {-1., 1.})
				{
					Stroke({0, 12}, {S * 9, 0}, 1.6);
					Stroke({S * 9, 0}, {0, -12}, 1.6);
				}
		}
		if (bComplete)
		{
			const double Spread = FMath::SmoothStep(.32, 1.15, Age);
			const double Lift = 9. * FMath::Sin((Age - .35) * 3.2) * Spread;
			for (double S : {-1., 1.})
			{
				const FVector2D Wrist(S * (13. + 16. * Spread), 13. + Lift * .35);
				Stroke({S * 5, 1}, Wrist, 1.8);
				for (int32 I = 0; I < 4; ++I)
				{
					const FVector2D Root = Wrist - FVector2D(I * 3.5 * S, I * 4.);
					Stroke(Root, {Root.X + S * (6. + (20. - I * 3.) * Spread),
						Root.Y + Lift + Spread * (9. - I * 5.)}, 1.7);
				}
			}
		}
	}
}

void AAesirCompanionAIController::RevealClue(AAesirCompanionCharacter& Alice, const ACharacter& Player)
{
	if (Discovery != EDiscovery::Read || DiscoverySeal.IsValid() || !DiscoveryTarget.IsValid() ||
		!Discovered.Contains(DiscoveryIndex) ||
		GetNetMode() == NM_DedicatedServer) return;

	// Both assets already ship with the encounter. No geometry, decal material
	// or collision on the streamed actors themselves needs to be modified.
	auto* Piece = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	auto* Glow = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Aesir/VFX/M_AesirCombatGlow.M_AesirCombatGlow"));
	if (!Piece || !Glow) return;
	auto* Mesh = NewObject<UInstancedStaticMeshComponent>(&Alice, NAME_None, RF_Transient);
	auto* Material = UMaterialInstanceDynamic::Create(Glow, Mesh);
	if (!Material) return;
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetCastShadow(false);
	Mesh->SetReceivesDecals(false);
	Mesh->SetVisibleInRayTracing(false);
	Mesh->SetStaticMesh(Piece);
	Mesh->SetMaterial(0, Material);
	const FVector TowardPlayer = (Player.GetActorLocation() - DiscoveryTarget->GetActorLocation()).GetSafeNormal2D();
	Mesh->SetWorldRotation(TowardPlayer.Rotation());
	DiscoverySeal = Mesh;
	SealMaterial = Material;
	AnimateClue(0., Player);
	Mesh->RegisterComponent();
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CLUE_SEAL: site=%d complete=%d"), DiscoveryIndex, Discovered.Num() == UE_ARRAY_COUNT(Clues));
}

void AAesirCompanionAIController::AnimateClue(double Age, const ACharacter& Player)
{
	if (!DiscoveryTarget.IsValid() || !Discovered.Contains(DiscoveryIndex)) return;
	const bool bWall = DiscoveryIndex == 0;
	const bool bComplete = Discovered.Num() == UE_ARRAY_COUNT(Clues);
	const double Rise = FMath::SmoothStep(0., .85, Age);
	const double Fade = 1. - FMath::SmoothStep(3.2, 4.35, Age);
	const float Pulse = float(.5 + .5 * FMath::Sin(Age * 5.));
	const FLinearColor Tint = bWall ? FLinearColor(.18f, .77f, 1.f) : FLinearColor(1.f, .64f, .21f);
	const FLinearColor Color = FMath::Lerp(Tint, FLinearColor(1.f, .91f, .57f),
		bComplete ? float(FMath::SmoothStep(.5, 1.3, Age)) : 0.f);
	const FVector Anchor = DiscoveryTarget->GetActorLocation();
	if (auto* Light = DiscoveryLight.Get())
	{
		const FClue& Clue = Clues[DiscoveryIndex];
		Light->SetWorldLocation(Anchor + Clue.LightOffset + FVector::UpVector * (bWall ? 82. * Rise : -35. * Rise));
		Light->SetLightColor(Color);
		Light->SetIntensity(Clue.LightCandelas * (.85f + Pulse * .5f) * float(Fade));
	}

	auto* Mesh = DiscoverySeal.Get();
	auto* Material = SealMaterial.Get();
	if (!Mesh || !Material) return;
	// The completed seal flies from either site to the player's shoulder. Collection
	// already happened on F so leaving before the flourish ends is safe.
	const double Flight = bComplete ? FMath::SmoothStep(2.05, 3.5, Age) : 0.;
	const FVector Source = Anchor + Mesh->GetForwardVector() * (bWall ? 30. : 0.) +
		FVector::UpVector * ((bWall ? 3. : 47.) + 54. * Rise + 2. * FMath::Sin(Age * 3.));
	const FVector Shoulder = Player.GetActorLocation() + Player.GetActorRightVector() * 36. + FVector::UpVector * 46.;
	Mesh->SetWorldLocation(FMath::Lerp(Source, Shoulder, Flight) + FVector::UpVector * (180. * Flight * (1. - Flight)));
	Mesh->SetWorldScale3D(FVector((.1 + .9 * Rise) * (1. - .84 * Flight) * FMath::Max(.005, Fade)));
	Material->SetVectorParameterValue(TEXT("Tint"), Color);
	Material->SetScalarParameterValue(TEXT("Glow"), (5.f + Pulse * 2.f) * float(Fade));
	if (bComplete || Mesh->GetInstanceCount() == 0)
	{
		TArray<FTransform> Lines;
		DrawRavenSeal(Lines, bWall, bComplete, Age);
		if (Mesh->GetInstanceCount() == 0) Mesh->AddInstances(Lines, false, false, false);
		else Mesh->BatchUpdateInstancesTransforms(0, Lines, false, false, true);
	}
}

bool AAesirCompanionAIController::CanInspectDiscovery() const
{
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(UGameplayStatics::GetPlayerController(this, 0));
	const ACharacter* Player = PC ? PC->GetCharacter() : nullptr;
	const AActor* Target = DiscoveryTarget.Get();
	const auto* Orders = GetPawn() ? GetPawn()->FindComponentByClass<UTacticalOrderComponent>() : nullptr;
	const bool bCamp = (Discovery == EDiscovery::CampReady && !bCampFarewell) ||
		(Discovery == EDiscovery::CampStoryReady && bCampFarewell && !bHeardCampStory);
	const bool bLead = Discovery == EDiscovery::Suggesting && DiscoveryIndex != INDEX_NONE &&
		GetMoveStatus() == EPathFollowingStatus::Idle && GetWorld()->GetTimeSeconds() - DiscoverySince < 6.0;
	return (bCamp || bLead || Discovery == EDiscovery::Waiting) && Target && Player && !PC->IsCompanionChatOpen() &&
		!bWaitingForPlayerCommand && !bFollowingPlayerCommand && IsExplorationAllowed() &&
		(!CombatLesson.IsValid() || !CombatLesson->IsActive()) && (!Orders || !Orders->IsEncounterActive()) &&
		(!ScopedCombatComponent.IsValid() || (!ScopedCombatComponent->IsExecutingCombatAbility() &&
			!ScopedCombatComponent->HasPendingCombatDirective())) &&
		Player->GetCharacterMovement()->IsMovingOnGround() &&
		((bLead || bCamp) ? (Player->GetVelocity().SizeSquared2D() < 100.0 && (bLead || InReach(*Player, *Target, 620.0)) &&
			FVector::DistSquared(GetPawn()->GetActorLocation(), Player->GetActorLocation()) < FMath::Square(520.0))
		: (InReach(*Player, *Target, 380.0) &&
			FVector::DistSquared2D(GetPawn()->GetActorLocation(), Target->GetActorLocation()) < FMath::Square(340.0))) &&
		LineOfSightTo(Player);
}

bool AAesirCompanionAIController::InspectDiscovery()
{
	if (!CanInspectDiscovery()) return false;
	if (Discovery == EDiscovery::Suggesting)
	{
		ACharacter* Player = UGameplayStatics::GetPlayerCharacter(this, 0);
		if (Player && StartClueGuide(*Player)) return true;
		// Release any rejected detour before returning to the normal follow task.
		EndDiscovery();
		Discovery = EDiscovery::Suggesting;
		DiscoverySince = GetWorld()->GetTimeSeconds();
		SetDiscoveryCue(LOCTEXT("GuideBlocked", "这条路过不去，我跟你走。"));
		return true;
	}
	if (Discovery == EDiscovery::CampReady || Discovery == EDiscovery::CampStoryReady)
	{
		auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
		if (!Alice) return false;
		if (Discovery == EDiscovery::CampStoryReady)
		{
			bHeardCampStory = true;
			Discovery = EDiscovery::CampStory;
			DiscoverySince = GetWorld()->GetTimeSeconds();
			SetDiscoveryCue(LOCTEXT("CampStory", "小时候，我在桥头丢了一枚银币。\n第二天，一只渡鸦叼回来两枚。"));
			const bool bPlayed = Alice->PlayExplorationGesture(TEXT("gesture.think"), true);
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CAMP_STORY: played=%d"), bPlayed);
			return true;
		}
		bCampFarewell = true;
		Discovery = EDiscovery::CampDepart;
		DiscoverySince = GetWorld()->GetTimeSeconds();
		SetDiscoveryCue(LOCTEXT("CampDepart", "让火再烧一会儿。回来的时候，远远就能看见。"));
		const bool bPlayed = Alice->PlayExplorationGesture(TEXT("gesture.enthusiastic_nod"), true);
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CAMP_DEPART: nodded=%d"), bPlayed);
		return true;
	}
	Discovered.Add(DiscoveryIndex);
	if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
	{
		const FVector Site = Clues[DiscoveryIndex].Anchor;
		Audio->PlayCue(DiscoveryIndex == 0 ? EAesirAudioCue::Rune : EAesirAudioCue::Chest, Site);
		if (HasRavenCoin()) Audio->PlayCue(EAesirAudioCue::RavenCoin, Site);
	}
	bSuggestedMissingClue = false;
	LastNoticedClue = INDEX_NONE;
	Discovery = EDiscovery::Read;
	DiscoverySince = GetWorld()->GetTimeSeconds();
	FText Finding = Clues[DiscoveryIndex].Finding;
	if (Discovered.Num() == UE_ARRAY_COUNT(Clues))
		Finding = DiscoveryIndex == 1
			? LOCTEXT("ChestLast", "箱扣上也有渡鸦。这些银币是过桥人留下的。")
			: LOCTEXT("WallLast", "“过桥，留银币一枚。”难怪箱扣上也有渡鸦。");
	if (HasRavenCoin())
	{
		SetDiscoveryCue(Finding, FText::Format(LOCTEXT("CoinFound", "2 / 2　获得渡鸦银币 · 下次合击削韧 +{0}"),
			FText::AsNumber(RavenPoiseBonus)));
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_RAVEN_COIN: site=%d"), DiscoveryIndex);
	}
	else
	{
		SetDiscoveryCue(Finding, FText::Format(LOCTEXT("Finding", "渡鸦的印记　{0} / {1}"),
			FText::AsNumber(Discovered.Num()), FText::AsNumber(UE_ARRAY_COUNT(Clues))));
	}
	if (auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn()))
	{
		Alice->PlayExplorationGesture(TEXT("gesture.nod"), true);
		if (ACharacter* Player = UGameplayStatics::GetPlayerCharacter(this, 0))
			RevealClue(*Alice, *Player);
	}
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_READ: clue=%d count=%d"), DiscoveryIndex, Discovered.Num());
	return true;
}

bool AAesirCompanionAIController::UpdateCampFarewell(AAesirCompanionCharacter& Alice, ACharacter& Player,
	double Now, bool bStill)
{
	const bool bStarting = Discovery == EDiscovery::None;
	if (bStarting && bCampPromptExpired)
	{
		if (LevelFlowDirector.IsValid() && !InReach(Player, *LevelFlowDirector.Get(), 620.0)) bCampPromptExpired = false;
		return false;
	}
	if (bStarting && (bCampFarewell || StationarySince < 0.0 || Now - StationarySince < 3.0 ||
		!Discovered.IsEmpty() || (CombatLesson.IsValid() && CombatLesson->IsComplete()))) return false;
	auto* Camp = Cast<AAesirCampfireStart>(LevelFlowDirector.Get());
	if (!Camp || !bStill || GetMoveStatus() != EPathFollowingStatus::Idle ||
		Alice.GetVelocity().SizeSquared2D() >= 100.0 || !InReach(Player, *Camp, 620.0) ||
		FVector::DistSquared(Alice.GetActorLocation(), Player.GetActorLocation()) >= FMath::Square(520.0) ||
		!LineOfSightTo(&Player))
	{
		if (!bStarting) EndDiscovery();
		return false;
	}
	if (bStarting)
	{
		Discovery = EDiscovery::CampReady;
		DiscoveryTarget = Camp;
		DiscoverySince = Now;
		SetDiscoveryCue(FText::GetEmpty(), LOCTEXT("CampReady", "[F]　和艾莉商量出发"));
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CAMP_READY"));
	}
	// A player walking out after the farewell never needs another input.
	// The invitation is timed independently of the optional glance montage.
	if ((Discovery == EDiscovery::CampLook || Discovery == EDiscovery::CampDepart) &&
		Now - DiscoverySince >= 4.0)
	{
		Discovery = EDiscovery::CampStoryReady;
		DiscoverySince = Now;
		SetDiscoveryCue(LOCTEXT("CampStoryReady", "你听过渡鸦桥的故事吗？"), LOCTEXT("Listen", "[F]　再听一会儿"));
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CAMP_STORY_READY"));
	}
	if (Discovery == EDiscovery::CampReady || Discovery == EDiscovery::CampStoryReady)
	{
		if (Now - DiscoverySince > 9.0)
		{
			EndDiscovery();
			// Avoid repeating the prompt until the player leaves camp.
			bCampPromptExpired = true;
			return false;
		}
		if (!Alice.IsPlayingExplorationGesture(false)) TurnTo(Alice, Player.GetActorLocation());
	}
	else if (Now - DiscoverySince >= 5.5)
	{
		EndDiscovery();
		return false;
	}
	else if (Discovery == EDiscovery::CampDepart && Now - DiscoverySince >= 1.2 &&
		!Alice.IsPlayingExplorationGesture(false))
	{
		const FVector Fire = Camp->GetActorLocation() - Alice.GetActorLocation();
		const double Angle = FMath::FindDeltaAngleDegrees(Alice.GetActorRotation().Yaw, Fire.Rotation().Yaw);
		const TCHAR* Gesture = FMath::Abs(Angle) < 18.0 ? TEXT("gesture.think") :
			(Angle < 0.0 ? TEXT("gesture.glance_left") : TEXT("gesture.glance_right"));
		const bool bPlayed = Alice.PlayExplorationGesture(Gesture);
		Discovery = EDiscovery::CampLook;
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_CAMP_LOOK: gesture=%s played=%d"), Gesture, bPlayed);
	}
	return true;
}

bool AAesirCompanionAIController::StartClueGuide(ACharacter& Player)
{
	auto* Alice = Cast<AAesirCompanionCharacter>(GetPawn());
	auto* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	if (!Alice || !Nav || !DiscoveryTarget.IsValid() || DiscoveryIndex == INDEX_NONE) return false;
	const FClue& Clue = Clues[DiscoveryIndex];
	FNavLocation Goal;
	if (!Nav->ProjectPointToNavigation(Clue.Stand, Goal, FVector(65, 65, 85), &Alice->GetNavAgentPropertiesRef()) ||
		FVector::Dist2D(Goal.Location, Clue.Anchor) > 305.0) return false;

	PauseDefaultBehavior();
	FAIMoveRequest Request(Goal.Location);
	Request.SetAllowPartialPath(false);
	Request.SetAcceptanceRadius(20.f);
	Request.SetReachTestIncludesAgentRadius(false);
	Request.SetProjectGoalLocation(false);
	FNavPathSharedPtr Route;
	const auto Result = Super::MoveTo(Request, &Route);
	if (Result.Code != EPathFollowingRequestResult::RequestSuccessful) return false;
	DiscoveryMove = Result.MoveId;
	// A long detour can lead through an encounter or away from the player.
	if (!Route.IsValid() || Route->IsPartial() || Route->GetLength() > 2450.0) return false;
	Alice->StopExplorationGesture();
	Discovery = EDiscovery::Guiding;
	DiscoverySince = GetWorld()->GetTimeSeconds();
	ClosestClueDistance = FVector::Dist2D(Player.GetActorLocation(), Clue.Stand);
	SetDiscoveryCue(LOCTEXT("FollowMe", "跟我来。"));
	LightClue(*Alice);
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_GUIDE_START: clue=%d length=%.0f"), DiscoveryIndex, Route->GetLength());
	return true;
}

bool AAesirCompanionAIController::UpdateClueGuide(AAesirCompanionCharacter& Alice, ACharacter& Player, double Now)
{
	const AActor* Target = DiscoveryTarget.Get();
	const double Distance = FVector::Dist2D(Player.GetActorLocation(), Clues[DiscoveryIndex].Stand);
	const double Gap = FVector::Dist(Player.GetActorLocation(), Alice.GetActorLocation());
	ClosestClueDistance = FMath::Min(ClosestClueDistance, Distance);
	if (!Target || Now - DiscoverySince > 16.0 || Gap > 920.0 || Distance > ClosestClueDistance + 185.0)
	{
		EndDiscovery();
		NextDiscoveryAt = Now + 1.5;
		return false;
	}
	auto* Path = GetPathFollowingComponent();
	if (DiscoveryMove.IsValid() && Path && Path->GetCurrentRequestId() == DiscoveryMove)
	{
		if (Gap > 560.0 && Path->GetStatus() == EPathFollowingStatus::Moving)
		{
			Path->PauseMove(DiscoveryMove);
			SetDiscoveryCue(LOCTEXT("GuideWait", "我在这儿等你。"));
		}
		else if (Gap < 350.0 && Path->GetStatus() == EPathFollowingStatus::Paused)
		{
			Path->ResumeMove(DiscoveryMove);
			SetDiscoveryCue();
		}
		else if (Path->GetStatus() == EPathFollowingStatus::Paused)
			TurnTo(Alice, Player.GetActorLocation());
		else if (Now - DiscoverySince > 2.0)
			SetDiscoveryCue();
		return true;
	}

	// Arrival never awards progress. Rejoin the normal examination and F interaction.
	DiscoveryMove = FAIRequestID::InvalidRequest;
	if (GetMoveStatus() != EPathFollowingStatus::Idle ||
		FVector::Dist2D(Alice.GetActorLocation(), Target->GetActorLocation()) > 340.0)
	{
		EndDiscovery();
		NextDiscoveryAt = Now + 2.0;
		return false;
	}
	if (Distance > 430.0 || !InReach(Player, *Target, 660.0))
	{
		TurnTo(Alice, Player.GetActorLocation());
		SetDiscoveryCue(LOCTEXT("ComeCloser", "过来看看这个。"));
		return true;
	}
	Discovery = EDiscovery::Studying;
	DiscoverySince = Now;
	SetDiscoveryCue();
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_GUIDE_ARRIVE: clue=%d"), DiscoveryIndex);
	return true;
}

bool AAesirCompanionAIController::UpdateDiscovery(AAesirCompanionCharacter& Alice, ACharacter& Player,
	double Now, bool bStill)
{
	if (Discovery == EDiscovery::CampReady || Discovery == EDiscovery::CampDepart || Discovery == EDiscovery::CampLook ||
		Discovery == EDiscovery::CampStoryReady || Discovery == EDiscovery::CampStory)
		return UpdateCampFarewell(Alice, Player, Now, bStill);
	if (Discovery == EDiscovery::None && UpdateCampFarewell(Alice, Player, Now, bStill)) return true;
	const FVector Feet = Player.GetCharacterMovement()->GetActorFeetLocation();
	if (Discovery == EDiscovery::Guiding) return UpdateClueGuide(Alice, Player, Now);
	if (Discovery == EDiscovery::Suggesting)
	{
		const bool bHasGuide = DiscoveryTarget.IsValid();
		if (bStill && (bHasGuide || DiscoveryIndex == INDEX_NONE) &&
			Now - DiscoverySince < (bHasGuide ? 6.0 : 4.0) && GetMoveStatus() == EPathFollowingStatus::Idle &&
			FVector::DistSquared(Alice.GetActorLocation(), Player.GetActorLocation()) < FMath::Square(520.0))
			return true;
		EndDiscovery();
		return false;
	}
	if (Discovery == EDiscovery::None)
	{
		if (Now < NextDiscoveryAt || Discovered.Num() == UE_ARRAY_COUNT(Clues)) return false;
		NextDiscoveryAt = Now + 0.25;
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Clues); ++Index)
		{
			const FClue& Clue = Clues[Index];
			if (Discovered.Contains(Index) || FVector::DistSquared(Feet, Clue.Stand) > FMath::Square(465.0) ||
				FVector::DistSquared(Alice.GetActorLocation(), Feet) > FMath::Square(640.0) ||
				FVector::DistSquared2D(Feet, Clue.Anchor) > FMath::Square(655.0) ||
				FMath::Abs(Player.GetActorLocation().Z - Clue.Anchor.Z) > 165.0) continue;
			DiscoveryTarget = FindClueActor(GetWorld(), Clue);
			if (!DiscoveryTarget.IsValid())
			{
				NextDiscoveryAt = Now + 2.0;
				continue;
			}
			DiscoveryIndex = Index;
			Discovery = EDiscovery::Noticed;
			DiscoverySince = Now;
			if (bHeardCampStory)
			{
				SetDiscoveryCue(Index == 0
					? LOCTEXT("RavenWallNotice", "看，墙上那只渡鸦！跟桥头的一模一样。")
					: LOCTEXT("RavenChestNotice", "那只箱子上也有渡鸦。我的银币不会是从这儿来的吧？"));
				UE_LOG(LogAesirWarden, Display, TEXT("ALICE_STORY_RECALL: clue=%d"), Index);
			}
			else SetDiscoveryCue(Clue.Notice);
			ClosestClueDistance = FVector::Dist2D(Feet, Clue.Stand);
			LastNoticedClue = Index;
			LightClue(Alice);
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_NOTICE: clue=%d target=%s"), Index, *DiscoveryTarget->GetName());
			break;
		}
		if (Discovery == EDiscovery::None)
		{
			// A player may have walked straight past the first clue. Offer to backtrack
			// once per find, without leaving the party until explicitly invited.
			if (!bStill || bSuggestedMissingClue || StationarySince < 0.0 ||
				(Discovered.IsEmpty() && LastNoticedClue == INDEX_NONE) ||
				Now - StationarySince < 4.5 || GetMoveStatus() != EPathFollowingStatus::Idle ||
				Alice.GetVelocity().SizeSquared2D() >= 100.0 || Alice.IsPlayingExplorationGesture(false) ||
				FVector::DistSquared(Alice.GetActorLocation(), Player.GetActorLocation()) >= FMath::Square(520.0))
				return false;
			const int32 Missing = Discovered.IsEmpty() ? LastNoticedClue : (Discovered.Contains(0) ? 1 : 0);
			const double Distance = FVector::Dist(Feet, Clues[Missing].Stand);
			if (Distance < 500.0 || Distance > 1650.0 || !LineOfSightTo(&Player)) return false;
			if (AActor* Site = FindClueActor(GetWorld(), Clues[Missing]))
			{
				DiscoveryTarget = Site;
				DiscoveryIndex = Missing;
			}
			Discovery = EDiscovery::Suggesting;
			DiscoverySince = Now;
			bSuggestedMissingClue = true;
			SetDiscoveryCue(Missing == 1
				? LOCTEXT("LookForCoins", "那么多银币，总得有个地方收着。看看石堆那边？")
				: LOCTEXT("LookForRunes", "箱扣上的渡鸦……我们找找石壁上有没有一样的记号。"));
			if (Discovered.IsEmpty())
				SetDiscoveryCue(Missing == 1
					? LOCTEXT("MissedChest", "刚才那只箱子，想回去看看吗？")
					: LOCTEXT("MissedWall", "刚才墙上的字，你看清了吗？"));
			if (DiscoveryTarget.IsValid())
				DiscoveryPrompt = LOCTEXT("GuideOffer", "[F]　请艾莉带路");
			const bool bPlayed = Alice.PlayExplorationGesture(TEXT("gesture.look_around"));
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_LEAD: clue=%d gesture=%d"), Missing, bPlayed);
			return true;
		}
	}

	const double Age = Now - DiscoverySince;
	const AActor* Target = DiscoveryTarget.Get();
	const bool bInspected = Discovery == EDiscovery::Read || Discovery == EDiscovery::Reacting;
	if (!Target || !InReach(Player, *Target, 690.0) || FVector::DistSquared(Alice.GetActorLocation(), Feet) > FMath::Square(750.0) ||
		(bInspected && (Age > 4.5 || !bStill || GetMoveStatus() != EPathFollowingStatus::Idle)))
	{
		EndDiscovery();
		return false;
	}
	if (bInspected)
	{
		AnimateClue(Age, Player);
		// Keep the original reading deadline. A missing animation or an interruption
		// must never delay follow, repeat the finding or queue a future reaction.
		if (Discovery == EDiscovery::Read && Age >= 1.2 && !Alice.IsPlayingExplorationGesture(false) &&
			LineOfSightTo(&Player) && TurnTo(Alice, Player.GetActorLocation()))
		{
			Discovery = EDiscovery::Reacting;
			const TCHAR* Gesture = Discovered.Num() == UE_ARRAY_COUNT(Clues)
				? TEXT("gesture.enthusiastic_nod") : TEXT("gesture.think");
			const bool bPlayed = Alice.PlayExplorationGesture(Gesture);
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_REACTION: clue=%d gesture=%s played=%d"),
				DiscoveryIndex, Gesture, bPlayed);
		}
		return true;
	}
	if ((Discovery == EDiscovery::Waiting && Age > 14.0) ||
		(Discovery == EDiscovery::Studying && Age > 3.0))
	{
		EndDiscovery();
		NextDiscoveryAt = Now + 8.0;
		return false;
	}
	const FClue& Clue = Clues[DiscoveryIndex];
	const double PlayerDistance = FVector::Dist2D(Feet, Clue.Stand);
	ClosestClueDistance = FMath::Min(ClosestClueDistance, PlayerDistance);
	// Let the player circle the object, but release the follower as soon as they
	// leave it behind instead of keeping the BT paused to the edge of the site.
	if (!bStill && ((Discovery != EDiscovery::Noticed && PlayerDistance > 470.0) ||
		(PlayerDistance > 300.0 && PlayerDistance > ClosestClueDistance + 185.0)))
	{
		EndDiscovery();
		NextDiscoveryAt = Now + 1.5;
		return false;
	}
	const FVector Here = Alice.GetCharacterMovement()->GetActorFeetLocation();
	const double Gap = FVector::Dist2D(Here, Clue.Stand);
	if (Discovery == EDiscovery::Noticed)
	{
		if (!bStill || GetMoveStatus() != EPathFollowingStatus::Idle || Alice.GetVelocity().SizeSquared2D() > 100.0 ||
			Alice.IsPlayingExplorationGesture(false) || !LineOfSightTo(&Player))
		{
			DiscoverySince = Now;
			return true;
		}
		if (Age < 0.55) return true;
		// As with a wait order, suspend automatic BT tracking while Alice steps away.
		PauseDefaultBehavior();
		if (Gap > 85.0)
		{
			UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
			FNavLocation Goal;
			FVector Hit;
			const FVector Side = FVector::CrossProduct(FVector::UpVector, (Clue.Stand - Clue.Anchor).GetSafeNormal2D());
			bool bReachable = false;
			for (double Lateral : {0.0, 100.0, -100.0, 150.0, -150.0})
			{
				if (!Nav || !Nav->ProjectPointToNavigation(Clue.Stand + Side * Lateral, Goal,
					FVector(45, 45, 85), &Alice.GetNavAgentPropertiesRef()) ||
					FVector::Dist2D(Goal.Location, Here) > 640.0 ||
					FVector::Dist2D(Goal.Location, Clue.Anchor) > 305.0 ||
					FMath::PointDistToSegment(FVector(Feet.X,Feet.Y,0), FVector(Here.X,Here.Y,0),
						FVector(Goal.Location.X,Goal.Location.Y,0)) < 100.0 ||
					UNavigationSystemV1::NavigationRaycast(this, Here, Goal.Location, Hit, nullptr, this)) continue;
				bReachable = true;
				break;
			}
			if (!bReachable)
			{
				// If the player stands in the way, inspect from here when already close.
				if (FVector::Dist2D(Here, Clue.Anchor) > 325.0)
				{
					UE_LOG(LogAesirWarden, Verbose, TEXT("ALICE_DISCOVERY_BLOCKED: clue=%d here=%s feet=%s"),
						DiscoveryIndex, *Here.ToCompactString(), *Feet.ToCompactString());
					EndDiscovery();
					NextDiscoveryAt = Now + 3.0;
					return false;
				}
			}
			else
			{
				FAIMoveRequest Request(Goal.Location);
				Request.SetAllowPartialPath(false);
				Request.SetAcceptanceRadius(20.f);
				Request.SetReachTestIncludesAgentRadius(false);
				Request.SetProjectGoalLocation(false);
				const auto Result = Super::MoveTo(Request);
				if (Result.Code == EPathFollowingRequestResult::RequestSuccessful)
				{
					DiscoveryMove = Result.MoveId;
					Discovery = EDiscovery::Walking;
					DiscoverySince = Now;
					UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_WALK: clue=%d gap=%.1f"), DiscoveryIndex, Gap);
					return true;
				}
				EndDiscovery();
				NextDiscoveryAt = Now + 3.0;
				return false;
			}
		}
		Discovery = EDiscovery::Studying;
		DiscoverySince = Now;
	}
	else if (Discovery == EDiscovery::Walking)
	{
		if (Age > 4.0)
		{
			EndDiscovery();
			NextDiscoveryAt = Now + 2.0;
			return false;
		}
		if (GetPathFollowingComponent() && GetPathFollowingComponent()->GetCurrentRequestId() == DiscoveryMove) return true;
		DiscoveryMove = FAIRequestID::InvalidRequest;
		if (FVector::Dist2D(Here, Clue.Anchor) > 340.0)
		{
			UE_LOG(LogAesirWarden, Verbose, TEXT("ALICE_DISCOVERY_INTERRUPTED: clue=%d here=%s"), DiscoveryIndex, *Here.ToCompactString());
			EndDiscovery();
			NextDiscoveryAt = Now + 2.0;
			return false;
		}
		Discovery = EDiscovery::Studying;
		DiscoverySince = Now;
	}
	if (GetMoveStatus() != EPathFollowingStatus::Idle || FVector::Dist2D(Here, Clue.Anchor) > 340.0)
	{
		EndDiscovery();
		NextDiscoveryAt = Now + 4.0;
		return false;
	}
	if (Discovery == EDiscovery::Studying)
	{
		if (Alice.GetVelocity().SizeSquared2D() > 100.0 || !TurnTo(Alice, Target->GetActorLocation())) return true;
		if (!Alice.IsPlayingExplorationGesture(false))
			Alice.PlayExplorationGesture(TEXT("gesture.think"));
		Discovery = EDiscovery::Waiting;
		DiscoverySince = Now;
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_DISCOVERY_WAIT: clue=%d gap=%.1f"), DiscoveryIndex, Gap);
	}
	else if (Discovery == EDiscovery::Waiting)
	{
		if (Age > 1.5 && !Alice.IsPlayingExplorationGesture(false)) TurnTo(Alice, Player.GetActorLocation());
		if (CanInspectDiscovery()) SetDiscoveryCue(FText::GetEmpty(), Clue.Prompt);
		else SetDiscoveryCue(LOCTEXT("ComeCloser", "过来看看这个。"));
	}
	return true;
}

#undef LOCTEXT_NAMESPACE
