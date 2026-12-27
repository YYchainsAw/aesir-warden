// Fill out your copyright notice in the Description page of Project Settings.


#include "Characters/Player/AesirPlayerCharacter.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Components/AudioComponent.h"

#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "EnhancedInputComponent.h"
#include "EnhancedPlayerInput.h"
#include "InputAction.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "TimerManager.h"
#include "GameplayEffect.h"
#include "GameplayEffectExtension.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Abilities/AesirAbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "Tags/AesirGameplayTags.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Framework/Camera/AesirCameraGuideTrigger.h"

namespace
{
	const FName InvulnerabilityWindowName(
		TEXT("InvulnerabilityWindow"));
}

AAesirPlayerCharacter::AAesirPlayerCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	bUseControllerRotationYaw = false;
	GetCharacterMovement()->bOrientRotationToMovement = false;
	GetCharacterMovement()->bUseControllerDesiredRotation = false;
	
	AbilitySystemComponent =
		CreateDefaultSubobject<UAesirAbilitySystemComponent>(TEXT("AbilitySystemComponent"));

	CoreAttributeSet = 
		CreateDefaultSubobject<UAesirAttributeSet>(TEXT("CoreAttributeSet"));

	PlayerAttributeSet = 
		CreateDefaultSubobject<UAesirPlayerAttributeSet>(TEXT("PlayerAttributeSet"));
	
	CombatComponent = 
		CreateDefaultSubobject<UAesirCombatComponent>(TEXT("CombatComponent"));
	if (CombatComponent)
	{
		CombatComponent->SetAllowCrossTypeComboBranching(true);
	}
	
	HealthComponent =
		CreateDefaultSubobject<UAesirHealthComponent>(TEXT("HealthComponent"));

	TargetingComponent =
		CreateDefaultSubobject<UAesirTargetingComponent>(TEXT("TargetingComponent"));

	CombatStateComponent =
		CreateDefaultSubobject<UAesirCombatStateComponent>(TEXT("CombatStateComponent"));
}

UAbilitySystemComponent*
AAesirPlayerCharacter::GetAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

void AAesirPlayerCharacter::InitializeDefaultAttributes()
{
	if (!AbilitySystemComponent || !DefaultAttributesEffect)
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("Player GAS attributes were not initialized: "
				 "DefaultAttributesEffect is missing."));
		return;
	}

	FGameplayEffectContextHandle EffectContext =
		AbilitySystemComponent->MakeEffectContext();

	EffectContext.AddSourceObject(this);

	const FGameplayEffectSpecHandle EffectSpec =
		AbilitySystemComponent->MakeOutgoingSpec(
			DefaultAttributesEffect,
			1.0f,
			EffectContext);

	if (!EffectSpec.Data.IsValid())
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("Failed to create player initialization effect spec."));
		return;
	}

	AbilitySystemComponent->ApplyGameplayEffectSpecToSelf(
		*EffectSpec.Data.Get());
}

void AAesirPlayerCharacter::GrantStartupAbilities()
{
	if (!HasAuthority() || !AbilitySystemComponent)
		return;

	for (const TSubclassOf<UGameplayAbility>& AbilityClass :
		StartupAbilities)
	{
		if (!AbilityClass)
			continue;

		if (AbilitySystemComponent->
			FindAbilitySpecFromClass(AbilityClass))
			continue;

		AbilitySystemComponent->GiveAbility(
			FGameplayAbilitySpec(
				AbilityClass,
				1,
				INDEX_NONE,
				this));
	}
}

UAesirAbilitySystemComponent*
AAesirPlayerCharacter::GetAesirAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

bool AAesirPlayerCharacter::TryAcquireCameraGuide(AActor* GuideOwner)
{
	if (!IsValid(GuideOwner) || !CanAcceptCameraGuide() || IsCameraGuideActive())
	{
		return false;
	}
	ActiveCameraGuideOwner = GuideOwner;
	return true;
}

void AAesirPlayerCharacter::ReleaseCameraGuide(AActor* GuideOwner)
{
	if (ActiveCameraGuideOwner.Get() == GuideOwner)
	{
		ActiveCameraGuideOwner.Reset();
	}
}

bool AAesirPlayerCharacter::IsCameraGuideActive() const
{
	return ActiveCameraGuideOwner.IsValid();
}

bool AAesirPlayerCharacter::CanAcceptCameraGuide() const
{
	if (IsActorBeingDestroyed() || bIsHitStunned || IsGASDead())
	{
		return false;
	}
	if (CombatStateComponent)
	{
		const EAesirCombatState State = CombatStateComponent->GetCombatState();
		return State != EAesirCombatState::HitReact && State != EAesirCombatState::Stunned &&
			State != EAesirCombatState::Dead && State != EAesirCombatState::AttackRecoiled;
	}
	return true;
}

void AAesirPlayerCharacter::DoLook(float Yaw, float Pitch)
{
	if (IsCameraGuideActive())
	{
		return;
	}
	const bool bLockedOn =
		TargetingComponent &&
		TargetingComponent->IsLockedOn();

	if (bLockedOn)
	{
		if (!FMath::IsNearlyZero(Pitch))
		{
			LockOnManualPitchHoldRemaining = LockOnManualPitchHoldSeconds;
		}
		// 锁定时水平角由目标控制，只保留手动俯仰。
		Super::DoLook(0.0f, Pitch * LockOnPitchInputScale);
		return;
	}

	Super::DoLook(Yaw, Pitch);
}

void AAesirPlayerCharacter::DoMove(float Right, float Forward)
{
	DesiredMoveWorldDirection = FVector::ZeroVector;

	if (const AController* OwnerController = GetController())
	{
		const FRotator CameraYaw(
			0.0f,
			OwnerController->GetControlRotation().Yaw,
			0.0f);
		const FRotationMatrix CameraBasis(CameraYaw);
		DesiredMoveWorldDirection = (
			CameraBasis.GetUnitAxis(EAxis::X) * Forward +
			CameraBasis.GetUnitAxis(EAxis::Y) * Right).GetSafeNormal();
	}

	// Retain the stick direction for a dodge out of the charge. The planted
	// stance and the plunge use the montage and gravity for translation.
	if (BladeHold == EBladeHold::None || BladeHold == EBladeHold::Pending)
		Super::DoMove(Right, Forward);
	UpdateFacingMode();
}

float AAesirPlayerCharacter::GetLocomotionDirectionAngle() const
{
	FVector MovementDirection = GetVelocity();
	MovementDirection.Z = 0.0f;

	if (!MovementDirection.Normalize())
		return 0.0f;
	
	FVector BasisForward = GetActorForwardVector();
	FVector BasisRight = GetActorRightVector();

	TryGetLockOnMovementBasis(
		BasisForward,
		BasisRight);
	
	const float ForwardAmount =
		FVector::DotProduct(MovementDirection, BasisForward);

	const float RightAmount =
		FVector::DotProduct(MovementDirection, BasisRight);

	return FMath::RadiansToDegrees(
		FMath::Atan2(RightAmount, ForwardAmount));
}

float AAesirPlayerCharacter::GetDesiredMoveDirectionAngle() const
{
	if (DesiredMoveWorldDirection.IsNearlyZero())
		return 0.0f;

	FVector BasisForward = GetActorForwardVector();
	FVector BasisRight = GetActorRightVector();
	TryGetLockOnMovementBasis(BasisForward, BasisRight);

	return FMath::RadiansToDegrees(FMath::Atan2(
		FVector::DotProduct(DesiredMoveWorldDirection, BasisRight),
		FVector::DotProduct(DesiredMoveWorldDirection, BasisForward)));
}

void AAesirPlayerCharacter::SetDesiredGait(EAesirPlayerGait NewGait)
{
	DesiredGait = NewGait;
	ApplyDesiredGait();
}

void AAesirPlayerCharacter::HandleToggleGaitInput()
{
	SetDesiredGait(DesiredGait == EAesirPlayerGait::Jog
		? EAesirPlayerGait::Walk
		: EAesirPlayerGait::Jog);
}

void AAesirPlayerCharacter::HandleMoveInputReleased()
{
	DesiredMoveWorldDirection = FVector::ZeroVector;
	UpdateFacingMode();
}

void AAesirPlayerCharacter::ApplyDesiredGait()
{
	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		Movement->MaxWalkSpeed = DesiredGait == EAesirPlayerGait::Walk
			? WalkMaxSpeed
			: JogMaxSpeed;
	}
}

void AAesirPlayerCharacter::UpdateFacingMode()
{
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	if (!Movement)
		return;

	const bool bLockedOn = TargetingComponent && TargetingComponent->IsLockedOn();
	const bool bAttacking = CombatComponent && CombatComponent->IsAttacking();
	const bool bCameraFacing = !DesiredMoveWorldDirection.IsNearlyZero() &&
		!bLockedOn && !bAttacking &&
		AttackFacingAssistTimeRemaining <= 0.0f &&
		EvadeState == EAesirEvadeState::None &&
		!bIsHitStunned && !IsGASDead();

	Movement->bOrientRotationToMovement = false;
	Movement->bUseControllerDesiredRotation = bCameraFacing;
}

float AAesirPlayerCharacter::GetGASHealth() const
{
	return CoreAttributeSet
		? CoreAttributeSet->GetHealth()
		: 0.0f;
}

float AAesirPlayerCharacter::GetGASMaxHealth() const
{
	return CoreAttributeSet
		? CoreAttributeSet->GetMaxHealth()
		: 0.0f;
}

float AAesirPlayerCharacter::GetGASGuardPressure() const
{
	return PlayerAttributeSet
		? PlayerAttributeSet->GetGuardPressure()
		: 0.0f;
}

