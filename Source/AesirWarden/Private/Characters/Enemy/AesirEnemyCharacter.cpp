// Fill out your copyright notice in the Description page of Project Settings.


#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Characters/Enemy/AesirBossAnimInstance.h"

#include "AbilitySystemComponent.h"
#include "GameplayEffect.h"
#include "TimerManager.h"
#include "AI/Enemy/AesirEnemyAIController.h"
#include "Abilities/AesirAbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Tags/AesirGameplayTags.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Components/CapsuleComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/PackageName.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Components/PointLightComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MotionWarpingComponent.h"

// Sets default values

AAesirEnemyCharacter::AAesirEnemyCharacter()
{
	PrimaryActorTick.bCanEverTick = false;

	AbilitySystemComponent =
		CreateDefaultSubobject<UAesirAbilitySystemComponent>(
			TEXT("AbilitySystemComponent"));

	CoreAttributeSet =
		CreateDefaultSubobject<UAesirAttributeSet>(
			TEXT("CoreAttributeSet"));

	HealthComponent =
		CreateDefaultSubobject<UAesirHealthComponent>(TEXT("HealthComponent"));
	CombatComponent = 
		CreateDefaultSubobject<UAesirCombatComponent>(TEXT("CombatComponent"));
	MotionWarpingComponent =
		CreateDefaultSubobject<UMotionWarpingComponent>(
			TEXT("MotionWarpingComponent"));
	CombatStateComponent =
		CreateDefaultSubobject<UAesirCombatStateComponent>(TEXT("CombatStateComponent"));
	PoiseComponent =
		CreateDefaultSubobject<UAesirPoiseComponent>(TEXT("PoiseComponent"));
	
	// Weapon traces read socket transforms; keep bones fresh when offscreen.
	if (USkeletalMeshComponent* CharacterMesh = GetMesh())
	{
		CharacterMesh->VisibilityBasedAnimTickOption =
			EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	}

	bUseControllerRotationYaw = false;

	GetCharacterMovement()->bOrientRotationToMovement = false;
	GetCharacterMovement()->bUseControllerDesiredRotation = true;
	GetCharacterMovement()->RotationRate = FRotator(0.0f, 600.0f, 0.0f);
	GetCharacterMovement()->MaxWalkSpeed = 250.0f;

	AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;
	AIControllerClass = AAesirEnemyAIController::StaticClass();
}

UAbilitySystemComponent*
AAesirEnemyCharacter::GetAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

UAesirAbilitySystemComponent*
AAesirEnemyCharacter::GetAesirAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

float AAesirEnemyCharacter::GetGASHealth() const
{
	return CoreAttributeSet
		? CoreAttributeSet->GetHealth()
		: 0.0f;
}

float AAesirEnemyCharacter::GetGASMaxHealth() const
{
	return CoreAttributeSet
		? CoreAttributeSet->GetMaxHealth()
		: 0.0f;
}

void AAesirEnemyCharacter::InitializeDefaultAttributes()
{
	if (!AbilitySystemComponent || !CoreAttributeSet)
		return;

	if (DefaultAttributesEffect)
	{
		FGameplayEffectContextHandle Context =
			AbilitySystemComponent->MakeEffectContext();

		Context.AddSourceObject(this);

		const FGameplayEffectSpecHandle Spec =
			AbilitySystemComponent->MakeOutgoingSpec(
				DefaultAttributesEffect,
				1.0f,
				Context);

		if (Spec.Data.IsValid())
		{
			AbilitySystemComponent->ApplyGameplayEffectSpecToSelf(
				*Spec.Data.Get());
			return;
		}
	}

	const float LegacyMaxHealth = HealthComponent
		? HealthComponent->GetMaxHealth()
		: CoreAttributeSet->GetMaxHealth();

	CoreAttributeSet->SetMaxHealth(LegacyMaxHealth);
	CoreAttributeSet->SetHealth(LegacyMaxHealth);
}

void AAesirEnemyCharacter::HandleGASHealthChanged(
	const FOnAttributeChangeData& Data)
{
	const bool bHealthDecreased = Data.NewValue < Data.OldValue;
	const bool bFatalChange = bHealthDecreased && Data.NewValue <= 0.0f;

	if (bHealthDecreased && !bFatalChange && GetMesh())
	{
		if (auto* Anim = Cast<UAesirBossAnimInstance>(GetMesh()->GetAnimInstance()))
		{
			Anim->ReactToContact(false);
			if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
				Audio->PlayCue(EAesirAudioCue::BossWound, GetActorLocation());
		}
	}

	if (bFatalChange)
	{
		if (bGASDeathHandled)
			return;

		bGASDeathHandled = true;

		if (AbilitySystemComponent)
		{
			AbilitySystemComponent->AddLooseGameplayTag(
				AesirGameplayTags::State_Dead);
			AbilitySystemComponent->CancelAllAbilities();
		}
	}

	if (HealthComponent && CoreAttributeSet)
	{
		HealthComponent->SynchronizeHealthFromGAS(
			Data.NewValue,
			CoreAttributeSet->GetMaxHealth());
	}

	if (bFatalChange && !HealthComponent)
		HandleDeath(nullptr, nullptr);
}

