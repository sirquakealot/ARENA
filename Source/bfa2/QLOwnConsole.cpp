#include "QLOwnConsole.h"

#include "QLCore.h"

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "QLPlayerController.h"
#include "QLQuakeFS.h"
#include "Styling/CoreStyle.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <windows.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	TAutoConsoleVariable<int32> CVarOwnConsole(TEXT("con_ownConsole"), 0,
		TEXT("1 = the game's own console instead of the engine's (the packaged Shipping build always uses it). On the next start."));
	// Quake Live's console look
	TAutoConsoleVariable<float> CVarHeight(TEXT("con_height"), 0.45f, TEXT("Console height as a part of the screen (0.1-1)."));
	TAutoConsoleVariable<float> CVarOpacity(TEXT("con_opacity"), 0.88f, TEXT("Opacity of the console's background (0-1)."));
	TAutoConsoleVariable<int32> CVarTimestamps(TEXT("con_timestamps"), 0,
		TEXT("Clock time in front of new console lines: 0 off, 1 hours:minutes, 2 hours:minutes:seconds."));

	struct FLine
	{
		FString Text;
		FDateTime Time;
		FLinearColor Color;
	};
	TSharedPtr<SWidget> Panel;
	TSharedPtr<SScrollBox> OutputBox;
	TSharedPtr<SEditableTextBox> InputBox;
	TWeakObjectPtr<APlayerController> Owner;
	TArray<FLine> Output;     // kept while closed
	TArray<FString> History;
	int32 HistoryIndex = -1;
	// the ^ that opened it is a dead key on a German keyboard: Windows puts it onto the next letter (i -> î)
	bool bJustOpened = false;

	FSlateFontInfo ConsoleFont() { return FCoreStyle::GetDefaultFontStyle("Mono", 11); }

	void AddOutputLine(const FLine& Line)
	{
		if (OutputBox.IsValid())
		{
			const int32 Stamps = CVarTimestamps.GetValueOnGameThread();
			const FString Text = Stamps <= 0 ? Line.Text
				: Line.Time.ToString(Stamps == 1 ? TEXT("[%H:%M] ") : TEXT("[%H:%M:%S] ")) + Line.Text;
			OutputBox->AddSlot()[ SNew(STextBlock).Font(ConsoleFont()).ColorAndOpacity(Line.Color).Text(FText::FromString(Text)) ];
			OutputBox->ScrollToEnd();
		}
	}

	// Tab: the cvar / command names starting with what was typed; one -> completed, more -> listed
	void Complete()
	{
		if (!InputBox.IsValid())
		{
			return;
		}
		const FString Typed = InputBox->GetText().ToString().TrimStart();
		if (Typed.IsEmpty() || Typed.Contains(TEXT(" ")))
		{
			return;
		}
		TArray<FString> Names;
		IConsoleManager::Get().ForEachConsoleObjectThatStartsWith(FConsoleObjectVisitor::CreateLambda([&Names](const TCHAR* Name, IConsoleObject*)
		{
			Names.Add(Name);
		}), *Typed);
		Names.Sort();
		if (Names.Num() == 1)
		{
			InputBox->SetText(FText::FromString(Names[0] + TEXT(" ")));
		}
		else if (Names.Num() > 1)
		{
			FString Common = Names[0];
			for (const FString& N : Names)
			{
				int32 L = 0;
				while (L < Common.Len() && L < N.Len() && FChar::ToLower(Common[L]) == FChar::ToLower(N[L]))
				{
					++L;
				}
				Common = Common.Left(L);
			}
			QLOwnConsole::Print(TEXT("]") + Typed);
			for (int32 I = 0; I < Names.Num() && I < 40; ++I)
			{
				QLOwnConsole::Print(TEXT("   ") + Names[I]);
			}
			InputBox->SetText(FText::FromString(Common));
		}
	}

	void Run(const FString& Line)
	{
		const FString Typed = Line.TrimStartAndEnd();
		// Quake: a leading "/" or "\" marks a command ("/players", "\give portalgun me")
		FString Command = Typed;
		while (Command.StartsWith(TEXT("/")) || Command.StartsWith(TEXT("\\")))
		{
			Command = Command.Mid(1).TrimStart();
		}
		if (Command.IsEmpty())
		{
			return;
		}
		History.Remove(Typed);
		History.Add(Typed);
		HistoryIndex = -1;
		QLOwnConsole::Print(TEXT("]") + Typed);
		APlayerController* PC = Owner.Get();
		if (!PC)
		{
			return;
		}
		// a cvar alone: its value and help, like Quake
		if (!Command.Contains(TEXT(" ")))
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Command))
			{
				QLOwnConsole::Print(FString::Printf(TEXT("\"%s\" is \"%s\""), *Command, *Var->GetString()));
				QLOwnConsole::Print(FString(TEXT("   ")) + Var->GetHelp());
				return;
			}
		}
		// online, a server setting goes to the server for its admin; everybody else hears that only the admin changes it
		if (AQLPlayerController* QLPC = Cast<AQLPlayerController>(PC); QLPC && QLPC->RouteServerSetting(Command))
		{
			return;
		}
		const FString Result = PC->ConsoleCommand(Command, false);
		TArray<FString> Lines;
		Result.ParseIntoArrayLines(Lines);
		for (const FString& L : Lines)
		{
			QLOwnConsole::Print(L);
		}
	}

	class SQLOwnConsoleInput : public SEditableTextBox
	{
	public:
		virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override
		{
			const FKey Key = Event.GetKey();
			if (Key == EKeys::Escape)
			{
				QLOwnConsole::Toggle(Owner.Get());
				return FReply::Handled();
			}
			if (Key == EKeys::Tab)
			{
				Complete();
				return FReply::Handled();
			}
			if ((Key == EKeys::Up || Key == EKeys::Down) && History.Num() > 0)
			{
				HistoryIndex = HistoryIndex < 0 ? History.Num() : HistoryIndex;
				HistoryIndex = FMath::Clamp(HistoryIndex + (Key == EKeys::Up ? -1 : 1), 0, History.Num());
				SetText(FText::FromString(History.IsValidIndex(HistoryIndex) ? History[HistoryIndex] : FString()));
				return FReply::Handled();
			}
			return SEditableTextBox::OnKeyDown(Geometry, Event);
		}
	};
}