float AAesirPlayerCharacter::GetGASMaxGuardPressure() const
{
	return PlayerAttributeSet
		? PlayerAttributeSet->GetMaxGuardPressure()
		: 0.0f;
}

bool AAesirPlayerCharacter::IsGASDead() const
{
	return (CoreAttributeSet && CoreAttributeSet->GetHealth() <= 0.0f) ||
		(HealthComponent && HealthComponent->IsDead());
}

bool AAesirPlayerCharacter::HasEvadeCounterWindow() const
{
	return EvadeCounterTarget.IsValid() && !IsGASDead() && !bIsHitStunned &&
		GetWorld() && GetWorld()->GetTimeSeconds() < EvadeCounterDeadline;
}

bool AAesirPlayerCharacter::TryOpenEvadeCounter(AActor* Attacker)
{
	static const FName TutorialOpponent(TEXT("Aesir.TutorialOpponent"));
	if (!IsValid(Attacker) || Attacker == this || Attacker->ActorHasTag(TutorialOpponent) ||
		!IsEvading() || !ActiveEvadeMontage || !HealthComponent || !HealthComponent->IsInvulnerable() ||
		IsGASDead() || bIsHitStunned || !GetWorld() || GetWorld()->GetTimeSeconds() >= PerfectEvadeDeadline)
		return false;

	// Consume the timing opportunity on first contact. Multi-hit moves cannot refresh it.
	PerfectEvadeDeadline = -1.0;
	EvadeCounterTarget = Attacker;
	EvadeCounterDeadline = GetWorld()->GetTimeSeconds() + EvadeCounterDuration;
	UE_LOG(LogTemp, Display, TEXT("PLAYER_PERFECT_EVADE attacker=%s duration=%.2f"),
		*GetNameSafe(Attacker), EvadeCounterDuration);
	return true;
}

AActor* AAesirPlayerCharacter::ConsumeEvadeCounter()
{
	AActor* Target = HasEvadeCounterWindow() && !IsEvading() ? EvadeCounterTarget.Get() : nullptr;
	EvadeCounterTarget.Reset();
	return Target;
}

bool AAesirPlayerCharacter::HasGuardCounterWindow() const
{
	return bEnableGuardCounter && !IsGASDead() &&
		AbilitySystemComponent &&
		AbilitySystemComponent->HasMatchingGameplayTag(
			AesirGameplayTags::State_GuardCounterWindow) &&
		GuardCounterTarget.IsValid() &&
		GetWorld() && GetWorld()->GetTimeSeconds() < GuardCounterDeadline;
}

bool AAesirPlayerCharacter::TryConsumeGuardCounter(
	AActor*& OutCounterTarget)
{
	OutCounterTarget = nullptr;

	if (!HasGuardCounterWindow())
	{
		EndGuardCounterWindow();
		return false;
	}

	OutCounterTarget = GuardCounterTarget.Get();
	EndGuardCounterWindow();

	UE_LOG(LogTemp, Display,
		TEXT("Guard counter window consumed: target=%s"),
		*GetNameSafe(OutCounterTarget));
	return true;
}

void AAesirPlayerCharacter::SetDamageInvulnerable(
	bool bInvulnerable)
{
	if (HealthComponent)
		HealthComponent->SetInvulnerable(bInvulnerable);

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->SetLooseGameplayTagCount(
			AesirGameplayTags::State_Invulnerable,
			bInvulnerable ? 1 : 0);
	}
}

void AAesirPlayerCharacter::HandleBlockingTagChanged(
	FGameplayTag Tag,
	int32 NewCount)
{
	GetWorldTimerManager().ClearTimer(
		PerfectGuardWindowTimerHandle);

	if (!AbilitySystemComponent ||
		Tag != AesirGameplayTags::State_Blocking ||
		NewCount <= 0)
	{
		EndPerfectGuardWindow();
		return;
	}

	AbilitySystemComponent->SetLooseGameplayTagCount(
		AesirGameplayTags::State_PerfectGuard,
		1);

	GetWorldTimerManager().SetTimer(
		PerfectGuardWindowTimerHandle,
		this,
		&AAesirPlayerCharacter::EndPerfectGuardWindow,
		PerfectGuardWindowDuration,
		false);

	UE_LOG(LogTemp, Display,
		TEXT("Perfect guard window opened: %.2f seconds."),
		PerfectGuardWindowDuration);
}

void AAesirPlayerCharacter::EndPerfectGuardWindow()
{
	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->SetLooseGameplayTagCount(
			AesirGameplayTags::State_PerfectGuard,
			0);
	}
}

void AAesirPlayerCharacter::BindGuardCounterEvents()
{
	if (!bEnableGuardCounter || !AbilitySystemComponent)
		return;

	AbilitySystemComponent->GenericGameplayEventCallbacks.FindOrAdd(
		AesirGameplayTags::Event_Player_Guard_Perfect).AddUObject(
			this, &AAesirPlayerCharacter::HandlePerfectGuardEvent);

	// Tutorial retry protects both participants before the final weapon sweep.
	AbilitySystemComponent->RegisterGameplayTagEvent(
		AesirGameplayTags::State_Invulnerable, EGameplayTagEventType::NewOrRemoved)
		.AddWeakLambda(this, [this](FGameplayTag, int32 Count)
		{
			if (Count > 0 && !IsEvading())
				EvadeCounterTarget.Reset();
			if (Count > 0 && GuardCounterTarget.IsValid())
				EndGuardCounterWindow();
		});
}

void AAesirPlayerCharacter::HandlePerfectGuardEvent(
	const FGameplayEventData* Payload)
{
	if (!bEnableGuardCounter)
	{
		EndGuardCounterWindow();
		return;
	}

	AActor* Attacker = Payload
		? const_cast<AActor*>(Payload->Instigator.Get())
		: nullptr;

	if (!AbilitySystemComponent || !IsValid(Attacker) || Attacker == this ||
		IsGASDead() || bIsHitStunned || EvadeState != EAesirEvadeState::None ||
		AbilitySystemComponent->HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable))
		return;

	EvadeCounterTarget.Reset();
	GuardCounterTarget = Attacker;
	GuardCounterDeadline = GetWorld()->GetTimeSeconds() + GuardCounterWindowDuration;
	AbilitySystemComponent->SetLooseGameplayTagCount(
		AesirGameplayTags::State_GuardCounterWindow,
		1);

	GetWorldTimerManager().ClearTimer(
		GuardCounterWindowTimerHandle);
	GetWorldTimerManager().SetTimer(
		GuardCounterWindowTimerHandle,
		this,
		&AAesirPlayerCharacter::EndGuardCounterWindow,
		GuardCounterWindowDuration,
		false);

	UE_LOG(LogTemp, Display,
		TEXT("Guard counter window opened: target=%s duration=%.2f"),
		*GetNameSafe(Attacker),
		GuardCounterWindowDuration);
}

void AAesirPlayerCharacter::EndGuardCounterWindow()
{
	GuardCounterDeadline = -1.0;
	GetWorldTimerManager().ClearTimer(
		GuardCounterWindowTimerHandle);

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->SetLooseGameplayTagCount(
			AesirGameplayTags::State_GuardCounterWindow,
			0);
	}

	GuardCounterTarget.Reset();
}

void AAesirPlayerCharacter::HandleGASHealthChanged(
	const FOnAttributeChangeData& Data)
{
	const bool bHealthDecreased = Data.NewValue < Data.OldValue;
	const bool bFatalChange = bHealthDecreased && Data.NewValue <= 0.0f;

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
		AActor* DamageCauser = Data.GEModData
			? Data.GEModData->EffectSpec.GetContext().GetEffectCauser() : nullptr;
		HealthComponent->SynchronizeHealthFromGAS(
			Data.NewValue,
			CoreAttributeSet->GetMaxHealth(),
			DamageCauser);
	}

	if (!bHealthDecreased)
		return;

	if (bFatalChange)
	{
		if (!HealthComponent)
			HandlePlayerDeath(nullptr, nullptr);
		return;
	}

	if (!HealthComponent)
		HandleHitReceived(GetActorLocation(), nullptr, false);
}

