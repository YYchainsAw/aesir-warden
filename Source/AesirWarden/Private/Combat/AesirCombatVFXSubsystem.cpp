// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Combat/AesirCombatVFXSubsystem.h"

#include "AesirWarden.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Kismet/GameplayStatics.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/Character.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Math/RotationMatrix.h"
#include "Misc/App.h"
#include "HAL/IConsoleManager.h"
#include "Misc/PackageName.h"
#include "NiagaraComponent.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraScript.h"
#include "NiagaraShader.h"
#include "NiagaraShared.h"
#include "NiagaraSystem.h"
#include "TimerManager.h"
#include "GlobalShader.h"
#include "PipelineStateCache.h"
#include "RenderingThread.h"
#include "DynamicRHI.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	// Conventional GPU emitters have their own compiled permutations. Request them
	// without changing Niagara's readiness flags or blocking activation on a miss.
	void PrecacheEmitterPipelines(TConstArrayView<UNiagaraSystem*> Systems)
	{
		if (!GDynamicRHI || RHIGetInterfaceType() != ERHIInterfaceType::D3D12 ||
			!FApp::ShouldUseThreadingForPerformance()) return;
		TSet<FRHIComputeShader*> Seen;
		FPSOPrecacheRequestParams Request;
		Request.CollectorName = TEXT("AesirCombatFX");
		Request.bForcePrecache = true;
		int32 Submitted = 0;
		for (const UNiagaraSystem* System : Systems)
		{
			if (!IsValid(System)) continue;
			for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
			{
				const auto* Data = Handle.GetEmitterData();
				if (!Handle.GetIsEnabled() || !Data || Data->SimTarget != ENiagaraSimTarget::GPUComputeSim) continue;
				const UNiagaraScript* Script = Data->GetGPUComputeScript();
				if (!Script || !Script->DidScriptCompilationSucceed(true)) continue;
				const auto* Shaders = Script->GetRenderThreadScript();
				if (!Shaders) continue;
				for (int32 Index = 0; Index < Shaders->GetNumPermutations(); ++Index)
				{
					const auto Shader = Shaders->GetShaderGameThread(Index);
					if (!Shader.IsValid()) continue;
					FRHIComputeShader* Compute = Shader.GetComputeShader();
					if (!Compute || Seen.Contains(Compute)) continue;
					Seen.Add(Compute);
					const auto Result = PipelineStateCache::PrecacheComputePipelineState(
						FComputePipelineStateInitializer(Compute), Request);
					if (Result.IsValid()) ++Submitted;
				}
			}
		}
		UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_FX_PRECACHE gpu_permutations=%d submitted=%d"), Seen.Num(), Submitted);
	}

	// UE 5.9's stateless Niagara dispatch uses a global compute shader. Loading the
	// Niagara asset alone only prepares its renderer materials. Ask DX12 for the
	// compute pipeline before the first lightning windup. Never wait for it here.
	void PrecacheStatelessCombatFX()
	{
		if (!GDynamicRHI || RHIGetInterfaceType() != ERHIInterfaceType::D3D12 ||
			!FApp::ShouldUseThreadingForPerformance()) return;

		// Resolve by registered name to avoid a dependency on Niagara's internal headers.
		FShaderType* Type = FShaderType::GetShaderTypeByName(TEXT("FSimulationShaderDefaultCS"));
		if (!Type || Type->GetFrequency() != SF_Compute) return;
		ENQUEUE_RENDER_COMMAND(AesirPrecacheStatelessFX)([Type](FRHICommandListImmediate&)
		{
			const FGlobalShaderMap* Map = GetGlobalShaderMap(GMaxRHIShaderPlatform);
			if (!Map || !Map->HasShader(Type, 0)) return;
			const auto Shader = Map->GetShader(Type, 0);
			if (!Shader.IsValid()) return;
			FPSOPrecacheRequestParams Request;
			Request.CollectorName = TEXT("AesirStatelessFX");
#if WITH_EDITOR
			// In a standalone -game editor build the automatic global pass is disabled.
			Request.bForcePrecache = !GIsEditor;
#endif
			const auto Result = PipelineStateCache::PrecacheComputePipelineState(
				FComputePipelineStateInitializer(Shader.GetComputeShader()), Request);
			UE_LOG(LogAesirWarden, Display, TEXT("COMBAT_FX_PRECACHE stateless_request=%d"), Result.IsValid());
		});
	}

	constexpr int32 MaxActiveVisuals = 16;
	constexpr int32 MaxTrackedNiagara = 12;
	constexpr int32 WarmupPieces = 9;
	constexpr int32 PoisePieces = 21;
	constexpr int32 ExplosionRingPieces = 19;
	constexpr int32 ExplosionFragments = 21;
	constexpr int32 ImpactFragments = 9;
	constexpr int32 MaxBladePieces = 24;
	constexpr float LightTrailFade = 0.26f;
	constexpr float HeavyTrailFade = 0.36f;

	const FName TintParameter(TEXT("Tint"));
	const FName GlowParameter(TEXT("Glow"));
	const FName AliceBow(TEXT("bow_base"));

	TAutoConsoleVariable<float> CVarBladeGlow(TEXT("Aesir.Player.BladeGlow"), 1.f,
		TEXT("Player sword trail intensity for the Main map. Range 0 to 3."));

	FLinearColor ScaleEmissive(FLinearColor Color, float Gain)
	{
		return FLinearColor(Color.R * Gain, Color.G * Gain, Color.B * Gain, Color.A);
	}

	FLinearColor BladeGlow(FLinearColor Color)
	{
		// Main uses daylight exposure around EV 9. The source systems were
		// authored at preview-room exposure. Preserve opacity and tint.
		const float Gain = 360.f * FMath::Clamp(CVarBladeGlow.GetValueOnGameThread(), 0.f, 3.f);
		return ScaleEmissive(Color, Gain);
	}

	// SoftTofu's ribbon facing and fire cylinder use local Z. TraceStart and
	// TraceEnd are on the rigid blade, so the attachment follows it without polling.
	UNiagaraComponent* AttachBladeEffect(UNiagaraSystem* System, UMeshComponent& Weapon, FName EndSocket,
		const FVector& BladeStart, float& OutLength)
	{
		const FVector LocalStart = Weapon.GetSocketTransform(EndSocket).InverseTransformPosition(BladeStart);
		OutLength = static_cast<float>(LocalStart.Size());
		if (OutLength < 1.f) return nullptr;
		return UNiagaraFunctionLibrary::SpawnSystemAttached(System, &Weapon, EndSocket, LocalStart * .5,
			FRotationMatrix::MakeFromZ(-LocalStart).Rotator(), FVector::OneVector,
			EAttachLocation::KeepRelativeOffset, true, ENCPoolMethod::None, false, false);
	}

	void SetExposedColor(UNiagaraComponent& Component, const FName Parameter, const FLinearColor& Color)
	{
		const FNiagaraUserRedirectionParameterStore& Parameters = Component.GetAsset()->GetExposedParameters();
		if (Parameters.IndexOf(FNiagaraVariableBase(FNiagaraTypeDefinition::GetColorDef(), Parameter)) != INDEX_NONE)
		{
			Component.SetVariableLinearColor(Parameter, Color);
		}
		else if (Parameters.IndexOf(FNiagaraVariableBase(FNiagaraTypeDefinition::GetVec3Def(), Parameter)) != INDEX_NONE)
		{
			Component.SetVariableVec3(Parameter, FVector(Color.R, Color.G, Color.B));
		}
	}
}

UAesirCombatVFXSubsystem::UAesirCombatVFXSubsystem()
{
	static const ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	PieceMesh = Cube.Object;
}

void UAesirCombatVFXSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (!CanSpawnNiagara())
	{
		return;
	}

	PrecacheStatelessCombatFX();
	// Some example emitters own component templates that need the engine registries ready.
	DirtImpactSystem = LoadObject<UNiagaraSystem>(nullptr,
		TEXT("/Game/NiagaraExamples/FX_Explosions/NS_Dirt_Explosion_Small.NS_Dirt_Explosion_Small"));
	MetalImpactSystem = LoadObject<UNiagaraSystem>(nullptr,
		TEXT("/Game/NiagaraExamples/FX_Weapons/Impacts/NS_Impact_Metal.NS_Impact_Metal"));
	SparkBurstSystem = LoadObject<UNiagaraSystem>(nullptr,
		TEXT("/Game/NiagaraExamples/FX_Sparks/NS_Spark_Burst.NS_Spark_Burst"));
	ArcaneBurstSystem = LoadObject<UNiagaraSystem>(nullptr,
		TEXT("/Game/NiagaraExamples/FX_Misc/NS_FireworkBurst.NS_FireworkBurst"));
	WeaponTrailSystem = LoadObject<UNiagaraSystem>(nullptr,
		TEXT("/Game/NiagaraExamples/FX_Weapons/Trails/NS_SimpleRibbonTrail.NS_SimpleRibbonTrail"));
	auto LoadBladeFX = [](const TCHAR* Relative)
	{
		const FString Package = FString(TEXT("/Game/SlashTrail_SoftTofu/Niagara/")) + Relative;
		return FPackageName::DoesPackageExist(Package) ?
			LoadObject<UNiagaraSystem>(nullptr, *(Package + TEXT(".") + FPackageName::GetShortName(Package))) : nullptr;
	};
	BladeTrail = LoadBladeFX(TEXT("Basic/NS_SlashTrail_Basic_Loop"));
	BladeHit = LoadBladeFX(TEXT("Basic/NS_Hit_Basic_Once"));
	ChargeFire = LoadBladeFX(TEXT("Fire/NS_Sword_Fire"));
	FireTrail = LoadBladeFX(TEXT("Fire/NS_SlashTrail_Fire_Loop"));
	CounterTrail = LoadBladeFX(TEXT("Lightning/NS_SlashTrail_Lightning_Loop"));
	SwordStorm = LoadBladeFX(TEXT("Lightning/NS_Sword_Lightning"));
	StormAura = LoadBladeFX(TEXT("Lightning/NS_AuraFX_Lightning"));
	SwordFrost = LoadBladeFX(TEXT("Ice/NS_Sword_Ice"));
	Boundary = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/NiagaraExamples/FX_Misc/NS_Boundary_Cylinder.NS_Boundary_Cylinder"));
	GroundDust = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/NiagaraExamples/FX_Explosions/NS_Dirt_Explosion_Medium.NS_Dirt_Explosion_Medium"));
	IceTrail = LoadBladeFX(TEXT("Ice/NS_SlashTrail_Ice_Loop"));
	IceImpact = LoadBladeFX(TEXT("Ice/NS_Hit_Ice_Once"));
	PerfectHit = LoadBladeFX(TEXT("Lightning/NS_Hit_Lightning_once"));
#if WITH_EDITORONLY_DATA
	// Queue deferred Niagara compilation while the opening is still running in PIE.
	for (UNiagaraSystem* System : {DirtImpactSystem.Get(), MetalImpactSystem.Get(),
		SparkBurstSystem.Get(), ArcaneBurstSystem.Get(), WeaponTrailSystem.Get(),
		BladeTrail.Get(), BladeHit.Get(), ChargeFire.Get(), FireTrail.Get(), CounterTrail.Get(), PerfectHit.Get(), IceTrail.Get(), IceImpact.Get(),
		SwordStorm.Get(), StormAura.Get(), SwordFrost.Get(), Boundary.Get(), GroundDust.Get()})
	{
		if (System && System->NeedsRequestCompile())
		{
			System->PollForCompilationComplete();
		}
	}
#endif
	PrepareCombatPipelines();
}

void UAesirCombatVFXSubsystem::PrepareCombatPipelines()
{
	UNiagaraSystem* const Systems[] = {StormAura.Get(), SwordStorm.Get(), SparkBurstSystem.Get(),
		DirtImpactSystem.Get(), ArcaneBurstSystem.Get(), GroundDust.Get(), Boundary.Get(),
		CounterTrail.Get(), IceTrail.Get(), IceImpact.Get(), PerfectHit.Get()};
#if WITH_EDITORONLY_DATA
	// In uncooked -game runs the GPU scripts often finish several frames after BeginPlay.
	// Never flush shader compilation on the game thread or keep polling a broken asset.
	if (PipelineChecksLeft > 0 && FApp::CanEverRender())
	{
		for (const UNiagaraSystem* System : Systems)
		{
			if (System && System->HasOutstandingCompilationRequests(true))
			{
				--PipelineChecksLeft;
				GetWorld()->GetTimerManager().SetTimer(PipelineTimer, this,
					&ThisClass::PrepareCombatPipelines, .25f, false);
				return;
			}
		}
	}
#endif
	PrecacheEmitterPipelines(Systems);
}

bool UAesirCombatVFXSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE || WorldType == EWorldType::GamePreview;
}

bool UAesirCombatVFXSubsystem::IsTickable() const
{
	return IsInitialized() && (!Visuals.IsEmpty() || !TrackedNiagara.IsEmpty() || WarningTime > 0.f);
}

TStatId UAesirCombatVFXSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UAesirCombatVFXSubsystem, STATGROUP_Tickables);
}

void UAesirCombatVFXSubsystem::Deinitialize()
{
#if WITH_EDITORONLY_DATA
	if (UWorld* World = GetWorld()) World->GetTimerManager().ClearTimer(PipelineTimer);
#endif
	StopBossWarning(WarningOwner.Get());
	for (const FTrackedNiagara& Tracked : TrackedNiagara)
	{
		if (UNiagaraComponent* Component = Tracked.Component.Get())
		{
			Component->DestroyComponent();
		}
	}
	TrackedNiagara.Reset();
	for (int32 Index = Visuals.Num() - 1; Index >= 0; --Index)
	{
		RemoveVisual(Index);
	}
	if (AActor* Host = VisualHost.Get())
	{
		Host->Destroy();
	}
	VisualHost.Reset();
	Super::Deinitialize();
}

UAesirCombatVFXSubsystem::FVisual* UAesirCombatVFXSubsystem::CreateVisual(
	EEffect Kind, const FVector& Origin, int32 PieceCount, float Lifetime, const FLinearColor& Color)
{
	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || World->IsCleanedUp() || World->GetNetMode() == NM_DedicatedServer || !PieceMesh)
	{
		return nullptr;
	}

	if (!bTriedLoadingMaterial)
	{
		bTriedLoadingMaterial = true;
		GlowMaterial = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/Aesir/VFX/M_AesirCombatGlow.M_AesirCombatGlow"));
		if (!GlowMaterial)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Failed to load the combat VFX material."));
		}
	}
	if (!GlowMaterial)
	{
		return nullptr;
	}

	AActor* Host = VisualHost.Get();
	if (!Host)
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Host = World->SpawnActor<AActor>(Params);
		if (!Host)
		{
			return nullptr;
		}
		USceneComponent* Root = NewObject<USceneComponent>(Host, NAME_None, RF_Transient);
		Host->SetRootComponent(Root);
		Root->RegisterComponent();
		VisualHost = Host;
	}

	if (Visuals.Num() >= MaxActiveVisuals)
	{
		// Preserve active warnings while discarding the oldest short impact.
		const int32 FirstImpact = Visuals.IndexOfByPredicate([](const FVisual& Entry)
		{
			return Entry.Kind != EEffect::AliceWarmup;
		});
		RemoveVisual(FirstImpact == INDEX_NONE ? 0 : FirstImpact);
	}

	UInstancedStaticMeshComponent* Mesh = NewObject<UInstancedStaticMeshComponent>(Host, NAME_None, RF_Transient);
	Mesh->SetupAttachment(Host->GetRootComponent());
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetCastShadow(false);
	Mesh->SetReceivesDecals(false);
	Mesh->SetVisibleInRayTracing(false);
	Mesh->SetStaticMesh(PieceMesh);
	Mesh->SetRelativeLocation(Origin);

	UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(GlowMaterial, Mesh);
	Material->SetVectorParameterValue(TintParameter, Color);
	Material->SetScalarParameterValue(GlowParameter, 0.0f);
	Mesh->SetMaterial(0, Material);

	FVisual& Visual = Visuals.AddDefaulted_GetRef();
	Visual.Kind = Kind;
	Visual.Mesh = Mesh;
	Visual.Material = Material;
	Visual.Lifetime = Lifetime;
	Visual.Pieces.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector(0.01f)), PieceCount);
	Mesh->AddInstances(Visual.Pieces, false, false, false);
	Mesh->RegisterComponent();
	return &Visual;
}