namespace
{
	// the console keys of the engine's console (Tilde, Caret: ^ / degree on German keyboards)
	class FQLConsoleKeys : public IInputProcessor
	{
		// ~ (Tilde), and on a German keyboard ^ / degree: that key comes as a dead key named "^" (its character with the
		// dead-key bit set), not as EKeys::Caret
		static bool IsConsoleKey(const FKeyEvent& Event)
		{
			const FKey Key = Event.GetKey();
			if (Key == EKeys::Tilde || Key == EKeys::Caret)
			{
				return true;
			}
			const FString Name = Key.ToString();
			if (Name == TEXT("^") || Name == TEXT("`") || Name == TEXT("°"))
			{
				return true;
			}
			const uint32 Char = Event.GetCharacter();
			if ((Char & 0x80000000u) != 0 && ((Char & 0xFFFFu) == '^' || (Char & 0xFFFFu) == '`'))
			{
				return true;
			}
#if PLATFORM_WINDOWS
			// like Quake Live: the key below Escape on every keyboard layout (scan code 0x29: ^ German, § Swiss,
			// ² French, ` US), not the key that happens to carry a "^" (on a Swiss keyboard: next to Backspace)
			return Event.GetKeyCode() != 0 && ::MapVirtualKeyW(Event.GetKeyCode(), MAPVK_VK_TO_VSC) == 0x29;
#else
			return false;
#endif
		}

