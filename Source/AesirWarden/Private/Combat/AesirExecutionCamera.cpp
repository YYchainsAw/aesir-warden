#include "Combat/AesirExecutionCamera.h"

#include "AesirWarden.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Components/PointLightComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"

namespace
{
	float ExecutionMotion()
	{
		const auto* Setting = IConsoleManager::Get().FindConsoleVariable(TEXT("aesir.Combat.ImpactShake"));
		return Setting ? FMath::Clamp(Setting->GetFloat(), 0.f, 1.f) : 1.f;
	}
}

AAesirExecutionShot::AAesirExecutionShot(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	GetCameraComponent()->SetConstraintAspectRatio(false);
	GetCameraComponent()->SetFieldOfView(67.f);
}

bool AAesirExecutionShot::IsClear(const FVector& From, const FVector& To) const
{
	const UWorld* World = GetWorld();
	FCollisionQueryParams Query(SCENE_QUERY_STAT(AesirExecutionCamera), false, GetOwner());
	Query.AddIgnoredActor(Opponent.Get());
	Query.AddIgnoredActor(this);
	const auto Probe = FCollisionShape::MakeSphere(14.f);
	if (World->OverlapBlockingTestByChannel(From, FQuat::Identity, ECC_Camera, Probe, Query) ||
		(!From.Equals(To) && World->SweepTestByChannel(From, To, FQuat::Identity, ECC_Camera, Probe, Query))) return false;

	// The camera may fit behind a wall while one of the two characters is hidden.
	for (const AActor* Subject : {GetOwner(), Opponent.Get()})
	{
		const FVector Chest = Subject->GetActorLocation() + FVector(0, 0, 32);
		if (World->LineTraceTestByChannel(To, Chest, ECC_Camera, Query) ||
			World->LineTraceTestByChannel(To, Chest, ECC_Visibility, Query)) return false;
	}
	return true;
}

void FAesirExecutionCamera::Begin(ACharacter* Player, AActor* Boss, float Duration, bool bKneeling)
{
	if (!IsValid(Player) || !IsValid(Boss) || Player == Boss || !FMath::IsFinite(Duration) || Duration <= 0.f) return;
	UWorld* World = Player->GetWorld();
	auto* PC = Cast<APlayerController>(Player->GetController());
	if (!World || World->bIsTearingDown || Boss->GetWorld() != World || !PC ||
		(World->GetNetMode() != NM_Standalone && !PC->IsLocalController()) || !PC->PlayerCameraManager) return;
	AActor* Previous = PC->GetViewTarget();
	if (!IsValid(Previous) || Previous->IsA<AAesirExecutionShot>()) return;
	const float Motion = ExecutionMotion();
	if (Motion <= 0.f)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_SKIP reason=motion_disabled"));
		return;
	}

	const FVector Separation = Boss->GetActorLocation() - Player->GetActorLocation();
	if (Separation.ContainsNaN() || Separation.GetSafeNormal2D().IsNearlyZero()) return;
	FActorSpawnParameters Params;
	Params.Owner = Player;
	Params.ObjectFlags |= RF_Transient;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto* Shot = World->SpawnActor<AAesirExecutionShot>(Params);
	if (!Shot) return;
	Shot->Viewer = PC;
	Shot->Previous = Previous;
	Shot->Opponent = Boss;
	Shot->DurationSeconds = Duration;
	Shot->bWaitingForInput = bKneeling;
	if (!Shot->Compose(false, Motion))
	{
		Shot->Destroy();
		UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_SKIP reason=occluded"));
		return;
	}
	Shot->FrameAt(0.f, true);
	// Keep a stationary archer out of the space between the two silhouettes.
	// Hide only from this viewer and only while this camera owns the cut.
	for (TActorIterator<AAesirCompanionCharacter> It(World); It; ++It)
	{
		if (PC->HiddenActors.Contains(*It)) continue;
		Shot->ExcludedFromShot.Add(*It);
		PC->HiddenActors.Add(*It);
	}
	if (bKneeling)
		PC->SetViewTargetWithBlend(Shot, .48f, VTBlend_EaseInOut, 2.f, true);
	else PC->SetViewTarget(Shot);
	UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_BEGIN duration=%.3f"), Duration);
}