void AAesirPlayerCharacter::BeginPlay()
{
	Super::BeginPlay();
	PreloadAirAnimations();
	if (USpringArmComponent* Boom = GetCameraBoom())
	{
		BaseCameraArmLength = Boom->TargetArmLength;
		BaseCameraSocketOffset = Boom->SocketOffset;
		if (bEnableLockOnCameraLag && !Boom->bEnableCameraLag)
		{
			Boom->bEnableCameraLag = true;
			Boom->CameraLagSpeed = 12.0f;
			Boom->CameraLagMaxDistance = 60.0f;
		}
	}
	ApplyDesiredGait();
	InitializeCameraOcclusion();
	
	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->InitAbilityActorInfo(this, this);
		AbilitySystemComponent->RegisterGameplayTagEvent(
			AesirGameplayTags::State_Blocking,
			EGameplayTagEventType::NewOrRemoved).
			AddUObject(
				this,
				&AAesirPlayerCharacter::HandleBlockingTagChanged);

		BindGuardCounterEvents();

		AbilitySystemComponent->
			GetGameplayAttributeValueChangeDelegate(
				UAesirAttributeSet::GetHealthAttribute()).
			AddUObject(
				this,
				&AAesirPlayerCharacter::HandleGASHealthChanged);

		InitializeDefaultAttributes();

		if (HealthComponent && CoreAttributeSet)
		{
			HealthComponent->SynchronizeHealthFromGAS(
				CoreAttributeSet->GetHealth(),
				CoreAttributeSet->GetMaxHealth());
		}

		GrantStartupAbilities();

		UE_LOG(
			LogTemp,
			Display,
			TEXT(
				"Player GAS initialized: Health=%.1f/%.1f "
				"GuardPressure=%.1f/%.1f"),
			CoreAttributeSet
				? CoreAttributeSet->GetHealth()
				: -1.0f,
			CoreAttributeSet
				? CoreAttributeSet->GetMaxHealth()
				: -1.0f,
			PlayerAttributeSet
				? PlayerAttributeSet->GetGuardPressure()
				: -1.0f,
			PlayerAttributeSet
				? PlayerAttributeSet->GetMaxGuardPressure()
				: -1.0f);
	}
	
	if (HealthComponent)
	{
		HealthComponent->OnHitReceived.AddUniqueDynamic(
			this,
			&AAesirPlayerCharacter::HandleHitReceived);
		
		HealthComponent->OnDeath.AddUniqueDynamic(
			this,
			&AAesirPlayerCharacter::HandlePlayerDeath);
	}
	
	if (CombatComponent)
	{
		CombatComponent->OnAttackStateChanged.AddUniqueDynamic(
			this,
			&AAesirPlayerCharacter::HandleAttackStateChanged);
		CombatComponent->OnRecoveryCancelWindowOpened.AddUObject(
			this, &AAesirPlayerCharacter::HandleRecoveryCancelWindowOpened);
		CombatComponent->OnAttackWindowStarted.AddUniqueDynamic(this, &AAesirPlayerCharacter::OnBladeContactWindow);
		CombatComponent->OnComboStepStarted.AddUObject(
			this, &AAesirPlayerCharacter::HandleComboStepStarted);
	}
	
	if (UAnimInstance* AnimInstance =
		GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		AnimInstance->OnPlayMontageNotifyBegin.AddUniqueDynamic(
			this,
			&AAesirPlayerCharacter::HandleEvadeNotifyBegin);

		AnimInstance->OnPlayMontageNotifyEnd.AddUniqueDynamic(
			this,
			&AAesirPlayerCharacter::HandleEvadeNotifyEnd);
		
		AnimInstance->OnMontageEnded.AddUniqueDynamic(
			this,
			&AAesirPlayerCharacter::HandleEvadeMontageEnded);
	}
	UpdateFacingMode();
}

void AAesirPlayerCharacter::EndPlay(
	const EEndPlayReason::Type EndPlayReason)
{
	AirClips.Reset();
	CancelBladeWindup();
	if (UWorld* World = GetWorld())
	{
		FTimerManager& Timers = World->GetTimerManager();
		Timers.ClearTimer(HitStunTimerHandle);
		Timers.ClearTimer(PerfectGuardWindowTimerHandle);
		Timers.ClearTimer(GuardCounterWindowTimerHandle);
	}

	if (CombatComponent)
	{
		CombatComponent->OnAttackWindowStarted.RemoveDynamic(this, &AAesirPlayerCharacter::OnBladeContactWindow);
		CombatComponent->OnRecoveryCancelWindowOpened.RemoveAll(this);
		CombatComponent->OnComboStepStarted.RemoveAll(this);
	}

	if (AAesirCameraGuideTrigger* Guide = Cast<AAesirCameraGuideTrigger>(ActiveCameraGuideOwner.Get()))
	{
		Guide->CancelGuide();
	}
	ActiveCameraGuideOwner.Reset();
	for (const TPair<TWeakObjectPtr<AActor>, float>& Entry :
		 CameraFadeAmounts)
	{
		if (AActor* Actor = Entry.Key.Get())
			SetActorCameraFade(Actor, 1.0f);
	}

	CameraOccludingActors.Reset();
	CameraFadeAmounts.Reset();
	Super::EndPlay(EndPlayReason);
}

void AAesirPlayerCharacter::FrameGreeting(AAesirCompanionCharacter* Companion)
{
	GreetingPartner = Companion;
}

void AAesirPlayerCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (BladeHold != EBladeHold::None) TickBladeWindup(DeltaSeconds);
	TickAirAnimation(DeltaSeconds);
	TickFootsteps(DeltaSeconds);
	TickBladeCamera(DeltaSeconds);
	if (FallbackEvadeDeadline >= 0.0 && GetWorld()->GetTimeSeconds() >= FallbackEvadeDeadline)
	{
		FallbackEvadeDeadline = -1.0;
		PerfectEvadeDeadline = -1.0;
		SetDamageInvulnerable(false);
	}

	if (ActiveEvadeMontage) TryLinkEvadeRecovery();
	UpdateCameraFades(DeltaSeconds);
	UpdateFacingMode();
	UpdateMeleeStep(DeltaSeconds);
	UpdateAttackFacing(DeltaSeconds);

	if (CombatStateComponent &&
		(CombatStateComponent->IsInCombatState(EAesirCombatState::Idle) ||
		 CombatStateComponent->IsInCombatState(EAesirCombatState::Combat)))
	{
		RestoreDefaultCombatState();
	}
	
	const bool bShouldAssistCamera =
		TargetingComponent &&
		TargetingComponent->IsLockedOn() &&
		!IsGASDead() && !IsCameraGuideActive();

	if (USpringArmComponent* Boom = GetCameraBoom())
	{
		// Slide along the collision-tested boom. Leave control rotation alone,
		// and release the framing when the player turns or moves away.
		if (AAesirCompanionCharacter* Partner = GreetingPartner.Get())
		{
			const FVector ToPartner = Partner->GetActorLocation() - GetActorLocation();
			if (!Partner->IsPlayingExplorationGesture(false) || GetVelocity().SizeSquared2D() > 100.0 ||
				bShouldAssistCamera || IsCameraGuideActive() || IsGASDead() || ChargeFocus > 0.f ||
				FVector::DotProduct(GetControlRotation().Vector().GetSafeNormal2D(), ToPartner.GetSafeNormal2D()) < 0.4)
				GreetingPartner.Reset();
			else
				GreetingFocus = GetActorLocation() + ToPartner * 0.76 + FVector(0, 0, 20);
		}
		GreetingBlend = FMath::FInterpTo(GreetingBlend, GreetingPartner.IsValid() ? 1.f : 0.f, DeltaSeconds, 5.f);
		const float TargetArm = BaseCameraArmLength + (bShouldAssistCamera ? LockOnCameraArmLengthBonus : 0.f)
			- ChargeFocus * 18.f + ReleasePull * 85.f + StrikePulse * 36.f;
		const float TargetSocketZ = bShouldAssistCamera
			? BaseCameraSocketOffset.Z + LockOnCameraSocketZBonus
			: BaseCameraSocketOffset.Z;
		Boom->TargetArmLength = FMath::FInterpTo(
			Boom->TargetArmLength, TargetArm, DeltaSeconds, LockOnCameraArmInterpSpeed);
		FVector SocketOffset = Boom->SocketOffset;
		// Slide to the sword side using the collision-tested spring arm.
		SocketOffset.Y = BaseCameraSocketOffset.Y + ChargeFocus * 91.f + GreetingBlend * 165.f;
		SocketOffset.Z = FMath::FInterpTo(
			SocketOffset.Z, TargetSocketZ, DeltaSeconds, LockOnCameraArmInterpSpeed);
		Boom->SocketOffset = SocketOffset;
	}

	LockOnManualPitchHoldRemaining = FMath::Max(0.0f, LockOnManualPitchHoldRemaining - DeltaSeconds);

	if (!bShouldAssistCamera)
		return;
	
	AActor* Target = TargetingComponent->GetCurrentTarget();

	if (!IsValid(Target))
		return;
	
	FVector DirectionToTarget =
		Target->GetActorLocation() - GetActorLocation();

	DirectionToTarget.Z = 0.0f;

	if (EvadeState == EAesirEvadeState::None && !bIsHitStunned && !DirectionToTarget.IsNearlyZero())
	{
		const FRotator DesiredFacing =
			DirectionToTarget.Rotation();

		const FRotator NewFacing = FMath::RInterpTo(
			GetActorRotation(),
			DesiredFacing,
			DeltaSeconds,
			LockOnFacingRotationSpeed);

		SetActorRotation(
			FRotator(0.0f, NewFacing.Yaw, 0.0f));
	}
	
	AController* OwnerController = GetController();

	if (!IsValid(OwnerController) || !GetFollowCamera())
		return;

	// Aim from the fighters' roots. Feeding the displaced spring arm or
	// swinging weapon bounds back into control rotation causes wall jitter.
	const auto* PC = Cast<APlayerController>(OwnerController);
	if (!PC || !PC->IsLocalController() || PC->GetViewTarget() != this) return;
	const FRotator CurrentControl = OwnerController->GetControlRotation();
	const float Gap = DirectionToTarget.Size2D();
	const double TargetYaw = Gap > 1.f ? DirectionToTarget.Rotation().Yaw : CurrentControl.Yaw;
	const double YawDelta = FMath::FindDeltaAngleDegrees(CurrentControl.Yaw, TargetYaw);
	const double MaxStep = 240. * DeltaSeconds;
	const double NewYaw = CurrentControl.Yaw + FMath::Clamp(
		YawDelta * (1. - FMath::Exp(-LockOnCameraRotationSpeed * DeltaSeconds)), -MaxStep, MaxStep);

	float NewPitch = FMath::Clamp(
		FMath::UnwindDegrees(CurrentControl.Pitch),
		LockOnMinPitch,
		LockOnMaxPitch);
	if (LockOnManualPitchHoldRemaining <= 0.0f)
	{
		const float Height = Target->GetActorLocation().Z - GetActorLocation().Z;
		const float Slope = FMath::RadiansToDegrees(FMath::Atan2(Height, Gap + BaseCameraArmLength));
		const float Close = 1.f - FMath::SmoothStep(100.f, LockOnCloseDistanceBlendCm, Gap);
		const float DesiredPitch = FMath::Clamp(
			LockOnPitchOffsetDegrees - 7.f - Close * 4.f + Slope,
			LockOnMinPitch,
			LockOnMaxPitch);
		NewPitch = FMath::FInterpTo(NewPitch, DesiredPitch, DeltaSeconds, LockOnCameraPitchInterpSpeed);
	}

	OwnerController->SetControlRotation(FRotator(NewPitch, NewYaw, 0.0f));
}

void AAesirPlayerCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	if (!ToggleGaitAction)
		PlayerInputComponent->BindKey(EKeys::CapsLock, IE_Pressed, this, &AAesirPlayerCharacter::HandleToggleGaitInput);

	if (UEnhancedInputComponent* EnhancedInputComponent =
		Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		if (MoveAction)
		{
			EnhancedInputComponent->BindAction(
				MoveAction,
				ETriggerEvent::Completed,
				this,
				&AAesirPlayerCharacter::HandleMoveInputReleased);
			EnhancedInputComponent->BindAction(
				MoveAction,
				ETriggerEvent::Canceled,
				this,
				&AAesirPlayerCharacter::HandleMoveInputReleased);
		}

		if (ToggleGaitAction)
		{
			EnhancedInputComponent->BindAction(
				ToggleGaitAction,
				ETriggerEvent::Started,
				this,
				&AAesirPlayerCharacter::HandleToggleGaitInput);
		}

		if (LightAttackAction)
		{
			EnhancedInputComponent->BindAction(
				LightAttackAction,
				ETriggerEvent::Started,
				this,
				&AAesirPlayerCharacter::HandleLightAttackInput);
		}
		
		if (HeavyAttackAction)
		{
			EnhancedInputComponent->BindAction(
				HeavyAttackAction,
				ETriggerEvent::Started,
				this,
				&AAesirPlayerCharacter::PressHeavy);
			EnhancedInputComponent->BindAction(HeavyAttackAction, ETriggerEvent::Completed, this, &AAesirPlayerCharacter::ReleaseHeavy);
			EnhancedInputComponent->BindAction(HeavyAttackAction, ETriggerEvent::Canceled, this, &AAesirPlayerCharacter::CancelBladeWindup);
		}
		
		if (LockOnAction)
		{
			EnhancedInputComponent->BindAction(
				LockOnAction,
				ETriggerEvent::Started,
				this,
				&AAesirPlayerCharacter::HandleLockOnInput);
		}
		
		if (EvadeAction)
		{
			EnhancedInputComponent->BindAction(
				EvadeAction,
				ETriggerEvent::Started,
				this,
				&AAesirPlayerCharacter::HandleEvadeInput);
		}
	}
}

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

void AAesirPlayerCharacter::HandleLightAttackInput()
{
	CancelBladeWindup();
	if (IsGASDead())
		return;

	if (bIsHitStunned || EvadeState != EAesirEvadeState::None)
	{
		BufferPlayerAction(EAesirBufferedPlayerAction::LightAttack);
		// A prompt can appear before the dodge montage releases input.
		if (HasEvadeCounterWindow())
			BufferedPlayerActionExpireTime = EvadeCounterDeadline;
		return;
	}

	ClearBufferedPlayerAction();
	StopActiveHitReactMontage(0.10f);
	ReleaseActiveGuard();
	
	if (CombatComponent)
	{
		AActor* AttackTarget = HasEvadeCounterWindow() ? EvadeCounterTarget.Get() :
			HasGuardCounterWindow() ? GuardCounterTarget.Get() : ResolveAttackAssistTarget();

		AttackAssistTarget = AttackTarget;
		AttackFacingAssistTimeRemaining =
			AttackFacingAssistDuration;
		
		UE_LOG(
			LogTemp,
			Log,
			TEXT("[STT] Attack target: %s"),
			*GetNameSafe(AttackTarget));

		CombatComponent->TryLightAttack();
	}
}

bool AAesirPlayerCharacter::CanUseRunningAttack() const
{
	const AActor* Target = AttackAssistTarget.Get();
	return GetCharacterMovement()->IsMovingOnGround() &&
		FVector::DotProduct(GetVelocity(), GetActorForwardVector()) > 310.f &&
		FVector::DotProduct(DesiredMoveWorldDirection, GetActorForwardVector()) > .6f &&
		(!Target || GetDistanceTo(Target) > 250.f);
}

bool AAesirPlayerCharacter::CanAcceptBladeInput() const
{
	const auto* PC = Cast<APlayerController>(GetController());
	const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	return IsValid(PC) && PC->InputEnabled() && InputEnabled() && !IsMoveInputIgnored() &&
		!IsGASDead() && CombatComponent && (!Mode || Mode->GetMatchResult() == EAesirMatchResult::None);
}

bool AAesirPlayerCharacter::CanContinueBladeWindup() const
{
	if (!CanAcceptBladeInput() || bIsHitStunned || EvadeState != EAesirEvadeState::None ||
		CombatComponent->IsAttacking()) return false;

	const auto* Movement = GetCharacterMovement();
	if (!Movement || (!Movement->IsMovingOnGround() && !Movement->IsFalling())) return false;
	if (BladeHold != EBladeHold::Plunging && BladeHold != EBladeHold::Pending && Movement->IsFalling()) return false;

	const auto* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	return Anim && (!WindupMontage || Anim->Montage_IsActive(WindupMontage));
}

void AAesirPlayerCharacter::DoJumpStart()
{
	if (CanAcceptBladeInput() && !bIsHitStunned && !bGuardInputHeld && EvadeState == EAesirEvadeState::None &&
		BladeHold == EBladeHold::None && !CombatComponent->IsAttacking() &&
		!IsCameraGuideActive() && CanJump())
	{
		LastEvadeInputTime = -1.0;
		Jump();
	}
}

void AAesirPlayerCharacter::PressHeavy()
{
	if (BladeHold != EBladeHold::None || !CanAcceptBladeInput()) return;
	// Combo, stun and dodge buffers must still see the press immediately.
	if (bIsHitStunned || EvadeState != EAesirEvadeState::None || CombatComponent->IsAttacking() ||
		!CombatComponent->GetPlayerMove(TEXT("Charge_Attack-To-Attack")))
	{
		HandleHeavyAttackInput();
		return;
	}
	LastEvadeInputTime = -1.0;
	BladeHold = EBladeHold::Pending;
	HoldSeconds = 0.f;
	TickBladeWindup(0.f);
}

void AAesirPlayerCharacter::CancelBladeWindup()
{
	if (BladeHold == EBladeHold::None) return;
	if (auto* Sound = ChargeSound.Get()) Sound->FadeOut(.05f, 0.f);
	ChargeSound.Reset();
	const bool bLit = BladeHold == EBladeHold::Ready;
	BladeHold = EBladeHold::None;
	if (bLit && CombatComponent) CombatComponent->SetPlayerChargeFX(false);
	if (WindupMontage && GetMesh() && GetMesh()->GetAnimInstance())
		GetMesh()->GetAnimInstance()->Montage_Stop(.075f, WindupMontage);
	WindupMontage = nullptr;
}

void AAesirPlayerCharacter::ReleaseHeavy()
{
	if (BladeHold == EBladeHold::None || BladeHold == EBladeHold::Plunging) return;
	// Opening chat and entering a cutscene both flush the pressed keys. A
	// synthetic Completed can arrive before the next pawn tick.
	if (!CanContinueBladeWindup())
	{
		CancelBladeWindup();
		return;
	}
	UAnimMontage* Strike = BladeHold == EBladeHold::Ready ?
		CombatComponent->GetPlayerMove(TEXT("Charge_Attack-To-Attack")) : nullptr;
	CancelBladeWindup();
	CommitHeavy(Strike);
}

void AAesirPlayerCharacter::TickBladeWindup(float Seconds)
{
	if (!CanContinueBladeWindup())
	{
		CancelBladeWindup();
		return;
	}
	HoldSeconds += Seconds;
	const bool bAir = GetCharacterMovement()->IsFalling();
	auto PlayWindup = [this](FName Move)
	{
		UAnimMontage* Next = CombatComponent->GetPlayerMove(Move);
		if (!Next) return false;
		// These transient, per-player montages are explicitly stopped on cancel
		// or replaced by the next phase. Auto blend-out would end the 0.30 s
		// plunge start before the switch to its loop at 0.20 s.
		Next->bEnableAutoBlendOut = false;
		if (GetMesh()->GetAnimInstance()->Montage_Play(Next) <= 0.f) return false;
		WindupMontage = Next;
		return true;
	};
	if (BladeHold == EBladeHold::Pending)
	{
		if (!bAir && HoldSeconds < .17f) return;
		ClearBufferedPlayerAction();
		ReleaseActiveGuard();
		StopActiveHitReactMontage(.08f);
		EndGuardCounterWindow();
		EvadeCounterTarget.Reset();
		if (!PlayWindup(bAir ? TEXT("Plunge_Attack_Start") : TEXT("Charge_Attack_Start")))
		{
			ReleaseHeavy();
			return;
		}
		BladeHold = bAir ? EBladeHold::Plunging : EBladeHold::Charging;
		if (!bAir && IsLocallyControlled())
		{
			if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
				ChargeSound = Audio->PlayCue(EAesirAudioCue::ChargeRise, GetActorLocation());
		}
		ConsumeMovementInputVector();
	}
	if (BladeHold == EBladeHold::Plunging)
	{
		if (!bAir)
		{
			CancelBladeWindup();
			if (GetCharacterMovement()->IsMovingOnGround())
				CommitHeavy(CombatComponent->GetPlayerMove(TEXT("Plunge_Attack_End")));
		}
		else if (HoldSeconds > 4.f || (HoldSeconds >= .2f &&
			WindupMontage == CombatComponent->GetPlayerMove(TEXT("Plunge_Attack_Start")) &&
			!PlayWindup(TEXT("Plunge_Attack_Loop"))))
			CancelBladeWindup();
		return;
	}
	if (BladeHold == EBladeHold::Charging && HoldSeconds >= .57f)
	{
		if (!PlayWindup(TEXT("Charge_Attack_Loop"))) { ReleaseHeavy(); return; }
		BladeHold = EBladeHold::Ready;
		CombatComponent->SetPlayerChargeFX(true);
		if (IsLocallyControlled())
		{
			if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
				ChargeSound = Audio->PlayCue(EAesirAudioCue::ChargeReady, GetActorLocation());
		}
	}
	if (HoldSeconds >= 2.5f) ReleaseHeavy();
}

