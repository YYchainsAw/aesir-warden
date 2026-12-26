#include "Characters/Companion/AesirCompanionCharacter.h"

#include "Abilities/AesirAbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/Companion/AesirCompanionAttributeSet.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "AI/Companion/AliceDialogue.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "AesirWarden.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Misc/PackageName.h"
#include "Combat/AesirHealthComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Tags/AesirGameplayTags.h"

AAesirCompanionCharacter::AAesirCompanionCharacter()
{
	PrimaryActorTick.bCanEverTick = false;
	CompanionAbilitySystem = CreateDefaultSubobject<UAesirAbilitySystemComponent>(TEXT("CompanionAbilitySystem"));
	CoreAttributes = CreateDefaultSubobject<UAesirAttributeSet>(TEXT("CompanionCoreAttributes"));
	CompanionAttributes = CreateDefaultSubobject<UAesirCompanionAttributeSet>(TEXT("CompanionResourceAttributes"));
	CompanionCombat = CreateDefaultSubobject<UAesirCompanionCombatComponent>(TEXT("ScopedCompanionCombat"));
}

UAbilitySystemComponent* AAesirCompanionCharacter::GetAbilitySystemComponent() const
{
	return CompanionAbilitySystem;
}

bool AAesirCompanionCharacter::GetCombatAnimation(const FString& AbilityId, UAnimMontage*& OutMontage, float& OutPlayRate) const
{
	OutMontage = nullptr;
	OutPlayRate = 1.0f;
	if (AbilityId == TEXT("ability.alice.basic_attack"))
	{
		OutMontage = BasicAttackMontage;
		if (BasicShots.IsValidIndex(BasicIndex) && IsValid(OutMontage) && OutMontage->GetFName() == TEXT("AM_Alice_BasicAttack"))
			OutMontage = BasicShots[BasicIndex].Get();
		OutPlayRate = BasicAttackPlayRate;
	}
	else if (AbilityId == TEXT("ability.alice.explosion"))
	{
		OutMontage = ExplosionMontage;
		if (PowerShots.IsValidIndex(PowerIndex) && IsValid(OutMontage) && OutMontage->GetFName() == TEXT("AM_Alice_Explosion"))
			OutMontage = PowerShots[PowerIndex].Get();
		OutPlayRate = ExplosionPlayRate;
	}
	return IsValid(OutMontage) && FMath::IsFinite(OutPlayRate) && OutPlayRate > 0.0f;
}

void AAesirCompanionCharacter::ReadLocomotionAnimationState(
	float& Speed, float& TurnLean, float& SlopePitch, bool& bMoving, bool& bInAir) const
{
	const FVector Velocity = GetVelocity();
	Speed = Velocity.Size2D();
	bMoving = Speed >= 10.0f;
	if (!bMoving)
	{
		Speed = 0.0f;
	}

	const UCharacterMovementComponent* Movement = GetCharacterMovement();
	bInAir = Movement && Movement->IsFalling();
	TurnLean = bMoving
		? FMath::Clamp(FMath::FindDeltaAngleDegrees(Velocity.Rotation().Yaw, GetActorRotation().Yaw), -45.0f, 45.0f)
		: 0.0f;
	SlopePitch = 0.0f;
	if (bMoving && Movement && Movement->IsMovingOnGround() && Movement->CurrentFloor.IsWalkableFloor())
	{
		const FVector Normal = Movement->CurrentFloor.HitResult.ImpactNormal;
		const double Grade = -FVector::DotProduct(Normal, Velocity.GetSafeNormal2D());
		SlopePitch = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan2(Grade, Normal.Z)), -25.0, 25.0);
	}
}

void AAesirCompanionCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (CompanionId == TEXT("companion.alice") && GetNetMode() != NM_DedicatedServer)
	{
		LoadExplorationGestures();
		LoadSparrowAnimations();
	}
	// Preserve the existing Blueprint health component rather than introducing a duplicate native one.
	LinkedHealth = FindComponentByClass<UAesirHealthComponent>();
	if (!LinkedHealth.IsValid())
	{
		UAesirHealthComponent* Health = NewObject<UAesirHealthComponent>(this, TEXT("CompanionHealthRuntime"));
		AddInstanceComponent(Health);
		Health->RegisterComponent();
		Health->SynchronizeHealthFromGAS(Health->GetMaxHealth(), Health->GetMaxHealth());
		LinkedHealth = Health;
	}
	CompanionAbilitySystem->InitAbilityActorInfo(this, this);
	CoreAttributes->SetMaxHealth(LinkedHealth->GetMaxHealth());
	CoreAttributes->SetHealth(LinkedHealth->GetCurrentHealth());
	CompanionAbilitySystem->GetGameplayAttributeValueChangeDelegate(UAesirAttributeSet::GetHealthAttribute())
		.AddUObject(this, &AAesirCompanionCharacter::HandleGASHealthChanged);
	LinkedHealth->OnHealthChanged.AddUniqueDynamic(this, &AAesirCompanionCharacter::HandleLegacyHealthChanged);
	LinkedHealth->OnDeath.AddUniqueDynamic(this, &AAesirCompanionCharacter::HandleCompanionDeath);
	CompanionCombat->InitializeAbilities();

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
	
}

void AAesirCompanionCharacter::Landed(const FHitResult& Hit)
{
	const bool bPlayLanding = GetVelocity().Z <= -180.0f;
	Super::Landed(Hit);
	if (bPlayLanding)
	{
		PlayCosmeticAnimation(LandingMontage);
	}
}

void AAesirCompanionCharacter::LoadSparrowAnimations()
{
	const FString Root = TEXT("/Game/Aesir/Animations/Companions/Alice/Sparrow/");
	const auto* MeshAsset = GetMesh()->GetSkeletalMeshAsset();
	if (!MeshAsset) return;
	auto LoadShot = [&](const TCHAR* Name, TArray<TStrongObjectPtr<UAnimMontage>>& Shots)
	{
		const FString Package = Root + TEXT("AM_Alice_") + Name;
		if (!FPackageName::DoesPackageExist(Package)) return;
		const FString Path = Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package);
		auto* Shot = LoadObject<UAnimMontage>(nullptr, *Path);
		if (Shot && Shot->GetSkeleton() == MeshAsset->GetSkeleton() && Shot->Notifies.Num() == 1 &&
			Shot->Notifies[0].NotifyName == TEXT("CompanionCombatHit") && Shot->Notifies[0].IsBranchingPoint())
			Shots.Emplace(Shot);
	};
	LoadShot(TEXT("Primary_Fire_Med"), BasicShots);
	LoadShot(TEXT("Primary_Fire_Fast"), BasicShots);
	LoadShot(TEXT("Primary_Fire_Slow"), BasicShots);
	LoadShot(TEXT("R_Ability_Slow_Fire"), PowerShots);
	LoadShot(TEXT("R_Ability_Med_Fire"), PowerShots);
	auto LoadMotion = [&](const TCHAR* Id, const TCHAR* Name)
	{
		const FString Package = Root + TEXT("AS_Alice_") + Name;
		if (!FPackageName::DoesPackageExist(Package)) return;
		const FString Path = Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package);
		auto* Clip = LoadObject<UAnimSequence>(nullptr, *Path);
		if (Clip && Clip->GetSkeleton() == MeshAsset->GetSkeleton())
			ExplorationGestures.Emplace(Id, TStrongObjectPtr<UAnimSequence>(Clip));
	};
	LoadMotion(TEXT("step.left"), TEXT("Jog_Left"));
	LoadMotion(TEXT("step.right"), TEXT("Jog_Right"));
	LoadMotion(TEXT("step.back"), TEXT("Jog_Bwd"));
	LoadMotion(TEXT("gesture.bow"), TEXT("Emote_Bow_M1"));
	LoadMotion(TEXT("gesture.balance"), TEXT("Emote_BowBalance_T1"));
	LoadMotion(TEXT("gesture.kick"), TEXT("Emote_Taunt_KickUpDust_M2"));
	for (const auto& Body : AliceDialogue::Bodies)
	{
		for (const auto& Expression : AliceDialogue::Expressions)
		{
			const FString Package = AliceDialogue::Package(Body, Expression);
			UAnimSequence* Clip = nullptr;
			if (FPackageName::DoesPackageExist(Package))
			{
				const FString Path = Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package);
				Clip = LoadObject<UAnimSequence>(nullptr, *Path);
			}
			if (!Clip || Clip->GetSkeleton() != MeshAsset->GetSkeleton())
			{
				// Partial checkouts can still play the existing gesture.
				const auto* Fallback = ExplorationGestures.Find(Body.Gesture);
				Clip = Fallback ? Fallback->Get() : nullptr;
			}
			if (Clip) ExplorationGestures.Emplace(AliceDialogue::Key(Body, Expression), TStrongObjectPtr<UAnimSequence>(Clip));
		}
	}
}

