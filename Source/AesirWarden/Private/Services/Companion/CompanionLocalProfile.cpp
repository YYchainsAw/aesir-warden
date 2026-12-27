// Copyright (c) 2026 YYchainsAw. All rights reserved.
#include "Services/Companion/CompanionLocalProfile.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <bcrypt.h>
#include <dpapi.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif
#include "Serialization/JsonSerializer.h"

namespace CompanionLocalProfile
{
// Only the DPAPI envelope is persisted. Neither the install secret nor the
// server bearer belongs in the portable game directory or the save profile.
bool LoadOrCreateInstallation(const FString& Filename, FString& OutKey)
{
	OutKey.Reset();
#if PLATFORM_WINDOWS
	if (Filename.IsEmpty()) return false;
	auto& Files = IFileManager::Get();
	if (!Files.FileExists(*Filename))
	{
		if (!Files.MakeDirectory(*FPaths::GetPath(Filename), true)) return false;
		uint8 Random[32] = {};
		if (BCryptGenRandom(nullptr, Random, sizeof(Random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return false;
		DATA_BLOB Plain{sizeof(Random), Random}, Cipher{};
		const bool bProtected = !!CryptProtectData(&Plain, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Cipher);
		FMemory::Memzero(Random, sizeof(Random));
		if (!bProtected) return false;
		const FString Temp = Filename + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const bool bWritten = FFileHelper::SaveArrayToFile(TArrayView<const uint8>(Cipher.pbData, Cipher.cbData), *Temp);
		LocalFree(Cipher.pbData);
		// A concurrent launch may win. Always read the winner, never overwrite it.
		if (!bWritten || !MoveFileExW(*FPaths::ConvertRelativePathToFull(Temp), *FPaths::ConvertRelativePathToFull(Filename), MOVEFILE_WRITE_THROUGH))
		{
			Files.Delete(*Temp);
			if (!Files.FileExists(*Filename)) return false;
		}
	}
	TArray<uint8> Bytes;
	if (Files.FileSize(*Filename) > 4096 || !FFileHelper::LoadFileToArray(Bytes, *Filename) || Bytes.IsEmpty()) return false;
	DATA_BLOB Cipher{static_cast<uint32>(Bytes.Num()), Bytes.GetData()}, Plain{};
	if (!CryptUnprotectData(&Cipher, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Plain)) return false;
	if (Plain.cbData == 32) OutKey = BytesToHex(Plain.pbData, Plain.cbData);
	FMemory::Memzero(Plain.pbData, Plain.cbData);
	LocalFree(Plain.pbData);
	return OutKey.Len() == 64;
#else
	return false;
#endif
}

FString Path()
{
	const FString Root = FPlatformProcess::UserSettingsDir();
	return Root.IsEmpty() ? FString() : FPaths::Combine(Root, TEXT("AesirWarden/Companion/Connection.json"));
}

FString Load(const FString& Filename, const FString& ServiceUrl, const FString& GameId, FString* PlayerId)
{
	if (PlayerId) PlayerId->Reset();
	if (Filename.IsEmpty()) return {};
	const int64 Size = IFileManager::Get().FileSize(*Filename);
	if (Size <= 0 || Size > 4096) return {};
	FString Json, Url, Game, Save;
	FGuid Id;
	TSharedPtr<FJsonObject> Profile;
	if (!FFileHelper::LoadFileToString(Json, *Filename) ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Profile) || !Profile ||
		!Profile->TryGetStringField(TEXT("service"), Url) || Url != ServiceUrl ||
		!Profile->TryGetStringField(TEXT("game"), Game) || !Game.Equals(GameId, ESearchCase::CaseSensitive) ||
		!Profile->TryGetStringField(TEXT("save"), Save) || !FGuid::Parse(Save, Id) || !Id.IsValid()) return {};
	// Legacy profiles are upgraded only after the service authorizes a binding.
	if (Profile->HasField(TEXT("player")))
	{
		FString Owner;
		FGuid Guid;
		if (!Profile->TryGetStringField(TEXT("player"), Owner) || !FGuid::Parse(Owner, Guid) || !Guid.IsValid()) return {};
		if (PlayerId) *PlayerId = Guid.ToString(EGuidFormats::DigitsWithHyphensLower);
	}
	return Id.ToString(EGuidFormats::DigitsWithHyphensLower);
}

bool Store(const FString& Filename, const FString& ServiceUrl, const FString& GameId, const FString& SaveId, const FString& PlayerId)
{
	FGuid Id;
	if (Filename.IsEmpty() || ServiceUrl.IsEmpty() || GameId.IsEmpty() || !FGuid::Parse(SaveId, Id) || !Id.IsValid()) return false;
	auto Profile = MakeShared<FJsonObject>();
	if (!PlayerId.IsEmpty())
	{
		FGuid Owner;
		if (!FGuid::Parse(PlayerId, Owner) || !Owner.IsValid()) return false;
		Profile->SetStringField(TEXT("player"), Owner.ToString(EGuidFormats::DigitsWithHyphensLower));
	}
	Profile->SetStringField(TEXT("service"), ServiceUrl);
	Profile->SetStringField(TEXT("game"), GameId);
	Profile->SetStringField(TEXT("save"), Id.ToString(EGuidFormats::DigitsWithHyphensLower));
	FString Json;
	if (!FJsonSerializer::Serialize(Profile, TJsonWriterFactory<>::Create(&Json))) return false;

	IFileManager& Files = IFileManager::Get();
	const FString Folder = FPaths::GetPath(Filename);
	if (!Files.MakeDirectory(*Folder, true)) return false;
	const FString Temp = FPaths::CreateTempFilename(*Folder, TEXT("Connection-"), TEXT(".tmp"));
	if (FFileHelper::SaveStringToFile(Json, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) &&
		Files.Move(*Filename, *Temp, true)) return true;
	Files.Delete(*Temp);
	return false;
}
}
