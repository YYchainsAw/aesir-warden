#include "Characters/Enemy/AesirBossAnimInstance.h"

#include "AesirWarden.h"
#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "AnimationRuntime.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/PackageName.h"

namespace
{
	const FName CombatSlot(TEXT("DefaultSlot"));
	constexpr int32 Directions = 8;
	constexpr int32 Idle = 0, Walk = 1, Run = Walk + Directions, Hurt = Run + Directions, Block = Hurt + 1;
	const TCHAR* const Suffixes[] = {
		TEXT("Fw"), TEXT("FR"), TEXT("R_FacingFw"), TEXT("BR"),
		TEXT("Bw"), TEXT("BL"), TEXT("L_FacingFw"), TEXT("FL")
	};
	// Ground speed (cm/s) of the matching root motion takes. Each loop spans two strides.
	constexpr float WalkSpeed[] = {239, 239, 231, 148, 149, 148, 234, 239};
	constexpr float RunSpeed[] = {517, 518, 362, 330, 331, 331, 289, 517};
	// Offset each clip to the same left foot plant before crossfading.
	constexpr float WalkPhase[] = {0, 0, 0, .167f, .167f, .167f, .25f, 0};
	constexpr float RunPhase[] = {0, 0, .25f, .167f, .167f, .167f, -.083f, 0};

	float TravelPerLoop(int32 Dir, float RunAlpha)
	{
		const float RunLength = Dir == 2 ? 37.f / 30.f : 41.f / 30.f;
		return FMath::Lerp(WalkSpeed[Dir] * (52.f / 30.f), RunSpeed[Dir] * RunLength, RunAlpha);
	}
}

AesirBossGait::FStride AesirBossGait::Resolve(FVector LocalVelocity)
{
	const float Speed = LocalVelocity.Size2D();
	float Sector = FMath::Atan2(LocalVelocity.Y, LocalVelocity.X) * (4.f / PI);
	if (Sector < 0.f) Sector += Directions;
	const int32 Dir = FMath::FloorToInt(Sector) % Directions;
	const int32 Next = (Dir + 1) % Directions;
	const float Fraction = FMath::Frac(Sector);
	const float JogSpeed = FMath::Lerp(WalkSpeed[Dir], WalkSpeed[Next], Fraction);
	const float RunAlpha = FMath::SmoothStep(JogSpeed, JogSpeed * 1.46f, Speed);
	const float Distance = FMath::Lerp(TravelPerLoop(Dir, RunAlpha), TravelPerLoop(Next, RunAlpha), Fraction);
	return {Dir, Fraction, RunAlpha, FMath::SmoothStep(6.f, 96.f, Speed), FMath::Min(Speed / Distance, 1.23f)};
}

bool AesirBossGait::LoadClips(const USkeleton* Skeleton, TArray<TObjectPtr<UAnimSequence>>& Clips)
{
	Clips.Reset();
	auto Add = [&](const FString& Name)
	{
		const FString Asset = TEXT("A_GreatSwordCombatAnimationV1_") + Name + TEXT("_IP");
		const FString Package = TEXT("/Game/Aesir/Animations/Enemies/Boss/Library/IP/") + Asset;
		auto* Clip = FPackageName::DoesPackageExist(Package)
			? LoadObject<UAnimSequence>(nullptr, *(Package + TEXT(".") + Asset)) : nullptr;
		if (!Clip || Clip->GetSkeleton() != Skeleton || Clip->GetPlayLength() <= 0.f)
		{
			UE_LOG(LogAesirWarden, Warning, TEXT("Boss keeps authored animation blueprint, unavailable clip %s"), *Package);
			return false;
		}
		Clips.Add(Clip);
		return true;
	};
	if (!Add(TEXT("Idle"))) return false;
	for (const TCHAR* Gait : {TEXT("Walk_"), TEXT("Run_")})
		for (const TCHAR* Suffix : Suffixes)
			if (!Add(FString(Gait) + Suffix)) return false;
	// Missing optional retargets must not disable the entire locomotion set.
	const FString Package = TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Execution/AS_Boss_Hurt_Light_F");
	auto* Flinch = FPackageName::DoesPackageExist(Package)
		? LoadObject<UAnimSequence>(nullptr, *(Package + TEXT(".AS_Boss_Hurt_Light_F"))) : nullptr;
	Clips.Add(Flinch && Flinch->GetSkeleton() == Skeleton && Flinch->GetPlayLength() > .5f ? Flinch : nullptr);
	if (!Add(TEXT("Defence_Idle_Hit"))) return false;
	if (!Clips[Hurt]) Clips[Hurt] = Clips[Block];
	return true;
}