// Validation can query a shot many times. Only a confirmed hit advances its rotation.
void AAesirCompanionCharacter::AdvanceShot(bool bExplosion)
{
	int32& Index = bExplosion ? PowerIndex : BasicIndex;
	const int32 Count = bExplosion ? PowerShots.Num() : BasicShots.Num();
	if (Count) Index = (Index + 1) % Count;
}

void AAesirCompanionCharacter::LoadExplorationGestures()
{
	// Local clips can be restored by setup_companion_exploration.py in a partial checkout.
	auto AddGesture = [this](const TCHAR* Id, const TCHAR* Name)
	{
		const FString Package = FString(TEXT("/Game/Aesir/Animations/Companions/Alice/Exploration/AS_Alice_")) + Name;
		if (!FPackageName::DoesPackageExist(Package)) return;
		const FString Path = Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package);
		if (auto* Clip = LoadObject<UAnimSequence>(nullptr, *Path))
			ExplorationGestures.Emplace(Id, TStrongObjectPtr<UAnimSequence>(Clip));
	};
	for (const auto& Body : AliceDialogue::Bodies)
		AddGesture(Body.Gesture, Body.Clip);
	AddGesture(TEXT("gesture.look_around"), TEXT("LookAround"));
	AddGesture(TEXT("idle"), TEXT("Relaxed"));
	AddGesture(TEXT("walk"), TEXT("Walk"));
	AddGesture(TEXT("jog"), TEXT("Jog"));
	AddGesture(TEXT("sit"), TEXT("Sit"));
	AddGesture(TEXT("rest"), TEXT("Rest"));
	AddGesture(TEXT("rise"), TEXT("Rise"));
	AddGesture(TEXT("gesture.glance_left"), TEXT("GlanceLeft"));
	AddGesture(TEXT("gesture.glance_right"), TEXT("GlanceRight"));
	AddGesture(TEXT("gesture.nod_left"), TEXT("NodLeft"));
	AddGesture(TEXT("gesture.nod_right"), TEXT("NodRight"));
}

bool AAesirCompanionCharacter::IsPlayingExplorationGesture(bool bIncludeIdle) const
{
	const UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	return (bIncludeIdle || ExplorationClip.StartsWith(TEXT("gesture."))) && Anim && ExplorationMontage.IsValid() && Anim->Montage_IsActive(ExplorationMontage.Get());
}

void AAesirCompanionCharacter::StopExplorationGesture(float BlendOut)
{
	if (IsPlayingExplorationGesture())
		GetMesh()->GetAnimInstance()->Montage_Stop(BlendOut, ExplorationMontage.Get());
	ExplorationMontage.Reset();
	ExplorationClip.Reset();
}