void AAesirEnemyCharacter::BeginPlay()
{
	// Install before the combat component binds its montage delegates in BeginPlay.
	const bool bMatchBoss = ActorHasTag(TEXT("Aesir.MatchBoss"));
	if (bMatchBoss && GetMesh())
		UAesirBossAnimInstance::Install(*GetMesh());

	Super::BeginPlay();

	TInlineComponentArray<UPrimitiveComponent*> PrimitiveComponents;
	GetComponents(PrimitiveComponents);
	for (UPrimitiveComponent* PrimitiveComponent : PrimitiveComponents)
	{
		if (IsValid(PrimitiveComponent))
		{
			PrimitiveComponent->SetCollisionResponseToChannel(
				ECC_Camera,
				ECR_Ignore);
		}
	}

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->InitAbilityActorInfo(this, this);
		InitializeDefaultAttributes();

		// Scale the authored objective once, before health observers bind or the fight is retried.
		if (bMatchBoss && CoreAttributeSet)
		{
			constexpr float BossHealthMultiplier = 2.0f;
			CoreAttributeSet->SetMaxHealth(CoreAttributeSet->GetMaxHealth() * BossHealthMultiplier);
			CoreAttributeSet->SetHealth(CoreAttributeSet->GetHealth() * BossHealthMultiplier);
		}

		if (HealthComponent && CoreAttributeSet)
		{
			HealthComponent->SynchronizeHealthFromGAS(
				CoreAttributeSet->GetHealth(),
				CoreAttributeSet->GetMaxHealth());
		}

		AbilitySystemComponent->
			GetGameplayAttributeValueChangeDelegate(
				UAesirAttributeSet::GetHealthAttribute()).
			AddUObject(
				this,
				&AAesirEnemyCharacter::HandleGASHealthChanged);

		UE_LOG(LogTemp, Display,
			TEXT("Enemy GAS initialized: %s Health=%.1f/%.1f"),
			*GetNameSafe(this),
			CoreAttributeSet
				? CoreAttributeSet->GetHealth()
				: -1.0f,
			CoreAttributeSet
				? CoreAttributeSet->GetMaxHealth()
				: -1.0f);
	}

	if (!IsValid(PoiseComponent))
	{
		PoiseComponent =
			FindComponentByClass<UAesirPoiseComponent>();
	}

	if (IsValid(PoiseComponent))
	{
		PoiseComponent->OnPoiseBroken.AddUniqueDynamic(
			this,
			&AAesirEnemyCharacter::HandlePoiseBroken);
	}
	if (IsValid(HealthComponent))
	{
		HealthComponent->OnDeath.AddUniqueDynamic(
			this,
			&AAesirEnemyCharacter::HandleDeath);
	}
	if (IsValid(CombatComponent))
	{
		if (GetRootComponent())
		{
			UPointLightComponent* Light = NewObject<UPointLightComponent>(this, TEXT("BossTelegraphLight"));
			Light->SetMobility(EComponentMobility::Movable);
			Light->SetCastShadows(false);
			Light->SetVisibility(false);
			Light->SetupAttachment(GetRootComponent());
			Light->SetRelativeLocation(FVector(45.0f, 0.0f, 75.0f));
			Light->RegisterComponent();
			TelegraphLight = Light;
		}
		TelegraphStartedHandle = CombatComponent->OnAttackTelegraphStarted.AddUObject(
			this,
			&AAesirEnemyCharacter::HandleAttackTelegraphStarted);
		TelegraphEndedHandle = CombatComponent->OnAttackTelegraphEnded.AddUObject(
			this,
			&AAesirEnemyCharacter::HandleAttackTelegraphEnded);
	}
}

void AAesirEnemyCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(SoloImpactTimer);
	GetWorldTimerManager().ClearTimer(ExecutionFallTimer);
	if (IsValid(CombatComponent))
	{
		if (TelegraphStartedHandle.IsValid())
		{
			CombatComponent->OnAttackTelegraphStarted.Remove(TelegraphStartedHandle);
		}
		if (TelegraphEndedHandle.IsValid())
		{
			CombatComponent->OnAttackTelegraphEnded.Remove(TelegraphEndedHandle);
		}
	}
	TelegraphStartedHandle.Reset();
	TelegraphEndedHandle.Reset();
	HandleAttackTelegraphEnded();
	if (UPointLightComponent* Light = TelegraphLight.Get(); IsValid(Light))
	{
		Light->DestroyComponent();
	}
	TelegraphLight.Reset();
	Super::EndPlay(EndPlayReason);
}

