#include "Abilities/Executions/AesirDamageExecutionCalculation.h"

#include "AbilitySystemComponent.h"
#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "Tags/AesirGameplayTags.h"
#include "GameplayEffect.h"
#include "AI/Boss/AesirBossAdaptationSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Framework/AesirCombatPrototypeGameMode.h"

void UAesirDamageExecutionCalculation::Execute_Implementation(
	const FGameplayEffectCustomExecutionParameters& ExecutionParams,
	FGameplayEffectCustomExecutionOutput& OutExecutionOutput) const
{
	const FGameplayEffectSpec& Spec = ExecutionParams.GetOwningSpec();
	UAbilitySystemComponent* SourceASC =
		ExecutionParams.GetSourceAbilitySystemComponent();
	UAbilitySystemComponent* TargetASC =
		ExecutionParams.GetTargetAbilitySystemComponent();

	if (!TargetASC)
	{
		return;
	}

	const bool bUsesPlayerGuardPressure =
		TargetASC->HasAttributeSetForAttribute(
			UAesirPlayerAttributeSet::GetGuardPressureAttribute());

	if (bUsesPlayerGuardPressure &&
		TargetASC->HasMatchingGameplayTag(
			AesirGameplayTags::State_Blocking))
	{
		return;
	}

	const float BaseDamage = FMath::Max(
		Spec.GetSetByCallerMagnitude(
			AesirGameplayTags::Data_Damage,
			false,
			0.0f),
		0.0f);

	if (BaseDamage <= 0.0f)
		return;

	float PhysicalPower = 1.0f;

	if (SourceASC && SourceASC->HasAttributeSetForAttribute(
		UAesirPlayerAttributeSet::GetPhysicalPowerAttribute()))
	{
		PhysicalPower = SourceASC->GetNumericAttribute(
			UAesirPlayerAttributeSet::GetPhysicalPowerAttribute());
	}

	float DamageReduction = 0.0f;

	if (TargetASC->HasAttributeSetForAttribute(
		UAesirPlayerAttributeSet::GetDamageReductionAttribute()))
	{
		DamageReduction = TargetASC->GetNumericAttribute(
			UAesirPlayerAttributeSet::GetDamageReductionAttribute());
	}

	PhysicalPower = FMath::Max(PhysicalPower, 0.0f);
	DamageReduction = FMath::Clamp(DamageReduction, 0.0f, 0.8f);

	// Only the registered boss hitting the match player gets difficulty scaling.
	// Keep allies, training opponents and guard pressure independent of the preset.
	float BossScale = 1.f;
	if (SourceASC && bUsesPlayerGuardPressure)
	{
		UWorld* World = TargetASC->GetWorld();
		const auto* Mode = World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
		if (Mode && Mode->GetMatchBoss() && Mode->GetMatchBoss() == SourceASC->GetAvatarActor() &&
			Mode->IsMatchPlayer(TargetASC->GetAvatarActor()))
		{
			if (const auto* Adaptation = UGameInstance::GetSubsystem<UAesirBossAdaptationSubsystem>(World->GetGameInstance()))
				BossScale = Adaptation->GetTuning().DamageMultiplier;
		}
	}
	const float FinalDamage = FMath::Max(
		BaseDamage * PhysicalPower * (1.0f - DamageReduction) * BossScale,
		0.0f);

	if (FinalDamage <= 0.0f)
		return;

	OutExecutionOutput.AddOutputModifier(
		FGameplayModifierEvaluatedData(
			UAesirAttributeSet::GetDamageAttribute(),
			EGameplayModOp::Additive,
			FinalDamage));

	UE_LOG(LogTemp, Display,
		TEXT("GAS damage calculation: source=%s target=%s "
			"Base=%.1f PhysicalPower=%.2f "
			"DamageReduction=%.2f Final=%.1f"),
		*GetNameSafe(SourceASC ? SourceASC->GetAvatarActor() : nullptr),
		*GetNameSafe(TargetASC->GetAvatarActor()),
		BaseDamage,
		PhysicalPower,
		DamageReduction,
		FinalDamage);
}