bool AAesirCompanionCharacter::PlayExplorationClip(const FString& Id, float Rate, bool bLoop, float Phase)
{
	const auto* Entry = ExplorationGestures.Find(Id);
	UAnimSequence* Clip = Entry ? Entry->Get() : nullptr;
	UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (!Clip || !Anim || !LinkedHealth.IsValid() || LinkedHealth->IsDead() ||
		CompanionCombat->IsExecutingCombatAbility() || CompanionCombat->HasPendingCombatDirective()) return false;
	if (!GetCharacterMovement()->IsMovingOnGround())
	{
		// Match resolution disables movement. Allow only the two victory gestures while immobilized.
		if (GetCharacterMovement()->MovementMode != MOVE_None ||
			(Id != TEXT("gesture.nod") && Id != TEXT("gesture.enthusiastic_nod"))) return false;
		const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		if (!Mode || Mode->GetMatchResult() != EAesirMatchResult::Victory) return false;
	}

	UAnimMontage* Active = Anim->GetCurrentActiveMontage();
	if (Active && Active != ExplorationMontage.Get()) return false;
	if (Active && ExplorationClip == Id && bLoop)
	{
		if (Id == TEXT("walk") || Id == TEXT("jog")) Anim->Montage_SetPlayRate(Active, Rate);
		return true;
	}

	const float Blend = Id.StartsWith(TEXT("step.")) ? 0.07f :
		(Id == TEXT("walk") || Id == TEXT("jog") ? 0.14f : 0.18f);
	if (Active) StopExplorationGesture(Blend);
	ExplorationMontage = Anim->PlaySlotAnimationAsDynamicMontage(Clip, TEXT("DefaultSlot"),
		Blend, 0.20f, Rate, bLoop ? 1000 : 1, -1.0f, Phase * Clip->GetPlayLength());
	if (!ExplorationMontage.IsValid()) return false;
	ExplorationClip = Id;
	bGestureInterruptible = true;
	UE_LOG(LogAesirWarden, Verbose, TEXT("Alice exploration: %s rate=%.2f"), *Id, Rate);
	return true;
}

bool AAesirCompanionCharacter::UpdateExplorationGait()
{
	const float Speed = GetVelocity().Size2D();
	const bool bWalk = IsPlayingExplorationClip(TEXT("walk"));
	const bool bJog = IsPlayingExplorationClip(TEXT("jog"));
	if (Speed < 10.f)
	{
		if (bWalk || bJog) PlayExplorationClip(TEXT("idle"), 1.f, true);
		return false;
	}

	// The source strides cover 196 cm in 34 frames and 311 cm in 20.
	// Keep the supporting foot when the speed crosses the walk/jog band.
	const bool bRun = Speed >= (bJog ? 245.f : 285.f);
	float Phase = 0.f;
	if ((bRun && bWalk) || (!bRun && bJog))
	{
		const float Seconds = GetMesh()->GetAnimInstance()->Montage_GetPosition(ExplorationMontage.Get());
		const float Period = ExplorationGestures.FindChecked(ExplorationClip)->GetPlayLength();
		Phase = FMath::Frac(Seconds / Period);
	}
	const float Rate = FMath::Clamp(Speed / (bRun ? 466.5f : 173.f), 0.55f, 1.55f);
	if (!PlayExplorationClip(bRun ? TEXT("jog") : TEXT("walk"), Rate, true, Phase))
		StopExplorationGesture();
	return true;
}

void AAesirCompanionCharacter::BeginCampRise(float PlayRate, float StartPhase)
{
	PlayExplorationClip(TEXT("rise"), FMath::Clamp(PlayRate, 0.1f, 3.f), false, StartPhase);
}

bool AAesirCompanionCharacter::UpdateCampPose()
{
	if (!ExplorationGestures.Contains(TEXT("sit")) || !ExplorationGestures.Contains(TEXT("rest")) ||
		!ExplorationGestures.Contains(TEXT("rise"))) return false;

	if (IsPlayingExplorationClip(TEXT("rest"))) return true;
	if (!IsPlayingExplorationClip(TEXT("sit"))) return PlayExplorationClip(TEXT("sit"), 1.f, false);
	UAnimMontage* Sit = ExplorationMontage.Get();
	if (Sit->GetPlayLength() - GetMesh()->GetAnimInstance()->Montage_GetPosition(Sit) <= 0.30f)
		return PlayExplorationClip(TEXT("rest"), 1.f, true);
	return true;
}

bool AAesirCompanionCharacter::PlayExplorationGesture(const FString& GestureId, bool bReply, bool bInterruptible)
{
	const bool bIdle = GestureId == TEXT("idle");
	if ((!bIdle && !GestureId.StartsWith(TEXT("gesture."))) || GetVelocity().SizeSquared2D() >= 100.0)
		return false;
	if (IsPlayingExplorationGesture())
	{
		if (bIdle)
		{
			const UAnimMontage* Active = ExplorationMontage.Get();
			if (ExplorationClip == TEXT("idle") ||
				Active->GetPlayLength() - GetMesh()->GetAnimInstance()->Montage_GetPosition(Active) > 0.34f)
				return false;
		}
		else if (!bGestureInterruptible || (!bReply && ExplorationClip != TEXT("idle"))) return false;
	}
	// Give short dialogue nods enough time to read the expression past the blend-in.
	const bool bShortReply = GestureId.StartsWith(TEXT("gesture.dialogue.Nod.")) ||
		GestureId.StartsWith(TEXT("gesture.dialogue.Agree."));
	if (!PlayExplorationClip(GestureId, bShortReply ? .76f : 1.f, bIdle)) return false;
	bGestureInterruptible = bInterruptible;
	UE_LOG(LogAesirWarden, Verbose, TEXT("Alice gesture: %s reply=%d"), *GestureId, bReply);
	return true;
}

