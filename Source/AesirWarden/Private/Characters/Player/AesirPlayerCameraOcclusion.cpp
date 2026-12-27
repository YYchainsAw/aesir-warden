#include "Characters/Player/AesirPlayerCharacter.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"

void AAesirPlayerCharacter::InitializeCameraOcclusion()
{
	if (!bEnableCameraOcclusionFade ||
		CameraFadeableActorTag.IsNone())
	{
		return;
	}

	TArray<AActor*> FadeableActors;
	UGameplayStatics::GetAllActorsWithTag(
		this,
		CameraFadeableActorTag,
		FadeableActors);

	for (AActor* Actor : FadeableActors)
		SetActorCameraCollisionIgnored(Actor);
}

void AAesirPlayerCharacter::RefreshCameraOccluders()
{
	CameraOccludingActors.Reset();

	const APlayerController* PlayerController =
		Cast<APlayerController>(GetController());
	const APlayerCameraManager* CameraManager =
		PlayerController
			? PlayerController->PlayerCameraManager
			: nullptr;

	if (!CameraManager || !GetWorld())
		return;

	const FVector TraceStart = CameraManager->GetCameraLocation();
	const FVector TraceEnd =
		GetActorLocation() + CameraOcclusionTargetOffset;

	FCollisionObjectQueryParams ObjectQuery;
	ObjectQuery.AddObjectTypesToQuery(ECC_Pawn);
	ObjectQuery.AddObjectTypesToQuery(ECC_WorldDynamic);
	ObjectQuery.AddObjectTypesToQuery(ECC_WorldStatic);

	FCollisionQueryParams QueryParams(
		SCENE_QUERY_STAT(AesirCameraOcclusion),
		false,
		this);

	TArray<FHitResult> Hits;
	GetWorld()->SweepMultiByObjectType(
		Hits,
		TraceStart,
		TraceEnd,
		FQuat::Identity,
		ObjectQuery,
		FCollisionShape::MakeSphere(CameraOcclusionTraceRadius),
		QueryParams);

	for (const FHitResult& Hit : Hits)
	{
		AActor* HitActor = Hit.GetActor();
		if (!IsCameraFadeableActor(HitActor))
			continue;

		CameraOccludingActors.Add(HitActor);

		if (HitActor->ActorHasTag(CameraFadeableActorTag))
			SetActorCameraCollisionIgnored(HitActor);
	}
}

void AAesirPlayerCharacter::UpdateCameraFades(float DeltaSeconds)
{
	if (!bEnableCameraOcclusionFade)
		return;

	CameraOcclusionTraceTimeRemaining -= DeltaSeconds;
	if (CameraOcclusionTraceTimeRemaining <= 0.0f)
	{
		RefreshCameraOccluders();
		CameraOcclusionTraceTimeRemaining =
			CameraOcclusionTraceInterval;
	}

	for (const TWeakObjectPtr<AActor>& Actor :
		 CameraOccludingActors)
	{
		if (Actor.IsValid() && !CameraFadeAmounts.Contains(Actor))
			CameraFadeAmounts.Add(Actor, 1.0f);
	}

	for (auto It = CameraFadeAmounts.CreateIterator(); It; ++It)
	{
		AActor* Actor = It.Key().Get();
		if (!IsValid(Actor))
		{
			It.RemoveCurrent();
			continue;
		}

		const bool bIsOccluding =
			CameraOccludingActors.Contains(It.Key());
		const float TargetFade = bIsOccluding
			? CameraOccludedFadeAmount
			: 1.0f;

		It.Value() = FMath::FInterpTo(
			It.Value(),
			TargetFade,
			DeltaSeconds,
			CameraFadeInterpSpeed);

		SetActorCameraFade(Actor, It.Value());

		if (!bIsOccluding && FMath::IsNearlyEqual(It.Value(), 1.0f, 0.01f))
		{
			SetActorCameraFade(Actor, 1.0f);
			It.RemoveCurrent();
		}
	}
}

void AAesirPlayerCharacter::SetActorCameraFade(
	AActor* Actor,
	float FadeAmount) const
{
	if (!IsValid(Actor) || CameraFadeMaterialParameter.IsNone())
		return;

	TInlineComponentArray<UMeshComponent*> MeshComponents;
	Actor->GetComponents(MeshComponents);

	for (UMeshComponent* MeshComponent : MeshComponents)
	{
		if (IsValid(MeshComponent))
		{
			MeshComponent->SetScalarParameterValueOnMaterials(
				CameraFadeMaterialParameter,
				FadeAmount);
		}
	}
}

void AAesirPlayerCharacter::SetActorCameraCollisionIgnored(
	AActor* Actor) const
{
	if (!IsValid(Actor))
		return;

	TInlineComponentArray<UPrimitiveComponent*> PrimitiveComponents;
	Actor->GetComponents(PrimitiveComponents);

	for (UPrimitiveComponent* PrimitiveComponent : PrimitiveComponents)
	{
		if (IsValid(PrimitiveComponent))
		{
			PrimitiveComponent->SetCollisionResponseToChannel(
				ECC_Camera,
				ECR_Ignore);
		}
	}
}

bool AAesirPlayerCharacter::IsCameraFadeableActor(
	const AActor* Actor) const
{
	if (!IsValid(Actor) || Actor == this)
		return false;

	return (bFadeOtherPawns && Actor->IsA<APawn>()) ||
		Actor->ActorHasTag(CameraFadeableActorTag);
}