bool AAesirExecutionShot::Compose(bool bPaired, float Motion)
{
	const FVector Separation = Opponent->GetActorLocation() - GetOwner()->GetActorLocation();
	const FVector Axis = Separation.GetSafeNormal2D();
	const FVector Side = FVector::CrossProduct(FVector::UpVector, Axis);
	const FVector Center = GetOwner()->GetActorLocation() + Separation * .5;
	const FVector Focus = Center + FVector(0, 0, 15);

	// Check the whole move before choosing a side. Try a tighter arc at the arena wall.
	const double Distance = FMath::Max(415.0, Separation.Size2D() * 1.25 + 170.0);
	for (const double Offset : {1.0, -1.0, 0.76, -0.76})
	{
		decltype(Frames) Plan;
		const double Radius = Distance * FMath::Abs(Offset);
		if (bPaired)
		{
			// AS_SSH_Execution_01 sampled in sixtieths of the clip. Local X runs
			// from attacker to victim. Follow the meshes while the capsules stay put.
			static const FShotKey Beats[] = {
				{0.f,       {-98, 432,  48}, { 12, 0,  24}, 65.f},
				{7.f / 60,  {-35, 375,  14}, { 45, 0,  49}, 60.f}, // thrust
				{35.f / 60, { 85, 469, -40}, { 52, 0,  27}, 64.f}, // lift
				{48.f / 60, {162, 532,  42}, {122, 0,   0}, 65.f}, // landing
				{57.f / 60, {193, 503,  58}, {126, 0,  -4}, 64.f}  // hold through black
			};
			const FVector Neutral = Center + Side * (Distance * Offset) + FVector(0, 0, 35);
			for (const FShotKey& Beat : Beats)
			{
				const FVector Aim = Center + Axis * Beat.Aim.X + FVector::UpVector * Beat.Aim.Z;
				const FVector Eye = Center + Axis * Beat.Eye.X + Side * (Beat.Eye.Y * Offset) + FVector::UpVector * Beat.Eye.Z;
				const float Lens = FMath::Lerp(67.f, Beat.FOV, Motion);
				// Widen the lens on the tighter route to retain both silhouettes.
				const float FOV = 2.f * FMath::RadiansToDegrees(FMath::Atan(
					FMath::Tan(FMath::DegreesToRadians(Lens * .5f)) / float(FMath::Abs(Offset))));
				Plan.Add({Beat.Position, FMath::Lerp(Neutral, Eye, Motion), FMath::Lerp(Focus, Aim, Motion), FOV});
			}
		}
		else if (bWaitingForInput)
		{
			const FVector Aim = Center + Axis * 26. + FVector(0, 0, 3);
			const FVector Eye = Center - Axis * 190. + Side * (Offset * 352.) + FVector(0, 0, 86);
			Plan.Add({0.f, Eye, Aim, 65.f});
			Plan.Add({1.f, Eye, Aim, 65.f});
		}
		else
		{
			const FVector Direction = (Side * Offset - Axis * 0.32).GetSafeNormal();
			const FVector End = Focus + Direction * Radius + FVector(0, 0, 55);
			Plan.Add({0.f, End + (Direction * 68.0 + FVector(0, 0, 26)) * Motion, Focus, 67.f});
			Plan.Add({1.f, End, Focus, 67.f});
		}
		FVector From = Plan[0].Eye;
		bool bClear = true;
		for (const FShotKey& Key : Plan)
		{
			if (!IsClear(From, Key.Eye))
			{
				bClear = false;
				break;
			}
			From = Key.Eye;
		}
		if (!bClear) continue;
		Frames = MoveTemp(Plan);
		return true;
	}
	if (!bPaired) return false;

	// MakeRoomForFall can move both fighters several metres after the kneel.
	// A blocked rail must never leave the lens pointing at their old positions.
	// Keep the eye stationary, then pan from the lift to the landing.
	auto FramePair = [&](FVector Eye, float FOV)
	{
		if (!IsClear(Eye, Eye)) return false;
		const FVector Lift = Center + Axis * 42. + FVector::UpVector * 31.;
		const FVector Fall = Center + Axis * 106. - FVector::UpVector * 4.;
		Frames.Reset();
		Frames.Add({0.f, Eye, Lift, FOV});
		Frames.Add({.56f, Eye, Lift, FOV});
		Frames.Add({.83f, Eye, FMath::Lerp(Lift, Fall, Motion), FOV});
		UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_WALL fov=%.1f"), FOV);
		return true;
	};
	for (const double Sign : {1., -1.})
	{
		for (const FVector& Offset : {FVector(-125, 445, 95), FVector(-202, 320, 155), FVector(-90, 245, 224)})
		{
			const FVector Eye = Center + Axis * Offset.X + Side * (Sign * Offset.Y) + FVector::UpVector * Offset.Z;
			if (FramePair(Eye, Offset.Y > 400. ? 71.f : 84.f)) return true;
		}
	}
	return !Frames.IsEmpty() && FramePair(Frames[0].Eye, 86.f);
}