void AAesirPlayerCharacter::HandleHeavyAttackInput()
{
	CancelBladeWindup();
	CommitHeavy(nullptr);
}

void AAesirPlayerCharacter::CommitHeavy(UAnimMontage* Variant)
{
	if (IsGASDead())
		return;

	EndGuardCounterWindow();
	EvadeCounterTarget.Reset();
	if (bIsHitStunned || EvadeState != EAesirEvadeState::None)
	{
		BufferPlayerAction(EAesirBufferedPlayerAction::HeavyAttack);
		return;
	}

	ClearBufferedPlayerAction();
	StopActiveHitReactMontage(0.10f);
	ReleaseActiveGuard();
	
	if (CombatComponent)
	{
		AActor* AttackTarget = ResolveAttackAssistTarget();

		AttackAssistTarget = AttackTarget;
		AttackFacingAssistTimeRemaining =
			AttackFacingAssistDuration;
		
		UE_LOG(
			LogTemp,
			Log,
			TEXT("[STT] Attack target: %s"),
			*GetNameSafe(AttackTarget));

		if (!Variant || !CombatComponent->TryAttackVariant(EAesirAttackType::Heavy, Variant))
			CombatComponent->TryHeavyAttack();
		else if (IsLocallyControlled() && CombatComponent->IsPlayerMove(TEXT("Charge_Attack-To-Attack")))
		{
			if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
				Audio->PlayCue(EAesirAudioCue::ChargeRelease, GetActorLocation());
		}
	}
}

void AAesirPlayerCharacter::HandleGuardPressed()
{
	CancelBladeWindup();
	bGuardInputHeld = true;
	if (IsGASDead())
		return;

	if (bIsHitStunned || EvadeState != EAesirEvadeState::None)
	{
		BufferPlayerAction(EAesirBufferedPlayerAction::Guard);
		return;
	}

	if (CombatComponent && CombatComponent->IsAttacking())
	{
		if (!CombatComponent->CanCancelRecovery())
		{
			BufferPlayerAction(EAesirBufferedPlayerAction::Guard);
			return;
		}

		CombatComponent->CancelAttack(0.08f);
	}

	ClearBufferedPlayerAction();
	TryActivateGuardAbility();
}

void AAesirPlayerCharacter::HandleGuardReleased()
{
	bGuardInputHeld = false;
	if (BufferedPlayerAction == EAesirBufferedPlayerAction::Guard)
	{
		ClearBufferedPlayerAction();
	}
	ReleaseActiveGuard();
}

void AAesirPlayerCharacter::ReleaseActiveGuard()
{
	if (!AbilitySystemComponent ||
		!AbilitySystemComponent->HasMatchingGameplayTag(AesirGameplayTags::State_Blocking))
	{
		return;
	}

	const FGameplayTag ReleaseTag =
		FGameplayTag::RequestGameplayTag(FName(TEXT("Event.Player.Guard.Release")), false);
	if (ReleaseTag.IsValid())
	{
		UAbilitySystemBlueprintLibrary::SendGameplayEventToActor(this, ReleaseTag, FGameplayEventData());
	}
}

bool AAesirPlayerCharacter::TryActivateGuardAbility()
{
	LastEvadeInputTime = -1.0;
	const FGameplayTag GuardTag =
		FGameplayTag::RequestGameplayTag(FName(TEXT("Ability.Player.Guard")), false);
	if (!AbilitySystemComponent || !GuardTag.IsValid())
		return false;

	StopActiveHitReactMontage(0.08f);
	return AbilitySystemComponent->TryActivateAbilitiesByTag(FGameplayTagContainer(GuardTag));
}

void AAesirPlayerCharacter::BufferPlayerAction(EAesirBufferedPlayerAction Action)
{
	const UWorld* World = GetWorld();
	BufferedPlayerAction = Action;
	// Keep evasive transitions responsive without replaying old taps on recovery.
	const float Duration = IsEvading() || Action == EAesirBufferedPlayerAction::Evade
		? FMath::Min(ActionInputBufferDuration, .15f) : ActionInputBufferDuration;
	// A held guard request is canceled by HandleGuardReleased.
	BufferedPlayerActionExpireTime = World && Action != EAesirBufferedPlayerAction::Guard
		? World->GetTimeSeconds() + Duration
		: -1.0;

	// The blade opening can appear before hit stun ends. Keep an attack
	// entered on that cue until recovery without interrupting the reaction.
	if (World && bIsHitStunned &&
		(Action == EAesirBufferedPlayerAction::LightAttack || Action == EAesirBufferedPlayerAction::HeavyAttack))
	{
		const auto* Target = ResolveAttackAssistTarget();
		const auto* Poise = Target ? Target->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
		if (Poise && Poise->IsCounterWindowOpen())
		{
			const float Remaining = GetWorldTimerManager().GetTimerRemaining(HitStunTimerHandle);
			const float Grace = FMath::Clamp(Remaining + 0.08f, 0.f, 0.55f);
			BufferedPlayerActionExpireTime = World->GetTimeSeconds() + FMath::Max(ActionInputBufferDuration, Grace);
		}
	}

	if (CombatComponent &&
		(Action == EAesirBufferedPlayerAction::Evade || Action == EAesirBufferedPlayerAction::Guard))
	{
		CombatComponent->ClearBufferedAttack();
	}
}

void AAesirPlayerCharacter::ClearBufferedPlayerAction()
{
	BufferedPlayerAction = EAesirBufferedPlayerAction::None;
	BufferedPlayerActionExpireTime = -1.0;
}

bool AAesirPlayerCharacter::TryConsumeBufferedPlayerAction()
{
	if (BufferedPlayerAction == EAesirBufferedPlayerAction::None)
		return false;

	const UWorld* World = GetWorld();
	if (World && BufferedPlayerActionExpireTime >= 0.0 &&
		World->GetTimeSeconds() > BufferedPlayerActionExpireTime)
	{
		ClearBufferedPlayerAction();
		return false;
	}

	const EAesirBufferedPlayerAction Action = BufferedPlayerAction;
	ClearBufferedPlayerAction();

	switch (Action)
	{
	case EAesirBufferedPlayerAction::LightAttack:
		HandleLightAttackInput();
		return true;
	case EAesirBufferedPlayerAction::HeavyAttack:
		HandleHeavyAttackInput();
		return true;
	case EAesirBufferedPlayerAction::Evade:
		RequestEvade(BufferedEvadeDirection);
		return true;
	case EAesirBufferedPlayerAction::Guard:
		if (bGuardInputHeld)
		{
			HandleGuardPressed();
			return true;
		}
		return false;
	default:
		return false;
	}
}

void AAesirPlayerCharacter::HandleRecoveryCancelWindowOpened()
{
	if (!CombatComponent || !CombatComponent->CanCancelRecovery())
		return;

	if (BufferedPlayerAction == EAesirBufferedPlayerAction::Evade ||
		(BufferedPlayerAction == EAesirBufferedPlayerAction::Guard && bGuardInputHeld))
	{
		TryConsumeBufferedPlayerAction();
	}
}

void AAesirPlayerCharacter::HandleComboStepStarted(EAesirAttackType, int32 ComboIndex)
{
	BeginMeleeStep();
	bPowerWindowPlayed = false;
	if (CombatComponent && CombatComponent->IsPlayerMove(TEXT("Charge_Attack-To-Attack")))
	{
		ReleasePull = 1.f;
		KickBladeCamera(.34f);
	}
	if (ComboIndex > 0)
	{
		AttackAssistTarget = ResolveAttackAssistTarget();
		AttackFacingAssistTimeRemaining = AttackFacingAssistDuration;
	}
}

float AAesirPlayerCharacter::MeleeStepDistance(float Distance, float Facing, bool bOpening)
{
	if (Facing < .72f || Distance > (bOpening ? 275.f : 225.f)) return 0.f;
	return FMath::Clamp(Distance - 150.f, 0.f, bOpening ? 82.f : 40.f);
}

void AAesirPlayerCharacter::BeginMeleeStep()
{
	MeleeStepTarget.Reset();
	if (!TargetingComponent || !TargetingComponent->IsLockedOn() || !CombatComponent ||
		!GetCharacterMovement()->IsMovingOnGround() ||
		CombatComponent->IsPlayerMove(TEXT("Plunge_Attack_End")) ||
		CombatComponent->IsPlayerMove(TEXT("Charge_Attack-To-Attack"))) return;

	AActor* Boss = TargetingComponent->GetCurrentTarget();
	const auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
	if (!IsValid(Boss) || !Mode || Mode->GetMatchBoss() != Boss ||
		Mode->GetMatchResult() != EAesirMatchResult::None) return;
	const auto* Poise = Boss->FindComponentByClass<UAesirPoiseComponent>();
	const bool bOpening = Poise && Poise->IsCounterWindowOpen();
	const FVector Delta = Boss->GetActorLocation() - GetActorLocation();
	MeleeStepLength = MeleeStepDistance(Delta.Size2D(),
		FVector::DotProduct(GetActorForwardVector(), Delta.GetSafeNormal2D()), bOpening);
	if (MeleeStepLength <= 0.f) return;
	MeleeStepAge = 0.f;
	MeleeStepTarget = Boss;
}