void UAesirCombatVFXSubsystem::StartBossWarning(AActor* Attacker, UMeshComponent* Weapon, FName Base, FName Tip,
	bool bArea, bool bUnblockable)
{
	StopBossWarning(WarningOwner.Get());
	if (!CanSpawnNiagara() || !IsLiveVisualOwner(Attacker)) return;
	WarningOwner = Attacker;
	WarningTime = 4.f;
	if (bArea)
	{
		if (auto* Ring = CreateNiagaraBurst(Boundary, GroundMarkPosition(*Attacker), FRotator::ZeroRotator, 1.f))
		{
			WarningRing = Ring;
			Ring->SetVariableFloat(TEXT("User.Radius"), 216.f);
			Ring->SetVariableFloat(TEXT("User.Height"), 12.f);
			Ring->SetVariableBool(TEXT("User.Particles"), true);
			Ring->SetVariableBool(TEXT("User.Decal"), true);
			SetExposedColor(*Ring, TEXT("User.Color"), FLinearColor(1780.f,100.f,18.f));
			ActivateNiagara(*Ring, TEXT("BossDangerZone"));
		}
	}
	auto* Charge = bUnblockable ? SwordStorm.Get() : SwordFrost.Get();
	if (!Charge || !IsValid(Weapon) || !Weapon->DoesSocketExist(Base) || !Weapon->DoesSocketExist(Tip)) return;
	float Length = 0.f;
	if (auto* Blade = AttachBladeEffect(Charge,*Weapon,Tip,Weapon->GetSocketLocation(Base),Length))
	{
		WarningBlade = Blade;
		Blade->SetVariableFloat(TEXT("User.SwordLength"), Length);
		if (!bUnblockable)
			Blade->SetVariableVec3(TEXT("User.EndParticle_Position"), FVector(0,0,Length*.5f));
		SetExposedColor(*Blade, TEXT("User.Color"), bUnblockable ?
			FLinearColor(5800.f,410.f,80.f) : FLinearColor(130.f,730.f,1600.f));
		ActivateNiagara(*Blade, TEXT("BossWindup"));
	}
}

void UAesirCombatVFXSubsystem::StopBossWarning(AActor* Attacker)
{
	if (WarningOwner.Get() != Attacker) return;
	if (auto* Blade = WarningBlade.Get()) Blade->DestroyComponent();
	if (auto* Ring = WarningRing.Get()) Ring->DestroyComponent();
	WarningBlade.Reset();
	WarningRing.Reset();
	WarningOwner.Reset();
	WarningTime = 0.f;
}

void UAesirCombatVFXSubsystem::SpawnPoiseBreak(AActor* Actor, const FVector& Location)
{
	const FVector Origin = Location.IsNearlyZero() && IsValid(Actor)
		? Actor->GetActorLocation() : Location;
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (Mode && Actor && Mode->GetMatchBoss() == Actor)
	{
		StormBurst(Origin, .85f);
		SpawnGuardEmbers(Origin);
		return;
	}
	if (FVisual* Visual = CreateVisual(EEffect::PoiseBreak, Origin, PoisePieces, 0.48f, FLinearColor(1.0f, 0.62f, 0.12f)))
	{
		InitFragments(*Visual, PoisePieces, 285.0f, 9.0f);
		UpdateVisual(*Visual);
		UE_LOG(LogAesirWarden, Display, TEXT("Combat VFX spawned: PoiseBreak"));
	}
}

void UAesirCombatVFXSubsystem::SpawnAliceWarmup(AActor* Alice)
{
	if (!IsLiveVisualOwner(Alice))
	{
		return;
	}
	StopAliceWarmup(Alice);

	if (FVisual* Visual = CreateVisual(EEffect::AliceWarmup, Alice->GetActorLocation(), WarmupPieces, 1.25f,
		FLinearColor(0.57f, 0.26f, 1.0f)))
	{
		Visual->Actor = Alice;
		Visual->HandMesh = Alice->FindComponentByClass<USkeletalMeshComponent>();
		if (USkeletalMeshComponent* Mesh = Visual->HandMesh.Get(); Mesh && Mesh->DoesSocketExist(AliceBow))
		{
			Visual->HandSocket = AliceBow;
		}
		UpdateVisual(*Visual);
		UE_LOG(LogAesirWarden, Display, TEXT("Combat VFX spawned: AliceWarmup"));
	}
}

void UAesirCombatVFXSubsystem::StopAliceWarmup(AActor* Alice)
{
	StopOwnedVisual(EEffect::AliceWarmup, Alice);
}

void UAesirCombatVFXSubsystem::SpawnAliceArrow(AActor* Alice, const FVector& Impact, bool bExplosion)
{
	if (!IsLiveVisualOwner(Alice)) return;
	const auto* Mesh = Alice->FindComponentByClass<USkeletalMeshComponent>();
	if (!Mesh || !Mesh->DoesSocketExist(AliceBow)) return;
	const FVector Start = Mesh->GetSocketLocation(AliceBow);
	const FVector Delta = Impact - Start;
	if (Delta.SizeSquared() < FMath::Square(20.0)) return;
	const FLinearColor Color = bExplosion ? FLinearColor(0.57f, 0.26f, 1.f) : FLinearColor(0.22f, 0.91f, 1.f);
	if (FVisual* Trail = CreateVisual(EEffect::AliceArrow, Start, 10, bExplosion ? 0.24f : 0.16f, Color))
	{
		Trail->ArrowDelta = Delta;
		UpdateVisual(*Trail);
		UE_LOG(LogAesirWarden, Verbose, TEXT("Alice arrow trail: power=%d length=%.0f"), bExplosion, Delta.Size());
	}
}

void UAesirCombatVFXSubsystem::ShowTeamMark(AActor* Boss, float Duration)
{
	if (!IsLiveVisualOwner(Boss)) return;
	HideTeamMark(Boss);
	if (FVisual* Mark = CreateVisual(EEffect::TeamMark, Boss->GetActorLocation(), 5, Duration, FLinearColor(0.12f, 0.92f, 1.f)))
	{
		Mark->Actor = Boss;
		UpdateVisual(*Mark);
	}
}

void UAesirCombatVFXSubsystem::HideTeamMark(AActor* Boss)
{
	StopOwnedVisual(EEffect::TeamMark, Boss);
}

void UAesirCombatVFXSubsystem::SpawnAliceExplosion(const FVector& Location)
{
	const FLinearColor Violet(0.54f, 0.18f, 1.0f);
	if (UNiagaraComponent* Burst = CreateNiagaraBurst(ArcaneBurstSystem, Location, FRotator::ZeroRotator, 0.92f))
	{
		SetExposedColor(*Burst, TEXT("User.Burst Color"), Violet);
		SetExposedColor(*Burst, TEXT("User.Jet Color"), Violet);
		Burst->SetVariableBool(TEXT("User.Celebrate"), false);
		Burst->SetVariableBool(TEXT("User.Enable Burst"), true);
		Burst->SetVariableFloat(TEXT("User.Spawn Duration Scale"), 0.48f);
		Burst->SetVariableFloat(TEXT("User.Ring Radius"), 80.0f);
		ActivateNiagara(*Burst, TEXT("AliceExplosion"));
	}
	if (FVisual* Visual = CreateVisual(EEffect::AliceExplosion, Location, ExplosionRingPieces + ExplosionFragments,
		0.68f, FLinearColor(0.56f, 0.24f, 1.0f)))
	{
		InitFragments(*Visual, ExplosionFragments, 435.0f, 12.0f);
		UpdateVisual(*Visual);
		UE_LOG(LogAesirWarden, Display, TEXT("Combat VFX spawned: AliceExplosion"));
	}
}