	public:
		virtual void Tick(const float, FSlateApplication&, TSharedRef<ICursor>) override {}
		virtual bool HandleKeyDownEvent(FSlateApplication&, const FKeyEvent& Event) override
		{
			// while it is open: Tab completes, Up / Down walk the history (Slate would move the focus with them)
			if (QLOwnConsole::IsOpen() && InputBox.IsValid())
			{
				const FKey Key = Event.GetKey();
				if (Key == EKeys::Tab)
				{
					Complete();
					return true;
				}
				if ((Key == EKeys::Up || Key == EKeys::Down) && History.Num() > 0)
				{
					HistoryIndex = HistoryIndex < 0 ? History.Num() : HistoryIndex;
					HistoryIndex = FMath::Clamp(HistoryIndex + (Key == EKeys::Up ? -1 : 1), 0, History.Num());
					InputBox->SetText(FText::FromString(History.IsValidIndex(HistoryIndex) ? History[HistoryIndex] : FString()));
					return true;
				}
			}
			if (!IsConsoleKey(Event) || Event.IsRepeat() || !GEngine || !GEngine->GameViewport)
			{
				return false;
			}
			UWorld* World = GEngine->GameViewport->GetWorld();
			QLOwnConsole::Toggle(World ? World->GetFirstPlayerController() : nullptr);
			return true;
		}
		virtual const TCHAR* GetDebugName() const override { return TEXT("QLConsoleKeys"); }
	};
}

namespace QLOwnConsole
{
	void InstallKeyHook()
	{
		static bool bInstalled = false;
		if (bInstalled || !IsNeeded() || !FSlateApplication::IsInitialized())
		{
			return;
		}
		bInstalled = true;
		FSlateApplication::Get().RegisterInputPreProcessor(MakeShared<FQLConsoleKeys>());
	}

	bool IsNeeded()
	{
		static const bool bNeeded = !ALLOW_CONSOLE || CVarOwnConsole.GetValueOnGameThread() != 0;
		return bNeeded;
	}

	bool IsOpen()
	{
		if (Panel.IsValid() && !Owner.IsValid())
		{
			Toggle(nullptr); // the map changed while it was open
		}
		return Panel.IsValid();
	}

	void Print(const FString& Line, const FLinearColor& Color)
	{
		Output.Add(FLine{ Line, FDateTime::Now(), Color });
		if (Output.Num() > 500)
		{
			Output.RemoveAt(0, Output.Num() - 500);
		}
		AddOutputLine(Output.Last());
	}

