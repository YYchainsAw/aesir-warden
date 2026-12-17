// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirBossEntrance.h"

#include "AesirWarden.h"
#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/Pawn.h"
#include "UObject/ConstructorHelpers.h"

AAesirBossEntrance::AAesirBossEntrance()
{
#if WITH_EDITOR
	SetIsSpatiallyLoaded(false);
#endif

	USceneComponent* EntranceRoot = CreateDefaultSubobject<USceneComponent>(TEXT("EntranceRoot"));
	EntranceRoot->SetMobility(EComponentMobility::Static);
	SetRootComponent(EntranceRoot);

	TriggerBox = CreateDefaultSubobject<UBoxComponent>(TEXT("TriggerBox"));
	TriggerBox->SetupAttachment(EntranceRoot);
	TriggerBox->SetCollisionResponseToAllChannels(ECR_Ignore);
	TriggerBox->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	TriggerBox->SetGenerateOverlapEvents(true);
	TriggerBox->SetCanEverAffectNavigation(false);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> PostMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	LeftPost = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("LeftPost"));
	RightPost = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("RightPost"));
	for (UStaticMeshComponent* Post : {LeftPost.Get(), RightPost.Get()})
	{
		Post->SetupAttachment(EntranceRoot);
		Post->SetStaticMesh(PostMesh.Object);
		Post->SetRelativeScale3D(FVector(0.16, 0.22, 2.10));
		Post->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Post->SetCanEverAffectNavigation(false);
	}

	LeftLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("LeftLight"));
	RightLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("RightLight"));
	for (UPointLightComponent* Light : {LeftLight.Get(), RightLight.Get()})
	{
		Light->SetupAttachment(EntranceRoot);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetLightColor(FLinearColor(1.0f, 0.42f, 0.12f));
		Light->SetIntensity(1600.0f);
		Light->SetAttenuationRadius(360.0f);
		Light->SetCastShadows(false);
	}

	EntranceTitle = NSLOCTEXT("AesirBossEntrance", "ArenaSign", "BOSS ARENA");
	EntranceSign = CreateDefaultSubobject<UTextRenderComponent>(TEXT("EntranceSign"));
	EntranceSign->SetupAttachment(EntranceRoot);
	EntranceSign->SetHorizontalAlignment(EHTA_Center);
	EntranceSign->SetWorldSize(56.0f);
	EntranceSign->SetTextRenderColor(FColor(255, 212, 150));
	EntranceSign->SetRelativeRotation(FRotator(0.0, 180.0, 0.0));
	UpdateLayout();
}

AAesirBossRouteMarker::AAesirBossRouteMarker()
{
	bRouteMarkerOnly = true;
	UpdateLayout();
}

void AAesirBossEntrance::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	UpdateLayout();
}

void AAesirBossEntrance::UpdateLayout()
{
	const FVector Extents = TriggerHalfExtents.ComponentMax(FVector::OneVector);
	TriggerBox->SetBoxExtent(Extents);
	TriggerBox->SetRelativeLocation(FVector(0.0, 0.0, 110.0));
	TriggerBox->SetCollisionEnabled(bRouteMarkerOnly || bOpened
		? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryOnly);

	const double PostOffset = (bRouteMarkerOnly ? FMath::Min(Extents.Y, 110.0) : Extents.Y) + 14.0;
	LeftPost->SetRelativeLocation(FVector(0.0, -PostOffset, 105.0));
	RightPost->SetRelativeLocation(FVector(0.0, PostOffset, 105.0));
	LeftLight->SetRelativeLocation(FVector(-18.0, -PostOffset, 192.0));
	RightLight->SetRelativeLocation(FVector(-18.0, PostOffset, 192.0));
	EntranceSign->SetRelativeLocation(FVector(-24.0, 0.0, 254.0));
	EntranceSign->SetText(EntranceTitle);
}

bool AAesirBossEntrance::IsOnApproach(const FVector& Position) const
{
	const FVector Local = GetActorTransform().InverseTransformPositionNoScale(Position);
	return !RouteHint.IsEmpty() && Local.X >= -950.0 && Local.X <= 130.0 &&
		FMath::Abs(Local.Y) <= 450.0 && FMath::Abs(Local.Z) <= 350.0;
}

