#include "Combat/AesirCombatComponent.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "AnimNotifies/AnimNotify_PlayMontageNotify.h"
#include "Characters/Player/AesirPlayerCharacter.h"
#include "Combat/AesirCombatVFXSubsystem.h"
#include "Components/MeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/PackageName.h"

namespace PlayerBlade
{
	struct FStrike
	{
		const TCHAR* Clip;
		float Start = 0, End = 0, ComboStart = 0, ComboEnd = 0;
		float Scale = 1;
		float SecondStart = 0, SecondEnd = 0;
	};

	// Seconds on the retargeted Greystone sword track. Scale applies per contact.
	constexpr FStrike Strikes[] = {
		{TEXT("Attack_C_01"), .16f, .305f, .72f, 1.04f, .62f, .52f, .71f},
		{TEXT("Attack_C_02"), .13f, .305f, .68f, 1.06f, .7f, .50f, .66f},
		{TEXT("Attack_D_01"), .14f, .32f, .33f, .67f},
		{TEXT("Attack_D_02"), .14f, .34f, .35f, .72f},
		{TEXT("Attack_B_03_C"), .415f, .64f, .65f, 1.05f, 1.15f},
		{TEXT("Run-To-Attack_01"), .15f, .29f, .64f, .98f, .6f, .47f, .63f},
		{TEXT("Run-To-Attack_02"), .13f, .40f, .41f, .8f},
		{TEXT("Air_Attack_01"), .14f, .31f, .32f, .58f},
		{TEXT("Air_Attack_02"), .14f, .31f, .32f, .58f},
		{TEXT("Charge_Attack-To-Attack"), .48f, .695f, .71f, 1.08f, 1.6f},
		{TEXT("Plunge_Attack_End"), .035f, .21f, .30f, .69f, 1.3f},
		{TEXT("Charge_Attack_Start")}, {TEXT("Charge_Attack_Loop")},
		{TEXT("Plunge_Attack_Start")}, {TEXT("Plunge_Attack_Loop")}
	};

	bool AddWindow(UAnimMontage& Montage, const UAnimMontage& Opener, FName Name, float Start, float End)
	{
		for (const auto& Source : Opener.Notifies)
		{
			const auto* Window = Cast<UAnimNotify_PlayMontageNotifyWindow>(Source.NotifyStateClass.Get());
			if (!Window || Window->GetNotifyName() != Name) continue;
			FAnimNotifyEvent& Event = Montage.Notifies.AddDefaulted_GetRef();
			Event.NotifyStateClass = Source.NotifyStateClass;
			Event.NotifyName = Source.NotifyName;
			Event.MontageTickType = EMontageNotifyTickType::BranchingPoint;
			Event.Link(&Montage, Start);
			Event.EndLink.Link(&Montage, End);
			Event.SetDuration(End - Start);
			return true;
		}
		return false;
	}
}

void UAesirCombatComponent::BuildPlayerMoves()
{
	const auto* Opener = GetAttackOpener(EAesirAttackType::Light);
	if (!Opener || Opener->SlotAnimTracks.IsEmpty()) return;
	for (const auto& Move : PlayerBlade::Strikes)
	{
		const FString Clip(Move.Clip);
		const TCHAR* Folder = Clip.StartsWith(TEXT("Air_")) ? TEXT("Library/Air_Attack") : TEXT("Combat/Attack");
		const FString Package = FString::Printf(TEXT("/Game/Aesir/Animations/Player/%s/AS_SSH_%s"), Folder, Move.Clip);
		if (!FPackageName::DoesPackageExist(Package)) continue;
		auto* Seq = LoadObject<UAnimSequence>(nullptr, *(Package + TEXT(".") + FPackageName::GetShortName(Package)));
		if (!Seq || Seq->GetSkeleton() != Opener->GetSkeleton() || Seq->GetPlayLength() < Move.ComboEnd) continue;
		auto* Montage = UAnimMontage::CreateSlotAnimationAsDynamicMontage(Seq,
			Opener->SlotAnimTracks[0].SlotName, .075f, .15f, 1.f, Clip.EndsWith(TEXT("_Loop")) ? 32 : 1);
		if (!Montage) continue;
		if (Move.End > 0)
		{
			if (!PlayerBlade::AddWindow(*Montage, *Opener, TEXT("AttackWindow"), Move.Start, Move.End) ||
				(Move.SecondEnd > 0 && !PlayerBlade::AddWindow(*Montage, *Opener, TEXT("AttackWindow"), Move.SecondStart, Move.SecondEnd)) ||
				!PlayerBlade::AddWindow(*Montage, *Opener, TEXT("ComboWindow"), Move.ComboStart, Move.ComboEnd)) continue;
#if WITH_EDITOR
			Montage->InitializeNotifyTrack();
#endif
			Montage->RefreshCacheData();
		}
		PlayerMoves.Add(FName(Move.Clip), Montage);
	}
	UE_LOG(LogTemp, Display, TEXT("PLAYER_BLADE_READY moves=%d/%d"), PlayerMoves.Num(), int32(UE_ARRAY_COUNT(PlayerBlade::Strikes)));
}