	void Toggle(APlayerController* PC)
	{
		static bool bHooked = false;
		if (!bHooked)
		{
			bHooked = true;
			FCoreUObjectDelegates::PreLoadMap.AddLambda([](const FString&) { if (Panel.IsValid()) { Toggle(nullptr); } });
		}
		if (!GEngine || !GEngine->GameViewport || !FSlateApplication::IsInitialized())
		{
			return;
		}
		if (Panel.IsValid())
		{
			GEngine->GameViewport->RemoveViewportWidgetContent(Panel.ToSharedRef());
			Panel.Reset();
			OutputBox.Reset();
			InputBox.Reset();
			if (APlayerController* Old = Owner.Get())
			{
				Old->SetInputMode(FInputModeGameOnly());
			}
			Owner.Reset();
			FSlateApplication::Get().SetAllUserFocusToGameViewport();
			return;
		}
		if (!PC)
		{
			return;
		}
		Owner = PC;
		TSharedRef<SEditableTextBox> Box = SNew(SQLOwnConsoleInput)
			.Font(ConsoleFont())
			.ClearKeyboardFocusOnCommit(false)
			.SelectAllTextWhenFocused(false)
			.OnTextChanged_Lambda([](const FText& Text)
			{
				// the toggle keys' characters (^, the degree sign, `) never stay in the line
				const FString S = Text.ToString();
				FString Clean = S.Replace(TEXT("^"), TEXT("")).Replace(TEXT("°"), TEXT("")).Replace(TEXT("`"), TEXT(""));
				if (bJustOpened && !Clean.IsEmpty())
				{
					// the first letter after opening carries the dead ^: back to the plain letter
					static const TCHAR* const Hat = TEXT("âêîôûÂÊÎÔÛ");
					static const TCHAR* const Plain = TEXT("aeiouAEIOU");
					for (int32 I = 0; I < 10; ++I)
					{
						if (Clean[0] == Hat[I])
						{
							Clean[0] = Plain[I];
						}
					}
					bJustOpened = false;
				}
				if (Clean != S && InputBox.IsValid())
				{
					InputBox->SetText(FText::FromString(Clean));
				}
			})
			.OnTextCommitted_Lambda([](const FText& Text, ETextCommit::Type How)
			{
				if (How == ETextCommit::OnEnter)
				{
					Run(Text.ToString());
					if (InputBox.IsValid())
					{
						InputBox->SetText(FText::GetEmpty());
						FSlateApplication::Get().SetKeyboardFocus(InputBox);
					}
				}
			});
		InputBox = Box;
		bJustOpened = true;
		OutputBox = SNew(SScrollBox);
		for (const FLine& Line : Output)
		{
			AddOutputLine(Line);
		}
		// con_height: the console's part of the screen, the rest stays empty (live, at any resolution and DPI scale)
		auto Height = []() { return FMath::Clamp(CVarHeight.GetValueOnGameThread(), 0.1f, 1.f); };
		Panel = SNew(SVerticalBox)
			+ SVerticalBox::Slot().FillHeight(TAttribute<float>::CreateLambda(Height))
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
				.BorderBackgroundColor_Lambda([]() { return FLinearColor(0.02f, 0.02f, 0.03f, FMath::Clamp(CVarOpacity.GetValueOnGameThread(), 0.f, 1.f)); })
				.Padding(FMargin(8.f, 6.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().FillHeight(1.f)[ OutputBox.ToSharedRef() ]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[ Box ]
				]
			]
			+ SVerticalBox::Slot().FillHeight(TAttribute<float>::CreateLambda([Height]() { return 1.f - Height(); }))
			[
				SNew(SSpacer)
			];
		GEngine->GameViewport->AddViewportWidgetContent(Panel.ToSharedRef(), 2000);
		PC->FlushPressedKeys();
		FInputModeUIOnly Mode;
		Mode.SetWidgetToFocus(Box);
		PC->SetInputMode(Mode);
		FSlateApplication::Get().SetKeyboardFocus(Box);
		OutputBox->ScrollToEnd();
	}
}

namespace
{
	// the key hook as soon as the engine (and Slate) is up: the main menu and every other screen get it
	struct FInstallAtStart
	{
		FInstallAtStart()
		{
			FCoreDelegates::GetOnPostEngineInit().AddLambda([]() { QLOwnConsole::InstallKeyHook(); });
		}
	} InstallAtStart;

	FAutoConsoleCommandWithWorld QLConsoleCommand(TEXT("qlconsole"), TEXT("Opens the game's own console (the one the packaged Shipping build uses)."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			QLOwnConsole::Toggle(World ? World->GetFirstPlayerController() : nullptr);
		}));

	// condump [file]: Quake Live's console dump - the console's text (the last 500 lines, with their times) into
	// baseq3/<file> (only a file name; .txt when it has no extension)
	FAutoConsoleCommandWithWorldArgsAndOutputDevice CondumpCommand(TEXT("condump"),
		TEXT("condump [file]: saves the console's text (the last 500 lines) as baseq3/<file>, default condump.txt - like Quake Live."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*, FOutputDevice& Ar)
		{
			FString Name = Args.Num() > 0 ? FPaths::GetCleanFilename(Args[0].TrimQuotes()) : FString();
			if (Name.IsEmpty())
			{
				Name = TEXT("condump.txt");
			}
			if (FPaths::GetExtension(Name).IsEmpty())
			{
				Name += TEXT(".txt");
			}
			FString Text;
			for (const FLine& Line : Output)
			{
				Text += Line.Time.ToString(TEXT("[%H:%M:%S] ")) + Line.Text + TEXT("\r\n");
			}
			const FString Path = FPaths::ConvertRelativePathToFull(FQLQuakeFS::ProjectBaseDir() / Name);
			if (FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				Ar.Log(FString::Printf(TEXT("condump: %d lines saved to %s"), Output.Num(), *Path));
			}
			else
			{
				Ar.Log(TEXT("condump: cannot write ") + Path);
			}
		}));
}