bool UAesirBossAnimInstance::Install(USkeletalMeshComponent& Mesh)
{
	auto* Asset = Mesh.GetSkeletalMeshAsset();
	TArray<TObjectPtr<UAnimSequence>> Library;
	if (!Asset || !AesirBossGait::LoadClips(Asset->GetSkeleton(), Library)) return false;
	Mesh.SetAnimInstanceClass(StaticClass());
	auto* Anim = Cast<UAesirBossAnimInstance>(Mesh.GetAnimInstance());
	if (!Anim) return false;
	Anim->Clips = MoveTemp(Library);
	Anim->SetRootMotionMode(ERootMotionMode::RootMotionFromMontagesOnly);
	UE_LOG(LogAesirWarden, Display, TEXT("BOSS_GAIT_READY clips=%d"), Anim->Clips.Num());
	return true;
}

void UAesirBossAnimInstance::ReactToContact(bool bBlocked)
{
	if (bBlocked) bGuardHit = true;
	else bHit = true;
}

struct FAesirBossAnimProxy final : FAnimInstanceProxy
{
	explicit FAesirBossAnimProxy(UAnimInstance* Anim) : FAnimInstanceProxy(Anim) {}

	virtual void Initialize(UAnimInstance* Anim) override
	{
		FAnimInstanceProxy::Initialize(Anim);
		RegisterSlotNodeWithAnimInstance(CombatSlot);
	}

	virtual void PreUpdate(UAnimInstance* Anim, float Delta) override
	{
		FAnimInstanceProxy::PreUpdate(Anim, Delta);
		auto* Instance = CastChecked<UAesirBossAnimInstance>(Anim);
		const auto* Boss = Cast<AAesirEnemyCharacter>(Instance->TryGetPawnOwner());
		if (!Boss || Instance->Clips.Num() != Block + 1) return;
		for (int32 I = 0; I <= Block; ++I) Clips[I] = Instance->Clips[I];
		const FVector Local = Boss->GetActorQuat().UnrotateVector(Boss->GetVelocity());
		const auto Gait = AesirBossGait::Resolve(Local);
		IdleTime = FMath::Fmod(IdleTime + Delta, Clips[Idle]->GetPlayLength());
		Phase = FMath::Frac(Phase + Delta * Gait.CyclesPerSecond);
		float Target[Hurt] = {};
		Target[Idle] = 1.f - Gait.Travel;
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const int32 D = (Gait.Direction + Side) % Directions;
			const float W = Gait.Travel * (Side ? Gait.DirectionBlend : 1.f - Gait.DirectionBlend);
			Target[Walk + D] = W * (1.f - Gait.Run);
			Target[Run + D] = W * Gait.Run;
		}
		const float Alpha = 1.f - FMath::Exp(-22.f * Delta);
		int32 Main = Idle;
		for (int32 I = 0; I < Hurt; ++I)
		{
			Weights[I] = FMath::Lerp(Weights[I], Target[I], Alpha);
			if (Weights[I] > Weights[Main]) Main = I;
		}
		if (Main != Previous && Weights[Main] > .55f)
		{
			Previous = Main;
			UE_LOG(LogAesirWarden, Verbose, TEXT("BOSS_GAIT clip=%s speed=%.0f"), *Clips[Main]->GetName(), Local.Size2D());
		}

