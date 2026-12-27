// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Characters/Player/AesirPlayerCharacter.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Camera/CameraTypes.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace
{
	FSoftObjectPath AirClipPath(const FString& Clip)
	{
		const FString Name = TEXT("AS_SSH_Jump_In-") + Clip;
		return FSoftObjectPath(TEXT("/Game/Aesir/Animations/Player/Locomotion/Airborne/") + Name + TEXT(".") + Name);
	}

	const FName JumpStartPhase(TEXT("Start"));
	const FName JumpLoopPhase(TEXT("Loop"));
	const FName JumpLandPhase(TEXT("Land"));

	// Brief floor-contact losses on uneven stairs can play a landing montage every few frames.
	bool ShouldSoundLanding(double PeakZ, double FloorZ, float MaxStepHeight)
	{
		return PeakZ - FloorZ > MaxStepHeight;
	}

	FString JumpDirection(const FVector& Velocity)
	{
		if (Velocity.SizeSquared2D() < FMath::Square(65.f)) return TEXT("Place");
		if (Velocity.X > FMath::Abs(Velocity.Y) * .7f) return TEXT("Move_F");
		if (Velocity.X < -FMath::Abs(Velocity.Y) * 2.4f) return TEXT("Move_B");
		if (Velocity.X < -FMath::Abs(Velocity.Y) * .41f) return Velocity.Y > 0 ? TEXT("Move_BR") : TEXT("Move_BL");
		return Velocity.Y > 0 ? TEXT("Move_R") : TEXT("Move_L");
	}
}

void AAesirPlayerCharacter::PreloadAirAnimations()
{
	if (GetNetMode() == NM_DedicatedServer || AirClips) return;

	// Any step down can enter the falling loop, even without a jump input.
	TArray<FSoftObjectPath> Paths;
	for (const TCHAR* Direction : {TEXT("Move_F"), TEXT("Move_B"), TEXT("Move_BL"), TEXT("Move_BR"),
		TEXT("Move_L"), TEXT("Move_R"), TEXT("Place")})
	{
		for (FName Phase : {JumpStartPhase, JumpLoopPhase, JumpLandPhase})
			Paths.Add(AirClipPath(FString(Direction) + TEXT("_") + Phase.ToString()));
	}
	AirClips = UAssetManager::GetStreamableManager().RequestAsyncLoad(MoveTemp(Paths));
}

void AAesirPlayerCharacter::PlayAirPhase(FName Phase)
{
	UAnimInstance* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	const UAnimMontage* Opener = CombatComponent ? CombatComponent->GetAttackOpener(EAesirAttackType::Light) : nullptr;
	if (!Anim || !Opener || Opener->SlotAnimTracks.IsEmpty()) return;
	if (const auto* Other = Anim->GetCurrentActiveMontage(); Other && Other != AirMontage) return;

	// End the old phase even when a landing clip is missing. Leaving the loop
	// active under the landing makes it reappear after the landing blends out.
	if (AirMontage)
	{
		Anim->Montage_Stop(Phase == JumpLandPhase ? .055f : .085f, AirMontage);
		AirMontage = nullptr;
	}

	const FString Clip = AirDirection + TEXT("_") + Phase.ToString();
	const FName Key(*Clip);
	if (!AirAnimations.Contains(Key))
	{
		// Never force the async loader to drain on the movement frame.
		// If streaming is unfinished, preserve locomotion and retry on the next phase.
		UAnimSequence* Seq = Cast<UAnimSequence>(AirClipPath(Clip).ResolveObject());
		if (!Seq || Seq->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad)) return;
		UAnimMontage* Move = nullptr;
		if (Seq->GetSkeleton() == Opener->GetSkeleton())
		{
			Move = UAnimMontage::CreateSlotAnimationAsDynamicMontage(Seq, Opener->SlotAnimTracks[0].SlotName,
				Phase == JumpLandPhase ? .055f : .085f, .13f, 1.f, Phase == JumpLoopPhase ? 32 : 1);
		}
		AirAnimations.Add(Key, Move);
	}
	UAnimMontage* Move = AirAnimations.FindRef(Key);
	if (!Move) return;
	const float Rate = Phase == JumpLandPhase ? 1.35f : 1.f;
	if (Anim->Montage_Play(Move, Rate) <= 0.f) return;
	// Only the character movement component determines the ballistic trajectory.
	if (auto* Instance = Anim->GetActiveInstanceForMontage(Move)) Instance->PushDisableRootMotion();
	AirMontage = Move;
	const bool bLanding = Phase == JumpLandPhase &&
		ShouldSoundLanding(AirPeakZ, GetActorLocation().Z, GetCharacterMovement()->MaxStepHeight);
	if ((Phase == JumpStartPhase || bLanding) && IsLocallyControlled())
	{
		if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
			Audio->PlayCue(Phase == JumpStartPhase ? EAesirAudioCue::JumpStart : EAesirAudioCue::JumpLand,
				GetActorLocation());
	}
	UE_LOG(LogTemp, Log, TEXT("PLAYER_AIR clip=%s vz=%.1f"), *Clip, GetVelocity().Z);
}