void FAesirExecutionCamera::Update(ACharacter* Player, float NormalizedPosition)
{
	if (!IsValid(Player) || !FMath::IsFinite(NormalizedPosition)) return;
	auto* PC = Cast<APlayerController>(Player->GetController());
	auto* Shot = PC ? Cast<AAesirExecutionShot>(PC->GetViewTarget()) : nullptr;
	if (!IsValid(Shot) || Shot->GetOwner() != Player || !Shot->Opponent.IsValid()) return;
	const bool bFirst = Shot->MontagePosition < 0.f;
	if (bFirst)
	{
		Shot->bWaitingForInput = false;
		Shot->Elapsed = 0.f;
		if (!Shot->Compose(true, ExecutionMotion()))
		{
			Shot->Finish();
			return;
		}
		// A soft, stationary key keeps the blade readable against the dark arena.
		const FVector Center = (Player->GetActorLocation() + Shot->Opponent->GetActorLocation()) * .5;
		const FVector Side = (Shot->Frames[0].Eye - Center).GetSafeNormal2D();
		auto* Key = NewObject<UPointLightComponent>(Shot);
		Key->SetMobility(EComponentMobility::Movable);
		Key->SetCastShadows(false);
		Key->SetIntensityUnits(ELightUnits::Candelas);
		Key->SetIntensity(2500.f);
		Key->SetAttenuationRadius(440.f);
		Key->SetLightColor(FLinearColor(1.f,.73f,.48f));
		Key->SetWorldLocation(Center + Side * 200. + FVector(0.,0.,155.));
		Key->RegisterComponent();
		UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_PAIRED staged=1"));
	}
	// A completed montage can report zero on its final update. Never rewind the shot.
	Shot->MontagePosition = FMath::Max(Shot->MontagePosition, FMath::Clamp(NormalizedPosition, 0.f, 1.f));
	Shot->FrameAt(Shot->MontagePosition, bFirst);
}

void AAesirExecutionShot::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Elapsed += DeltaSeconds;
	if (!Viewer.IsValid() || Viewer->GetViewTarget() != this || !IsValid(GetOwner()) ||
		Viewer->GetPawn() != GetOwner() || !Opponent.IsValid() || (!bWaitingForInput && Elapsed >= DurationSeconds) || ExecutionMotion() <= 0.f)
	{
		Finish();
		return;
	}

	if (!bWaitingForInput && MontagePosition < 0.f) FrameAt(Elapsed / DurationSeconds, false);
}

void AAesirExecutionShot::FrameAt(float Position, bool bCut)
{
	int32 Index = 1;
	while (Index + 1 < Frames.Num() && Position > Frames[Index].Position) ++Index;
	const FShotKey& From = Frames[Index - 1];
	const FShotKey& To = Frames[Index];
	const float Alpha = FMath::SmoothStep(From.Position, To.Position, Position);
	const FVector Next = FMath::Lerp(From.Eye, To.Eye, Alpha);
	if (!bCut && !IsClear(GetActorLocation(), Next))
	{
		// Keep a valid view if a moving obstruction crosses the camera rail.
		if (!IsClear(GetActorLocation(), GetActorLocation())) Finish();
		return;
	}
	const FVector Focus = FMath::Lerp(From.Aim, To.Aim, Alpha);
	GetCameraComponent()->SetFieldOfView(FMath::Lerp(From.FOV, To.FOV, Alpha));
	SetActorLocationAndRotation(Next, (Focus - Next).Rotation());
}

void AAesirExecutionShot::Finish()
{
	if (Viewer.IsValid())
		for (const auto& Actor : ExcludedFromShot)
			if (Actor.IsValid()) Viewer->HiddenActors.Remove(Actor.Get());
	ExcludedFromShot.Reset();
	bool bRestored = false;
	if (Viewer.IsValid() && Viewer->GetViewTarget() == this)
	{
		AActor* Restore = Previous.IsValid() && Viewer->GetPawn() == GetOwner() ? Previous.Get() : Viewer->GetPawn();
		if (IsValid(Restore))
		{
			Viewer->SetViewTarget(Restore);
			bRestored = Viewer->GetViewTarget() == Restore;
		}
	}
	UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_END restored=%d elapsed=%.3f"), bRestored, Elapsed);
	Destroy();
}

void FAesirExecutionCamera::End(ACharacter* Player)
{
	if (!IsValid(Player) || !Player->GetWorld() || Player->GetWorld()->bIsTearingDown) return;
	for (TActorIterator<AAesirExecutionShot> It(Player->GetWorld()); It; ++It)
		if (It->GetOwner() == Player) It->Finish();
}