		const bool bStunned = Boss->IsStunned() && !Boss->IsDead();
		if (bStunned && !bWasStunned)
		{
			StunTime = 0.f;
			UE_LOG(LogAesirWarden, Display, TEXT("BOSS_REACTION stagger"));
		}
		bWasStunned = bStunned;
		StunTime = FMath::Min(StunTime + Delta, .34f);
		StunAlpha = FMath::FInterpConstantTo(StunAlpha, bStunned ? 1.f : 0.f, Delta, bStunned ? 11.f : 5.f);
		if (Instance->bGuardHit || Instance->bHit)
		{
			bBlockHit = Instance->bGuardHit;
			ContactTime = 0.f;
			Instance->bHit = Instance->bGuardHit = false;
		}
		if (Boss->IsDead() || Boss->IsAttacking() || Boss->IsDodging() || bStunned)
		{
			ContactTime = 1.f;
			if (!bStunned) StunAlpha = 0.f;
		}
		else if (ContactTime < 1.f)
		{
			if (ContactTime == 0.f)
				UE_LOG(LogAesirWarden, Verbose, TEXT("BOSS_REACTION %s"), bBlockHit ? TEXT("guard") : TEXT("hurt"));
			ContactTime += Delta;
		}
	}

	virtual void UpdateAnimationNode(const FAnimationUpdateContext& Context) override
	{
		GetSlotWeight(CombatSlot, SlotWeight, SourceWeight, TotalWeight);
		UpdateSlotNodeWeight(CombatSlot, SlotWeight, Context.GetFinalBlendWeight());
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		if (!Clips[Idle]) { Output.ResetToRefPose(); return true; }
		FPoseContext Base(Output);
		Base.ResetToRefPose();
		const FCompactPoseBoneIndex Root(0);
		const auto Sample = [&](int32 Clip, float Time, FPoseContext& Pose)
		{
			FAnimationPoseData Data(Pose);
			Clips[Clip]->GetAnimationPose(Data, FAnimExtractContext(static_cast<double>(Time)));
			// Navigation owns the capsule. Never add the translation of the authored flinch.
			Pose.Pose[Root].SetTranslation(FVector::ZeroVector);
		};
		const auto Mix = [&](FPoseContext& A, FPoseContext& B, float WeightB, FPoseContext& Out)
		{
			FAnimationPoseData First(A), Second(B), Result(Out);
			FAnimationRuntime::BlendTwoPosesTogether(First, Second, 1.f - WeightB, Result);
		};
		float Sum = 0.f;
		if (SourceWeight > ZERO_ANIMWEIGHT_THRESH)
		{
			for (int32 I = 0; I < Hurt; ++I)
			{
				if (Weights[I] < .002f) continue;
				float Time = IdleTime;
				if (I != Idle)
				{
					const float Offset = I >= Run ? RunPhase[I - Run] : WalkPhase[I - Walk];
					Time = FMath::Frac(1.f + Phase + Offset) * Clips[I]->GetPlayLength();
				}
				if (Sum == 0.f) Sample(I, Time, Base);
				else
				{
					FPoseContext Other(Output), Blended(Output);
					Sample(I, Time, Other);
					Mix(Base, Other, Weights[I] / (Sum + Weights[I]), Blended);
					Base = Blended;
				}
				Sum += Weights[I];
			}
		}
		if (SlotWeight > ZERO_ANIMWEIGHT_THRESH)
		{
			FAnimationPoseData Input(Base), Result(Output);
			SlotEvaluatePose(CombatSlot, Input, SourceWeight, Result, SlotWeight, TotalWeight);
		}
		else Output = Base;

		const float Duration = bBlockHit ? .45f : .30f;
		if (StunAlpha > 0.f || ContactTime < Duration)
		{
			FPoseContext Reaction(Output), Blended(Output);
			const bool bBreak = StunAlpha > 0.f;
			const float Time = bBreak ? StunTime : ContactTime * (bBlockHit ? 1.9f : 1.6f);
			Sample(!bBreak && bBlockHit ? Block : Hurt, Time, Reaction);
			const float Weight = bBreak ? StunAlpha : (bBlockHit ? .92f : .38f) *
				FMath::SmoothStep(0.f, .075f, ContactTime) * (1.f - FMath::SmoothStep(.12f, Duration, ContactTime));
			if (!bBreak && !bBlockHit)
			{
				// Keep the feet on their current stride when a normal hit lands.
				const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
				const int32 Spine = Bones.GetPoseBoneIndexForBoneName(TEXT("spine_01"));
				if (Spine == INDEX_NONE) return true;
				const auto Start = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Spine));
				UpperWeights.SetNumZeroed(Output.Pose.GetNumBones());
				for (const FCompactPoseBoneIndex Index : Output.Pose.ForEachBoneIndex())
				{
					const auto Parent = Bones.GetParentBoneIndex(Index);
					UpperWeights[Index.GetInt()] = Index == Start ? Weight :
						Parent.IsValid() ? UpperWeights[Parent.GetInt()] : 0.f;
				}
				FAnimationPoseData Original(Output), Flinch(Reaction), Result(Blended);
				FAnimationRuntime::BlendTwoPosesTogetherPerBone(Original, Flinch, UpperWeights, Result);
			}
			else Mix(Output, Reaction, Weight, Blended);
			Output = Blended;
		}
		return true;
	}

private:
	// Borrowed from the anim instance's UPROPERTY for the duration of parallel evaluation.
	UAnimSequence* Clips[Block + 1] = {};
	TArray<float> UpperWeights;
	float Weights[Hurt] = {1.f};
	float SlotWeight = 0.f, SourceWeight = 1.f, TotalWeight = 0.f;
	float IdleTime = 0.f, Phase = 0.f, ContactTime = 1.f, StunTime = 0.f, StunAlpha = 0.f;
	bool bBlockHit = false, bWasStunned = false;
	int32 Previous = INDEX_NONE;
};

FAnimInstanceProxy* UAesirBossAnimInstance::CreateAnimInstanceProxy()
{
	return new FAesirBossAnimProxy(this);
}