void AAesirPlayerCharacter::TickFootsteps(float DeltaSeconds)
{
	const auto* Movement = GetCharacterMovement();
	const float Speed = GetVelocity().Size2D();
	if (!IsLocallyControlled() || !Movement || !Movement->IsMovingOnGround() || Speed < 50.f ||
		IsGASDead() || IsEvading() || AirMontage || bIsHitStunned || ActiveHitReactMontage ||
		BladeHold != EBladeHold::None || (CombatComponent && CombatComponent->IsAttacking()))
	{
		StepProgress = 0.f;
		return;
	}

	// Use a speed-dependent stride across locomotion blends.
	const float Stride = FMath::GetMappedRangeValueClamped(FVector2f(100.f, 550.f), FVector2f(62.f, 154.f), Speed);
	StepProgress += DeltaSeconds * Speed / Stride;
	if (StepProgress < 1.f) return;
	StepProgress = FMath::Frac(StepProgress);

	// Use the movement floor rather than tracing or assigning one material to the entire bridge.
	const FHitResult& Floor = Movement->CurrentFloor.HitResult;
	const auto* Surface = Cast<UStaticMeshComponent>(Floor.GetComponent());
	const FString MeshName = Surface ? GetNameSafe(Surface->GetStaticMesh()) : FString();
	const bool bWood = MeshName.Contains(TEXT("Wood")) || MeshName.Contains(TEXT("Plank"));
	if (auto* Audio = GetWorld()->GetSubsystem<UAesirEncounterAudioSubsystem>())
		Audio->PlayFootstep(Floor.bBlockingHit ? FVector(Floor.ImpactPoint) : GetActorLocation(), bWood);
}

