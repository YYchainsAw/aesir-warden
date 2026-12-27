#pragma once

#include "CoreMinimal.h"
#include "Algo/AnyOf.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

#include <initializer_list>

namespace CompanionJson
{
// All protocol counters must round-trip through a JSON double.
inline constexpr int64 MaxExactJsonInteger = 9007199254740991LL;

inline bool Fail(FString& Error, const TCHAR* Message)
{
	Error = Message;
	return false;
}

inline bool String(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, FString& Out)
{
	const TSharedPtr<FJsonValue> Value = Object.IsValid() ? Object->TryGetField(Key) : nullptr;
	return Value.IsValid() && Value->Type == EJson::String && Value->TryGetString(Out);
}

inline bool Object(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Key, TSharedPtr<FJsonObject>& Out)
{
	const TSharedPtr<FJsonObject>* Value = nullptr;
	if (!Parent.IsValid() || !Parent->TryGetObjectField(Key, Value) || !Value || !Value->IsValid())
	{
		return false;
	}
	Out = *Value;
	return true;
}

inline bool Guid(const FString& Value)
{
	FGuid Parsed;
	return FGuid::ParseExact(Value, EGuidFormats::DigitsWithHyphens, Parsed);
}

inline bool SameGuid(const FString& Actual, const FString& Expected)
{
	FGuid ParsedActual;
	FGuid ParsedExpected;
	return FGuid::ParseExact(Actual, EGuidFormats::DigitsWithHyphens, ParsedActual) &&
		FGuid::ParseExact(Expected, EGuidFormats::DigitsWithHyphens, ParsedExpected) &&
		ParsedActual == ParsedExpected;
}

inline bool GuidField(const TSharedPtr<FJsonObject>& Root, const TCHAR* Key, FString& Out)
{
	return String(Root, Key, Out) && Guid(Out);
}

inline bool MatchGuid(const TSharedPtr<FJsonObject>& Root, const TCHAR* Key, const FString& Expected)
{
	FString Actual;
	return String(Root, Key, Actual) && SameGuid(Actual, Expected);
}

inline bool MatchString(const TSharedPtr<FJsonObject>& Root, const TCHAR* Key, const FString& Expected)
{
	FString Actual;
	return String(Root, Key, Actual) && Actual == Expected;
}

inline bool Null(const TSharedPtr<FJsonObject>& Root, const TCHAR* Key)
{
	const TSharedPtr<FJsonValue> Value = Root.IsValid() ? Root->TryGetField(Key) : nullptr;
	return Value.IsValid() && Value->Type == EJson::Null;
}

inline bool Integer(const TSharedPtr<FJsonObject>& Root, const TCHAR* Key, int64& Out, int64 Minimum = 0)
{
	const TSharedPtr<FJsonValue> Value = Root.IsValid() ? Root->TryGetField(Key) : nullptr;
	double Number = 0.0;
	if (!Value.IsValid() || Value->Type != EJson::Number || !Value->TryGetNumber(Number) ||
		!FMath::IsFinite(Number) || Number < static_cast<double>(Minimum) ||
		Number > static_cast<double>(MaxExactJsonInteger) || FMath::FloorToDouble(Number) != Number)
	{
		return false;
	}
	Out = static_cast<int64>(Number);
	return true;
}

inline bool StringArray(const TSharedPtr<FJsonObject>& Root, const TCHAR* Key)
{
	const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
	if (!Root.IsValid() || !Root->TryGetArrayField(Key, Values) || !Values)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Values)
	{
		if (!Value.IsValid() || Value->Type != EJson::String)
		{
			return false;
		}
	}
	return true;
}

inline bool OnlyKeys(const TSharedPtr<FJsonObject>& Root, std::initializer_list<const TCHAR*> Allowed)
{
	if (!Root.IsValid())
	{
		return false;
	}
	for (const auto& Pair : Root->Values)
	{
		if (!Algo::AnyOf(Allowed, [&Pair](const TCHAR* Key) { return Pair.Key == Key; }))
		{
			return false;
		}
	}
	return true;
}
}