bool UAesirCombatVFXSubsystem::CanSpawnNiagara() const
{
	const UWorld* World = GetWorld();
	return FApp::CanEverRender() && World && !World->bIsTearingDown && !World->IsCleanedUp()
		&& World->GetNetMode() != NM_DedicatedServer;
}

UNiagaraComponent* UAesirCombatVFXSubsystem::CreateNiagaraBurst(UNiagaraSystem* System,
	const FVector& Position, const FRotator& Rotation, float Scale) const
{
	if (!System || !CanSpawnNiagara())
	{
		return nullptr;
	}
	return UNiagaraFunctionLibrary::SpawnSystemAtLocation(GetWorld(), System, Position, Rotation,
		FVector(Scale), true, false, ENCPoolMethod::None);
}

void UAesirCombatVFXSubsystem::ActivateNiagara(UNiagaraComponent& Component, const TCHAR* Event) const
{
	Component.SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Component.Activate();
	UE_LOG(LogAesirWarden, Display, TEXT("Combat Niagara: %s system=%s at %s"),
		Event, *GetNameSafe(Component.GetAsset()), *Component.GetComponentLocation().ToCompactString());
}

void UAesirCombatVFXSubsystem::TrackNiagara(UNiagaraComponent& Component, float Lifetime, AActor* SwingOwner)
{
	if (TrackedNiagara.Num() >= MaxTrackedNiagara)
	{
		// A cluster of impacts should not evict a held charge or an active trail.
		const int32 Candidate = TrackedNiagara.IndexOfByPredicate([](const FTrackedNiagara& Entry)
		{
			return !Entry.SwingOwner.IsValid();
		});
		const int32 Index = Candidate == INDEX_NONE ? 0 : Candidate;
		if (UNiagaraComponent* Oldest = TrackedNiagara[Index].Component.Get())
		{
			Oldest->DestroyComponent();
		}
		TrackedNiagara.RemoveAt(Index, EAllowShrinking::No);
	}
	TrackedNiagara.Add({&Component, SwingOwner, Lifetime});
}

void UAesirCombatVFXSubsystem::SpawnStormArc(const FVector& From, const FVector& To, float Lifetime, const TCHAR* Event)
{
	const FVector Axis = From - To;
	if (Axis.IsNearlyZero()) return;
	// The imported blade arc runs along local Z, centered on its origin.
	if (auto* Bolt = CreateNiagaraBurst(SwordStorm, (From + To) * .5, FRotationMatrix::MakeFromZ(Axis).Rotator(), 1.f))
	{
		// Keep the electrical ribbon only. The companion mesh in this asset
		// is useful on a held blade but floats in mid-air on a free strike.
		Bolt->SetEmitterEnable(TEXT("Sword"), false);
		Bolt->SetVariableFloat(TEXT("User.SwordLength"), static_cast<float>(Axis.Size()));
		SetExposedColor(*Bolt, TEXT("User.Color"), FLinearColor(36.f, 168.f, 405.f));
		TrackNiagara(*Bolt, Lifetime);
		ActivateNiagara(*Bolt, Event);
	}
}

void UAesirCombatVFXSubsystem::SpawnBossReveal(AActor* Boss, const FVector& Tip)
{
	if (!IsLiveVisualOwner(Boss) || !CanSpawnNiagara()) return;
	const FVector Origin = Tip + FVector::UpVector * 480. - Boss->GetActorRightVector() * 130.;
	SpawnStormArc(Origin, Tip, .44f, TEXT("BossRevealBolt"));
	StormBurst(Tip, 1.28f);
	if (auto* Dust = CreateNiagaraBurst(DirtImpactSystem, GroundMarkPosition(*Boss), FRotator::ZeroRotator, .57f))
	{
		Dust->SetEmitterEnable(TEXT("NE_PostProcess"), false);
		SetExposedColor(*Dust, TEXT("User.Dust Color"), FLinearColor(.25f, .37f, .48f));
		TrackNiagara(*Dust, .9f);
		ActivateNiagara(*Dust, TEXT("BossRevealDust"));
	}
}

void UAesirCombatVFXSubsystem::SpawnBossPhaseShift(AActor* Boss)
{
	if (!IsLiveVisualOwner(Boss))
		return;

	if (auto* Player = Cast<AAesirPlayerCharacter>(UGameplayStatics::GetPlayerPawn(this,0)))
		Player->ReactToBossShock(Boss->GetActorLocation(),.70f);
	StormBurst(Boss->GetActorLocation() + FVector(0,0,44), 1.38f);
	// Two arcs converge on the shoulders. Keep the ground clear of red warning rings.
	const FVector Base = GroundMarkPosition(*Boss);
	const FVector Center = Boss->GetActorLocation();
	// A longer body effect keeps the phase change readable after the two short arcs fade.
	if (IsValid(Boss->GetRootComponent()) && StormAura && CanSpawnNiagara())
	{
		if (auto* Aura = UNiagaraFunctionLibrary::SpawnSystemAttached(StormAura, Boss->GetRootComponent(),
			NAME_None, Base, FRotator::ZeroRotator, FVector(1.55f),
			EAttachLocation::KeepWorldPosition, true, ENCPoolMethod::None, false, false))
		{
			SetExposedColor(*Aura, TEXT("User.Color"), FLinearColor(170.f, 1170.f, 2380.f));
			TrackNiagara(*Aura, 1.12f);
			ActivateNiagara(*Aura, TEXT("BossStormAura"));
		}
	}
	if (UNiagaraComponent* Dust = CreateNiagaraBurst(DirtImpactSystem, Base, FRotator::ZeroRotator, 0.78f))
	{
		Dust->SetEmitterEnable(TEXT("NE_PostProcess"), false);
		SetExposedColor(*Dust, TEXT("User.Dust Color"), FLinearColor(0.26f, 0.32f, 0.46f));
		ActivateNiagara(*Dust, TEXT("BossPhaseDust"));
	}
	for (const float Side : {-1.f, 1.f})
	{
		const FVector Offset = Boss->GetActorRightVector() * Side;
		const FVector Shoulder = Center + Offset * 40.0 + FVector(0, 0, 45);
		const FVector Origin = Shoulder + Offset * 115.0 + FVector(0, 0, 180);
		SpawnStormArc(Origin, Shoulder, .31f, TEXT("BossPhaseArc"));
		if (UNiagaraComponent* Sparks = CreateNiagaraBurst(SparkBurstSystem, Shoulder, Offset.Rotation(), 0.68f))
		{
			SetExposedColor(*Sparks, TEXT("User.Spark Color Gain"), FLinearColor(0.47f, 0.75f, 1.f));
			Sparks->SetVariableFloat(TEXT("User.Speed"), 0.65f);
			ActivateNiagara(*Sparks, TEXT("BossPhaseSparks"));
		}
	}
}