void AAesirPlayerCharacter::UpdateMeleeStep(float DeltaSeconds)
{
	if (!MeleeStepTarget.IsValid() || DeltaSeconds <= 0.f) return;
	auto* Boss = Cast<AAesirEnemyCharacter>(MeleeStepTarget.Get());
	auto* Movement = GetCharacterMovement();
	EAesirAttackType Type;
	EAesirGuardInteraction Guard;
	// A step belongs to this windup only. It cannot resume on a return strike.
	if (!Boss || Boss->IsDead() || Boss->IsDodging() || IsGASDead() || bIsHitStunned ||
		IsEvading() || !Movement || !Movement->IsMovingOnGround() ||
		!TargetingComponent->IsLockedOn() || TargetingComponent->GetCurrentTarget() != Boss ||
		!CombatComponent->GetActiveTelegraph(Type, Guard) || CombatComponent->IsDamageWindowActive())
	{
		MeleeStepTarget.Reset();
		return;
	}

	const FVector Delta = Boss->GetActorLocation() - GetActorLocation();
	const FVector Direction = Delta.GetSafeNormal2D();
	if (Delta.Size2D() <= 150.f || FMath::Abs(Delta.Z) > 75.f ||
		FVector::DotProduct(Direction, GetActorForwardVector()) < .72 ||
		FVector::DotProduct(Direction, GetLastMovementInputVector()) < -.25)
	{
		MeleeStepTarget.Reset();
		return;
	}

	constexpr float Duration = .14f;
	const float Previous = FMath::SmoothStep(0.f, Duration, MeleeStepAge);
	MeleeStepAge += DeltaSeconds;
	const float Fraction = FMath::SmoothStep(0.f, Duration, MeleeStepAge) - Previous;
	const FVector Offset = Direction * FMath::Min<double>(Delta.Size2D() - 150., MeleeStepLength * Fraction);
	FFindFloorResult Floor;
	Movement->FindFloor(GetActorLocation() + Offset, Floor, false);
	if (!Floor.IsWalkableFloor() || Floor.FloorDist > 12.f)
	{
		MeleeStepTarget.Reset();
		return;
	}

	FHitResult Hit;
	AddActorWorldOffset(Offset, true, &Hit);
	if (Previous == 0.f)
		UE_LOG(LogTemp, Log, TEXT("PLAYER_MELEE_STEP distance=%.1f planned=%.1f"), Delta.Size2D(), MeleeStepLength);
	if (Hit.bBlockingHit || MeleeStepAge >= Duration) MeleeStepTarget.Reset();
}

AActor* AAesirPlayerCharacter::ResolveAttackAssistTarget() const
{
	if (!TargetingComponent)
		return nullptr;

	AActor* LockedTarget =
		TargetingComponent->GetCurrentTarget();

	if (IsValid(LockedTarget))
		return LockedTarget;

	AAesirEnemyCharacter* AssistTarget =
		TargetingComponent->FindBestTarget(
			AttackAssistRadius,
			AttackAssistMaxViewAngle);

	return AssistTarget;
}

void AAesirPlayerCharacter::UpdateAttackFacing(float DeltaSeconds)
{
	if (AttackFacingAssistTimeRemaining <= 0.0f)
	{
		AttackAssistTarget.Reset();
		return;
	}

	const bool bCannotAssistFacing =
		IsGASDead() ||
		bIsHitStunned ||
		EvadeState != EAesirEvadeState::None ||
		(TargetingComponent &&
			TargetingComponent->IsLockedOn());

	if (bCannotAssistFacing)
	{
		AttackFacingAssistTimeRemaining = 0.0f;
		AttackAssistTarget.Reset();
		return;
	}

	FVector FacingDirection = FVector::ZeroVector;

	if (AttackAssistTarget.IsValid())
	{
		FacingDirection =
			AttackAssistTarget->GetActorLocation() -
			GetActorLocation();
	}
	else if (const AController* OwnerController = GetController())
		FacingDirection =
			OwnerController->GetControlRotation().Vector();

	FacingDirection.Z = 0.0f;

	if (!FacingDirection.Normalize())
	{
		AttackFacingAssistTimeRemaining = 0.0f;
		AttackAssistTarget.Reset();
		return;
	}
	
	const FRotator DesiredFacing =
		FacingDirection.Rotation();

	const FRotator DesiredActorRotation(
		0.0f,
		DesiredFacing.Yaw,
		0.0f);

	const FRotator NewFacing =
		FMath::RInterpConstantTo(
			GetActorRotation(),
			DesiredActorRotation,
			DeltaSeconds,
			AttackFacingRotationSpeed);

	SetActorRotation(NewFacing);

	AttackFacingAssistTimeRemaining =
		FMath::Max(
			0.0f,
			AttackFacingAssistTimeRemaining - DeltaSeconds);

	if (AttackFacingAssistTimeRemaining <= 0.0f)
		AttackAssistTarget.Reset();
}

void AAesirPlayerCharacter::HandleLockOnInput()
{
	if (bIsHitStunned ||
		IsGASDead() || IsCameraGuideActive())
		return;
	
	if (TargetingComponent)
	{
		TargetingComponent->ToggleLockOn();
		UpdateFacingMode();

		if (CombatStateComponent &&
			(CombatStateComponent->IsInCombatState(EAesirCombatState::Idle) ||
			 CombatStateComponent->IsInCombatState(EAesirCombatState::Combat)))
		{
			RestoreDefaultCombatState();
		}
	}
}

void AAesirPlayerCharacter::TryLinkEvadeRecovery()
{
	const bool bLight = BufferedPlayerAction == EAesirBufferedPlayerAction::LightAttack;
	if (!ActiveEvadeMontage || bIsHitStunned || IsGASDead() || !GetWorld()) return;
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bAttack = (bLight || BufferedPlayerAction == EAesirBufferedPlayerAction::HeavyAttack) &&
		BufferedPlayerActionExpireTime >= Now;
	const bool bMove = !DesiredMoveWorldDirection.IsNearlyZero();
	if (!bAttack && !bGuardInputHeld && !bMove) return;
	UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	UAnimMontage* Evade = ActiveEvadeMontage;
	if (!Anim) return;

	if (bAttack && bLight && HasEvadeCounterWindow())
	{
		// A perfect dodge can still counter during the protected part of the move.
		if (Now < EvadeCounterDeadline - EvadeCounterDuration + 0.14f) return;
	}
	else
	{
		// Match the actual roll, including its natural blend out. A fresh input can
		// replace the get-up only after protection ends and most travel has finished.
		if (!HealthComponent || HealthComponent->IsInvulnerable() || !GetCharacterMovement()->IsMovingOnGround()) return;
		const auto* Instance = Anim->GetMontageInstanceForID(EvadeInstanceId);
		if (!Instance || !Instance->IsPlaying() || Instance->Montage != Evade ||
			(Anim->GetCurrentActiveMontage() && Anim->GetCurrentActiveMontage() != Evade)) return;
		const float Rate = Instance->GetPlayRate() * Evade->RateScale;
		const float Position = Instance->GetPosition();
		const float Length = Evade->GetPlayLength();
		if (Rate <= 0.f || Length <= 0.f || Position < .70f * Length) return;
		const float Remaining = (Length - Position) / Rate;
		float LinkTime = (bAttack || bGuardInputHeld) ? .15f : .08f;
		if (bAttack && TargetingComponent)
		{
			const AActor* Target = TargetingComponent->GetCurrentTarget();
			const auto* Poise = IsValid(Target) ? Target->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
			if (Poise && Poise->IsCounterWindowOpen()) LinkTime = .20f;
		}
		if (Remaining > LinkTime) return;
		UE_LOG(LogTemp, Verbose, TEXT("PLAYER_EVADE_LINK attack=%d guard=%d remaining=%.3f"), bAttack, bGuardInputHeld, Remaining);
	}

	Anim->Montage_Stop(0.08f, Evade);
	HandleEvadeMontageEnded(Evade, false);
}

void AAesirPlayerCharacter::HandleEvadeInput()
{
	// Shift is the evade action itself. Only a second press can promote a dash.
	RequestEvade(DetermineEvadeDirection());
}

bool AAesirPlayerCharacter::CanChainRoll() const
{
	return LastEvadeInputTime >= 0.0 && GetWorld() &&
		GetWorld()->GetTimeSeconds() - LastEvadeInputTime <= RollDoubleTapWindow;
}

void AAesirPlayerCharacter::RequestEvade(EAesirEvadeDirection Direction)
{
	const UCharacterMovementComponent* Movement = GetCharacterMovement();
	if (IsGASDead() || (Movement && Movement->IsFalling()))
		return;

	UWorld* World = GetWorld();
	if (!World || EvadeState == EAesirEvadeState::Rolling)
		return;
	const bool bRoll = CanChainRoll();
	if (IsEvading() && !bRoll) return;

	CancelBladeWindup();

	EndGuardCounterWindow();
	const bool bAttacking = CombatComponent && CombatComponent->IsAttacking();
	if (bIsHitStunned || (bAttacking && !CombatComponent->CanCancelRecovery()))
	{
		BufferedEvadeDirection = Direction;
		BufferPlayerAction(EAesirBufferedPlayerAction::Evade);
		return;
	}

	if (bAttacking)
	{
		CombatComponent->CancelAttack(0.08f);
	}

	ClearBufferedPlayerAction();
	StopActiveHitReactMontage(0.08f);
	ReleaseActiveGuard();

	if (TryPlayEvadeMontage(bRoll ? RollMontages : DashMontages, Direction,
		bRoll ? EAesirEvadeState::Rolling : EAesirEvadeState::Dashing))
	{
		ActiveEvadeDirection = Direction;
		LastEvadeInputTime = bRoll ? -1.0 : World->GetTimeSeconds();
	}
}

