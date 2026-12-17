// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AesirBossEntrance.generated.h"

class AAesirCombatPrototypeGameMode;
class AAesirLevelFlowDirector;
class UBoxComponent;
class UPointLightComponent;
class UPrimitiveComponent;
class UStaticMeshComponent;
class UTextRenderComponent;

/** Place on the approach at floor level, with local +X facing the arena. */
UCLASS(meta = (DisplayName = "Aesir Boss Entrance"))
class AESIRWARDEN_API AAesirBossEntrance : public AActor
{
	GENERATED_BODY()

public:
	AAesirBossEntrance();

	UFUNCTION(BlueprintPure, Category = "Aesir|Boss Entrance")
	bool HasOpened() const { return bOpened; }

	UFUNCTION(BlueprintPure, Category = "Aesir|Boss Entrance")
	bool IsRouteMarkerOnly() const { return bRouteMarkerOnly; }

	const FText& GetAliceRouteHint() const { return AliceRouteHint; }
	const FText& GetRouteHint() const { return RouteHint; }
	bool IsOnApproach(const FVector& Position) const;

protected:
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	void UpdateLayout();

	UPROPERTY(EditInstanceOnly, Category = "Aesir|Boss Entrance")
	bool bRouteMarkerOnly = false;

private:
	friend class AAesirCombatPrototypeGameMode;

	bool TryOpen(AAesirLevelFlowDirector& Flow, const APawn& Player, AActor& Boss);

	UFUNCTION()
	void HandleBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor,
		UPrimitiveComponent* OtherComponent, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aesir|Boss Entrance", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UBoxComponent> TriggerBox;

	UPROPERTY(EditAnywhere, Category = "Aesir|Boss Entrance", meta = (ClampMin = "1.0", Units = "cm"))
	FVector TriggerHalfExtents = FVector(230.0, 420.0, 220.0);

	UPROPERTY(EditAnywhere, Category = "Aesir|Boss Entrance")
	FText EntranceTitle;

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Boss Entrance")
	TObjectPtr<UStaticMeshComponent> LeftPost;

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Boss Entrance")
	TObjectPtr<UStaticMeshComponent> RightPost;

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Boss Entrance")
	TObjectPtr<UPointLightComponent> LeftLight;

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Boss Entrance")
	TObjectPtr<UPointLightComponent> RightLight;

	UPROPERTY(VisibleAnywhere, Category = "Aesir|Boss Entrance")
	TObjectPtr<UTextRenderComponent> EntranceSign;

	FText RouteHint;
	FText AliceRouteHint;
	TWeakObjectPtr<AAesirCombatPrototypeGameMode> MatchMode;
	bool bOpened = false;
	bool bOpening = false;
};

/** Visual wayfinding on the approach. This marker has no gameplay trigger. */
UCLASS(meta = (DisplayName = "Aesir Boss Route Marker"))
class AESIRWARDEN_API AAesirBossRouteMarker : public AAesirBossEntrance
{
	GENERATED_BODY()

public:
	AAesirBossRouteMarker();
};