void UAesirCombatVFXSubsystem::StartBossSwing(AActor* Boss, UMeshComponent* WeaponMesh, FName Socket,
	const FVector& BladeStart, EAesirAttackType Type, bool bPhaseTwo)
{
	if (!CanSpawnNiagara() || !IsLiveVisualOwner(Boss) || !IsValid(WeaponMesh)) return;
	StopWeaponSwing(Boss);
	const bool bArea = Type == EAesirAttackType::UnblockableArea;
	const bool bHeavy = bArea || Type == EAesirAttackType::Heavy;
	const bool bLightning = bArea || bPhaseTwo || Type == EAesirAttackType::GapCloser;
	UNiagaraSystem* System = bLightning && CounterTrail ? CounterTrail.Get() :
		IceTrail ? IceTrail.Get() : BladeTrail.Get();
	if (!System) return;
	float Length = 0.f;
	if (auto* Trail = AttachBladeEffect(System, *WeaponMesh, Socket, BladeStart, Length))
	{
		Trail->SetVariableFloat(TEXT("User.Lifetime_SlashTrail"), bHeavy ? .235f : .165f);
		Trail->SetVariableFloat(TEXT("User.Trail Width"), Length * (bHeavy ? 1.f : .84f));
		Trail->SetVariableFloat(TEXT("User.SpawnRate_SlashTrail"), 135.f);
		Trail->SetVariableVec3(TEXT("User.EndParticle_Position"), FVector(0, 0, Length * .5f));
		// Lightning has its own emissive end particle. The daylight gain used for
		// plain ribbons blows it out when the greatsword crosses the camera.
		const FLinearColor Tint = bArea ? FLinearColor(123, 36, 8)
			: bLightning ? FLinearColor(34, 76, 145) : FLinearColor(10, 51, 90);
		SetExposedColor(*Trail, TEXT("User.Color_"), ScaleEmissive(Tint, System == CounterTrail ? 64.f : 360.f));
		TrackNiagara(*Trail, 1.35f, Boss);
		ActivateNiagara(*Trail, bArea ? TEXT("BossAreaBlade") : bLightning ? TEXT("BossStormBlade") : TEXT("BossFrostBlade"));
	}
}

void UAesirCombatVFXSubsystem::FrostBurst(const FVector& Location, float Scale, bool bMajor)
{
	if (auto* Burst = CreateNiagaraBurst(IceImpact, Location, FRotator::ZeroRotator, Scale))
	{
		SetExposedColor(*Burst, TEXT("User.Color"), FLinearColor(1.2f,4.6f,7.4f));
		Burst->SetVariableFloat(TEXT("User.Brightness"), bMajor ? 1950.f : 1150.f);
		Burst->SetVariableInt(TEXT("User.Spawn Count_Spark"), bMajor ? 36 : 12);
		Burst->SetVariableInt(TEXT("User.Spawn Count_Fragment"), bMajor ? 24 : 11);
		Burst->SetVariableVec2(TEXT("User.Size_Flare"), bMajor ? FVector2D(12,410) : FVector2D(4,145));
		TrackNiagara(*Burst, 1.35f);
		ActivateNiagara(*Burst, TEXT("BossFrostImpact"));
	}
}

void UAesirCombatVFXSubsystem::StormBurst(const FVector& Location, float Scale)
{
	if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		Feedback->TriggerStormFlash(Location, Scale);
	if (auto* Burst = CreateNiagaraBurst(PerfectHit, Location, FRotator::ZeroRotator, Scale))
	{
		Burst->SetVariableFloat(TEXT("User.Brightness"), 510.f);
		Burst->SetVariableFloat(TEXT("User.Camera Offset Amount"), 0.f);
		Burst->SetVariableFloat(TEXT("User.Lifetime_Lightning"), .38f);
		Burst->SetVariableVec2(TEXT("User.Size_Flare"), FVector2D(10,345));
		Burst->SetVariableInt(TEXT("User.Spawn Count_Spark"), 44);
		SetExposedColor(*Burst,TEXT("User.Color"),FLinearColor(3.4f,11.f,26.f));
		TrackNiagara(*Burst, 1.1f);
		ActivateNiagara(*Burst, TEXT("BossStormImpact"));
	}
}

void UAesirCombatVFXSubsystem::SpawnBossAttackImpact(AActor* Boss, EAesirAttackType AttackType,
	const FVector& GroundLocation)
{
	const bool bArea = AttackType == EAesirAttackType::UnblockableArea;
	if (!IsLiveVisualOwner(Boss) || (!bArea && AttackType != EAesirAttackType::Heavy)) return;
	if (auto* Player = Cast<AAesirPlayerCharacter>(UGameplayStatics::GetPlayerPawn(this,0)))
		Player->ReactToBossShock(GroundLocation, bArea ? 1.f : .35f);

	if (auto* Dust = CreateNiagaraBurst(bArea ? GroundDust : DirtImpactSystem, GroundLocation,
		Boss->GetActorRotation(), bArea ? .94f : .63f))
	{
		Dust->SetEmitterEnable(TEXT("NE_PostProcess"), false);
		SetExposedColor(*Dust,TEXT("User.Dust Color"),FLinearColor(.21f,.29f,.36f));
		TrackNiagara(*Dust, 1.8f);
		ActivateNiagara(*Dust,bArea ? TEXT("BossAreaImpact") : TEXT("BossSlam"));
	}
	if (!bArea)
	{
		FrostBurst(GroundLocation, .9f, true);
		return;
	}
	StormBurst(GroundLocation+FVector(0,0,32), 1.55f);
	SpawnStormArc(GroundLocation + FVector(0, 0, 630), GroundLocation, .32f, TEXT("BossLightning"));
	// Scatter the ice outwards on the stone deck only, never up a wall or over the edge.
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(BossFrost),false,Boss);
	for (int32 I=0; I<6; ++I)
	{
		const FVector Offset = Boss->GetActorForwardVector().RotateAngleAxis(60.f*I,FVector::UpVector)*178.;
		const FVector Point = GroundMarkPosition(*Boss)+Offset;
		FHitResult Hit;
		if (GetWorld()->LineTraceSingleByObjectType(Hit, Point+FVector(0,0,110),Point-FVector(0,0,55),
			FCollisionObjectQueryParams(ECC_WorldStatic),Query) && FMath::Abs(Hit.ImpactPoint.Z-GroundLocation.Z)<24.)
			FrostBurst(Hit.ImpactPoint+FVector(0,0,9),.89f,false);
	}
}

void UAesirCombatVFXSubsystem::SpawnMetalImpact(const FVector& Location, const FVector& OutgoingNormal,
	const FLinearColor& Color, float Scale, const TCHAR* Event)
{
	if (!CanSpawnNiagara())
	{
		return;
	}
	const FVector Normal = OutgoingNormal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	if (UNiagaraComponent* Metal = CreateNiagaraBurst(MetalImpactSystem, Location, Normal.Rotation(), Scale))
	{
		Metal->SetEmitterEnable(TEXT("LightDecal"), false);
		Metal->SetVariableVec3(TEXT("User.Hit Normal"), Normal);
		Metal->SetVariableVec3(TEXT("User.Hit Direction"), -Normal);
		SetExposedColor(*Metal, TEXT("User.Base Color"), Color);
		ActivateNiagara(*Metal, Event);
	}
	if (FVisual* Flash = CreateVisual(EEffect::MetalImpact, Location + Normal * 14.0, ImpactFragments,
		0.22f + 0.10f * Scale, Color))
	{
		InitFragments(*Flash, ImpactFragments, 195.0 * Scale + 80.0, 6.0 * Scale + 3.0);
		for (FFragment& Fragment : Flash->Fragments)
		{
			Fragment.Direction = (Fragment.Direction * 0.75 + Normal).GetSafeNormal();
		}
		UpdateVisual(*Flash);
	}
}

void UAesirCombatVFXSubsystem::SpawnGuardEmbers(const FVector& Location)
{
	// A world-space one-shot can outlive the fallen guard and its weapon.
	if (auto* Sparks = CreateNiagaraBurst(SparkBurstSystem, Location, FVector::UpVector.Rotation(), .38f))
	{
		SetExposedColor(*Sparks, TEXT("User.Spark Color Gain"), FLinearColor(1.f, .46f, .10f));
		Sparks->SetVariableFloat(TEXT("User.Speed"), .20f);
		ActivateNiagara(*Sparks, TEXT("GuardEmbers"));
	}
}