EAesirEvadeDirection AAesirPlayerCharacter::DetermineEvadeDirection() const
{
	const bool bCharging = BladeHold == EBladeHold::Charging || BladeHold == EBladeHold::Ready;
	FVector InputDirection = bCharging ? DesiredMoveWorldDirection : GetPendingMovementInputVector();
	if (!bCharging && InputDirection.IsNearlyZero())
	{
		InputDirection = GetLastMovementInputVector();
	}

	// Started can arrive before Move's Triggered callback on the same frame.
	// Read the evaluated movement action before cancelling the planted stance.
	if (MoveAction)
	{
		const auto* PC = Cast<APlayerController>(GetController());
		const auto* Input = PC ? Cast<UEnhancedPlayerInput>(PC->PlayerInput) : nullptr;
		if (Input)
		{
			const FVector2D Axes = Input->GetActionValue(MoveAction).Get<FVector2D>();
			const FRotator Yaw(0.f, PC->GetControlRotation().Yaw, 0.f);
			InputDirection = Yaw.RotateVector(FVector(Axes.Y, Axes.X, 0.f));
		}
	}
	InputDirection.Z = 0.0f;

	if (InputDirection.IsNearlyZero())
		return CanChainRoll() ? ActiveEvadeDirection : EAesirEvadeDirection::Backward;

	FVector BasisForward = GetActorForwardVector();
	FVector BasisRight = GetActorRightVector();

	TryGetLockOnMovementBasis(
		BasisForward,
		BasisRight);

	const FVector NormalizedInput =
		InputDirection.GetSafeNormal();

	const float ForwardAmount =
		FVector::DotProduct(NormalizedInput, BasisForward);

	const float RightAmount =
		FVector::DotProduct(NormalizedInput, BasisRight);

	const float AngleDegrees = FMath::RadiansToDegrees(
		FMath::Atan2(RightAmount, ForwardAmount));

	const int32 DirectionIndex =
		(FMath::RoundToInt(AngleDegrees / 45.0f) + 8) % 8;

	return static_cast<EAesirEvadeDirection>(DirectionIndex);
}

void AAesirPlayerCharacter::AlignEvadeRootMotion(UAnimMontage* Montage, EAesirEvadeDirection Direction)
{
	// The pack only has six dashes and five rolls. Rotate a neighbouring
	// clip's travel into the requested octant, preserving its speed and lift.
	auto& AdjustMotion = GetCharacterMovement()->ProcessRootMotionPostConvertToWorld;
	if (AdjustMotion.IsBoundToObject(this)) AdjustMotion.Unbind();
	if (!Montage || AdjustMotion.IsBound() || !Montage->HasRootMotion()) return;

	const FTransform Travel = Montage->ExtractRootMotionFromTrackRange(0.f, Montage->GetPlayLength(), FAnimExtractContext());
	const FVector Authored = GetMesh()->ConvertLocalRootMotionToWorld(Travel).GetTranslation();
	if (Authored.SizeSquared2D() < 1.) return;

	FVector Forward = GetActorForwardVector();
	FVector Right = GetActorRightVector();
	TryGetLockOnMovementBasis(Forward, Right);
	const double Heading = Forward.Rotation().Yaw + 45.0 * static_cast<int32>(Direction);
	const double DeltaYaw = FRotator::NormalizeAxis(Heading - Authored.Rotation().Yaw);
	if (FMath::Abs(DeltaYaw) < 1.) return;

	const FQuat Correction(FVector::UpVector, FMath::DegreesToRadians(DeltaYaw));
	AdjustMotion.BindWeakLambda(this, [Correction](const FTransform& Motion, UCharacterMovementComponent*, float)
	{
		FTransform Result = Motion;
		Result.SetTranslation(Correction.RotateVector(Motion.GetTranslation()));
		return Result;
	});
}

bool AAesirPlayerCharacter::TryPlayEvadeMontage(const TMap<EAesirEvadeDirection, TObjectPtr<UAnimMontage>>& MontageMap,
	EAesirEvadeDirection Direction, EAesirEvadeState NewState)
{
	UAnimInstance* AnimInstance =
		GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (!AnimInstance)
		return false;

	const TObjectPtr<UAnimMontage>* FoundMontage =
		MontageMap.Find(Direction);

	if (!FoundMontage || !IsValid(FoundMontage->Get()))
	{
		using EDirection = EAesirEvadeDirection;
		// Each row follows EAesirEvadeDirection order, starting with Forward.
		static const TArray<EDirection, TInlineAllocator<4>> FallbackDirections[] =
		{
			{EDirection::ForwardLeft, EDirection::ForwardRight, EDirection::Left, EDirection::Right},
			{EDirection::Forward, EDirection::Right, EDirection::ForwardLeft},
			{EDirection::ForwardRight, EDirection::BackwardRight},
			{EDirection::Backward, EDirection::Right, EDirection::BackwardLeft},
			{EDirection::BackwardLeft, EDirection::BackwardRight, EDirection::Left, EDirection::Right},
			{EDirection::Backward, EDirection::Left, EDirection::BackwardRight},
			{EDirection::ForwardLeft, EDirection::BackwardLeft},
			{EDirection::Forward, EDirection::Left, EDirection::ForwardRight}
		};

		for (EDirection Fallback : FallbackDirections[static_cast<int32>(Direction)])
		{
			FoundMontage = MontageMap.Find(Fallback);
			if (FoundMontage && IsValid(FoundMontage->Get()))
				break;
		}
	}

	if (!FoundMontage || !IsValid(FoundMontage->Get()))
		return false;

	UAnimMontage* Montage = FoundMontage->Get();

	EvadeCounterTarget.Reset();
	if (ActiveEvadeMontage || FallbackEvadeDeadline >= 0.0)
	{
		SetDamageInvulnerable(false);
		FallbackEvadeDeadline = -1.0;
	}
	PerfectEvadeDeadline = -1.0;
	ActiveEvadeMontage = Montage;
	EvadeState = NewState;
	
	float RootMotionScale = 1.0f;
	float PlayRate = 1.0f;

	if (NewState == EAesirEvadeState::Dashing)
	{
		RootMotionScale = DashRootMotionTranslationScale;
		PlayRate = DashPlayRate;
	}
	else if (NewState == EAesirEvadeState::Rolling)
	{
		RootMotionScale = RollRootMotionTranslationScale;
		PlayRate = RollPlayRate;
	}

	SetAnimRootMotionTranslationScale(RootMotionScale);

	const float MontageDuration =
		AnimInstance->Montage_Play(Montage, PlayRate);

	if (MontageDuration <= 0.0f)
	{
		HandleEvadeMontageEnded(Montage, true);
		return false;
	}

	AlignEvadeRootMotion(Montage, Direction);
	if (IsLocallyControlled())
	{
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
		{
			Audio->PlayCue(NewState == EAesirEvadeState::Rolling ?
				EAesirAudioCue::EvadeRoll : EAesirAudioCue::EvadeDash, GetActorLocation());
		}
	}
	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->SetLooseGameplayTagCount(
			AesirGameplayTags::State_Dodging,
			1);
	}

	const auto* Instance = AnimInstance->GetActiveInstanceForMontage(Montage);
	EvadeInstanceId = Instance ? Instance->GetInstanceID() : INDEX_NONE;

	// The Greystone dash and roll assets ship without montage notify windows.
	// Authored windows, if present, still own their timing.
	if (Montage->Notifies.IsEmpty())
	{
		SetDamageInvulnerable(true);
		const double Start = GetWorld()->GetTimeSeconds();
		PerfectEvadeDeadline = Start + PerfectEvadeDuration;
		FallbackEvadeDeadline = Start + (NewState == EAesirEvadeState::Rolling ? 0.34 : 0.24);
		UE_LOG(LogTemp, Display, TEXT("PLAYER_EVADE_WINDOW montage=%s duration=%.2f"),
			*GetNameSafe(Montage), FallbackEvadeDeadline - Start);
	}

	GetCharacterMovement()->StopMovementImmediately();

	if (CombatStateComponent)
	{
		CombatStateComponent->SetCombatState(
			EAesirCombatState::Evading);
	}

	return true;
}

bool AAesirPlayerCharacter::TryGetLockOnMovementBasis(FVector& OutForwardDirection, FVector& OutRightDirection) const
{
	if (!TargetingComponent ||
		!TargetingComponent->IsLockedOn())
		return false;

	const AActor* Target =
		TargetingComponent->GetCurrentTarget();

	if (!IsValid(Target))
		return false;

	FVector ForwardDirection =
		Target->GetActorLocation() - GetActorLocation();

	ForwardDirection.Z = 0.0f;

	if (!ForwardDirection.Normalize())
		return false;

	OutForwardDirection = ForwardDirection;
	OutRightDirection = FVector::CrossProduct(
		FVector::UpVector,
		ForwardDirection).GetSafeNormal();

	return true;
}

UAnimMontage* AAesirPlayerCharacter::ResolveHitReactMontage(
	const FVector& HitLocation, const AActor* DamageCauser) const
{
	const FVector SourceLocation = DamageCauser ? DamageCauser->GetActorLocation() : HitLocation;
	const FVector HitDirection = (SourceLocation - GetActorLocation()).GetSafeNormal2D();
	UAnimMontage* Montage = HitReactFrontMontage;
	if (!HitDirection.IsNearlyZero())
	{
		const double ForwardDot = FVector::DotProduct(HitDirection, GetActorForwardVector().GetSafeNormal2D());
		const double RightDot = FVector::DotProduct(HitDirection, GetActorRightVector().GetSafeNormal2D());
		if (ForwardDot <= -0.5f)
		{
			Montage = HitReactBackMontage;
		}
		else if (ForwardDot < 0.5f)
		{
			Montage = RightDot >= 0.0f ? HitReactRightMontage.Get() : HitReactLeftMontage.Get();
		}
	}

	if (Montage)
		return Montage;

	for (UAnimMontage* Fallback : {HitReactFrontMontage.Get(), HitReactBackMontage.Get(),
		HitReactLeftMontage.Get(), HitReactRightMontage.Get()})
	{
		if (Fallback)
			return Fallback;
	}
	return nullptr;
}