UAnimMontage* UAesirCombatComponent::GetPlayerMove(FName Name) const
{
	return PlayerMoves.FindRef(Name).Get();
}

UAnimMontage* UAesirCombatComponent::SelectPlayerMove(EAesirAttackType Type, int32 Index) const
{
	const auto* Player = Cast<AAesirPlayerCharacter>(GetOwner());
	const bool bLight = Type == EAesirAttackType::Light;
	if (!Player || (!bLight && Type != EAesirAttackType::Heavy)) return nullptr;
	if (Index == 0)
	{
		if (bLight && Player->HasEvadeCounterWindow()) return GetPlayerMove(TEXT("Attack_D_02"));
		if (bLight && Player->HasGuardCounterWindow()) return GetPlayerMove(TEXT("Attack_D_01"));
		if (Player->GetCharacterMovement()->IsFalling()) return bLight ? GetPlayerMove(TEXT("Air_Attack_01")) : nullptr;
		if (Player->CanUseRunningAttack()) return GetPlayerMove(bLight ? TEXT("Run-To-Attack_01") : TEXT("Run-To-Attack_02"));
	}
	if (Index == 1)
	{
		if (bLight && ActiveAttackVariant && ActiveAttackVariant == GetPlayerMove(TEXT("Air_Attack_01")))
			return GetPlayerMove(TEXT("Air_Attack_02"));
		if (Type != CurrentAttackType) return GetPlayerMove(bLight ? TEXT("Attack_D_01") : TEXT("Attack_C_01"));
	}
	if (Index == 2)
	{
		if (!bLight && ActiveAttackVariant && ActiveAttackVariant == GetPlayerMove(TEXT("Attack_C_01")))
			return GetPlayerMove(TEXT("Attack_C_02"));
		if (bLight && (CurrentAttackType == EAesirAttackType::Heavy ||
			(ActiveAttackVariant && ActiveAttackVariant == GetPlayerMove(TEXT("Attack_D_01")))))
			return GetPlayerMove(TEXT("Attack_D_02"));
		if (!bLight && CurrentAttackType == EAesirAttackType::Light) return GetPlayerMove(TEXT("Attack_B_03_C"));
	}
	return nullptr;
}

void UAesirCombatComponent::ConfigurePlayerMove(UAnimMontage* Montage)
{
	StrikeScale = 1.f;
	bSecondStrikePending = bFireStrike = false;
	if (!Montage) return;
	for (const auto& Move : PlayerBlade::Strikes)
	{
		if (GetPlayerMove(Move.Clip) != Montage) continue;
		StrikeScale = Move.Scale;
		bSecondStrikePending = Move.SecondEnd > 0;
		bFireStrike = Montage == GetPlayerMove(TEXT("Charge_Attack-To-Attack")) || Montage == GetPlayerMove(TEXT("Plunge_Attack_End"));
		UE_LOG(LogTemp, Log, TEXT("PLAYER_BLADE_STRIKE clip=%s scale=%.2f"), Move.Clip, StrikeScale);
		break;
	}
}

bool UAesirCombatComponent::GetBladeFocusPoint(FVector& OutPoint) const
{
	if (!IsValid(WeaponMesh)) return false;
	OutPoint = FMath::Lerp(WeaponMesh->GetSocketLocation(TraceStartSocketName),
		WeaponMesh->GetSocketLocation(TraceEndSocketName), .44);
	return true;
}

void UAesirCombatComponent::SetPlayerChargeFX(bool bActive)
{
	if (auto* VFX = GetWorld() ? GetWorld()->GetSubsystem<UAesirCombatVFXSubsystem>() : nullptr)
	{
		if (bActive) VFX->StartPlayerCharge(GetOwner(), WeaponMesh, TraceEndSocketName);
		else VFX->StopPlayerSwing(GetOwner());
	}
}