void UAesirCombatVFXSubsystem::SpawnGuardImpact(const FVector& Location, const FVector& OutgoingNormal, bool bPerfect)
{
	if (bPerfect)
	{
		if (auto* Flash = CreateNiagaraBurst(PerfectHit, Location, OutgoingNormal.Rotation(), .58f))
		{
			Flash->SetVariableFloat(TEXT("User.Brightness"), 560.f);
			Flash->SetVariableFloat(TEXT("User.Camera Offset Amount"), 12.f);
			Flash->SetVariableVec2(TEXT("User.Size_Flare"), FVector2D(8.f, 300.f));
			Flash->SetVariableInt(TEXT("User.Spawn Count_Spark"), 36);
			Flash->SetVariableFloat(TEXT("User.Lifetime Spark"), .48f);
			Flash->SetVariableFloat(TEXT("User.Lifetime_Lightning"), .30f);
			TrackNiagara(*Flash, 1.f);
			ActivateNiagara(*Flash, TEXT("PerfectGuard"));
			return;
		}
	}
	SpawnMetalImpact(Location, OutgoingNormal,
		bPerfect ? FLinearColor(1.0f, 0.67f, 0.18f) : FLinearColor(0.68f, 0.83f, 1.0f),
		bPerfect ? 0.89f : 0.62f, bPerfect ? TEXT("PerfectGuard") : TEXT("ShieldBlock"));

	if (bPerfect)
	{
		const FVector Normal = OutgoingNormal.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
		if (UNiagaraComponent* Sparks = CreateNiagaraBurst(SparkBurstSystem, Location, Normal.Rotation(), 0.83f))
		{
			SetExposedColor(*Sparks, TEXT("User.Spark Color Gain"), FLinearColor(1.0f, 0.60f, 0.18f));
			Sparks->SetVariableFloat(TEXT("User.Speed"), 0.75f);
			ActivateNiagara(*Sparks, TEXT("PerfectGuardSparks"));
		}
	}
}

void UAesirCombatVFXSubsystem::StartPlayerCharge(AActor* Player, UMeshComponent* WeaponMesh, FName Socket)
{
	if (!CanSpawnNiagara() || !ChargeFire || !IsLiveVisualOwner(Player) || !IsValid(WeaponMesh)) return;
	StopWeaponSwing(Player);
	const FName BaseSocket = WeaponMesh->DoesSocketExist(TEXT("TraceStart")) ?
		TEXT("TraceStart") : TEXT("FX_Sword_Bottom");
	if (!WeaponMesh->DoesSocketExist(Socket) || !WeaponMesh->DoesSocketExist(BaseSocket)) return;
	float Length = 0.f;
	if (auto* Fire = AttachBladeEffect(ChargeFire, *WeaponMesh, Socket, WeaponMesh->GetSocketLocation(BaseSocket), Length))
	{
		Fire->SetVariableFloat(TEXT("User.SwordLength"), Length);
		Fire->SetVariableFloat(TEXT("User.Camera Offset"), 0.f);
		Fire->SetVariableFloat(TEXT("User.Lifetime_Ember"), .45f);
		Fire->SetVariableFloat(TEXT("User.SpawnRate_Ember"), 55.f);
		SetExposedColor(*Fire, TEXT("User.Color"), BladeGlow(FLinearColor(92.f, 15.f, 1.f)));
		TrackNiagara(*Fire, 2.6f, Player);
		ActivateNiagara(*Fire, TEXT("PlayerCharge"));
	}
}

void UAesirCombatVFXSubsystem::StartPlayerSwing(AActor* Player, UMeshComponent* WeaponMesh, FName Socket,
	const FVector& BladeStart, bool bHeavy, bool bFire, bool bCounter)
{
	if (!CanSpawnNiagara() || !IsLiveVisualOwner(Player) || !IsValid(WeaponMesh))
	{
		return;
	}
	StopWeaponSwing(Player);
	UNiagaraSystem* System = bCounter && CounterTrail ? CounterTrail.Get() :
		bFire && FireTrail ? FireTrail.Get() : BladeTrail.Get();
	if (System)
	{
		float Length = 0.f;
		if (auto* Trail = AttachBladeEffect(System, *WeaponMesh, Socket, BladeStart, Length))
		{
			Trail->SetVariableFloat(TEXT("User.Lifetime_SlashTrail"), bHeavy ? .165f : .115f);
			Trail->SetVariableFloat(TEXT("User.Trail Width"), Length * (bHeavy ? .81f : .58f));
			Trail->SetVariableFloat(TEXT("User.SpawnRate_SlashTrail"), 92.f);
			if (System == BladeTrail)
			{
				SetExposedColor(*Trail, TEXT("User.Color_"), bHeavy ?
					BladeGlow(FLinearColor(110, 49, 10)) : BladeGlow(FLinearColor(16, 45, 72)));
			}
			else
			{
				Trail->SetVariableVec3(TEXT("User.EndParticle_Position"), FVector(0, 0, Length * .5f));
				if (System == FireTrail)
				{
					Trail->SetVariableFloat(TEXT("User.SwordLength"), Length);
					Trail->SetVariableFloat(TEXT("User.SpawnRate_Ember"), 240.f);
					Trail->SetVariableFloat(TEXT("User.Lifetime_Ember"), .35f);
					SetExposedColor(*Trail, TEXT("User.Color_"), BladeGlow(FLinearColor(130.f, 18.f, 1.f)));
				}
			}
			TrackNiagara(*Trail, 1.5f, Player);
			ActivateNiagara(*Trail, bHeavy ? TEXT("PlayerHeavySwing") : TEXT("PlayerLightSwing"));
			return;
		}
	}
	const FVector Tip = WeaponMesh->GetSocketLocation(Socket);
	const FVector Blade = Tip - BladeStart;
	const FLinearColor Color = bHeavy ? FLinearColor(1.0f, 0.59f, 0.22f) : FLinearColor(0.72f, 0.88f, 1.0f);
	if (FVisual* Swing = CreateVisual(EEffect::PlayerSwing, Tip, MaxBladePieces, 1.5f, Color))
	{
		Swing->Actor = Player;
		Swing->bHeavySwing = bHeavy;
		if (const double BladeLength = Blade.Size(); BladeLength > 1.0)
		{
			const FVector Scale(FMath::Min(BladeLength * 0.5, 44.0), bHeavy ? 8.0 : 5.0, 2.2);
			Swing->BladePieces.Add({FTransform(Blade.Rotation(), -Blade * 0.21, Scale / 100.0), 0.0f});
		}
		UpdateVisual(*Swing);
	}
	if (WeaponTrailSystem)
	{
		if (UNiagaraComponent* Trail = UNiagaraFunctionLibrary::SpawnSystemAttached(WeaponTrailSystem, WeaponMesh,
			Socket, FVector::ZeroVector, FRotator::ZeroRotator, FVector(bHeavy ? 1.12f : 0.82f),
			EAttachLocation::KeepRelativeOffset, true, ENCPoolMethod::None, false, false))
		{
			TrackNiagara(*Trail, 1.5f, Player);
			ActivateNiagara(*Trail, bHeavy ? TEXT("PlayerHeavySwing") : TEXT("PlayerLightSwing"));
		}
	}
}

void UAesirCombatVFXSubsystem::SamplePlayerSwing(const AActor* Player, const FVector& PreviousStart,
	const FVector& PreviousEnd, const FVector& CurrentStart, const FVector& CurrentEnd)
{
	FVisual* Swing = Visuals.FindByPredicate([Player](const FVisual& Entry)
	{
		return Entry.Kind == EEffect::PlayerSwing && Entry.Actor.Get() == Player;
	});
	const UInstancedStaticMeshComponent* Mesh = Swing ? Swing->Mesh.Get() : nullptr;
	if (!Mesh)
	{
		return;
	}

	const FVector From = FMath::Lerp(PreviousStart, PreviousEnd, 0.91);
	const FVector To = FMath::Lerp(CurrentStart, CurrentEnd, 0.91);
	const FVector Travel = To - From;
	const double Distance = Travel.Size();
	if (Distance < 1.0 || Distance > 240.0)
	{
		return;
	}
	const FVector BladeAxis = ((PreviousEnd - PreviousStart) + (CurrentEnd - CurrentStart)).GetSafeNormal();
	const FQuat Rotation = FRotationMatrix::MakeFromXY(Travel, BladeAxis).ToQuat();
	const int32 Segments = FMath::Clamp(FMath::CeilToInt(Distance / 16.0), 1, 12);
	const int32 Overflow = Swing->BladePieces.Num() + Segments - MaxBladePieces;
	if (Overflow > 0)
	{
		Swing->BladePieces.RemoveAt(0, Overflow, EAllowShrinking::No);
	}
	const FVector Origin = Mesh->GetComponentLocation();
	const FVector Size(Distance / Segments + 3.0, Swing->bHeavySwing ? 23.0 : 15.0, 3.5);
	for (int32 Index = 0; Index < Segments; ++Index)
	{
		const FVector Center = FMath::Lerp(From, To, (Index + 0.5) / Segments) - Origin;
		Swing->BladePieces.Add({FTransform(Rotation, Center, Size / 100.0), Swing->Age});
	}
	UpdateVisual(*Swing);
}