void AAesirEnemyCharacter::HandlePoiseBroken()
{
	if (IsDead() || !IsValid(CombatStateComponent)) return;
	
	if (!CombatStateComponent->SetCombatState(
		EAesirCombatState::Stunned))
		return;

	HandleAttackTelegraphEnded();
	
	if (IsValid(CombatComponent))
		CombatComponent->CancelAttack();

	GetCharacterMovement()->StopMovementImmediately();

	if (UWorld* World = GetWorld())
	{
		if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			Feedback->TriggerPoiseBreakFeedback(this, nullptr);
		}
	}

	GetWorldTimerManager().SetTimer(
		StunTimerHandle,
		this,
		&AAesirEnemyCharacter::EndStun,
		StunDuration,
		false);
}

void AAesirEnemyCharacter::HandleDeath(AController* InstigatedBy, AActor* DamageCauser)
{
	if (!IsValid(CombatStateComponent)) return;

	GetWorldTimerManager().ClearTimer(StunTimerHandle);
	HandleAttackTelegraphEnded();

	if (UWorld* World = GetWorld())
	{
		if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			Feedback->ClearActorHitStop(this);
		}
	}

	if (IsValid(CombatComponent))
		CombatComponent->CancelAttack();

	GetCharacterMovement()->StopMovementImmediately();
	CombatStateComponent->SetCombatState(EAesirCombatState::Dead);
}

float AAesirEnemyCharacter::ExecutionRecoilTime(int32 Variant, float PlayerDuration)
{
	// Leave time for the longer second fall even though its player clip is shorter.
	return FMath::Min(Variant == 2 ? 0.38f : 0.78f, PlayerDuration * 0.35f);
}

float AAesirEnemyCharacter::ExecutionApproach(float Gap, float CapsuleRadii)
{
	// Never drag a distant victim into range or close through either capsule.
	if (Gap > 220.f || Gap <= 0.f)
		return 0.f;
	return FMath::Clamp(Gap - FMath::Max(CapsuleRadii + 8.f, 136.f), 0.f, 36.f);
}

bool AAesirEnemyCharacter::HasExecutionSpace(const AActor& Player, const ACharacter& Victim, int32 Variant)
{
	const UWorld* World = Victim.GetWorld();
	const auto* Body = Victim.GetCapsuleComponent();
	if (!World || !Body || (Variant != 1 && Variant != 2)) return false;
	const FVector Target = Victim.GetActorLocation();
	const FVector Direction = (Target - Player.GetActorLocation()).GetSafeNormal2D();
	if (Direction.IsNearlyZero()) return false;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirExecutionSpace), false, &Victim);
	Query.AddIgnoredActor(&Player);
	// MOVE_None discards extracted root motion. For the two matching takes,
	// keep the authored travel on the meshes while both capsules stay fixed.
	// The first lunge travels 81 cm and the body falls 124 cm backwards.
	// Include margin for the head and only keep this movement on level ground.
	const FVector From = Player.GetActorLocation();
	const FVector To = Target + Direction * (Variant == 1 ? 200.f : 32.f);
	const FVector Foot = Target - FVector::UpVector * Body->GetScaledCapsuleHalfHeight();
	const auto Corridor = FCollisionShape::MakeCapsule(32.f, 65.f);
	if (World->SweepTestByChannel(From, To, FQuat::Identity, ECC_Pawn, Corridor, Query) ||
		World->SweepTestByChannel(From, To, FQuat::Identity, ECC_Visibility, Corridor, Query))
		return false;
	for (float Fraction : {0.33f, 0.67f, 1.f})
	{
		const FVector Point = Foot + (To - Target) * Fraction;
		FHitResult Ground;
		if (!World->LineTraceSingleByChannel(Ground, Point + FVector::UpVector * 12.f,
			Point - FVector::UpVector * 12.f, ECC_Pawn, Query) || Ground.ImpactNormal.Z < 0.95)
			return false;
	}
	return true;
}