void AAesirPlayerCharacter::TickAirAnimation(float DeltaSeconds)
{
	const auto* Movement = GetCharacterMovement();
	const bool bAir = Movement && Movement->IsFalling();
	if (!bAir && TimeInAir <= 0.f && !AirMontage) return;
	auto* Anim = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (AirMontage && (!Anim || !Anim->Montage_IsActive(AirMontage))) AirMontage = nullptr;
	const bool bCanPose = Anim && Movement && (bAir || Movement->IsMovingOnGround()) && !IsGASDead() &&
		!bIsHitStunned && !ActiveHitReactMontage && EvadeState == EAesirEvadeState::None &&
		BladeHold == EBladeHold::None && CombatComponent && !CombatComponent->IsAttacking();
	if (!bCanPose)
	{
		if (AirMontage) Anim->Montage_Stop(.07f, AirMontage);
		AirMontage = nullptr;
		TimeInAir = 0.f;
		return;
	}
	if (bAir)
	{
		const double Height = GetActorLocation().Z;
		AirPeakZ = TimeInAir <= 0.f ? Height : FMath::Max(AirPeakZ, Height);
		if (TimeInAir <= 0.f)
		{
			AirDirection = JumpDirection(GetActorTransform().InverseTransformVectorNoScale(GetVelocity()));
			bAirDescending = false;
			if (GetVelocity().Z > 0.f) PlayAirPhase(JumpStartPhase);
		}
		TimeInAir += DeltaSeconds;
		// Ignore tiny ledge and stair transitions. A walk-off goes straight to the fall.
		if (!bAirDescending && GetVelocity().Z <= 0.f && TimeInAir >= .075f)
		{
			bAirDescending = true;
			PlayAirPhase(JumpLoopPhase);
		}
	}
	else if (TimeInAir > 0.f)
	{
		if (TimeInAir >= .12f) PlayAirPhase(JumpLandPhase);
		else if (AirMontage) Anim->Montage_Stop(.09f, AirMontage);
		TimeInAir = 0.f;
	}
	else if (AirMontage && GetVelocity().SizeSquared2D() > FMath::Square(85.f) &&
		Anim->Montage_GetPosition(AirMontage) > .19f)
	{
		Anim->Montage_Stop(.12f, AirMontage);
		AirMontage = nullptr;
	}
}

void AAesirPlayerCharacter::KickBladeCamera(float Strength)
{
	auto* PC = Cast<APlayerController>(GetController());
	if (!PC || !PC->IsLocalController() || PC->GetViewTarget() != this || IsCameraGuideActive() || IsGASDead()) return;
	static const auto* Shake = IConsoleManager::Get().FindConsoleVariable(TEXT("aesir.Combat.ImpactShake"));
	const float Scale = Shake ? FMath::Clamp(Shake->GetFloat(), 0.f, 2.f) : 1.f;
	if (Scale > 0.f) PC->ClientStartCameraShake(UAesirHeavyHitCameraShake::StaticClass(), Strength * Scale);
}

void AAesirPlayerCharacter::ReactToBossShock(const FVector& Origin, float Power)
{
	const auto* PC = Cast<APlayerController>(GetController());
	if (!PC || !PC->IsLocalController() || PC->GetViewTarget() != this || IsCameraGuideActive() || IsGASDead()) return;
	const float Distance = FVector::Distance(Origin, GetActorLocation());
	const float Pulse = Power * (1.f - FMath::SmoothStep(180.f, 1100.f, Distance));
	if (Pulse <= 0.f) return;
	// Share the short contact envelope. Never stack FOV impulses or change the lock target.
	StrikePulse = FMath::Max(StrikePulse, Pulse);
	KickBladeCamera(.62f * Pulse);
}

void AAesirPlayerCharacter::OnBladeContactWindow()
{
	if (bPowerWindowPlayed || !CombatComponent || CombatComponent->GetCurrentAttackType() != EAesirAttackType::Heavy) return;
	const bool bCharge = CombatComponent->IsPlayerMove(TEXT("Charge_Attack-To-Attack"));
	const bool bPlunge = CombatComponent->IsPlayerMove(TEXT("Plunge_Attack_End"));
	if (!bCharge && !bPlunge && CombatComponent->GetCurrentComboIndex() != 2) return;

	// Let the existing contact feedback supply the rest of the impact on a hit.
	bPowerWindowPlayed = true;
	StrikePulse = bCharge ? 1.f : bPlunge ? .9f : .55f;
	KickBladeCamera(StrikePulse * .62f);
	UE_LOG(LogTemp, Log, TEXT("PLAYER_POWER_PULSE charge=%d plunge=%d strength=%.2f"), bCharge, bPlunge, StrikePulse);
}

