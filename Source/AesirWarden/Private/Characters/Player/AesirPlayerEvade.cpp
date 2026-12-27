#include "Characters/Player/AesirPlayerCharacter.h"

#include "Abilities/AesirAbilitySystemComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatStateComponent.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "EnhancedPlayerInput.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "Tags/AesirGameplayTags.h"

namespace
{
	const FName InvulnerabilityWindowName(
		TEXT("InvulnerabilityWindow"));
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
