#include "Characters/Player/AesirPlayerCharacter.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/AudioComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"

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

		BeginAttackAssist(AttackTarget);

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
		BeginAttackAssist(ResolveAttackAssistTarget());

		if (!Variant || !CombatComponent->TryAttackVariant(EAesirAttackType::Heavy, Variant))
			CombatComponent->TryHeavyAttack();
		else if (IsLocallyControlled() && CombatComponent->IsPlayerMove(TEXT("Charge_Attack-To-Attack")))
		{
			if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
				Audio->PlayCue(EAesirAudioCue::ChargeRelease, GetActorLocation());
		}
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

void AAesirPlayerCharacter::BeginAttackAssist(AActor* AttackTarget)
{
	AttackAssistTarget = AttackTarget;
	AttackFacingAssistTimeRemaining = AttackFacingAssistDuration;
	UE_LOG(LogTemp, Log, TEXT("[STT] Attack target: %s"), *GetNameSafe(AttackTarget));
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