// The scaled Kwang mesh extends well beyond the root track when his head
// lands. Reframe both capsules together on the cut from kneel to sword lift.
static void MakeRoomForFall(ACharacter& Player, ACharacter& Boss, const FVector& Axis,
	const FCollisionQueryParams& Query)
{
	const auto* Body = Boss.GetCapsuleComponent();
	const auto* Attacker = Player.GetCapsuleComponent();
	UWorld* World = Boss.GetWorld();
	const FVector Start = Player.GetActorLocation();
	const FVector Target = Boss.GetActorLocation();
	const FVector Level = Target + FVector::UpVector * (58.f - Body->GetScaledCapsuleHalfHeight());
	FHitResult Wall;
	constexpr float Clearance = 312.f;
	if (!World->SweepSingleByChannel(Wall, Level, Level + Axis * Clearance, FQuat::Identity,
		ECC_WorldStatic, FCollisionShape::MakeSphere(26.f), Query) || Wall.bStartPenetrating) return;

	const FVector Offset = -Axis * (Clearance - Wall.Distance);
	auto CanMoveBack = [&](const UCapsuleComponent* Capsule, const FVector& From)
	{
		if (World->SweepTestByChannel(From, From + Offset, FQuat::Identity,
			ECC_Pawn, Capsule->GetCollisionShape(), Query)) return false;
		const FVector Feet = From - FVector::UpVector * Capsule->GetScaledCapsuleHalfHeight();
		for (float Fraction : {.33f, .67f, 1.f})
		{
			const FVector Sample = Feet + Offset * Fraction;
			FHitResult Floor;
			if (!World->LineTraceSingleByChannel(Floor, Sample + FVector::UpVector * 10.f,
				Sample - FVector::UpVector * 10.f, ECC_Pawn, Query) || Floor.ImpactNormal.Z < .96) return false;
		}
		return true;
	};
	if (!CanMoveBack(Attacker, Start) || !CanMoveBack(Body, Target)) return;
	Player.SetActorLocation(Start + Offset, true);
	if (Player.GetActorLocation().Equals(Start + Offset, 1.))
		Boss.SetActorLocation(Target + Offset, true);
	if (!Boss.GetActorLocation().Equals(Target + Offset, 1.))
	{
		Boss.SetActorLocation(Target, true);
		Player.SetActorLocation(Start, true);
		return;
	}
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_CLEARANCE shift=%.1f"), Offset.Size());
}

void AAesirEnemyCharacter::AlignForExecution(ACharacter& Player, int32 PairedVariant)
{
	const UCapsuleComponent* Body = GetCapsuleComponent();
	const UCapsuleComponent* Attacker = Player.GetCapsuleComponent();
	UWorld* World = GetWorld();
	if (!Body || !Attacker || !World)
		return;

	const FVector Start = Player.GetActorLocation();
	const FVector Target = GetActorLocation();
	const FVector Direction = (Target - Start).GetSafeNormal2D();
	const float Gap = FVector::Dist2D(Start, Target);
	FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirExecutionAlignment), false, this);
	Query.AddIgnoredActor(&Player);
	const float FeetDelta = (Start.Z - Attacker->GetScaledCapsuleHalfHeight()) -
		(Target.Z - Body->GetScaledCapsuleHalfHeight());
	if (Direction.IsNearlyZero() || Gap > 220.f || FMath::Abs(FeetDelta) > 45.f ||
		World->LineTraceTestByChannel(Start, Target, ECC_Visibility, Query) ||
		World->LineTraceTestByChannel(Start, Target, ECC_Pawn, Query))
		return;

	const float Step = ExecutionApproach(Gap, Body->GetScaledCapsuleRadius() + Attacker->GetScaledCapsuleRadius());
	// Fixed-height alignment is allowed on continuous level ground only. Never bypass the player's sweep.
	if (Step > 1.f && Attacker->IsQueryCollisionEnabled())
	{
		const FVector End = Start + Direction * Step;
		const FVector Feet = End - FVector::UpVector * Attacker->GetScaledCapsuleHalfHeight();
		FHitResult Ground;
		if (World->LineTraceSingleByChannel(Ground, Feet + FVector::UpVector * 12.f,
			Feet - FVector::UpVector * 12.f, ECC_Pawn, Query) && Ground.ImpactNormal.Z > 0.96 &&
			!World->SweepTestByChannel(Start, End, FQuat::Identity, ECC_Pawn, Attacker->GetCollisionShape(), Query))
		{
			Player.SetActorLocation(End, true);
		}
	}
	Player.SetActorRotation(Direction.Rotation());
	SetActorRotation((-Direction).Rotation());
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_ALIGN gap=%.1f final=%.1f"),
		Gap, FVector::Dist2D(Player.GetActorLocation(), Target));

	if (PairedVariant == 0)
		return;

	if (PairedVariant == 1) MakeRoomForFall(Player, *this, Direction, Query);
	if (!HasExecutionSpace(Player, *this, PairedVariant))
		return;
	auto* HeroAnim = Player.GetMesh() ? Player.GetMesh()->GetAnimInstance() : nullptr;
	auto* BossAnim = GetMesh()->GetAnimInstance();
	if (HeroAnim && BossAnim)
	{
		ExecutionPlayerAnim = HeroAnim;
		PreviousPlayerRootMode = HeroAnim->RootMotionMode.GetValue();
		HeroAnim->SetRootMotionMode(ERootMotionMode::NoRootMotionExtraction);
		BossAnim->SetRootMotionMode(ERootMotionMode::NoRootMotionExtraction);
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_ROOT visual=1 variant=%d"), PairedVariant);
	}
}

static UAnimSequence* LoadBossReaction(const USkeletalMeshComponent* Mesh, const FString& Name)
{
	const auto* ReactionMesh = Mesh ? Mesh->GetSkeletalMeshAsset() : nullptr;
	if (!ReactionMesh || !ReactionMesh->GetSkeleton()) return nullptr;
	const FString Package = TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Execution/") + Name;
	if (!FPackageName::DoesPackageExist(Package))
		return nullptr;
	auto* Clip = LoadObject<UAnimSequence>(nullptr, *(Package + TEXT(".") + Name));
	return Clip && Clip->GetSkeleton() == ReactionMesh->GetSkeleton() && Clip->GetPlayLength() > 0.f ? Clip : nullptr;
}

