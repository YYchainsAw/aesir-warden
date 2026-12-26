// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TimerManager.h"
#include "AesirCombatVFXSubsystem.generated.h"

class AActor;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UMeshComponent;
class UNiagaraComponent;
class UNiagaraSystem;
enum class EAesirAttackType : uint8;
class USkeletalMeshComponent;
class UStaticMesh;

/** Short-lived, world-owned combat visuals. These never alter hit detection. */
UCLASS()
class AESIRWARDEN_API UAesirCombatVFXSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	UAesirCombatVFXSubsystem();

	void SpawnBossPhaseShift(AActor* Boss);
	void SpawnBossReveal(AActor* Boss, const FVector& Tip);
	void StartBossWarning(AActor* Attacker, UMeshComponent* Weapon, FName Base, FName Tip, bool bArea, bool bUnblockable);
	void StopBossWarning(AActor* Attacker);
	void SpawnPoiseBreak(AActor* Actor, const FVector& Location);
	void SpawnAliceWarmup(AActor* Alice);
	void StopAliceWarmup(AActor* Alice);
	void SpawnAliceArrow(AActor* Alice, const FVector& Impact, bool bExplosion);
	void ShowTeamMark(AActor* Boss, float Duration);
	void HideTeamMark(AActor* Boss);
	void SpawnAliceExplosion(const FVector& Location);
	void SpawnBossAttackImpact(AActor* Boss, EAesirAttackType AttackType, const FVector& GroundLocation);
	void SpawnGuardImpact(const FVector& Location, const FVector& OutgoingNormal, bool bPerfect);
	void SpawnGuardEmbers(const FVector& Location);
	void StartPlayerSwing(AActor* Player, UMeshComponent* WeaponMesh, FName Socket, const FVector& BladeStart,
		bool bHeavy, bool bFire, bool bCounter);
	void StartPlayerCharge(AActor* Player, UMeshComponent* WeaponMesh, FName Socket);
	void SamplePlayerSwing(const AActor* Player, const FVector& PreviousStart, const FVector& PreviousEnd,
		const FVector& CurrentStart, const FVector& CurrentEnd);
	void StartBossSwing(AActor* Boss, UMeshComponent* WeaponMesh, FName Socket, const FVector& BladeStart,
		EAesirAttackType Type, bool bPhaseTwo);
	void StopWeaponSwing(AActor* Owner);
	void SpawnPlayerWeaponHit(const FVector& Location, const FVector& OutgoingNormal, bool bHeavy);

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool IsTickable() const override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;

protected:
	virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;

private:
	void PrepareCombatPipelines();
#if WITH_EDITORONLY_DATA
	FTimerHandle PipelineTimer;
	int32 PipelineChecksLeft = 40;
#endif

	enum class EEffect : uint8
	{
		PoiseBreak,
		AliceWarmup,
		TeamMark,
		AliceArrow,
		AliceExplosion,
		MetalImpact,
		PlayerSwing
	};

	struct FFragment
	{
		FVector Direction;
		double Speed;
		double Size;
		double Spin;
	};

	struct FBladePiece
	{
		FTransform Transform;
		float CreatedAt;
	};

	struct FVisual
	{
		EEffect Kind = EEffect::PoiseBreak;
		TWeakObjectPtr<AActor> Actor;
		TWeakObjectPtr<USkeletalMeshComponent> HandMesh;
		TWeakObjectPtr<UInstancedStaticMeshComponent> Mesh;
		TWeakObjectPtr<UMaterialInstanceDynamic> Material;
		FVector ArrowDelta = FVector::ZeroVector;
		FName HandSocket;
		float Lifetime = 0.0f;
		float Age = 0.0f;
		bool bHeavySwing = false;
		TArray<FFragment> Fragments;
		TArray<FTransform> Pieces;
		TArray<FBladePiece> BladePieces;
	};

	struct FTrackedNiagara
	{
		TWeakObjectPtr<UNiagaraComponent> Component;
		TWeakObjectPtr<AActor> SwingOwner;
		float SecondsRemaining = 0.0f;
	};

	UNiagaraComponent* CreateNiagaraBurst(UNiagaraSystem* System, const FVector& Position,
		const FRotator& Rotation, float Scale) const;
	void ActivateNiagara(UNiagaraComponent& Component, const TCHAR* Event) const;
	void TrackNiagara(UNiagaraComponent& Component, float Lifetime, AActor* SwingOwner = nullptr);
	void SpawnMetalImpact(const FVector& Location, const FVector& OutgoingNormal,
		const FLinearColor& Color, float Scale, const TCHAR* Event);
	bool CanSpawnNiagara() const;

	FVisual* CreateVisual(EEffect Kind, const FVector& Origin, int32 PieceCount, float Lifetime, const FLinearColor& Color);
	void UpdateVisual(FVisual& Visual);
	void RemoveVisual(int32 Index);
	void StopOwnedVisual(EEffect Kind, const AActor* Owner);
	static void DrawRing(TArray<FTransform>& Pieces, int32 Count, float Radius, float Thickness, float Height,
		float AngleOffset, float VerticalOffset = 0.0f);
	static void InitFragments(FVisual& Visual, int32 Count, double Speed, double Size);
	static void DrawFragments(FVisual& Visual, int32 Offset, float Fade, float Gravity);
	static FVector GroundMarkPosition(const AActor& Actor);
	static bool IsLiveVisualOwner(const AActor* Actor);

	UPROPERTY()
	TObjectPtr<UStaticMesh> PieceMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> GlowMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> DirtImpactSystem;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> MetalImpactSystem;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> SparkBurstSystem;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> ArcaneBurstSystem;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> WeaponTrailSystem;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> BladeTrail;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> BladeHit;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> ChargeFire;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> FireTrail;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> CounterTrail;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> PerfectHit;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> IceTrail;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> IceImpact;

	UPROPERTY(Transient) TObjectPtr<UNiagaraSystem> Boundary;
	UPROPERTY(Transient) TObjectPtr<UNiagaraSystem> SwordStorm;
	UPROPERTY(Transient) TObjectPtr<UNiagaraSystem> StormAura;
	UPROPERTY(Transient) TObjectPtr<UNiagaraSystem> SwordFrost;
	UPROPERTY(Transient) TObjectPtr<UNiagaraSystem> GroundDust;

	TWeakObjectPtr<AActor> WarningOwner;
	TWeakObjectPtr<UNiagaraComponent> WarningRing;
	TWeakObjectPtr<UNiagaraComponent> WarningBlade;
	float WarningTime = 0.f;
	void FrostBurst(const FVector& Location, float Scale, bool bMajor);
	void StormBurst(const FVector& Location, float Scale);
	void SpawnStormArc(const FVector& From, const FVector& To, float Lifetime, const TCHAR* Event);
	TWeakObjectPtr<AActor> VisualHost;
	TArray<FTrackedNiagara> TrackedNiagara;
	TArray<FVisual> Visuals;
	bool bTriedLoadingMaterial = false;
};