void UAesirCombatVFXSubsystem::StopWeaponSwing(AActor* Player)
{
	if (!Player)
	{
		return;
	}
	for (FVisual& Visual : Visuals)
	{
		if (Visual.Kind == EEffect::PlayerSwing && Visual.Actor.Get() == Player)
		{
			Visual.Actor.Reset();
			const float Fade = Visual.bHeavySwing ? HeavyTrailFade : LightTrailFade;
			Visual.Lifetime = FMath::Min(Visual.Lifetime, Visual.Age + Fade);
		}
	}
	for (FTrackedNiagara& Tracked : TrackedNiagara)
	{
		if (Tracked.SwingOwner.Get() == Player)
		{
			if (UNiagaraComponent* Trail = Tracked.Component.Get())
			{
				// A cancelled charge must not ride the sword into the next action.
				if (Trail->GetAsset() == ChargeFire)
					Trail->DeactivateImmediate();
				else
					Trail->Deactivate();
			}
			Tracked.SwingOwner.Reset();
			Tracked.SecondsRemaining = FMath::Min(Tracked.SecondsRemaining, 0.45f);
		}
	}
}

void UAesirCombatVFXSubsystem::SpawnPlayerWeaponHit(const FVector& Location, const FVector& OutgoingNormal, bool bHeavy)
{
	if (auto* Burst = CreateNiagaraBurst(BladeHit, Location, OutgoingNormal.Rotation(), bHeavy ? .8f : .52f))
	{
		SetExposedColor(*Burst, TEXT("User.Color"), bHeavy ?
			FLinearColor(4.f, 1.45f, .35f) : FLinearColor(.55f, 1.9f, 3.2f));
		Burst->SetVariableFloat(TEXT("User.Brightness"), bHeavy ? 640.f : 320.f);
		Burst->SetVariableFloat(TEXT("User.Camera Offset Amount"), 12.f);
		Burst->SetVariableVec2(TEXT("User.Size_Flare"), bHeavy ? FVector2D(7.f, 260.f) : FVector2D(5.f, 180.f));
		Burst->SetVariableInt(TEXT("User.Spawn Count_Spark"), bHeavy ? 46 : 24);
		Burst->SetVariableFloat(TEXT("User.Lifetime Spark"), bHeavy ? .48f : .32f);
		TrackNiagara(*Burst, .85f);
		ActivateNiagara(*Burst, bHeavy ? TEXT("PlayerHeavyHit") : TEXT("PlayerLightHit"));
		return;
	}
	SpawnMetalImpact(Location, OutgoingNormal, FLinearColor(1.0f, 0.80f, 0.61f),
		bHeavy ? 0.82f : 0.56f, bHeavy ? TEXT("PlayerHeavyHit") : TEXT("PlayerLightHit"));
}

void UAesirCombatVFXSubsystem::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (WarningTime > 0.f)
	{
		WarningTime -= DeltaSeconds;
		if (WarningTime <= 0.f || !IsLiveVisualOwner(WarningOwner.Get()))
			StopBossWarning(WarningOwner.Get());
		else if (auto* Ring = WarningRing.Get())
			Ring->SetWorldLocation(GroundMarkPosition(*WarningOwner.Get()));
	}
	for (int32 Index = TrackedNiagara.Num() - 1; Index >= 0; --Index)
	{
		FTrackedNiagara& Tracked = TrackedNiagara[Index];
		UNiagaraComponent* Component = Tracked.Component.Get();
		Tracked.SecondsRemaining -= DeltaSeconds;
		if (!Component || Tracked.SecondsRemaining <= 0.0f ||
			(!Tracked.SwingOwner.IsExplicitlyNull() && !IsLiveVisualOwner(Tracked.SwingOwner.Get())))
		{
			if (Component)
			{
				Component->DestroyComponent();
			}
			TrackedNiagara.RemoveAt(Index, EAllowShrinking::No);
		}
	}
	for (int32 Index = Visuals.Num() - 1; Index >= 0; --Index)
	{
		FVisual& Visual = Visuals[Index];
		Visual.Age += DeltaSeconds;
		const bool bUsesOwner = Visual.Kind == EEffect::AliceWarmup || Visual.Kind == EEffect::TeamMark;
		if (!Visual.Mesh.IsValid() || Visual.Age >= Visual.Lifetime || (bUsesOwner && !IsLiveVisualOwner(Visual.Actor.Get())))
		{
			RemoveVisual(Index);
		}
		else
		{
			UpdateVisual(Visual);
		}
	}
}