bool AAesirEnemyCharacter::BeginExecutionKneel()
{
	auto* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (!Anim || !IsDead() || ExecutionDeath || KneelMontage.IsValid()) return false;
	auto* Start = LoadBossReaction(GetMesh(), TEXT("AS_Boss_Kneel_Start"));
	KneelLoop = LoadBossReaction(GetMesh(), TEXT("AS_Boss_Kneel_Loop"));
	if (!Start || !KneelLoop) return false;

	auto* Montage = UAnimMontage::CreateSlotAnimationAsDynamicMontage(Start, TEXT("DefaultSlot"), .18f, 0.f);
	if (!Montage) return false;
	Montage->bEnableAutoBlendOut = false;
	GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	if (Anim->Montage_Play(Montage) <= 0.f) return false;
	KneelMontage = Montage;
	UE_LOG(LogTemp, Display, TEXT("BOSS_KNEEL_START length=%.3f"), Montage->GetPlayLength());
	return true;
}

void AAesirEnemyCharacter::UpdateKneelingSword(float Position)
{
	if (Position < .30f || bSwordLanded || !GetMesh()) return;
	if (ReleasePosition < 0.f)
	{
		// Kwang's sword shares its material with shoulder armor. Isolate the
		// weapon slot by index and retain the exact hand pose at release.
		USkeletalMeshComponent* Body = GetMesh();
		USkeletalMesh* Asset = Body->GetSkeletalMeshAsset();
		const int32 Slot = Body->GetMaterialIndex(TEXT("M16_Weapon"));
		if (!Asset || Slot == INDEX_NONE || !Body->DoesSocketExist(TEXT("FX_weapon_tip")) ||
			!Body->DoesSocketExist(TEXT("weapon_r")))
		{
			bSwordLanded = true;
			return;
		}
		ReleasePosition = Position;
		SwordRelease = Body->GetComponentTransform();
		SwordGrip = Body->GetSocketLocation(TEXT("weapon_r"));
		const FVector Blade = Body->GetSocketLocation(TEXT("FX_weapon_tip")) - SwordGrip;
		const FVector Side = GetActorRightVector();
		const FVector Drop = GetActorLocation() + Side * 78.;
		FHitResult Floor;
		const bool bGround = GetWorld()->LineTraceSingleByChannel(Floor, Drop, Drop - FVector(0,0,260),
			ECC_WorldStatic, FCollisionQueryParams(SCENE_QUERY_STAT(BossSwordDrop), false, this));
		const FVector Up = bGround ? Floor.ImpactNormal : FVector::UpVector;
		SwordLanding = (bGround ? Floor.ImpactPoint : Drop - FVector::UpVector *
			GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) + Up * 5.;
		const auto From = FRotationMatrix::MakeFromYX(Blade, Body->GetSocketQuaternion(TEXT("weapon_r")).GetAxisX());
		const auto To = FRotationMatrix::MakeFromXY(Up, -GetActorForwardVector() + .28 * Side);
		SwordTurn = To.ToQuat() * From.ToQuat().Inverse();

		auto* Sword = NewObject<UPoseableMeshComponent>(this, NAME_None, RF_Transient);
		Sword->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Sword->SetCanEverAffectNavigation(false);
		Sword->SetSkinnedAssetAndUpdate(Asset);
		Sword->SetWorldTransform(SwordRelease);
		Sword->SetMaterial(Slot, Body->GetMaterial(Slot));
		Sword->RegisterComponent();
		Sword->CopyPoseFromSkeletalComponent(Body);
		for (int32 Lod = 0; Lod < Asset->GetLODNum(); ++Lod)
		{
			Body->ShowMaterialSection(Slot, INDEX_NONE, false, Lod);
			for (int32 Index = 0; Index < Asset->GetMaterials().Num(); ++Index)
				Sword->ShowMaterialSection(Index, INDEX_NONE, Index == Slot, Lod);
		}
		FallenSword = Sword;
	}

	auto* Sword = FallenSword.Get();
	if (!Sword) return;
	// Pivot at the hand, not the mesh origin at the character's feet.
	const double Height = FMath::Max(0., SwordGrip.Z - SwordLanding.Z);
	const double Fall = FMath::Clamp(FMath::Sqrt(2. * Height / 980.), .23, .55);
	const double T = FMath::Clamp((Position - ReleasePosition) / Fall, 0., 1.);
	const FQuat Rotation = FQuat::Slerp(FQuat::Identity, SwordTurn, T);
	FVector Grip = FMath::Lerp(SwordGrip, SwordLanding, T);
	Grip.Z = FMath::Lerp(SwordGrip.Z, SwordLanding.Z, T * T);
	Sword->SetWorldLocationAndRotation(Grip + Rotation.RotateVector(SwordRelease.GetLocation() - SwordGrip),
		Rotation * SwordRelease.GetRotation());
	if (T >= 1.)
	{
		bSwordLanded = true;
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
			Audio->PlayCue(EAesirAudioCue::BladeDrop, SwordLanding);
		UE_LOG(LogTemp, Display, TEXT("BOSS_SWORD_LANDED position=%.3f"), Position);
	}
}

