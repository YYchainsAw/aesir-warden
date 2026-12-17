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
		const float End = AesirBossAttackTiming::LastWindowEnd(*Montage);
		AddInfo(FString::Printf(TEXT("%s first window %.3fs of %.3fs last end %.3fs"),
			Clip, Window, Montage->GetPlayLength(), End));
		TestTrue(FString::Printf(TEXT("%s ends its final damage window"), Clip),
			End > Window && End <= Montage->GetPlayLength() + KINDA_SMALL_NUMBER);
		if (FCString::Strcmp(Clip, TEXT("LightAttack")) == 0 || FCString::Strcmp(Clip, TEXT("Dash_Fw")) == 0)
			TestTrue(FString::Printf(TEXT("%s leaves time to link"), Clip),
				End + AesirBossAttackTiming::ComboPause < Montage->GetPlayLength());
		TestTrue(FString::Printf(TEXT("%s has windup and attack window"), Clip),
			Window > 0.0f && Window < Montage->GetPlayLength());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossPhaseTwoTest,
	"Aesir.Boss.AttackTiming.PhaseTwo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossPhaseTwoTest::RunTest(const FString& Parameters)
{
	using namespace AesirBossAttackTiming;
	TestFalse(TEXT("Tutorial is excluded"), ShouldEnterPhaseTwo(false, 10.f, 100.f));
	TestFalse(TEXT("Above half"), ShouldEnterPhaseTwo(true, 50.1f, 100.f));
	TestTrue(TEXT("Exactly half"), ShouldEnterPhaseTwo(true, 50.f, 100.f));
	TestFalse(TEXT("Lethal damage"), ShouldEnterPhaseTwo(true, 0.f, 100.f));
	TestFalse(TEXT("Uninitialized health"), ShouldEnterPhaseTwo(true, 1.f, 0.f));
	TestTrue(TEXT("Light opener"), IsOpener(EAesirBossAction::LightAttack));
	TestTrue(TEXT("Dash opener"), IsOpener(EAesirBossAction::GapCloserSkill));
	TestFalse(TEXT("No infinite chain"), IsOpener(EAesirBossAction::HeavyAttack));
	TestFalse(TEXT("No area follow-up"), IsOpener(EAesirBossAction::UnblockableAreaSkill));
	TestFalse(TEXT("Phase one unchanged"), CanLink(false, 3., 0., 190.f, 1.f));
	TestFalse(TEXT("Player escaped"), CanLink(true, 3., 0., 340.f, 1.f));
	TestFalse(TEXT("Side roll escapes"), CanLink(true, 3., 0., 190.f, 0.f));
	TestFalse(TEXT("Chain cooling down"), CanLink(true, 9.99, 10., 190.f, 1.f));
	TestTrue(TEXT("Ready in front"), CanLink(true, 10., 10., 190.f, 1.f));
	TestTrue(TEXT("Phase two offers a longer dodge window"),
		LockPosition(0.994f, PhaseLockLead) < LockPosition(0.994f, 0.14f));
	return true;
}

#endif
