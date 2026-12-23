// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "Components/VerticalBox.h"
#include "AesirDialoguePanel.generated.h"

class UCanvasPanel;
class UTextBlock;
class UWidgetTree;

/** Shared dialogue surface. The interactive chat, ambient subtitles and result
 *  page retain ownership of their own input and visibility. */
UCLASS()
class UAesirDialoguePanel final : public UVerticalBox
{
	GENERATED_BODY()
public:
	static UAesirDialoguePanel* AddCaption(UWidgetTree& Tree, UCanvasPanel& Canvas, FName LineName);
	void SetClearance(float Height);
protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
private:
	bool bCaption = false;
	TWeakPtr<class SBox> Dock;
};
