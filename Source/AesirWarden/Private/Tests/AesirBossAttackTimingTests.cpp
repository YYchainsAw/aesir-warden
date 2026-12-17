#if WITH_DEV_AUTOMATION_TESTS

#include "Abilities/Boss/AesirBossAttackTiming.h"
#include "Animation/AnimMontage.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossAttackTimingTest,
	"Aesir.Boss.AttackTiming.Playback", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossAttackTimingTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
	TestTrue(TEXT("Leave 140ms to evade"), FMath::IsNearlyEqual(LockPosition(0.75f, 0.14f), 0.61f));
	TestEqual(TEXT("Preserve short windup"), LockPosition(0.1f, 0.14f), 0.05f);
	TestEqual(TEXT("No window falls back to actual notify"), LockPosition(-1.0f, 0.14f), -1.0f);
	TestEqual(TEXT("Zero lead keeps original tracking"), LockPosition(0.8f, 0.0f), -1.0f);

	float Furthest = 0.0f;
	double LastProgress = 10.0;
	TestFalse(TEXT("Forward motion"), IsStalled(0.2f, 10.5, Furthest, LastProgress));
	TestFalse(TEXT("Brief hit stop"), IsStalled(0.2f, 10.65, Furthest, LastProgress));
	TestFalse(TEXT("Slow advance"), IsStalled(0.21f, 11.0, Furthest, LastProgress));
	TestFalse(TEXT("Brief section rewind"), IsStalled(0.1f, 11.5, Furthest, LastProgress));
	TestTrue(TEXT("Loop cannot hold the ability forever"), IsStalled(0.2f, 12.0, Furthest, LastProgress));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossAttackAssetsTest,
	"Aesir.Boss.AttackTiming.Montages", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossAttackAssetsTest::RunTest(const FString& Parameters)
{
	for (const TCHAR* Clip : {TEXT("LightAttack"), TEXT("HeavyAttack"), TEXT("Dash_Fw"), TEXT("AreaAttack")})
	{
		const FString Path = FString::Printf(
			TEXT("/Game/Aesir/Animations/Enemies/Boss/Combat/Montages/Attack/AM_Boss_%s.AM_Boss_%s"),
			Clip, Clip);
		const UAnimMontage* Montage = LoadObject<UAnimMontage>(nullptr, *Path);
		if (!TestNotNull(Clip, Montage))
			continue;

		const float Window = AesirBossAttackTiming::FirstWindowPosition(*Montage);
		AddInfo(FString::Printf(TEXT("%s first window %.3fs of %.3fs"), Clip, Window, Montage->GetPlayLength()));
		TestTrue(FString::Printf(TEXT("%s has windup and attack window"), Clip),
			Window > 0.0f && Window < Montage->GetPlayLength());
	}
	return true;
}

#endif
