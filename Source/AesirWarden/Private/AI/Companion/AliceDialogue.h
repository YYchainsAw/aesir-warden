#pragma once

#include "CoreMinimal.h"

namespace AliceDialogue
{
// Keep server IDs separate from local paths. All combinations are baked into
// one DefaultSlot clip, so a face can never interrupt its own body gesture.
struct FBody
{
	const TCHAR* Gesture;
	const TCHAR* Clip;
};
inline constexpr FBody Nod{TEXT("gesture.nod"), TEXT("Nod")};
inline constexpr FBody Agree{TEXT("gesture.enthusiastic_nod"), TEXT("Agree")};
inline constexpr FBody Think{TEXT("gesture.think"), TEXT("Think")};
inline constexpr FBody LookAway{TEXT("gesture.look_away"), TEXT("LookAway")};
inline constexpr FBody Wave{TEXT("gesture.small_wave"), TEXT("Wave")};
inline constexpr FBody Bodies[] = {Nod, Agree, Think, LookAway, Wave};

struct FExpression
{
	const TCHAR* Emotion;
	const TCHAR* Face;
	const TCHAR* Clip;
	FBody DefaultBody;
};

inline constexpr FExpression Expressions[] = {
	{TEXT("emotion.bright"), TEXT("face.bright_smile"), TEXT("Bright"), Nod},
	{TEXT("emotion.excited"), TEXT("face.excited"), TEXT("Excited"), Agree},
	{TEXT("emotion.pleased"), TEXT("face.gentle_smile"), TEXT("Pleased"), Nod},
	{TEXT("emotion.concerned"), TEXT("face.concerned"), TEXT("Concerned"), Think},
	{TEXT("emotion.shy"), TEXT("face.shy"), TEXT("Shy"), LookAway},
	{TEXT("emotion.playfully_annoyed"), TEXT("face.playfully_annoyed"), TEXT("Teasing"), LookAway},
	{TEXT("emotion.serious"), TEXT("face.serious"), TEXT("Serious"), Nod},
	{TEXT("emotion.thoughtful"), TEXT("face.thoughtful"), TEXT("Thoughtful"), Think},
};

inline FString Key(const FBody& Body, const FExpression& Expression)
{
	return FString::Printf(TEXT("gesture.dialogue.%s.%s"), Body.Clip, Expression.Clip);
}

inline FString Package(const FBody& Body, const FExpression& Expression)
{
	return FString::Printf(TEXT("/Game/Aesir/Animations/Companions/Alice/Sparrow/Dialogue/AS_Alice_%s_%s"),
		Body.Clip, Expression.Clip);
}

inline FString Resolve(const FString& Emotion, const FString& Face, const FString& Gesture)
{
	const FExpression* Expression = nullptr;
	const FExpression* Mood = nullptr;
	for (const FExpression& Candidate : Expressions)
	{
		if (Face == Candidate.Face) Expression = &Candidate;
		if (Emotion == Candidate.Emotion) Mood = &Candidate;
	}
	if (!Expression) Expression = Mood;
	// A step request is only a social cue. Never start navigation from dialogue.
	FBody Body = Mood ? Mood->DefaultBody : (Expression ? Expression->DefaultBody : Nod);
	for (const FBody& Candidate : Bodies)
		if (Gesture == Candidate.Gesture) Body = Candidate;
	if (Gesture == TEXT("gesture.fold_arms")) Body = Think;
	if (Gesture == TEXT("gesture.step_closer")) Body = Nod;
	return Expression ? Key(Body, *Expression) : FString(Body.Gesture);
}
}
