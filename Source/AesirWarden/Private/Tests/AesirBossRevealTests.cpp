// Copyright (c) 2026 YYchainsAw. All rights reserved.
#if WITH_DEV_AUTOMATION_TESTS
#include "Framework/Flow/AesirBossReveal.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAesirBossRevealTest, "Aesir.Boss.Reveal.CameraAndCues",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAesirBossRevealTest::RunTest(const FString&)
{
	using namespace AesirBossReveal;
	TestTrue(TEXT("A slow frame still strikes"), Crossed(.39f, .5f, Strike));
	TestFalse(TEXT("Never double fire on the cue boundary"), Crossed(Strike, Strike + .01f, Strike));
	TestTrue(TEXT("The hold comes after the strike"), Hold > Strike && TailRate > 1.f);
	const auto Rest = Sample(0.f, 0.f);
	for (int32 I = 0; I <= 100; ++I)
	{
		const float Time = I * .01f;
		const auto Stationary = Sample(Time, 0.f);
		TestTrue(TEXT("Zero motion locks the camera and aim"), Stationary.Offset.Equals(Rest.Offset) &&
			Stationary.AimHeight == Rest.AimHeight);
		const auto Frame = Sample(Time, 1.f);
		TestTrue(TEXT("Shot stays on the player side and above the floor"), Frame.Offset.X > 350. && Frame.Offset.Z > -60.);
	}
	// In Main the raised FX_weapon_tip is 387 cm above the capsule and 88 cm closer to the camera.
	const double HalfHeight = FMath::Tan(FMath::DegreesToRadians(HorizontalFOV * .5)) * 9. / 16.;
	for (float Motion : {0.f, .5f, 1.f})
	{
		for (float T : {Strike, Hold, .82f})
		{
			const FShot Frame = Sample(T, Motion);
			const FVector Aim = (FVector(0., 0., Frame.AimHeight) - Frame.Offset).GetSafeNormal();
			const FVector ToTip = FVector(90., 0., 390.) - Frame.Offset;
			const FVector Up = Aim.Rotation().RotateVector(FVector::UpVector);
			TestTrue(TEXT("Strike keeps the tip and spark margin in the frame at 16:9"),
				ToTip.Dot(Up) < .88 * HalfHeight * ToTip.Dot(Aim));
		}
	}
	TestTrue(TEXT("Camera follows the rising blade"), Sample(Strike, 1.f).AimHeight > Sample(Draw, 1.f).AimHeight + 65.f);
	TestTrue(TEXT("Blade flash subsides before handoff"), Sample(Strike, 1.f).Light > 90.f && Sample(.9f, 1.f).Light == 0.f);
	return true;
}
#endif