bool AAesirEnemyCharacter::UpdateExecutionKneel(bool& bInLoop)
{
	bInLoop = false;
	auto* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	auto* Montage = KneelMontage.Get();
	if (!Anim || !Montage || !Anim->Montage_IsActive(Montage)) return false;
	const float Position = Anim->Montage_GetPosition(Montage);
	if (!bKneelLooping)
	{
		UpdateKneelingSword(Position);
		if (Position + KINDA_SMALL_NUMBER < Montage->GetPlayLength()) return Anim->Montage_IsPlaying(Montage);
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
			Audio->PlayCue(EAesirAudioCue::FinisherKnee, GetActorLocation());
		// Match the final pose directly to frame zero without returning to locomotion.
		KneelMontage = Anim->PlaySlotAnimationAsDynamicMontage(KneelLoop, TEXT("DefaultSlot"), .06f, .12f, 1.f, 10000);
		bKneelLooping = KneelMontage.IsValid();
		UE_LOG(LogTemp, Display, TEXT("BOSS_KNEEL_LOOP start_end=%.3f"), Position);
		return bKneelLooping;
	}
	bInLoop = Position >= .18f || bKneelSettled;
	bKneelSettled = bInLoop;
	return Anim->Montage_IsPlaying(Montage);
}

bool AAesirEnemyCharacter::SyncExecutionReaction(float NormalizedPosition, float PlayerRate)
{
	auto* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	auto* Fall = ExecutionFall.Get();
	if (!Anim || !Fall || !Anim->Montage_IsActive(Fall)) return false;
	// Follow the paired animation through hit stop and the final speed ramp.
	if (NormalizedPosition > ExecutionSoundPosition)
	{
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
		{
			const auto Crossed = [this, NormalizedPosition](float At)
			{
				return ExecutionSoundPosition < At && NormalizedPosition >= At;
			};
			if (Crossed(.81f)) Audio->PlayCue(EAesirAudioCue::FinisherFall, GetActorLocation());
			else if (Crossed(.69f)) Audio->PlayCue(EAesirAudioCue::FinisherPull, GetActorLocation());
			else if (Crossed(.21f)) Audio->PlayCue(EAesirAudioCue::FinisherLift, GetActorLocation());
		}
		ExecutionSoundPosition = NormalizedPosition;
	}
	const float Target = NormalizedPosition * Fall->GetPlayLength();
	// Both slots tick normally. Correct drift only if a frame was skipped.
	if (FMath::Abs(Anim->Montage_GetPosition(Fall) - Target) > .025f)
		Anim->Montage_SetPosition(Fall, Target);
	Anim->Montage_SetPlayRate(Fall, PlayerRate * Fall->GetPlayLength() / ExecutionFallTime);
	return true;
}

bool AAesirEnemyCharacter::BeginUnpairedFall(float Duration)
{
	if (!IsDead() || ExecutionDeath || Duration <= 0.f) return false;
	ExecutionDeath = LoadBossReaction(GetMesh(), TEXT("AS_Boss_Die_01"));
	if (!ExecutionDeath) return false;
	ExecutionFallTime = Duration;
	PlayExecutionFall();
	// Only the solo fallback needs a separate impact. The paired montage has its own contact.
	GetWorldTimerManager().SetTimer(SoloImpactTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		if (IsDead())
			if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
				Audio->PlayCue(EAesirAudioCue::BossFall, GetActorLocation());
	}), Duration * .76f, false);
	return true;
}

