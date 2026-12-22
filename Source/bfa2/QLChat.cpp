#include "QLChat.h"

#include "QLCore.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SEditableText.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Styling/CoreStyle.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	TSharedPtr<SWidget> Input;
	TWeakObjectPtr<APlayerController> InputController;
	double OpenedAt = 0.0; // the key that opened the line types its character right after (keypad +): dropped
	TWeakPtr<SEditableTextBox> InputBox;

	void Send(const FString& Text, bool bTeam)
	{
		APlayerController* PC = InputController.Get();
		const FString Trimmed = Text.TrimStartAndEnd();
		QLChat::CloseInput();
		if (PC && !Trimmed.IsEmpty())
		{
			PC->ConsoleCommand(FString::Printf(TEXT("%s %s"), bTeam ? TEXT("say_team") : TEXT("say"), *Trimmed), false);
		}
	}
}

namespace QLChat
{
	FString StripColors(const FString& Text)
	{
		FString Plain;
		Plain.Reserve(Text.Len());
		for (int32 C = 0; C < Text.Len(); ++C)
		{
			if (Text[C] == TEXT('^') && C + 1 < Text.Len() && Text[C + 1] != TEXT('^'))
			{
				++C;
				continue;
			}
			Plain.AppendChar(Text[C]);
		}
		return Plain;
	}

	bool IsTyping()
	{
		if (Input.IsValid() && !InputController.IsValid())
		{
			CloseInput(); // the map changed while typing
		}
		return Input.IsValid();
	}

	void OpenInput(APlayerController* PC, bool bTeam)
	{
		static bool bHooked = false;
		if (!bHooked)
		{
			bHooked = true;
			FCoreUObjectDelegates::PreLoadMap.AddLambda([](const FString&) { CloseInput(); });
		}
		if (IsTyping() || !PC || !GEngine || !GEngine->GameViewport || !FSlateApplication::IsInitialized())
		{
			return;
		}
		const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Bold", 13);
		TSharedRef<SEditableTextBox> Box = SNew(SEditableTextBox)
			.Font(Font)
			.ClearKeyboardFocusOnCommit(false)
			.OnTextChanged_Lambda([](const FText& Text)
			{
				const FString S = Text.ToString();
				// the character of the key that opened the line comes right after it (a few ms): dropped, letters too
				// (a chat key "z" put a "z" in front of every message); typed letters come much later
				if (S.Len() == 1 && FPlatformTime::Seconds() - OpenedAt < (FChar::IsAlnum(S[0]) ? 0.1 : 0.25))
				{
					if (TSharedPtr<SEditableTextBox> Line = InputBox.Pin())
					{
						Line->SetText(FText::GetEmpty());
					}
				}
			})
			.OnTextCommitted_Lambda([bTeam](const FText& Text, ETextCommit::Type How)
			{
				if (How == ETextCommit::OnEnter)
				{
					Send(Text.ToString(), bTeam);
				}
				else if (How == ETextCommit::OnCleared)
				{
					CloseInput(); // Escape
				}
				else
				{
					// "focus moved" also comes when the input mode hands the focus to the box once more (right after
					// opening): the box passes it straight back to its text. Closed only if the focus really went
					// elsewhere (clicked away), seen a frame later.
					FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
					{
						const TSharedPtr<SEditableTextBox> Line = InputBox.Pin();
						if (Input.IsValid() && (!Line.IsValid() || !Line->HasKeyboardFocus()))
						{
							UE_LOG(LogQL, Display, TEXT("QLCHAT input line closed (the focus went elsewhere)"));
							CloseInput();
						}
						return false;
					}));
				}
			});
		Input = SNew(SBox)
			.HAlign(HAlign_Left)
			.VAlign(VAlign_Bottom)
			.Padding(FMargin(16.f, 0.f, 0.f, 150.f))
			[
				SNew(SBox).WidthOverride(560.f)
				[
					SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
					.BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.55f))
					.Padding(FMargin(6.f, 3.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f)
						[
							SNew(STextBlock).Font(Font).ColorAndOpacity(bTeam ? FLinearColor(0.4f, 1.f, 0.4f) : FLinearColor::White)
							.Text(FText::FromString(bTeam ? TEXT("say_team:") : TEXT("say:")))
						]
						+ SHorizontalBox::Slot().FillWidth(1.f)[ Box ]
					]
				]
			];
		InputController = PC;
		InputBox = Box;
		OpenedAt = FPlatformTime::Seconds();
		GEngine->GameViewport->AddViewportWidgetContent(Input.ToSharedRef(), 900);
		PC->FlushPressedKeys();
		FInputModeUIOnly Mode;
		Mode.SetWidgetToFocus(Box);
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::LockAlways);
		PC->SetInputMode(Mode);
		FSlateApplication::Get().SetKeyboardFocus(Box);
	}

	void CloseInput()
	{
		if (!Input.IsValid())
		{
			return;
		}
		if (GEngine && GEngine->GameViewport)
		{
			GEngine->GameViewport->RemoveViewportWidgetContent(Input.ToSharedRef());
		}
		Input.Reset();
		if (APlayerController* PC = InputController.Get())
		{
			PC->SetInputMode(FInputModeGameOnly());
		}
		InputController.Reset();
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().SetAllUserFocusToGameViewport();
		}
	}
}
