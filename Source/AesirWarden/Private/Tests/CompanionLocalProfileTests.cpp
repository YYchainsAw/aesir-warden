// Copyright (c) 2026 YYchainsAw. All rights reserved.
#if WITH_DEV_AUTOMATION_TESTS

#include "Services/Companion/CompanionLocalProfile.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCompanionLocalProfileTest,
	"Aesir.Companion.LocalProfile.OriginAndSaveIsolation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCompanionLocalProfileTest::RunTest(const FString&)
{
	const FString File = FPaths::CreateTempFilename(*FPaths::ProjectSavedDir(), TEXT("TestCompanion-"), TEXT(".json"));
	ON_SCOPE_EXIT { IFileManager::Get().Delete(*File); };
	const FString Url = TEXT("https://example.invalid");
	const FString Game = TEXT("aesir");
	const FString Save = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	TestTrue(TEXT("No implicit save"), CompanionLocalProfile::Load(File, Url, Game).IsEmpty());
	TestTrue(TEXT("Persist a validated profile"), CompanionLocalProfile::Store(File, Url, Game, Save));
	TestEqual(TEXT("Reopen the same profile"), CompanionLocalProfile::Load(File, Url, Game), Save);
	TestTrue(TEXT("No cross-service reuse"), CompanionLocalProfile::Load(File, TEXT("http://localhost:8011"), Game).IsEmpty());
	TestTrue(TEXT("No cross-game reuse"), CompanionLocalProfile::Load(File, Url, TEXT("other")).IsEmpty());
	TestFalse(TEXT("Reject a malformed update"), CompanionLocalProfile::Store(File, Url, Game, TEXT("invalid")));
	TestEqual(TEXT("Keep previous save"), CompanionLocalProfile::Load(File, Url, Game), Save);
	FString Player;
	TestEqual(TEXT("Legacy link still loads"), CompanionLocalProfile::Load(File, Url, Game, &Player), Save);
	TestTrue(TEXT("Legacy link has no verified owner"), Player.IsEmpty());
	const FString Owner = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	TestTrue(TEXT("Persist verified owner"), CompanionLocalProfile::Store(File, Url, Game, Save, Owner));
	TestFalse(TEXT("Reject malformed owner"), CompanionLocalProfile::Store(File, Url, Game, Save, TEXT("bad")));
	TestEqual(TEXT("Owned save loads"), CompanionLocalProfile::Load(File, Url, Game, &Player), Save);
	TestEqual(TEXT("Owner round trips"), Player, Owner);
	CompanionLocalProfile::Load(File, Url, TEXT("another"), &Player);
	TestTrue(TEXT("Scope mismatch clears cached owner"), Player.IsEmpty());
	FFileHelper::SaveStringToFile(TEXT("broken"), *File);
	TestTrue(TEXT("Corrupt file fails closed"), CompanionLocalProfile::Load(File, Url, Game).IsEmpty());
	return true;
}
#endif