void AAesirCompanionCharacter::PlayCosmeticAnimation(UAnimMontage* Montage)
{
	StopExplorationGesture(0.06f);
	UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (IsValid(Montage) && Anim && LinkedHealth.IsValid() && !LinkedHealth->IsDead() &&
		!CompanionCombat->IsExecutingCombatAbility() && !Anim->GetCurrentActiveMontage())
	{
		PlayAnimMontage(Montage);
	}
}

void AAesirCompanionCharacter::PlayCombatStep(const TCHAR* ClipId, float Speed)
{
	if (HitReactionMontage && GetMesh()->GetAnimInstance())
		GetMesh()->GetAnimInstance()->Montage_Stop(0.07f, HitReactionMontage);
	PlayExplorationClip(ClipId, FMath::Clamp(Speed / 410.f, 0.8f, 1.7f), true);
}

void AAesirCompanionCharacter::StopCombatStep()
{
	if (ExplorationClip.StartsWith(TEXT("step."))) StopExplorationGesture(0.10f);
}

UAnimMontage* AAesirCompanionCharacter::GetRescueShot() const
{
	for (const auto& Shot : BasicShots)
		if (Shot.Get() && Shot->GetFName() == TEXT("AM_Alice_Primary_Fire_Fast")) return Shot.Get();
	return BasicAttackMontage;
}

void AAesirCompanionCharacter::StopCosmeticAnimationForAttack()
{
	StopExplorationGesture(0.0f);
	if (UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		UAnimMontage* Active = Anim->GetCurrentActiveMontage();
		if (Active && (Active == LandingMontage || Active == HitReactionMontage))
		{
			Anim->Montage_Stop(0.0f, Active);
		}
	}
}

void AAesirCompanionCharacter::HandleGASHealthChanged(const FOnAttributeChangeData& Data)
{
	if (bSynchronizingHealth || !LinkedHealth.IsValid()) { return; }
	TGuardValue<bool> Guard(bSynchronizingHealth, true);
	LinkedHealth->SynchronizeHealthFromGAS(Data.NewValue, CoreAttributes->GetMaxHealth());
}

void AAesirCompanionCharacter::HandleLegacyHealthChanged(float CurrentHealth, float MaxHealth, float Delta)
{
	if (CurrentHealth > 0.0f && Delta < 0.0f)
	{
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
			Audio->PlayCue(EAesirAudioCue::AliceWound, GetActorLocation());
		PlayCosmeticAnimation(HitReactionMontage);
	}

	if (bSynchronizingHealth) { return; }
	TGuardValue<bool> Guard(bSynchronizingHealth, true);
	CompanionAbilitySystem->SetNumericAttributeBase(UAesirAttributeSet::GetMaxHealthAttribute(), MaxHealth);
	CompanionAbilitySystem->SetNumericAttributeBase(UAesirAttributeSet::GetHealthAttribute(), CurrentHealth);
}

void AAesirCompanionCharacter::HandleCompanionDeath(AController*, AActor*)
{
	StopExplorationGesture(0.0f);
	if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->PlayCue(EAesirAudioCue::AliceFall, GetActorLocation());
	CompanionAbilitySystem->AddLooseGameplayTag(AesirGameplayTags::State_Dead);
	CompanionCombat->ResetCombatContext(TEXT("COMPANION_DEAD"));
	CompanionAbilitySystem->CancelAllAbilities();
	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		Movement->StopMovementImmediately();
		Movement->DisableMovement();
	}
	if (IsValid(DeathMontage.Get()))
	{
		PlayAnimMontage(DeathMontage);
	}
}

void AAesirCompanionCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

}