void AAesirBossEntrance::BeginPlay()
{
	Super::BeginPlay();
	if (bRouteMarkerOnly)
	{
		// Recognize the three titles already cooked into Main. Leave custom signs and real gates alone.
		const FString Title = EntranceTitle.ToString();
		if (Title == TEXT("UP THE STAIRS"))
		{
			RouteHint = NSLOCTEXT("AesirRoute", "Stairs", "沿石阶上行");
			AliceRouteHint = NSLOCTEXT("AesirRoute", "AliceStairs", "艾莉　看那边的火光，沿石阶上去。");
			// The first flight runs diagonally from the approach to the landing.
			// Reuse the two existing shadowless lights to pick out its treads.
			LeftLight->SetRelativeLocation(FVector(455.0, -240.0, 165.0));
			RightLight->SetRelativeLocation(FVector(810.0, 160.0, 355.0));
			for (UPointLightComponent* Light : {LeftLight.Get(), RightLight.Get()})
			{
				Light->SetIntensityUnits(ELightUnits::Candelas);
				Light->SetIntensity(52000.0f);
				Light->SetAttenuationRadius(510.0f);
				Light->SetLightColor(FLinearColor(1.0f, 0.61f, 0.29f));
			}
		}
		else if (Title == TEXT("TO THE BRIDGE"))
		{
			RouteHint = NSLOCTEXT("AesirRoute", "Bridge", "穿过洞口，前往石桥");
			AliceRouteHint = NSLOCTEXT("AesirRoute", "AliceBridge", "艾莉　穿过洞口就是石桥，我跟着你。");
		}
		else if (Title == TEXT("JUMP"))
		{
			RouteHint = NSLOCTEXT("AesirRoute", "Cliff", "从崖边跃下");
			AliceRouteHint = NSLOCTEXT("AesirRoute", "AliceCliff", "艾莉　路在下面。从崖边跳下去，我随后就到。");
		}

		if (!RouteHint.IsEmpty())
		{
			EntranceSign->SetHiddenInGame(true);
			LeftPost->SetHiddenInGame(true);
			RightPost->SetHiddenInGame(true);
		}
		return;
	}

	if (AAesirCombatPrototypeGameMode* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>())
	{
		if (Mode->RegisterBossEntrance(*this))
		{
			MatchMode = Mode;
			TriggerBox->OnComponentBeginOverlap.AddUniqueDynamic(this, &ThisClass::HandleBeginOverlap);
		}
	}
}

void AAesirBossEntrance::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (AAesirCombatPrototypeGameMode* Mode = MatchMode.Get())
	{
		Mode->UnregisterBossEntrance(*this);
	}
	Super::EndPlay(EndPlayReason);
}

void AAesirBossEntrance::HandleBeginOverlap(UPrimitiveComponent*, AActor* OtherActor,
	UPrimitiveComponent* OtherComponent, int32, bool, const FHitResult&)
{
	APawn* Pawn = Cast<APawn>(OtherActor);
	AAesirCombatPrototypeGameMode* Mode = MatchMode.Get();
	if (Pawn && Pawn->GetRootComponent() == OtherComponent && Mode)
	{
		Mode->HandleBossEntranceOverlap(*this, *Pawn);
	}
}

bool AAesirBossEntrance::TryOpen(AAesirLevelFlowDirector& Flow, const APawn& Player, AActor& Boss)
{
	const UPrimitiveComponent* PlayerBody = Cast<UPrimitiveComponent>(Player.GetRootComponent());
	if (bOpened || bOpening || !PlayerBody || !TriggerBox->IsOverlappingComponent(PlayerBody))
	{
		return false;
	}

	TGuardValue<bool> OpeningGuard(bOpening, true);
	if (!Flow.BeginBossCombat(&Boss))
	{
		return false;
	}

	bOpened = true;
	TriggerBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	UE_LOG(LogAesirWarden, Display, TEXT("Boss entrance opened: entrance=%s player=%s boss=%s"),
		*GetPathName(), *Player.GetName(), *Boss.GetName());
	return true;
}
