// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AesirBossArenaPlatform.generated.h"

class UInstancedStaticMeshComponent;
class UNiagaraComponent;
class UNiagaraSystem;

/** Stone deck and guard walls above the Chamber of Doom. The actor origin is at deck level. */
UCLASS(meta = (DisplayName = "Aesir Boss Arena Platform"))
class AESIRWARDEN_API AAesirBossArenaPlatform : public AActor
{
	GENERATED_BODY()

public:
	AAesirBossArenaPlatform();
	virtual void PreRegisterAllComponents() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Stonework;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Flags;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Columns;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Arches;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Cliffs;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Crags;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Buttresses;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Trim;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Chains;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Pavement;
	UPROPERTY() TArray<TObjectPtr<UNiagaraComponent>> Hearths;
	UPROPERTY() TObjectPtr<UMaterialInterface> FlameMaterial;
	UPROPERTY() TSoftObjectPtr<UNiagaraSystem> HearthSystem;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Rubble;
};