void AAesirPlayerCharacter::TickBladeCamera(float DeltaSeconds)
{
	const auto* PC = Cast<APlayerController>(GetController());
	if (!PC || !PC->IsLocalController() || PC->GetViewTarget() != this || IsCameraGuideActive() || IsGASDead())
	{
		ChargeFocus = ReleasePull = StrikePulse = 0.f;
		FocusRotation = FRotator::ZeroRotator;
		return;
	}

	const bool bHolding = BladeHold == EBladeHold::Charging || BladeHold == EBladeHold::Ready;
	ReleasePull = FMath::Max(0.f, ReleasePull - DeltaSeconds / .58f);
	StrikePulse = FMath::Max(0.f, StrikePulse - DeltaSeconds / .24f);
	if (bHolding)
	{
		const float Target = FMath::SmoothStep(.17f, 1.1f, HoldSeconds);
		ChargeFocus = FMath::FInterpTo(ChargeFocus, Target, DeltaSeconds, 12.f);
	}
	else
	{
		ChargeFocus = FMath::FInterpConstantTo(ChargeFocus, 0.f, DeltaSeconds, ReleasePull > 0.f ? 5.8f : 4.f);
		if (ChargeFocus <= 0.f) FocusRotation = FRotator::ZeroRotator;
	}
}

void AAesirPlayerCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& View)
{
	Super::CalcCamera(DeltaTime, View);
	FrameMeleeCamera(DeltaTime, View);
	if (GreetingBlend > 0.f && ChargeFocus <= 0.f)
	{
		const FRotator Offset = ((GreetingFocus - View.Location).Rotation() - View.Rotation).GetNormalized();
		View.Rotation.Yaw += FMath::Clamp(Offset.Yaw, -42., 42.) * GreetingBlend;
		View.Rotation.Pitch += FMath::Clamp(Offset.Pitch, -20., 20.) * GreetingBlend;
	}
	if (ChargeFocus <= 0.f && ReleasePull <= 0.f && StrikePulse <= 0.f) return;

	FVector Blade;
	if (ChargeFocus > 0.f && CombatComponent && CombatComponent->GetBladeFocusPoint(Blade))
	{
		// Offsets are relative to today's player view. Never write the aim/lock-on rotation.
		const FVector Aim = FMath::Lerp(GetActorLocation() + FVector(0, 0, 22), Blade, .65);
		FRotator Delta = ((Aim - View.Location).Rotation() - View.Rotation).GetNormalized();
		Delta.Yaw = FMath::Clamp(Delta.Yaw, -46., 46.);
		Delta.Pitch = FMath::Clamp(Delta.Pitch, -32., 32.);
		Delta.Roll = 0.;
		FocusRotation = FMath::RInterpTo(FocusRotation, Delta, DeltaTime, 10.f);
		View.Rotation += FocusRotation * ChargeFocus;
	}
	View.FOV = FMath::Clamp(View.FOV - 11.f * ChargeFocus + 6.f * ReleasePull + 3.5f * StrikePulse, 40.f, 115.f);

	// Apply to this frame's view only. Other cameras and the authored volume stay untouched.
	auto& PP = View.PostProcessSettings;
	PP.bOverride_VignetteIntensity = true;
	PP.VignetteIntensity = FMath::Clamp(PP.VignetteIntensity + .27f * ChargeFocus + .15f * StrikePulse, 0.f, .75f);
	if (StrikePulse > 0.f || ReleasePull > 0.f)
	{
		PP.bOverride_SceneFringeIntensity = true;
		PP.SceneFringeIntensity = FMath::Max(PP.SceneFringeIntensity, 1.35f * StrikePulse + .55f * ReleasePull);
	}
	View.PostProcessBlendWeight = 1.f;
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirLandingAudioTest, "Aesir.Audio.Landing.StepHeight",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirLandingAudioTest::RunTest(const FString& Parameters)
{
	TestFalse(TEXT("Stair contact jitter"), ShouldSoundLanding(1452., 1447., 45.f));
	TestFalse(TEXT("Stepping up"), ShouldSoundLanding(1447., 1492., 45.f));
	TestFalse(TEXT("Normal step down"), ShouldSoundLanding(1492., 1447., 45.f));
	TestTrue(TEXT("Jump landing"), ShouldSoundLanding(1580., 1447., 45.f));
	return true;
}
#endif
