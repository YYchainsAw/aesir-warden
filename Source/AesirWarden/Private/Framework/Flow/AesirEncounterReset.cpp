// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirEncounterReset.h"

#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "AbilitySystemComponent.h"
#include "AesirWarden.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"

void AesirEncounter::RestorePlayer(AAesirPlayerCharacter& Player)
{
	const UAesirHealthComponent* Health = Player.FindComponentByClass<UAesirHealthComponent>();
	UAbilitySystemComponent* ASC = Player.GetAbilitySystemComponent();
	if (!Health || Health->IsDead() || !ASC || Player.GetGASHealth() <= 0.0f || Player.GetGASMaxHealth() <= 0.0f)
	{
		return;
	}
	ASC->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), Player.GetGASMaxHealth());
	ASC->SetNumericAttributeBase(UAesirPlayerAttributeSet::GetGuardPressureAttribute(), 0.0f);
}

bool AesirEncounter::MoveToMarker(ACharacter& Character, const AActor& Marker, const AActor* Other, const AActor* Boss)
{
	UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
	const FVector Location = Marker.GetActorLocation();
	FHitResult Floor;
	FCollisionQueryParams Trace(SCENE_QUERY_STAT(AesirEncounterFloor), false, &Character);
	Trace.AddIgnoredActor(&Marker);
	if (Other) Trace.AddIgnoredActor(Other);
	if (Boss) Trace.AddIgnoredActor(Boss);
	if (!Character.GetWorld()->LineTraceSingleByChannel(Floor, Location + FVector::UpVector * 160.0,
		Location - FVector::UpVector * 240.0, ECC_Pawn, Trace) || !Movement->IsWalkable(Floor))
	{
		UE_LOG(LogAesirWarden, Warning, TEXT("Encounter marker %s has no walkable floor."), *Marker.GetName());
		return false;
	}

	const FVector Position = Floor.ImpactPoint + FVector::UpVector *
		(Character.GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 3.0);
	Movement->StopMovementImmediately();
	if (!Character.TeleportTo(Position, FRotator(0.0, Marker.GetActorRotation().Yaw, 0.0)))
	{
		return false;
	}
	Movement->SetMovementMode(MOVE_Walking);
	return true;
}