void AAesirPlayerCharacter::StopActiveHitReactMontage(float BlendOutTime)
{
	if (ActiveHitReactMontage)
	{
		UAnimInstance* AnimInstance = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
		if (AnimInstance && AnimInstance->Montage_IsPlaying(ActiveHitReactMontage))
		{
			AnimInstance->Montage_Stop(BlendOutTime, ActiveHitReactMontage);
		}
		ActiveHitReactMontage = nullptr;
	}
}

void AAesirPlayerCharacter::HandleHitReceived(FVector HitLocation, AActor* DamageCauser, bool bFatalHit)
{
	CancelBladeWindup();
	EndGuardCounterWindow();
	EvadeCounterTarget.Reset();
	LastEvadeInputTime = -1.0;
	if (bFatalHit)
		return;

	ClearBufferedPlayerAction();
	if (CombatComponent)
		CombatComponent->CancelAttack(0.06f);

	UAnimInstance* AnimInstance = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (UAnimMontage* EvadeMontage = ActiveEvadeMontage)
	{
		if (AnimInstance)
		{
			AnimInstance->Montage_Stop(0.08f, EvadeMontage);
		}
		HandleEvadeMontageEnded(EvadeMontage, true);
	}

	bIsHitStunned = true;

	if (CombatStateComponent)
	{
		CombatStateComponent->SetCombatState(
			EAesirCombatState::HitReact);
	}
	
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->DisableMovement();
	StopJumping();
	
	FTimerManager& Timers = GetWorldTimerManager();
	Timers.ClearTimer(HitStunTimerHandle);
	Timers.SetTimer(
		HitStunTimerHandle,
		this,
		&AAesirPlayerCharacter::EndHitStun,
		HitStunDuration,
		false);

	const FGameplayTag GuardBrokenTag =
		FGameplayTag::RequestGameplayTag(FName(TEXT("state.guard_broken")), false);
	if (AbilitySystemComponent && GuardBrokenTag.IsValid() &&
		AbilitySystemComponent->HasMatchingGameplayTag(GuardBrokenTag))
	{
		return;
	}

	UAnimMontage* HitReactMontage = ResolveHitReactMontage(HitLocation, DamageCauser);
	const UAesirCombatComponent* SourceCombat = IsValid(DamageCauser)
		? DamageCauser->FindComponentByClass<UAesirCombatComponent>() : nullptr;
	const bool bHeavyImpact = SourceCombat && (SourceCombat->GetCurrentAttackType() == EAesirAttackType::Heavy ||
		SourceCombat->GetCurrentAttackType() == EAesirAttackType::UnblockableArea);
	const float ReactionRate = HitReactMontagePlayRate * (bHeavyImpact ? 0.85f : 1.0f);
	if (AnimInstance && HitReactMontage &&
		AnimInstance->Montage_Play(HitReactMontage, ReactionRate) > 0.0f)
	{
		ActiveHitReactMontage = HitReactMontage;
	}
}

void AAesirPlayerCharacter::HandleEvadeNotifyBegin(FName NotifyName,
	const FBranchingPointNotifyPayload& BranchingPointPayload)
{
	if (NotifyName != InvulnerabilityWindowName ||
	   Cast<UAnimMontage>(BranchingPointPayload.SequenceAsset) !=
		   ActiveEvadeMontage)
		return;

	FallbackEvadeDeadline = -1.0;
	SetDamageInvulnerable(true);
	if (!EvadeCounterTarget.IsValid())
		PerfectEvadeDeadline = GetWorld()->GetTimeSeconds() + PerfectEvadeDuration;
}

void AAesirPlayerCharacter::HandleEvadeNotifyEnd(FName NotifyName,
	const FBranchingPointNotifyPayload& BranchingPointPayload)
{
	if (NotifyName != InvulnerabilityWindowName ||
	   Cast<UAnimMontage>(BranchingPointPayload.SequenceAsset) !=
		   ActiveEvadeMontage)
		return;

	FallbackEvadeDeadline = -1.0;
	PerfectEvadeDeadline = -1.0;
	SetDamageInvulnerable(false);
}

void AAesirPlayerCharacter::HandleEvadeMontageEnded(UAnimMontage* Montage, bool bInterrupted)
{
	if (Montage != ActiveEvadeMontage)
		return;
	
	FallbackEvadeDeadline = -1.0;
	PerfectEvadeDeadline = -1.0;
	SetDamageInvulnerable(false);
	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->SetLooseGameplayTagCount(
			AesirGameplayTags::State_Dodging,
			0);
	}
	
	AlignEvadeRootMotion(nullptr, ActiveEvadeDirection);
	SetAnimRootMotionTranslationScale(1.0f);
	ActiveEvadeMontage = nullptr;
	EvadeState = EAesirEvadeState::None;

	if (CombatStateComponent &&
		CombatStateComponent->IsInCombatState(EAesirCombatState::Evading))
	{
		RestoreDefaultCombatState();
	}

	if (bInterrupted)
	{
		EvadeCounterTarget.Reset();
		LastEvadeInputTime = -1.0;
	}
	else if (!IsGASDead() && !bIsHitStunned && !TryConsumeBufferedPlayerAction() && bGuardInputHeld)
	{
		TryActivateGuardAbility();
	}
}

void AAesirPlayerCharacter::HandleAttackStateChanged(bool bIsAttacking)
{
	if (!bIsAttacking) MeleeStepTarget.Reset();
	else LastEvadeInputTime = -1.0;
	if (!CombatStateComponent)
		return;

	if (bIsAttacking)
	{
		CombatStateComponent->SetCombatState(
			EAesirCombatState::Attacking);
		return;
	}

	if (CombatStateComponent->IsInCombatState(
		EAesirCombatState::Attacking))
	{
		RestoreDefaultCombatState();
	}
}

void AAesirPlayerCharacter::HandlePlayerDeath(AController* InstigatedBy, AActor* DamageCauser)
{
	if (IsLocallyControlled())
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
			Audio->PlayCue(EAesirAudioCue::PlayerFall, GetActorLocation());
	CancelBladeWindup();
	StopActiveHitReactMontage(0.05f);
	ClearBufferedPlayerAction();
	bGuardInputHeld = false;

	GetWorldTimerManager().ClearTimer(HitStunTimerHandle);
	GetWorldTimerManager().ClearTimer(
		PerfectGuardWindowTimerHandle);
	GetWorldTimerManager().ClearTimer(
		GuardCounterWindowTimerHandle);
	bIsHitStunned = false;

	if (CombatComponent)
		CombatComponent->CancelAttack();

	FallbackEvadeDeadline = -1.0;
	PerfectEvadeDeadline = -1.0;
	SetDamageInvulnerable(false);
	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->SetLooseGameplayTagCount(
			AesirGameplayTags::State_Dodging,
			0);
	}
	EndPerfectGuardWindow();
	EndGuardCounterWindow();
	EvadeCounterTarget.Reset();

	if (TargetingComponent)
		TargetingComponent->ClearTarget();

	AttackAssistTarget.Reset();
	AttackFacingAssistTimeRemaining = 0.0f;
	LastEvadeInputTime = -1.0;

	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->DisableMovement();
	StopJumping();

	if (CombatStateComponent)
		CombatStateComponent->SetCombatState(
			EAesirCombatState::Dead);
	
	AlignEvadeRootMotion(nullptr, ActiveEvadeDirection);
	SetAnimRootMotionTranslationScale(1.0f);
	ActiveEvadeMontage = nullptr;
	EvadeState = EAesirEvadeState::None;

	if (UWorld* World = GetWorld())
	{
		if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			Feedback->ClearActorHitStop(this);
		}
	}

	UGameplayStatics::SetGlobalTimeDilation(
		this,
		DeathWorldTimeDilation);
		
	if (DeathMontage)
	{
		if (UAnimInstance* AnimInstance =
			GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
		{
			AnimInstance->Montage_Play(
				DeathMontage,
				DeathMontagePlayRate);
		}
	}
}

void AAesirPlayerCharacter::RestoreDefaultCombatState()
{
	if (!CombatStateComponent ||
		IsGASDead())
	{
		return;
	}

	const bool bLockedOn =
		TargetingComponent && TargetingComponent->IsLockedOn();

	CombatStateComponent->SetCombatState(
		bLockedOn
			? EAesirCombatState::Combat
			: EAesirCombatState::Idle);
}

void AAesirPlayerCharacter::EndHitStun()
{
	bIsHitStunned = false;

	if (!IsGASDead())
	{
		GetCharacterMovement()->SetMovementMode(MOVE_Walking);

		if (CombatStateComponent &&
			CombatStateComponent->IsInCombatState(EAesirCombatState::HitReact))
		{
			RestoreDefaultCombatState();
		}

		if (!TryConsumeBufferedPlayerAction() && bGuardInputHeld)
		{
			TryActivateGuardAbility();
		}
	}
}

void AAesirPlayerCharacter::DoLightAttack()
{
	HandleLightAttackInput();
}

void AAesirPlayerCharacter::DoHeavyAttack()
{
	HandleHeavyAttackInput();
}

void AAesirPlayerCharacter::DoEvade()
{
	HandleEvadeInput();
}