bool AAesirEnemyCharacter::BeginExecutionReaction(ACharacter* Player, int32 Variant, float PlayerDuration)
{
	const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	if (!Mode || Mode->GetMatchResult() != EAesirMatchResult::Victory || Mode->GetMatchBoss() != this ||
		!IsDead() || !IsValid(Player) || !Mode->IsMatchPlayer(Player) || ExecutionDeath ||
		PlayerDuration <= 0.f || (Variant != 1 && Variant != 2))
		return false;
	auto LoadReaction = [this](const FString& Name) { return LoadBossReaction(GetMesh(), Name); };
	// A matched target includes the recoil and the fall on the player's
	// timeline. Never substitute the other take, or play a second lead-in.
	ExecutionDeath = LoadReaction(FString::Printf(TEXT("AS_Boss_Target_%02d"), Variant));
	if (ExecutionDeath)
	{
		AlignForExecution(*Player, Variant);
		ExecutionFallTime = PlayerDuration;
		ExecutionSoundPosition = Variant == 1 ? 0.f : 1.f;
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_BEGIN variant=%d recoil=0.000 death=%s hp=%.1f paired=1"),
			Variant, *GetNameSafe(ExecutionDeath.Get()), GetGASHealth());
		PlayExecutionFall();
		if (auto* HeroAnim = Player->GetMesh() ? Player->GetMesh()->GetAnimInstance() : nullptr)
		{
			UpdateExecutionContact(HeroAnim, HeroAnim->GetCurrentActiveMontage(), Variant);
		}
		return true;
	}
	for (const int32 Choice : {Variant, 3 - Variant})
	{
		ExecutionDeath = LoadReaction(FString::Printf(TEXT("AS_Boss_Die_%02d"), Choice));
		if (ExecutionDeath)
			break;
	}
	if (!ExecutionDeath)
	{
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_SKIP reason=no_compatible_death"));
		return false;
	}

	AlignForExecution(*Player);
	float RecoilTime = 0.f;
	if (UAnimInstance* Anim = GetMesh()->GetAnimInstance())
	{
		if (UAnimSequence* HurtClip = LoadReaction(TEXT("AS_Boss_Hurt_Heavy_F")))
		{
			if (Anim->PlaySlotAnimationAsDynamicMontage(HurtClip, TEXT("DefaultSlot"), 0.06f, 0.1f))
				RecoilTime = ExecutionRecoilTime(Variant, PlayerDuration);
		}
	}
	ExecutionFallTime = FMath::Max(PlayerDuration - RecoilTime - 0.08f, 0.25f);
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_BEGIN variant=%d recoil=%.3f death=%s hp=%.1f"),
		Variant, RecoilTime, *GetNameSafe(ExecutionDeath.Get()), GetGASHealth());
	if (RecoilTime > 0.f)
		GetWorldTimerManager().SetTimer(ExecutionFallTimer, this, &ThisClass::PlayExecutionFall, RecoilTime, false);
	else
		PlayExecutionFall();
	return true;
}

float AAesirEnemyCharacter::ExecutionContactTime(int32 Variant, float Duration)
{
	// Paired pose samples at 1/60 intervals of each clip: the thrust reaches
	// the torso at 7/60, the overhead strike lands on the fallen foe at 25/60.
	return Duration * (Variant == 1 ? 7.f : 25.f) / 60.f;
}

void AAesirEnemyCharacter::UpdateExecutionContact(
	TWeakObjectPtr<UAnimInstance> HeroAnim, TWeakObjectPtr<UAnimMontage> HeroShot, int32 Variant)
{
	if (!HeroAnim.IsValid() || !HeroShot.IsValid() || !HeroAnim->Montage_IsPlaying(HeroShot.Get()) ||
		!IsDead() || !GetMesh())
		return;

	const float Position = HeroAnim->Montage_GetPosition(HeroShot.Get());
	const float Remaining = ExecutionContactTime(Variant, HeroShot->GetPlayLength()) - Position;
	if (Remaining > KINDA_SMALL_NUMBER)
	{
		// Paired clips have no delayed fall. Reuse its cancellable timer and
		// check montage time again on wake, including after a slow frame.
		GetWorldTimerManager().SetTimer(ExecutionFallTimer,
			FTimerDelegate::CreateUObject(this, &ThisClass::UpdateExecutionContact, HeroAnim, HeroShot, Variant),
			Remaining, false);
		return;
	}

	static const FName Chest(TEXT("spine_03"));
	if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
	{
		Feedback->TriggerExecutionContact(HeroAnim->GetOwningActor(), this, GetMesh()->GetSocketLocation(Chest));
		UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_CONTACT variant=%d position=%.3f"), Variant, Position);
	}
}

void AAesirEnemyCharacter::PlayExecutionFall()
{
	if (!ExecutionDeath || !IsDead() || !GetMesh())
		return;

	// Dynamic montages are transient. Hold this instance's last pose instead
	// of blending the dead character back to the locomotion state machine.
	if (UAnimInstance* Anim = GetMesh()->GetAnimInstance())
	{
		if (auto* Fall = UAnimMontage::CreateSlotAnimationAsDynamicMontage(
			ExecutionDeath, TEXT("DefaultSlot"), bKneelLooping ? .40f : .10f, 0.f))
		{
			Fall->bEnableAutoBlendOut = false;
			const float PlayRate = Fall->GetPlayLength() / ExecutionFallTime;
			if (Anim->Montage_Play(Fall, PlayRate) > 0.f)
			{
				ExecutionFall = Fall;
				UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_FALL sequence=%s rate=%.3f duration=%.3f"),
					*GetNameSafe(ExecutionDeath.Get()), PlayRate, ExecutionFallTime);
				return;
			}
		}
	}
	GetMesh()->PlayAnimation(ExecutionDeath, false);
	GetMesh()->SetPlayRate(ExecutionDeath->GetPlayLength() / ExecutionFallTime);
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_FALL sequence=%s fallback=single_node"), *GetNameSafe(ExecutionDeath.Get()));
}

