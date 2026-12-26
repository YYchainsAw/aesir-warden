// Copyright (c) 2026 YYchainsAw. All rights reserved.
#include "Services/Companion/CompanionLocalProfile.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace CompanionLocalProfile
{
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
