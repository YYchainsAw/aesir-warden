#include "Combat/AesirExecutionCamera.h"

#include "AesirWarden.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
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
		World->SweepTestByChannel(From, To, FQuat::Identity, ECC_Camera, Probe, Query)) return false;

	// The camera may fit behind a wall while one of the two characters is hidden.
	for (const AActor* Subject : {GetOwner(), Opponent.Get()})
	{
		const FVector Chest = Subject->GetActorLocation() + FVector(0, 0, 32);
		if (World->LineTraceTestByChannel(To, Chest, ECC_Camera, Query) ||
			World->LineTraceTestByChannel(To, Chest, ECC_Visibility, Query)) return false;
	}
	return true;
}

void FAesirExecutionCamera::Begin(ACharacter* Player, AActor* Boss, float Duration)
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
	const FVector Axis = Separation.GetSafeNormal2D();
	if (Axis.IsNearlyZero() || Separation.ContainsNaN()) return;
	const FVector Side = FVector::CrossProduct(FVector::UpVector, Axis);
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
	Shot->Focus = Player->GetActorLocation() + Separation * 0.5 + FVector(0, 0, 15);

	// Start just behind the player's shoulder line. Mirror the composition or
	// move in closer if the arena edge prevents a wider two-shot.
	const double Distance = FMath::Max(415.0, Separation.Size2D() * 1.25 + 170.0);
	for (const double Offset : {1.0, -1.0, 0.76, -0.76})
	{
		const FVector Direction = (Side * Offset - Axis * 0.32).GetSafeNormal();
		const double Radius = Distance * FMath::Abs(Offset);
		Shot->Destination = Shot->Focus + Direction * Radius + FVector(0, 0, 55);
		Shot->Start = Shot->Destination + (Direction * 68.0 + FVector(0, 0, 26)) * Motion;
		if (!Shot->IsClear(Shot->Start, Shot->Destination) || !Shot->IsClear(Shot->Destination, Shot->Start)) continue;

		Shot->SetActorLocationAndRotation(Shot->Start, (Shot->Focus - Shot->Start).Rotation());
		PC->SetViewTarget(Shot);
		UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_BEGIN duration=%.3f side=%.2f distance=%.1f"),
			Duration, Offset, Radius);
		return;
	}
	Shot->Destroy();
	UE_LOG(LogAesirWarden, Display, TEXT("EXECUTION_CAMERA_SKIP reason=occluded"));
}

void AAesirExecutionShot::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Elapsed += DeltaSeconds;
	if (!Viewer.IsValid() || Viewer->GetViewTarget() != this || !IsValid(GetOwner()) ||
		Viewer->GetPawn() != GetOwner() || !Opponent.IsValid() || Elapsed >= DurationSeconds || ExecutionMotion() <= 0.f)
	{
		Finish();
		return;
	}

	const float Alpha = FMath::SmoothStep(0.f, DurationSeconds, Elapsed);
	const FVector Next = FMath::Lerp(Start, Destination, Alpha);
	if (!IsClear(GetActorLocation(), Next))
	{
		Finish();
		return;
	}
	SetActorLocationAndRotation(Next, (Focus - Next).Rotation());
}

void AAesirExecutionShot::Finish()
{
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