void AAesirEnemyCharacter::FinishExecutionReaction()
{
	GetWorldTimerManager().ClearTimer(SoloImpactTimer);
	GetWorldTimerManager().ClearTimer(ExecutionFallTimer);
	if (auto* HeroAnim = ExecutionPlayerAnim.Get())
	{
		HeroAnim->SetRootMotionMode(static_cast<ERootMotionMode::Type>(PreviousPlayerRootMode));
		ExecutionPlayerAnim.Reset();
	}
	// Keep the already-dead boss in the same space as its final held pose.
	if (!ExecutionDeath || !IsDead() || !GetMesh())
		return;
	const auto* Anim = GetMesh()->GetAnimInstance();
	const float Position = Anim && ExecutionFall.IsValid() ? Anim->Montage_GetPosition(ExecutionFall.Get()) : 0.f;
	const float Length = ExecutionDeath->GetPlayLength();
	const bool bCompleted = Position >= Length - 0.05f;
	if (!bCompleted)
	{
		// If the montage disappeared, retain a terminal pose even when the
		// player's animation ended early. This actor is already permanently dead.
		GetMesh()->PlayAnimation(ExecutionDeath, false);
		GetMesh()->SetPosition(Length, false);
		GetMesh()->SetPlayRate(0.f);
	}
	UE_LOG(LogTemp, Display, TEXT("BOSS_EXECUTION_END position=%.3f length=%.3f held=%d dead=%d"),
		Position, Length, bCompleted ? 1 : 0, IsDead() ? 1 : 0);
}

void AAesirEnemyCharacter::HandleAttackTelegraphStarted(
	EAesirAttackType AttackType,
	EAesirGuardInteraction GuardInteraction)
{
	if (IsDead())
	{
		return;
	}

	UPointLightComponent* Light = TelegraphLight.Get();
	if (!IsValid(Light))
	{
		return;
	}

	switch (GuardInteraction)
	{
	case EAesirGuardInteraction::Unblockable:
		Light->SetLightColor(FLinearColor(1.0f, 0.08f, 0.06f));
		Light->SetIntensity(5500.0f);
		Light->SetAttenuationRadius(520.0f);
		break;

	case EAesirGuardInteraction::PerfectGuardRequired:
		Light->SetLightColor(FLinearColor(1.0f, 0.63f, 0.10f));
		Light->SetIntensity(4100.0f);
		Light->SetAttenuationRadius(400.0f);
		break;

	case EAesirGuardInteraction::Blockable:
	default:
		Light->SetLightColor(FLinearColor(0.84f, 0.91f, 1.0f));
		Light->SetIntensity(3500.0f);
		Light->SetAttenuationRadius(260.0f);
		break;
	}

	Light->SetVisibility(true);
}

void AAesirEnemyCharacter::HandleAttackTelegraphEnded()
{
	if (UPointLightComponent* Light = TelegraphLight.Get(); IsValid(Light))
	{
		Light->SetVisibility(false);
	}
}

void AAesirEnemyCharacter::EndStun()
{
	if (IsDead()) return;

	if (IsValid(PoiseComponent))
		PoiseComponent->ResetPoise();

	if (IsValid(CombatStateComponent))
		CombatStateComponent->SetCombatState(
			EAesirCombatState::Combat);
}

bool AAesirEnemyCharacter::TryAttack()
{
	if (IsDead() ||
		IsStunned() ||
		!IsValid(CombatComponent) ||
		CombatComponent->IsAttacking())
		return false;

	CombatComponent->TryLightAttack();

	return CombatComponent->IsAttacking();
}

bool AAesirEnemyCharacter::IsAttacking() const
{
	return IsValid(CombatComponent) && CombatComponent->IsAttacking();
}

bool AAesirEnemyCharacter::IsDodging() const
{
	return IsValid(AbilitySystemComponent) &&
		AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Dodging);
}

bool AAesirEnemyCharacter::IsDefending() const
{
	return IsValid(AbilitySystemComponent) &&
		AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Blocking);
}

bool AAesirEnemyCharacter::IsExecutingMovementAction() const
{
	if (!IsValid(AbilitySystemComponent))
		return false;

	return AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Pursuing) ||
		AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_Disengaging);
}

bool AAesirEnemyCharacter::IsDead() const
{
	return (CoreAttributeSet && CoreAttributeSet->GetHealth() <= 0.0f) ||
		(IsValid(HealthComponent) && HealthComponent->IsDead());
}

bool AAesirEnemyCharacter::IsStunned() const
{
	return IsValid(CombatStateComponent) &&
		(CombatStateComponent->IsInCombatState(
			EAesirCombatState::Stunned) ||
		 CombatStateComponent->IsInCombatState(
			EAesirCombatState::AttackRecoiled));
}