void UAesirCombatVFXSubsystem::UpdateVisual(FVisual& Visual)
{
	UInstancedStaticMeshComponent* Mesh = Visual.Mesh.Get();
	UMaterialInstanceDynamic* Material = Visual.Material.Get();
	if (!Mesh || !Material)
	{
		return;
	}

	const float Progress = FMath::Clamp(Visual.Age / Visual.Lifetime, 0.0f, 1.0f);
	const float EaseOut = Progress * (2.0f - Progress);
	const float Fade = 1.0f - Progress;
	float Glow = 0.0f;
	switch (Visual.Kind)
	{
	case EEffect::PoiseBreak:
		DrawFragments(Visual, 0, Fade, 375.0f);
		Glow = 4.1f * Fade;
		break;

	case EEffect::AliceWarmup:
	{
		const AActor* Alice = Visual.Actor.Get();
		if (!Alice)
		{
			return;
		}
		const USkeletalMeshComponent* HandMesh = Visual.HandMesh.Get();
		const FVector HandLocation = HandMesh && !Visual.HandSocket.IsNone()
			? HandMesh->GetSocketLocation(Visual.HandSocket)
			: Alice->GetActorLocation() + Alice->GetActorForwardVector() * 40.0f + FVector(0.0f, 0.0f, 55.0f);
		Mesh->SetWorldLocation(HandLocation);

		const float Growth = FMath::Lerp(0.3f, 1.0f, FMath::Clamp(Visual.Age * 5.0f, 0.0f, 1.0f));
		for (int32 Index = 0; Index < WarmupPieces - 1; ++Index)
		{
			const float Angle = Visual.Age * 8.0f + static_cast<float>(Index) * UE_TWO_PI / (WarmupPieces - 1);
			const FVector Offset(FMath::Cos(Angle) * 17.0f, FMath::Sin(Angle) * 17.0f,
				FMath::Sin(Angle * 2.0f) * 9.0f);
			Visual.Pieces[Index] = FTransform(FRotator(30.0f, FMath::RadiansToDegrees(Angle) + 90.0f, 12.0f),
				Offset * Growth, FVector(0.074f, 0.022f, 0.024f) * Growth);
		}
		Visual.Pieces.Last() = FTransform(FRotator(0.0f, Visual.Age * 160.0f, 45.0f), FVector::ZeroVector,
			FVector(0.085f) * Growth);
		Glow = 3.25f * Growth * FMath::Clamp(Fade * 4.0f, 0.0f, 1.0f);
		break;
	}

	case EEffect::TeamMark:
	{
		const AActor* Target = Visual.Actor.Get();
		const auto* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0);
		if (!Target || !Camera) return;
		const FVector Chest = Target->GetActorLocation() + FVector(0, 0, 43);
		const FVector TowardCamera = (Camera->GetCameraLocation() - Chest).GetSafeNormal();
		Mesh->SetWorldLocationAndRotation(Chest + TowardCamera * 69., TowardCamera.Rotation());
		const float Pulse = 1.f + 0.09f * FMath::Sin(Visual.Age * 11.f);
		const float Radius = (11.f + 5.f * Fade) * Pulse;
		for (int32 I = 0; I < 4; ++I)
		{
			const FQuat Turn(FVector::ForwardVector, (I + 0.5f) * UE_HALF_PI);
			Visual.Pieces[I] = FTransform(Turn, Turn.RotateVector(FVector(0, Radius, 0)),
				FVector(0.016, 0.018, Radius * 0.014));
		}
		Visual.Pieces[4] = FTransform(FRotator(0, 0, 45), FVector::ZeroVector, FVector(0.045 * Pulse));
		Glow = 4.f * Pulse * FMath::Min(1.f, Fade * 6.f);
		break;
	}
	case EEffect::AliceArrow:
	{
		// GAS confirms an instant hit. Leave a taper that burns away towards
		// the impact instead of showing a projectile arriving after damage.
		const FQuat Aim = Visual.ArrowDelta.Rotation().Quaternion();
		const double Step = (1.0 - EaseOut) / Visual.Pieces.Num();
		const double Length = Visual.ArrowDelta.Size() * Step;
		for (int32 Index = 0; Index < Visual.Pieces.Num(); ++Index)
		{
			const double T = (Index + 0.5) / Visual.Pieces.Num();
			const double Width = (0.5 + 1.9 * T) * Fade;
			Visual.Pieces[Index] = FTransform(Aim, Visual.ArrowDelta * (EaseOut + (Index + 0.5) * Step),
				FVector(Length * 1.02, Width, Width) * 0.01);
		}
		Glow = 6.f * Fade;
		break;
	}
	case EEffect::AliceExplosion:
		DrawRing(Visual.Pieces, ExplosionRingPieces, FMath::Lerp(36.0f, 156.0f, EaseOut),
			FMath::Lerp(10.0f, 2.0f, Progress), 4.0f, 9.0f, -25.0f);
		DrawFragments(Visual, ExplosionRingPieces, Fade, 400.0f);
		Glow = 7.2f * Fade;
		break;
	case EEffect::MetalImpact:
		DrawFragments(Visual, 0, Fade, 455.0f);
		Glow = 8.0f * FMath::Square(Fade);
		break;
	case EEffect::PlayerSwing:
	{
		const float TrailFade = Visual.bHeavySwing ? HeavyTrailFade : LightTrailFade;
		float Peak = 0.0f;
		for (int32 Index = 0; Index < Visual.Pieces.Num(); ++Index)
		{
			if (Visual.BladePieces.IsValidIndex(Index))
			{
				const FBladePiece& Piece = Visual.BladePieces[Index];
				const float Remaining = FMath::Clamp(1.0f - (Visual.Age - Piece.CreatedAt) / TrailFade, 0.0f, 1.0f);
				Visual.Pieces[Index] = Piece.Transform;
				const double Width = FMath::Max(static_cast<double>(Remaining), 0.001);
				Visual.Pieces[Index].MultiplyScale3D(FVector(Remaining > 0.0f ? 1.0 : 0.001, Width, Width));
				Peak = FMath::Max(Peak, Remaining);
			}
			else
			{
				Visual.Pieces[Index] = FTransform(FQuat::Identity, FVector::ZeroVector, FVector(0.001));
			}
		}
		Glow = (Visual.bHeavySwing ? 7.4f : 5.8f) * Peak;
		break;
	}
	}

	Material->SetScalarParameterValue(GlowParameter, Glow);
	Mesh->BatchUpdateInstancesTransforms(0, Visual.Pieces, false, false, true);
}

void UAesirCombatVFXSubsystem::DrawRing(TArray<FTransform>& Pieces, int32 Count, float Radius, float Thickness,
	float Height, float AngleOffset, float VerticalOffset)
{
	const float Step = 360.0f / Count;
	const float SegmentLength = 2.0f * Radius * FMath::Sin(FMath::DegreesToRadians(Step * 0.5f));
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const float AngleDegrees = AngleOffset + Index * Step;
		const float Angle = FMath::DegreesToRadians(AngleDegrees);
		const FVector Position(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle), VerticalOffset);
		constexpr float Fill = .83f;
		Pieces[Index] = FTransform(FRotator(0.0f, AngleDegrees + 90.0f, 0.0f), Position,
			FVector(SegmentLength * Fill, Thickness, Height) / 100.0f);
	}
}

void UAesirCombatVFXSubsystem::InitFragments(FVisual& Visual, int32 Count, double Speed, double Size)
{
	FRandomStream Random(Visual.Kind == EEffect::PoiseBreak ? 1831 : 7143);
	Visual.Fragments.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const double Angle = (Index + Random.FRandRange(-0.27, 0.27)) * UE_DOUBLE_TWO_PI / Count;
		const FVector Direction = FVector(FMath::Cos(Angle), FMath::Sin(Angle), Random.FRandRange(0.24, 1.16)).GetSafeNormal();
		Visual.Fragments.Add({Direction, Speed * Random.FRandRange(0.58, 1.24),
			Size * Random.FRandRange(0.55, 1.55), Random.FRandRange(-260.0, 260.0)});
	}
}

void UAesirCombatVFXSubsystem::DrawFragments(FVisual& Visual, int32 Offset, float Fade, float Gravity)
{
	const FVector Drop(0.0f, 0.0f, -0.5f * Gravity * FMath::Square(Visual.Age));
	for (int32 Index = 0; Index < Visual.Fragments.Num(); ++Index)
	{
		const FFragment& Particle = Visual.Fragments[Index];
		const FVector Position = Particle.Direction * (16.0f + Particle.Speed * Visual.Age) + Drop;
		FRotator Orientation = Particle.Direction.Rotation();
		Orientation.Roll += Visual.Age * Particle.Spin;
		Orientation.Pitch += Visual.Age * Particle.Spin * 0.4f;
		const FVector Scale = FVector(2.35f, 0.55f, 0.7f) * (Particle.Size * FMath::Lerp(0.28f, 1.0f, Fade) / 100.0f);
		Visual.Pieces[Index + Offset] = FTransform(Orientation, Position, Scale);
	}
}

void UAesirCombatVFXSubsystem::RemoveVisual(int32 Index)
{
	if (UInstancedStaticMeshComponent* Mesh = Visuals[Index].Mesh.Get())
	{
		Mesh->DestroyComponent();
	}
	Visuals.RemoveAt(Index, EAllowShrinking::No);
}

void UAesirCombatVFXSubsystem::StopOwnedVisual(EEffect Kind, const AActor* Owner)
{
	if (!Owner)
	{
		return;
	}
	const int32 Index = Visuals.IndexOfByPredicate([Kind, Owner](const FVisual& Visual)
	{
		return Visual.Kind == Kind && Visual.Actor.Get() == Owner;
	});
	if (Index != INDEX_NONE)
	{
		RemoveVisual(Index);
	}
}

FVector UAesirCombatVFXSubsystem::GroundMarkPosition(const AActor& Actor)
{
	FVector Location = Actor.GetActorLocation();
	if (const ACharacter* Character = Cast<ACharacter>(&Actor))
	{
		Location.Z -= Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
	}
	Location.Z += 4.0f;
	return Location;
}

bool UAesirCombatVFXSubsystem::IsLiveVisualOwner(const AActor* Actor)
{
	if (!IsValid(Actor) || Actor->IsActorBeingDestroyed())
	{
		return false;
	}
	const UAesirHealthComponent* Health = Actor->FindComponentByClass<UAesirHealthComponent>();
	return !Health || !Health->IsDead();
}
