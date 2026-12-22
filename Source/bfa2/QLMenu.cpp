#include "QLMenu.h"

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Components/AudioComponent.h"
#include "Containers/Ticker.h"
#include "QLBspMap.h"
#include "QLConfig.h"
#include "QLFileDialog.h"
#include "QLCvars.h"
#include "QLQuakeAssets.h"
#include "QLCore.h"
#include "QLDiag.h"
#include "QLFactories.h"
#include "QLGameState.h"
#include "QLMovementComponent.h"
#include "QLPawn.h"
#include "QLPlayerController.h"
#include "QLPlayerState.h"
#include "QLOptions.h"
#include "QLQuakeFS.h"
#include "HAL/FileManager.h"
#include "QLQuakeSounds.h"
#include "QLQuakeHud.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Images/SImage.h"
#include "Brushes/SlateColorBrush.h"
#include "UObject/StrongObjectPtr.h"
#include "Engine/Texture2D.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	// online: the server's maps for the Call Vote window (QLMenu::SetServerMaps)
	TArray<FString> GServerMaps;

	IConsoleVariable* FindVar(const FString& Name)
	{
		return IConsoleManager::Get().FindConsoleVariable(*Name);
	}

	FString GetVar(const FString& Name)
	{
		const IConsoleVariable* Var = FindVar(Name);
		return Var ? Var->GetString() : FString();
	}

	void SetVar(const FString& Name, const FString& Value)
	{
		if (IConsoleVariable* Var = FindVar(Name))
		{
			Var->Set(*Value, ECVF_SetByConsole);
		}
		if (Name.Equals(TEXT("cg_hudFiles"), ESearchCase::IgnoreCase))
		{
			FQLQuakeHud::Get().Reload();
		}
	}

	FSlateFontInfo Font(int32 Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}

	const FLinearColor Accent(1.f, 0.6f, 0.12f);         // Quake Live's orange
	const FLinearColor PanelColor(0.015f, 0.015f, 0.02f, 0.94f);
	const FLinearColor RowColor(1.f, 1.f, 1.f, 0.04f);
	const FLinearColor DimText(0.6f, 0.6f, 0.65f);

	bool SameValue(const FString& A, const FString& B)
	{
		if (A.Equals(B, ESearchCase::IgnoreCase))
		{
			return true;
		}
		return A.IsNumeric() && B.IsNumeric() && FMath::IsNearlyEqual(FCString::Atof(*A), FCString::Atof(*B), 1e-4f);
	}

	const FSlateBrush* White()
	{
		return FCoreStyle::Get().GetBrush("WhiteBrush");
	}

	// The keys bound to a command, Quake names ("MOUSE1, SPACE")
	FString KeysOf(const FString& Command)
	{
		TArray<FString> Keys;
		for (const TPair<FString, FString>& Bind : QLConfig::Binds())
		{
			if (Bind.Value.Equals(Command, ESearchCase::IgnoreCase))
			{
				Keys.Add(Bind.Key);
			}
		}
		Keys.Sort();
		return Keys.Num() > 0 ? FString::Join(Keys, TEXT(", ")) : FString(TEXT("—"));
	}
}

// Takes the next key, mouse button or wheel turn for a bind (Escape cancels).
class SQLKeyCatcher : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SQLKeyCatcher) {}
	SLATE_EVENT(TDelegate<void(FKey)>, OnKey)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		OnKey = InArgs._OnKey;
		ChildSlot
		[
			SNew(SBorder)
			.BorderImage(White())
			.BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.75f))
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Font(Font(22, true))
				.ColorAndOpacity(Accent)
				.Text(FText::FromString(TEXT("Press a key, a mouse button or turn the mouse wheel ... (Escape = cancel)")))
			]
		];
	}

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& Event) override { OnKey.ExecuteIfBound(Event.GetKey()); return FReply::Handled(); }
	virtual FReply OnMouseButtonDown(const FGeometry&, const FPointerEvent& Event) override { OnKey.ExecuteIfBound(Event.GetEffectingButton()); return FReply::Handled(); }
	virtual FReply OnMouseWheel(const FGeometry&, const FPointerEvent& Event) override
	{
		OnKey.ExecuteIfBound(Event.GetWheelDelta() > 0.f ? EKeys::MouseScrollUp : EKeys::MouseScrollDown);
		return FReply::Handled();
	}

private:
	TDelegate<void(FKey)> OnKey;
};

class SQLMenu : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SQLMenu) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, APlayerController* InController, bool bInFrontEnd)
	{
		Controller = InController;
		bFrontEnd = bInFrontEnd;
		ChildSlot
		[
			SAssignNew(Root, SOverlay)
			+ SOverlay::Slot()
			[
				SNew(SBorder)
				.BorderImage(White())
				.BorderBackgroundColor(bFrontEnd ? FLinearColor(0.f, 0.f, 0.f, 0.62f) : FLinearColor(0.f, 0.f, 0.f, 0.45f))
			]
			+ SOverlay::Slot()
			[
				SAssignNew(Body, SBox)
			]
		];
		ShowMain();
	}

	virtual bool SupportsKeyboardFocus() const override { return true; }

	virtual ~SQLMenu() override
	{
		if (UAudioComponent* Playing = Music.Get())
		{
			Playing->Stop();
		}
	}

	// the main menu's music: on while cg_menuMusic is 1 (switched in the options right away)
	virtual void Tick(const FGeometry& Geometry, const double CurrentTime, const float DeltaTime) override
	{
		SCompoundWidget::Tick(Geometry, CurrentTime, DeltaTime);
		// Call Vote: two levelshots per frame (the visible tiles ask for theirs)
		for (int32 Loads = 0; Loads < 2 && LevelshotQueue.Num() > 0; ++Loads)
		{
			const FString Map = LevelshotQueue[0];
			LevelshotQueue.RemoveAt(0);
			FLevelshot& Shot = Levelshots.FindOrAdd(Map);
			if (UTexture2D* Texture = FQLQuakeAssets::Get().LoadQuakeImage(TEXT("levelshots/") + Map, true, 1))
			{
				Shot.Texture.Reset(Texture);
				Shot.Brush = MakeShared<FSlateBrush>();
				Shot.Brush->SetResourceObject(Texture);
				Shot.Brush->ImageSize = FVector2D(208.f, 156.f);
			}
		}
		if (bPendingHost)
		{
			bPendingHost = false;
			ShowHost();
		}
		if (!bFrontEnd)
		{
			return;
		}
		// s_musicVolume (Quake Live's music volume, 0 = none) sets its loudness, live
		const float Volume = QLCvars::MusicVolume();
		const bool bWanted = FCString::Atoi(*GetVar(TEXT("cg_menuMusic"))) != 0 && Volume > 0.f;
		UAudioComponent* Playing = Music.Get();
		if (Playing && !Playing->IsPlaying())
		{
			Music.Reset(); // a song ended: the next one of the folder below
			Playing = nullptr;
		}
		if (!Playing && !PlayingSong.IsEmpty())
		{
			QLSound::Forget(PlayingSong); // songs are big: only the one playing stays decoded
			PlayingSong.Reset();
		}
		if (bWanted && !Playing && FPlatformTime::Seconds() >= NextMusicTry)
		{
			APlayerController* PC = Controller.Get();
			// every .mp3 / .ogg / .wav in baseq3/music, in turn (mainmenu.ogg first); read again before each song,
			// so songs copied in while the game runs play from the next song on
			TArray<FString> Files;
			IFileManager::Get().FindFiles(Files, *(FQLQuakeFS::ProjectBaseDir() / TEXT("music") / TEXT("*.*")), true, false);
			Files.Sort([](const FString& A, const FString& B) { return A.Equals(TEXT("mainmenu.ogg"), ESearchCase::IgnoreCase) || (!B.Equals(TEXT("mainmenu.ogg"), ESearchCase::IgnoreCase) && A < B); });
			TArray<FString> Songs;
			for (const FString& File : Files)
			{
				if (File.EndsWith(TEXT(".ogg"), ESearchCase::IgnoreCase) || File.EndsWith(TEXT(".wav"), ESearchCase::IgnoreCase) || File.EndsWith(TEXT(".mp3"), ESearchCase::IgnoreCase))
				{
					Songs.Add(TEXT("music/") + File);
				}
			}
			// one song after the other (a single song repeats); a song that does not play is skipped
			for (int32 Tries = 0; PC && PC->GetRootComponent() && Tries < Songs.Num() && !Music.IsValid(); ++Tries)
			{
				const FString& Song = Songs[NextSong % Songs.Num()];
				NextSong = (NextSong + 1) % Songs.Num();
				Music = QLSound::PlayLoop(PC->GetRootComponent(), Song, true, Volume, nullptr, false);
				if (Music.IsValid())
				{
					PlayingSong = Song;
				}
				else
				{
					QLSound::Forget(Song);
				}
			}
			if (!Music.IsValid())
			{
				NextMusicTry = FPlatformTime::Seconds() + 10.0; // nothing to play: the folder is looked at again later
			}
		}
		else if (!bWanted && Playing)
		{
			Playing->Stop();
			Music.Reset();
		}
		else if (Playing && !FMath::IsNearlyEqual(Playing->VolumeMultiplier, Volume))
		{
			Playing->SetVolumeMultiplier(Volume);
		}
	}

	virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override
	{
		if (Event.GetKey() == EKeys::Escape)
		{
			if (bMultiplayerPage)
			{
				ShowMultiplayer(); // Join / Start Server: back to the two tiles
			}
			else if (bOptions)
			{
				ShowMain();
			}
			else if (!bFrontEnd)
			{
				QLMenu::Close();
			}
			return FReply::Handled();
		}
		return SCompoundWidget::OnKeyDown(Geometry, Event);
	}

	// test: a page straight away (0 the main menu)
	void ShowPage(int32 Index)
	{
		if (Index == -3)
		{
			ShowHost();
		}
		else if (Index == -2)
		{
			ShowJoin();
		}
		else if (Index < 0)
		{
			ShowMultiplayer();
		}
		else if (Index == 0)
		{
			ShowMain();
		}
		else
		{
			static const EQLOptionPage Pages[] = { EQLOptionPage::Game, EQLOptionPage::Game, EQLOptionPage::Video, EQLOptionPage::Keys, EQLOptionPage::Rules,
				EQLOptionPage::Physics, EQLOptionPage::NewCmds, EQLOptionPage::Import };
			ShowOptions(Pages[FMath::Clamp(Index, 1, 7)]);
		}
	}

	// test: the Start Server page with this map and mode, then its "Start Server" button
	void TestHost(const FString& Map, const FString& Factory)
	{
		HostMap = Map;
		HostFactory = Factory;
		bHostChoiceLoaded = true;
		ShowHost();
		Command(TEXT("startserver ") + HostMap);
	}

private:
	TWeakObjectPtr<APlayerController> Controller;
	bool bFrontEnd = false; // the start level's main menu
	// Call Vote
	struct FLevelshot
	{
		TStrongObjectPtr<UTexture2D> Texture;
		TSharedPtr<FSlateBrush> Brush;
	};
	TMap<FString, FLevelshot> Levelshots;
	TArray<FString> LevelshotQueue;
	FSlateColorBrush NoLevelshot{ FLinearColor(0.06f, 0.06f, 0.07f) };
	TSharedPtr<SWrapBox> VoteTiles;
	FString VoteFilter;
	FString VoteFactory;
	TWeakObjectPtr<UAudioComponent> Music;
	FString PlayingSong;   // its game path (music/...), freed when it ends
	int32 NextSong = 0;    // baseq3/music, played in turn
	double NextMusicTry = 0.0;
	FString JoinAddress = TEXT("127.0.0.1");
	FString HostMap = TEXT("eyetoeye");
	FString HostFactory = TEXT("ffa");
	bool bHostChoiceLoaded = false; // HostMap / HostFactory read from ui_hostMap / ui_hostFactory (the last server started)
	FString JoinHint;
	TSharedPtr<SEditableTextBox> PasswordBox;
	bool bPendingHost = false;
	bool bMultiplayerPage = false;       // on Join Server / Start Server (Escape goes back to Multiplayer)           // the host page again after a combo box closed (not inside its callback)
	TSharedPtr<SOverlay> Root;
	TSharedPtr<SBox> Body;
	TSharedPtr<SWidget> Catcher;
	bool bOptions = false;
	EQLOptionPage Page = EQLOptionPage::Game;
	FString ExecName = TEXT("repconfig.cfg");
	FString ExecResult;
	// Import Configs: the Quake Live folder typed / picked, the single configs to import, what the last import did
	FString ImportFolder;
	TArray<FString> ImportFiles;
	TArray<FString> ImportLog;
	// the choices of the combo boxes (the boxes keep pointers to them)
	TArray<TSharedPtr<TArray<TSharedPtr<FQLOptionChoice>>>> ChoiceLists;

	TSharedRef<SWidget> MenuButton(const FString& Label, TFunction<void()> Action, int32 Size = 18)
	{
		return SNew(SBox)
			.MinDesiredWidth(Size > 16 ? 360.f : 0.f)
			.Padding(FMargin(0.f, 4.f))
			[
				SNew(SButton)
				.HAlign(HAlign_Center)
				.ContentPadding(FMargin(16.f, 8.f))
				.OnClicked_Lambda([Action]() { Action(); return FReply::Handled(); })
				[
					SNew(STextBlock).Font(Font(Size, true)).Text(FText::FromString(Label))
				]
			];
	}

	void Command(const FString& Line)
	{
		if (APlayerController* PC = Controller.Get())
		{
			PC->ConsoleCommand(Line);
		}
	}

	// connect to a server; with "password" set it goes along (g_password of private servers)
	void Join(const FString& Address)
	{
		const FString Password = GetVar(TEXT("password")).TrimStartAndEnd();
		Command(TEXT("open ") + Address + (Password.IsEmpty() ? FString() : TEXT("?password=") + Password));
	}

	void ShowFrontEnd()
	{
		Body->SetContent(
			SNew(SBox)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SVerticalBox)
				// only the name, nothing under it but the menu (user, 17.11.)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 40.f)
				[
					SNew(STextBlock).Font(Font(64, true)).ColorAndOpacity(Accent).Text(FText::FromString(TEXT("ARENA")))
				]
				// the packaged game ships no Quake Live files: where to put them
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 16.f)
				[
					SNew(STextBlock).Font(Font(15, true)).ColorAndOpacity(FLinearColor(1.f, 0.35f, 0.3f)).Justification(ETextJustify::Center)
					.Visibility_Lambda([]() { return FQLQuakeFS::Get().HasQuakeLiveFiles() ? EVisibility::Collapsed : EVisibility::Visible; })
					.Text(FText::FromString(FString::Printf(TEXT("Quake Live files not found.\nCopy pak00.pk3 from your Quake Live folder (Steam\\steamapps\\common\\Quake Live\\baseq3) into\n%s\nand start the game again."),
						*FQLQuakeFS::ProjectBaseDir())))
				]
				// why the last connection failed (wrong password, full, no answer)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 16.f)
				[
					SNew(STextBlock).Font(Font(15, true)).ColorAndOpacity(FLinearColor(1.f, 0.35f, 0.3f))
					.Visibility_Lambda([]() { return QLMenu::LastConnectError().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
					.Text_Lambda([]() { return FText::FromString(QLMenu::LastConnectError()); })
				]
				+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Multiplayer"), [this]() { ShowMultiplayer(); }, 22) ]
				+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Options"), [this]() { ShowOptions(EQLOptionPage::Game); }, 22) ]
				+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Quit"), [this]() { Command(TEXT("quit")); }, 22) ]
			]);
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}

	TSharedRef<SWidget> ChoiceBox(TSharedPtr<TArray<TSharedPtr<FQLOptionChoice>>> Choices, FString* Target, TFunction<void()> OnChange = nullptr)
	{
		ChoiceLists.Add(Choices);
		return SNew(SComboBox<TSharedPtr<FQLOptionChoice>>)
			.OptionsSource(Choices.Get())
			.OnGenerateWidget_Lambda([](TSharedPtr<FQLOptionChoice> C) { return SNew(STextBlock).Font(Font(14)).Text(FText::FromString(C->Label)); })
			.OnSelectionChanged_Lambda([Target, OnChange](TSharedPtr<FQLOptionChoice> C, ESelectInfo::Type)
			{
				if (C.IsValid() && *Target != C->Value)
				{
					*Target = C->Value;
					if (OnChange)
					{
						OnChange();
					}
				}
			})
			[
				SNew(STextBlock).Font(Font(14)).Text_Lambda([Target, Choices]()
				{
					for (const TSharedPtr<FQLOptionChoice>& C : *Choices)
					{
						if (C->Value == *Target)
						{
							return FText::FromString(C->Label);
						}
					}
					return FText::FromString(*Target);
				})
			];
	}

	// Multiplayer: two tiles
	TSharedRef<SWidget> Tile(const FString& Title, const FString& Text, TFunction<void()> Action)
	{
		return SNew(SBox)
			.WidthOverride(340.f)
			.HeightOverride(200.f)
			.Padding(FMargin(12.f))
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FLinearColor(0.22f, 0.2f, 0.18f))
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				.OnClicked_Lambda([Action]() { Action(); return FReply::Handled(); })
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 12.f)
					[
						SNew(STextBlock).Font(Font(26, true)).ColorAndOpacity(Accent).Text(FText::FromString(Title))
					]
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
					[
						SNew(STextBlock).Font(Font(13)).ColorAndOpacity(FLinearColor(0.85f, 0.85f, 0.88f)).Justification(ETextJustify::Center)
						.WrapTextAt(280.f).Text(FText::FromString(Text))
					]
				]
			];
	}

	void ShowMultiplayer()
	{
		bMultiplayerPage = false;
		QLMenu::ClearConnectError();
		bOptions = true;
		ChoiceLists.Reset();
		Body->SetContent(
			SNew(SBox)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 20.f)
				[
					SNew(STextBlock).Font(Font(34, true)).ColorAndOpacity(Accent).Text(FText::FromString(TEXT("MULTIPLAYER")))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()[ Tile(TEXT("Join Server"), TEXT("Connect to a server by its address (IP:port)."), [this]() { ShowJoin(); }) ]
					+ SHorizontalBox::Slot().AutoWidth()[ Tile(TEXT("Start Server"), TEXT("Host yourself: set map, game mode, rules, physics and weapons."), [this]() { ShowHost(); }) ]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 16.f, 0.f, 0.f)[ MenuButton(TEXT("Back"), [this]() { ShowMain(); }, 14) ]
			]);
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}

	// Join Server: only an address field (no server list, no master server) and the password of private servers
	void ShowJoin()
	{
		bOptions = true;
		bMultiplayerPage = true;
		ChoiceLists.Reset();
		JoinHint.Reset();
		Body->SetContent(
			SNew(SBox)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SBorder)
				.BorderImage(White())
				.BorderBackgroundColor(PanelColor)
				.Padding(FMargin(32.f, 24.f))
				[
					SNew(SBox).WidthOverride(820.f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)
						[
							SNew(STextBlock).Font(Font(26, true)).ColorAndOpacity(Accent).Text(FText::FromString(TEXT("JOIN SERVER")))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)
						[
							SNew(STextBlock).Font(Font(12)).ColorAndOpacity(DimText).WrapTextAt(800.f)
							.Text(FText::FromString(TEXT("Enter the server's address, e.g. 203.0.113.5:7777 (port 7777 if left out). Password only for private servers.")))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
							[
								SNew(STextBlock).Font(Font(14)).Text(FText::FromString(TEXT("Address")))
							]
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(SEditableTextBox)
								.Font(Font(14))
								.Text_Lambda([this]() { return FText::FromString(JoinAddress); })
								.OnTextChanged_Lambda([this](const FText& Text) { JoinAddress = Text.ToString().TrimStartAndEnd(); })
								.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type How)
								{
									JoinAddress = Text.ToString().TrimStartAndEnd();
									if (How == ETextCommit::OnEnter && !JoinAddress.IsEmpty())
									{
										Join(JoinAddress);
									}
								})
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(14.f, 0.f, 8.f, 0.f)
							[
								SNew(STextBlock).Font(Font(14)).Text(FText::FromString(TEXT("Password")))
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								SNew(SBox).WidthOverride(150.f)
								[
									SAssignNew(PasswordBox, SEditableTextBox)
									.Font(Font(14))
									.IsPassword(true)
									.Text_Lambda([]() { return FText::FromString(GetVar(TEXT("password"))); })
									.OnTextChanged_Lambda([](const FText& Text) { SetVar(TEXT("password"), Text.ToString()); })
									.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type How)
									{
										SetVar(TEXT("password"), Text.ToString());
										if (How == ETextCommit::OnEnter && !JoinAddress.IsEmpty())
										{
											Join(JoinAddress);
										}
									})
								]
							]
							+ SHorizontalBox::Slot().AutoWidth().Padding(10.f, 0.f, 0.f, 0.f)[ MenuButton(TEXT("Connect"), [this]() { if (!JoinAddress.IsEmpty()) { Join(JoinAddress); } }, 14) ]
							+ SHorizontalBox::Slot().AutoWidth().Padding(10.f, 0.f, 0.f, 0.f)[ MenuButton(TEXT("Back"), [this]() { ShowMultiplayer(); }, 14) ]
						]
					]
				]
			]);
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}

	// Server starten: name, map, mode, then the rules and the physics & weapons right here (they belong to the server)
	void ShowHost()
	{
		bOptions = true;
		bMultiplayerPage = true;
		ChoiceLists.Reset();
		// the map and mode of the last server started (first time: eyetoeye, CA PQL VAMP if that factory is there)
		if (!bHostChoiceLoaded)
		{
			bHostChoiceLoaded = true;
			const FString LastMap = GetVar(TEXT("ui_hostMap")).TrimStartAndEnd();
			const FString LastFactory = GetVar(TEXT("ui_hostFactory")).TrimStartAndEnd();
			if (!LastMap.IsEmpty())
			{
				HostMap = LastMap;
			}
			if (FQLFactories::Get().Find(LastFactory))
			{
				HostFactory = LastFactory;
			}
		}
		// the chosen mode's factory now, so the values below are the ones the server starts with (startserver keeps them)
		FQLFactories::Get().Apply(HostFactory);
		TSharedPtr<TArray<TSharedPtr<FQLOptionChoice>>> Maps = MakeShared<TArray<TSharedPtr<FQLOptionChoice>>>();
		for (const FString& Map : FQLQuakeFS::Get().MapNames())
		{
			Maps->Add(MakeShared<FQLOptionChoice>(FQLOptionChoice{ Map, Map }));
		}
		TSharedPtr<TArray<TSharedPtr<FQLOptionChoice>>> Modes = MakeShared<TArray<TSharedPtr<FQLOptionChoice>>>();
		for (const FQLFactory& Factory : FQLFactories::Get().All())
		{
			Modes->Add(MakeShared<FQLOptionChoice>(FQLOptionChoice{ FQLFactories::Get().DisplayName(Factory), Factory.Id }));
		}

		TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
		auto Heading = [&List](const TCHAR* Text, bool bFirst)
		{
			List->AddSlot().AutoHeight().Padding(FMargin(8.f, bFirst ? 4.f : 22.f, 8.f, 6.f))
			[
				SNew(STextBlock).Font(Font(18, true)).ColorAndOpacity(Accent).Text(FText::FromString(Text))
			];
		};
		auto Line = [&List](const TCHAR* Label, TSharedRef<SWidget> Widget, const TCHAR* Help)
		{
			List->AddSlot().AutoHeight().Padding(0.f, 1.f)
			[
				SNew(SBorder).BorderImage(White()).BorderBackgroundColor(RowColor).Padding(FMargin(8.f, 5.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[ SNew(SBox).WidthOverride(250.f)[ SNew(STextBlock).Font(Font(14)).Text(FText::FromString(Label)) ] ]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[ SNew(SBox).WidthOverride(300.f)[ Widget ] ]
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(16.f, 0.f, 0.f, 0.f)
					[
						SNew(STextBlock).Font(Font(12)).ColorAndOpacity(FLinearColor(0.82f, 0.82f, 0.85f)).AutoWrapText(true).Text(FText::FromString(Help))
					]
				]
			];
		};
		Heading(TEXT("Server"), true);
		Line(TEXT("Server name"), SNew(SEditableTextBox).Font(Font(13))
			.Text_Lambda([]() { return FText::FromString(GetVar(TEXT("sv_hostname"))); })
			.OnTextCommitted_Lambda([](const FText& Text, ETextCommit::Type) { SetVar(TEXT("sv_hostname"), Text.ToString()); }),
			TEXT("Your server's name (sv_hostname)."));
		Line(TEXT("Password"), SNew(SEditableTextBox).Font(Font(13))
			.Text_Lambda([]() { return FText::FromString(GetVar(TEXT("g_password"))); })
			.OnTextCommitted_Lambda([](const FText& Text, ETextCommit::Type) { SetVar(TEXT("g_password"), Text.ToString().TrimStartAndEnd()); }),
			TEXT("Empty = anyone can join. With a password = private: the server is listed as [Password], only who knows it gets in (g_password)."));
		Line(TEXT("Map"), ChoiceBox(Maps, &HostMap), TEXT("All Quake maps from your Quake Live files and the workshop."));
		Line(TEXT("Game mode"), ChoiceBox(Modes, &HostFactory, [this]() { bPendingHost = true; }), TEXT("Sets the rules of the mode (factory); you can adjust them below."));
		Line(TEXT("Max players"), SNew(SSpinBox<float>).Font(Font(13)).MinValue(2.f).MaxValue(32.f).MinSliderValue(2.f).MaxSliderValue(32.f).Delta(1.f)
			.Value_Lambda([]() { return FCString::Atof(*GetVar(TEXT("sv_maxclients"))); })
			.OnValueCommitted_Lambda([](float Value, ETextCommit::Type) { SetVar(TEXT("sv_maxclients"), FString::FromInt(FMath::RoundToInt32(Value))); }),
			TEXT("More players are turned away (sv_maxclients). Bots do not count."));
		int32 Row = 0;
		for (const EQLOptionPage Section : { EQLOptionPage::Rules, EQLOptionPage::Physics })
		{
			FString Sub;
			Heading(Section == EQLOptionPage::Rules ? TEXT("Rules") : TEXT("Physics & Weapons"), false);
			for (const FQLOption& Option : QLOptions::All())
			{
				if (Option.Page != Section)
				{
					continue;
				}
				if (Option.Section != Sub)
				{
					Sub = Option.Section;
					List->AddSlot().AutoHeight().Padding(FMargin(8.f, 10.f, 8.f, 4.f))
					[
						SNew(STextBlock).Font(Font(14, true)).ColorAndOpacity(FLinearColor(0.9f, 0.75f, 0.5f)).Text(FText::FromString(Sub))
					];
				}
				List->AddSlot().AutoHeight()[ MakeRow(Option, Row++) ];
			}
		}

		Body->SetContent(
			SNew(SBox)
			.Padding(FMargin(60.f, 40.f))
			[
				SNew(SBorder)
				.BorderImage(White())
				.BorderBackgroundColor(PanelColor)
				.Padding(FMargin(20.f, 16.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock).Font(Font(24, true)).ColorAndOpacity(Accent).Text(FText::FromString(TEXT("START SERVER")))
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 8.f, 0.f)[ MenuButton(TEXT("Reset rules"), [this]() { ShowHost(); }, 14) ]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 8.f, 0.f)[ MenuButton(TEXT("Back"), [this]() { ShowMultiplayer(); }, 14) ]
						+ SHorizontalBox::Slot().AutoWidth()[ MenuButton(TEXT("Start Server"), [this]()
						{
							SetVar(TEXT("ui_hostMap"), HostMap);
							SetVar(TEXT("ui_hostFactory"), HostFactory);
							Command(TEXT("startserver ") + HostMap);
						}, 16) ]
					]
					+ SVerticalBox::Slot().FillHeight(1.f)
					[
						SNew(SScrollBox) + SScrollBox::Slot()[ List ]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)
					[
						SNew(STextBlock).Font(Font(12)).ColorAndOpacity(DimText).WrapTextAt(1100.f)
						.Text(FText::FromString(TEXT("You play on the server yourself. Others join with your IP address (Multiplayer -> Join Server, or connect <IP> in the console). For players from the internet, forward UDP 7777 in your router. Bots: addbot in the console.")))
					]
				]
			]);
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}

	// Call Vote (the in-game menu): every map as a tile with its levelshot; a click calls "callvote map <map> [mode]"
	// on the server, everyone votes with F1 / F2
	void ShowCallVote()
	{
		bOptions = true; // Escape: back to the menu
		bMultiplayerPage = false;
		ChoiceLists.Reset();
		TSharedPtr<TArray<TSharedPtr<FQLOptionChoice>>> Modes = MakeShared<TArray<TSharedPtr<FQLOptionChoice>>>();
		Modes->Add(MakeShared<FQLOptionChoice>(FQLOptionChoice{ TEXT("The current mode"), FString() }));
		for (const FQLFactory& Factory : FQLFactories::Get().All())
		{
			Modes->Add(MakeShared<FQLOptionChoice>(FQLOptionChoice{ FQLFactories::Get().DisplayName(Factory), Factory.Id }));
		}
		VoteTiles = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(10.f, 10.f));
		if (AQLPlayerController* QLPC = Cast<AQLPlayerController>(Controller.Get()); QLPC && QLPC->GetWorld() && QLPC->GetWorld()->GetNetMode() == NM_Client)
		{
			QLPC->RequestServerMaps(); // the answer fills the tiles again (QLMenu::SetServerMaps)
		}
		FillVoteTiles();
		Body->SetContent(
			SNew(SBox)
			.Padding(FMargin(60.f, 40.f))
			[
				SNew(SBorder)
				.BorderImage(White())
				.BorderBackgroundColor(PanelColor)
				.Padding(FMargin(20.f, 16.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock).Font(Font(24, true)).ColorAndOpacity(Accent).Text(FText::FromString(TEXT("CALL VOTE")))
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 8.f, 0.f)
						[
							SNew(SBox).WidthOverride(220.f)
							[
								SNew(SEditableTextBox).Font(Font(13)).HintText(FText::FromString(TEXT("Search a map")))
								.OnTextChanged_Lambda([this](const FText& Text) { VoteFilter = Text.ToString().TrimStartAndEnd(); FillVoteTiles(); })
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 8.f, 0.f)
						[
							SNew(SBox).WidthOverride(280.f)[ ChoiceBox(Modes, &VoteFactory) ]
						]
						+ SHorizontalBox::Slot().AutoWidth()[ MenuButton(TEXT("Back"), [this]() { ShowMain(); }, 14) ]
					]
					+ SVerticalBox::Slot().FillHeight(1.f)
					[
						SNew(SScrollBox) + SScrollBox::Slot()[ VoteTiles.ToSharedRef() ]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)
					[
						SNew(STextBlock).Font(Font(12)).ColorAndOpacity(DimText)
						.Text(FText::FromString(TEXT("Click a map: the vote starts for everyone (F1 yes, F2 no). Mode: the server's current one, or pick another.")))
					]
				]
			]);
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}

public:
	// the server's map list arrived (QLMenu::SetServerMaps)
	void RefreshVoteTiles() { FillVoteTiles(); }
private:

	void FillVoteTiles()
	{
		if (!VoteTiles.IsValid())
		{
			return;
		}
		VoteTiles->ClearChildren();
		// online: the server's maps (the ones a vote can change to; a map you lack is downloaded), offline your own
		const APlayerController* PC = Controller.Get();
		const bool bOnline = PC && PC->GetWorld() && PC->GetWorld()->GetNetMode() == NM_Client;
		const TArray<FString> Maps = bOnline ? GServerMaps : FQLQuakeFS::Get().MapNames();
		if (bOnline && Maps.Num() == 0)
		{
			VoteTiles->AddSlot()[ SNew(STextBlock).Font(Font(14)).ColorAndOpacity(DimText).Text(FText::FromString(TEXT("Asking the server for its maps..."))) ];
		}
		for (const FString& Map : Maps)
		{
			if (!VoteFilter.IsEmpty() && !Map.Contains(VoteFilter))
			{
				continue;
			}
			VoteTiles->AddSlot()
			[
				SNew(SButton)
				.ContentPadding(FMargin(4.f))
				.OnClicked_Lambda([this, Map]()
				{
					Command(VoteFactory.IsEmpty() ? FString::Printf(TEXT("callvote map %s"), *Map) : FString::Printf(TEXT("callvote map %s %s"), *Map, *VoteFactory));
					QLMenu::Close();
					return FReply::Handled();
				})
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox).WidthOverride(208.f).HeightOverride(156.f)
						[
							SNew(SImage).Image_Lambda([this, Map]() { return Levelshot(Map); })
						]
					]
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 4.f, 0.f, 2.f)
					[
						SNew(STextBlock).Font(Font(13, true)).Text(FText::FromString(Map))
					]
				]
			];
		}
	}

	// a map's levelshot once it is loaded (a dark square until then)
	const FSlateBrush* Levelshot(const FString& Map)
	{
		if (const FLevelshot* Found = Levelshots.Find(Map))
		{
			return Found->Brush.IsValid() ? Found->Brush.Get() : &NoLevelshot;
		}
		LevelshotQueue.AddUnique(Map);
		return &NoLevelshot;
	}

	void ShowMain()
	{
		bOptions = false;
		bMultiplayerPage = false;
		ChoiceLists.Reset();
		if (bFrontEnd)
		{
			ShowFrontEnd();
			return;
		}
		// playing or watching (Quake Live's in-game menu: join a team / spectate)
		const APlayerController* PC = Controller.Get();
		const AQLPawn* Own = PC ? Cast<AQLPawn>(PC->GetPawn()) : nullptr;
		const AQLGameState* GameState = PC && PC->GetWorld() ? PC->GetWorld()->GetGameState<AQLGameState>() : nullptr;
		const bool bSpectator = Own && Own->GetQLMovement() && Own->GetQLMovement()->IsSpectator();
		const bool bTeams = GameState && GameState->IsTeamMode();
		TSharedRef<SVerticalBox> TeamButtons = SNew(SVerticalBox);
		auto TeamButton = [this, &TeamButtons](const TCHAR* Label, const TCHAR* Line)
		{
			const FString Cmd = Line;
			TeamButtons->AddSlot().AutoHeight()[ MenuButton(Label, [this, Cmd]() { Command(Cmd); QLMenu::Close(); }) ];
		};
		if (Own && bTeams)
		{
			if (bSpectator || Own->GetTeam() != EQLTeam::Red)
			{
				TeamButton(TEXT("Join Red"), TEXT("team red"));
			}
			if (bSpectator || Own->GetTeam() != EQLTeam::Blue)
			{
				TeamButton(TEXT("Join Blue"), TEXT("team blue"));
			}
			if (bSpectator)
			{
				TeamButton(TEXT("Auto Join"), TEXT("team auto"));
			}
		}
		else if (Own && bSpectator)
		{
			TeamButton(TEXT("Join Game"), TEXT("join"));
		}
		if (Own && !bSpectator)
		{
			TeamButton(TEXT("Spectate"), TEXT("team spec"));
		}
		Body->SetContent(
			SNew(SBox)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SBorder)
				.BorderImage(White())
				.BorderBackgroundColor(PanelColor)
				.Padding(FMargin(48.f, 32.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 20.f)
					[
						SNew(STextBlock).Font(Font(30, true)).ColorAndOpacity(Accent).Text(FText::FromString(TEXT("MENU")))
					]
					+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Resume"), []() { QLMenu::Close(); }) ]
					+ SVerticalBox::Slot().AutoHeight()[ TeamButtons ]
					+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Call Vote"), [this]() { ShowCallVote(); }) ]
					+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Options"), [this]() { ShowOptions(EQLOptionPage::Game); }) ]
					+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Main Menu"), [this]() { Command(TEXT("open /Game/Maps/MainMenu")); }) ]
					+ SVerticalBox::Slot().AutoHeight()[ MenuButton(TEXT("Quit"), [this]()
					{
						if (APlayerController* PC = Controller.Get())
						{
							PC->ConsoleCommand(TEXT("quit"));
						}
					}) ]
				]
			]);
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}

	void ShowOptions(EQLOptionPage InPage)
	{
		bOptions = true;
		bMultiplayerPage = false;
		Page = InPage;
		ChoiceLists.Reset();
		TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
		FString Section;
		int32 Row = 0;
		for (const FQLOption& Option : QLOptions::All())
		{
			if (Option.Page != Page)
			{
				continue;
			}
			if (Option.Section != Section)
			{
				Section = Option.Section;
				List->AddSlot().AutoHeight().Padding(FMargin(8.f, Row == 0 ? 4.f : 18.f, 8.f, 6.f))
				[
					SNew(STextBlock).Font(Font(16, true)).ColorAndOpacity(Accent).Text(FText::FromString(Section))
				];
			}
			List->AddSlot().AutoHeight()[ MakeRow(Option, Row++) ];
		}
		if (Page == EQLOptionPage::Import)
		{
			FillImportPage(List);
		}

		auto Tab = [this](const TCHAR* Label, EQLOptionPage Target)
		{
			const bool bCurrent = Page == Target;
			return SNew(SBox).Padding(FMargin(4.f, 0.f))
			[
				SNew(SButton)
				.ContentPadding(FMargin(18.f, 6.f))
				.ButtonColorAndOpacity(bCurrent ? Accent : FLinearColor(0.35f, 0.35f, 0.38f))
				.OnClicked_Lambda([this, Target]() { ShowOptions(Target); return FReply::Handled(); })
				[
					SNew(STextBlock).Font(Font(15, true)).Text(FText::FromString(Label))
				]
			];
		};

		Body->SetContent(
			SNew(SBox)
			.Padding(FMargin(60.f, 40.f))
			[
				SNew(SBorder)
				.BorderImage(White())
				.BorderBackgroundColor(PanelColor)
				.Padding(FMargin(20.f, 16.f))
				[
					SNew(SVerticalBox)
					// title and pages
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 24.f, 0.f)
						[
							SNew(STextBlock).Font(Font(24, true)).ColorAndOpacity(Accent).Text(FText::FromString(TEXT("OPTIONS")))
						]
						+ SHorizontalBox::Slot().AutoWidth()[ Tab(TEXT("Game"), EQLOptionPage::Game) ]
						+ SHorizontalBox::Slot().AutoWidth()[ Tab(TEXT("Video"), EQLOptionPage::Video) ]
						+ SHorizontalBox::Slot().AutoWidth()[ Tab(TEXT("Keys"), EQLOptionPage::Keys) ]
						+ SHorizontalBox::Slot().AutoWidth()[ Tab(TEXT("New Commands"), EQLOptionPage::NewCmds) ]
						+ SHorizontalBox::Slot().AutoWidth()[ Tab(TEXT("Import Configs"), EQLOptionPage::Import) ]
						+ SHorizontalBox::Slot().FillWidth(1.f)
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 8.f, 0.f)
						[
							Page == EQLOptionPage::NewCmds || Page == EQLOptionPage::Import ? SNullWidget::NullWidget : MenuButton(TEXT("Defaults"), [this]()
							{
								QLOptions::ResetPage(Page);
								ShowOptions(Page);
							}, 14)
						]
						+ SHorizontalBox::Slot().AutoWidth()[ MenuButton(TEXT("Back"), [this]() { ShowMain(); }, 14) ]
					]
					// the options
					+ SVerticalBox::Slot().FillHeight(1.f)
					[
						SNew(SScrollBox) + SScrollBox::Slot()[ List ]
					]
					// where it is saved (own configs go into the game's config folder, see the install guide)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)
					[
						SNew(STextBlock).Font(Font(12)).ColorAndOpacity(DimText).AutoWrapText(true)
						.Text_Lambda([this]()
						{
							if ((Page == EQLOptionPage::Rules || Page == EQLOptionPage::Physics) && Controller.IsValid() && Controller->GetWorld()
								&& Controller->GetWorld()->GetNetMode() == NM_Client)
							{
								return FText::FromString(TEXT("Online the server's rules count: changes here stay on your PC. Only the server admin changes them (server.cfg, or the console / !rcon with baseq3/admin.key)."));
							}
							if (Page == EQLOptionPage::Rules || Page == EQLOptionPage::Physics)
							{
								return FText::FromString(TEXT("Applies at once (offline you are the server), but is not saved: pm_preset and the factory set these values again on map load."));
							}
							if (Page == EQLOptionPage::Import)
							{
								return FText::FromString(TEXT("Imported settings are saved like any change (settings.cfg)."));
							}
							if (Page == EQLOptionPage::NewCmds)
							{
								return FText::FromString(TEXT("What this game adds to Quake Live. Only shown here: set them on the Game and Video pages or in the console (~)."));
							}
							return FText::FromString(FString::Printf(TEXT("Everything is saved at once: %s/settings.cfg and video.cfg"), *QLConfig::ConfigDir()));
						})
					]
				]
			]);
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}

	// Options -> Import Configs
	void FillImportPage(const TSharedRef<SVerticalBox>& List)
	{
		APlayerController* PC = Controller.Get();
		const TFunction<void(const FString&)> Console = [PC](const FString& Command)
		{
			if (PC)
			{
				PC->ConsoleCommand(Command, false);
			}
		};
		auto Heading = [&List](const TCHAR* Text)
		{
			List->AddSlot().AutoHeight().Padding(FMargin(8.f, 14.f, 8.f, 6.f))[ SNew(STextBlock).Font(Font(16, true)).ColorAndOpacity(Accent).Text(FText::FromString(Text)) ];
		};
		auto Note = [&List](const FString& Text, const FLinearColor& Color = FLinearColor(0.82f, 0.82f, 0.85f))
		{
			List->AddSlot().AutoHeight().Padding(FMargin(8.f, 2.f))[ SNew(STextBlock).Font(Font(12)).ColorAndOpacity(Color).AutoWrapText(true).Text(FText::FromString(Text)) ];
		};

		// 2. single configs from anywhere
		Heading(TEXT("Import configs"));
		Note(TEXT("Add your configs (several at once, from anywhere, e.g. your Quake Live folder Steam\\steamapps\\common\\Quake Live\\<number>\\baseq3), then Import: "
			"they run one after the other, if two set the same thing the newer file wins. For your HUD also add its file (baseq3\\ui\\<name>.cfg): it is copied with its ui folder and used. "
			"Quake Live's pak00.pk3 goes into the game's baseq3 folder."));
		Note(TEXT("A config that names its HUD (cg_hudFiles) brings the HUD along when its ui folder lies next to the config. "
			"Quake Live's low-detail picture settings (r_picmip, r_vertexLight, bloom off ...) are not taken, so the picture stays sharp and lit; tick the box below to take them too."));
		List->AddSlot().AutoHeight().Padding(FMargin(8.f, 4.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SCheckBox)
				.IsChecked_Lambda([]() { return GetVar(TEXT("cl_importLowDetail")) == TEXT("1") ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([](ECheckBoxState NewState) { SetVar(TEXT("cl_importLowDetail"), NewState == ECheckBoxState::Checked ? TEXT("1") : TEXT("0")); })
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f)
			[
				SNew(STextBlock).Font(Font(13)).Text(FText::FromString(TEXT("Also import the low-detail picture settings (blurry textures, flat light, like low-detail Quake Live)")))
			]
		];
		List->AddSlot().AutoHeight().Padding(FMargin(8.f, 6.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[ MenuButton(TEXT("Add configs..."), [this]()
			{
				TArray<FString> Files;
				if (QLFileDialog::PickFiles(TEXT("Configs to import"), TEXT("Quake configs (*.cfg)"), TEXT("*.cfg"), Files))
				{
					for (const FString& File : Files)
					{
						ImportFiles.AddUnique(File);
					}
				}
				ShowOptions(Page);
			}, 13) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)[ MenuButton(TEXT("Import"), [this, Console]()
			{
				ImportLog.Reset();
				if (ImportFiles.Num() == 0)
				{
					ImportLog.Add(TEXT("No configs in the list."));
				}
				QLConfig::ImportConfigs(ImportFiles, Console, ImportLog);
				Console(TEXT("loadhud"));
				ShowOptions(Page);
			}, 13) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)[ MenuButton(TEXT("Clear list"), [this]()
			{
				ImportFiles.Reset();
				ShowOptions(Page);
			}, 13) ]
		];
		// the list, oldest first (the order they run in)
		TArray<FString> Sorted = ImportFiles;
		Sorted.Sort([](const FString& A, const FString& B) { return IFileManager::Get().GetTimeStamp(*A) < IFileManager::Get().GetTimeStamp(*B); });
		for (const FString& File : Sorted)
		{
			List->AddSlot().AutoHeight().Padding(FMargin(16.f, 1.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[ MenuButton(TEXT("x"), [this, File]() { ImportFiles.Remove(File); ShowOptions(Page); }, 11) ]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(8.f, 0.f)
				[
					SNew(STextBlock).Font(Font(12)).Text(FText::FromString(FString::Printf(TEXT("%s   (%s)"), *File,
						*IFileManager::Get().GetTimeStamp(*File).ToString(TEXT("%Y-%m-%d %H:%M")))))
				]
			];
		}

		// what the last import did
		if (ImportLog.Num() > 0)
		{
			Heading(TEXT("Result"));
			for (const FString& Line : ImportLog)
			{
				Note(Line);
			}
		}
	}

	void RunExec()
	{
		APlayerController* PC = Controller.Get();
		QLConfig::FExecResult Result;
		const bool bFound = QLConfig::ExecFile(ExecName, [PC](const FString& Command)
		{
			if (PC)
			{
				PC->ConsoleCommand(Command, false);
			}
		}, &Result);
		ExecResult = !bFound ? FString::Printf(TEXT("%s not found (searched in baseq3/, your Quake Live folder and the QL packs)."), *ExecName)
			: FString::Printf(TEXT("%s: %d settings, %d keys applied; %d cvars do not exist here (skipped)."), *ExecName, Result.Cvars, Result.Binds,
				Result.UnknownCvars.Num());
		ShowOptions(Page);
	}

	TSharedRef<SWidget> MakeRow(const FQLOption& Option, int32 Row)
	{
		const bool bKey = Option.Page == EQLOptionPage::Keys;
		FString Help = Option.Help;
		if (Option.bNextMap && !Help.Contains(TEXT("map load")))
		{
			Help += TEXT(" Applies on the next map load.");
		}
		const FString CvarText = bKey ? FString() : Option.Type == EQLOptionType::Resolution ? FString(TEXT("r_customWidth / r_customHeight")) : Option.Cvar;
		return SNew(SBorder)
			.BorderImage(White())
			.BorderBackgroundColor(Row % 2 == 0 ? RowColor : FLinearColor::Transparent)
			.Padding(FMargin(8.f, 5.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(250.f)
					[
						SNew(STextBlock).Font(Font(14)).Text(FText::FromString(Option.Label))
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(bKey ? 420.f : 300.f)
					[
						bKey ? MakeKeyControl(Option) : MakeControl(Option)
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(16.f, 0.f, 0.f, 0.f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Font(Font(12)).ColorAndOpacity(FLinearColor(0.82f, 0.82f, 0.85f)).AutoWrapText(true).Text(FText::FromString(Help))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Font(Font(10)).ColorAndOpacity(DimText).Text(FText::FromString(CvarText))
					]
				]
			];
	}

	TSharedRef<SWidget> MakeControl(const FQLOption& Option)
	{
		const FString Cvar = Option.Cvar;
		switch (Option.Type)
		{
		case EQLOptionType::Bool:
			return SNew(SCheckBox)
				.IsChecked_Lambda([Cvar]() { return FCString::Atof(*GetVar(Cvar)) != 0.f ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([Cvar](ECheckBoxState State) { SetVar(Cvar, State == ECheckBoxState::Checked ? TEXT("1") : TEXT("0")); });

		case EQLOptionType::Range:
			return SNew(SSpinBox<float>)
				.Font(Font(13))
				.MinValue(Option.Min)
				.MaxValue(Option.Max)
				.MinSliderValue(Option.Min)
				.MaxSliderValue(Option.Max)
				.Delta(Option.Step)
				.Value_Lambda([Cvar]() { return FCString::Atof(*GetVar(Cvar)); })
				.OnValueChanged_Lambda([Cvar](float Value) { SetVar(Cvar, FString::SanitizeFloat(Value)); })
				.OnValueCommitted_Lambda([Cvar](float Value, ETextCommit::Type) { SetVar(Cvar, FString::SanitizeFloat(Value)); });

		case EQLOptionType::Info:
			return SNew(STextBlock)
				.Font(Font(13, true))
				.Text_Lambda([Cvar]()
				{
					IConsoleObject* Object = IConsoleManager::Get().FindConsoleObject(*Cvar);
					return FText::FromString(Object && Object->AsVariable() ? FString::Printf(TEXT("= %s"), *Object->AsVariable()->GetString()) : FString(TEXT("command")));
				});

		case EQLOptionType::Text:
			return SNew(SEditableTextBox)
				.Font(Font(13))
				.Text_Lambda([Cvar]() { return FText::FromString(GetVar(Cvar)); })
				.OnTextCommitted_Lambda([Cvar](const FText& Text, ETextCommit::Type) { SetVar(Cvar, Text.ToString()); });

		case EQLOptionType::Resolution:
		{
			TSharedPtr<TArray<TSharedPtr<FQLOptionChoice>>> Choices = MakeShared<TArray<TSharedPtr<FQLOptionChoice>>>();
			Choices->Add(MakeShared<FQLOptionChoice>(FQLOptionChoice{ TEXT("Desktop"), TEXT("0x0") }));
			TArray<FIntPoint> Resolutions;
			UKismetSystemLibrary::GetSupportedFullscreenResolutions(Resolutions);
			for (int32 I = Resolutions.Num() - 1; I >= 0; --I)
			{
				const FString Value = FString::Printf(TEXT("%dx%d"), Resolutions[I].X, Resolutions[I].Y);
				if (!Choices->ContainsByPredicate([&Value](const TSharedPtr<FQLOptionChoice>& C) { return C->Value == Value; }))
				{
					Choices->Add(MakeShared<FQLOptionChoice>(FQLOptionChoice{ Value.Replace(TEXT("x"), TEXT(" × ")), Value }));
				}
			}
			ChoiceLists.Add(Choices);
			return SNew(SComboBox<TSharedPtr<FQLOptionChoice>>)
				.OptionsSource(Choices.Get())
				.OnGenerateWidget_Lambda([](TSharedPtr<FQLOptionChoice> C) { return SNew(STextBlock).Font(Font(13)).Text(FText::FromString(C->Label)); })
				.OnSelectionChanged_Lambda([](TSharedPtr<FQLOptionChoice> C, ESelectInfo::Type)
				{
					FString W, H;
					if (C.IsValid() && C->Value.Split(TEXT("x"), &W, &H))
					{
						SetVar(TEXT("r_customWidth"), W);
						SetVar(TEXT("r_customHeight"), H);
					}
				})
				[
					SNew(STextBlock).Font(Font(13)).Text_Lambda([]()
					{
						const int32 W = FCString::Atoi(*GetVar(TEXT("r_customWidth")));
						const int32 H = FCString::Atoi(*GetVar(TEXT("r_customHeight")));
						return FText::FromString(W > 0 && H > 0 ? FString::Printf(TEXT("%d × %d"), W, H) : FString(TEXT("Desktop")));
					})
				];
		}

		case EQLOptionType::Choice:
		default:
		{
			TSharedPtr<TArray<TSharedPtr<FQLOptionChoice>>> Choices = MakeShared<TArray<TSharedPtr<FQLOptionChoice>>>();
			for (const FQLOptionChoice& C : Option.Choices)
			{
				Choices->Add(MakeShared<FQLOptionChoice>(C));
			}
			if (Option.bModels)
			{
				// every player model in the Quake files (a folder with a lower.md3)
				for (const FString& Path : FQLQuakeFS::Get().List(TEXT("models/players"), TEXT("/lower.md3")))
				{
					TArray<FString> Parts;
					Path.ParseIntoArray(Parts, TEXT("/"));
					if (Parts.Num() == 4 && !Choices->ContainsByPredicate([&Parts](const TSharedPtr<FQLOptionChoice>& C) { return C->Value == Parts[2]; }))
					{
						FString Label = Parts[2];
						Label[0] = FChar::ToUpper(Label[0]);
						Choices->Add(MakeShared<FQLOptionChoice>(FQLOptionChoice{ Label, Parts[2] }));
					}
				}
			}
			ChoiceLists.Add(Choices);
			return SNew(SComboBox<TSharedPtr<FQLOptionChoice>>)
				.OptionsSource(Choices.Get())
				.OnGenerateWidget_Lambda([](TSharedPtr<FQLOptionChoice> C) { return SNew(STextBlock).Font(Font(13)).Text(FText::FromString(C->Label)); })
				.OnSelectionChanged_Lambda([Cvar](TSharedPtr<FQLOptionChoice> C, ESelectInfo::Type)
				{
					if (C.IsValid())
					{
						SetVar(Cvar, C->Value);
					}
				})
				[
					SNew(STextBlock).Font(Font(13)).Text_Lambda([Cvar, Choices]()
					{
						// the label of the current value; a value the list does not have as it is
						const FString Value = GetVar(Cvar);
						for (const TSharedPtr<FQLOptionChoice>& C : *Choices)
						{
							if (SameValue(C->Value, Value))
							{
								return FText::FromString(C->Label);
							}
						}
						return FText::FromString(Value);
					})
				];
		}
		}
	}

	TSharedRef<SWidget> MakeKeyControl(const FQLOption& Option)
	{
		const FString Command = Option.Cvar;
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(SButton)
				.ContentPadding(FMargin(10.f, 4.f))
				.OnClicked_Lambda([this, Command]() { StartCatch(Command); return FReply::Handled(); })
				[
					SNew(STextBlock).Font(Font(13, true)).Text_Lambda([Command]() { return FText::FromString(KeysOf(Command)); })
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6.f, 0.f, 0.f, 0.f)
			[
				SNew(SButton)
				.ContentPadding(FMargin(10.f, 4.f))
				.OnClicked_Lambda([Command]()
				{
					TArray<FString> Keys;
					for (const TPair<FString, FString>& Bind : QLConfig::Binds())
					{
						if (Bind.Value.Equals(Command, ESearchCase::IgnoreCase))
						{
							Keys.Add(Bind.Key);
						}
					}
					for (const FString& Key : Keys)
					{
						QLConfig::RemoveBind(Key);
					}
					QLConfig::SaveIfChanged();
					return FReply::Handled();
				})
				[
					SNew(STextBlock).Font(Font(12)).Text(FText::FromString(TEXT("Clear")))
				]
			];
	}

	void StartCatch(const FString& Command)
	{
		if (Catcher.IsValid())
		{
			return;
		}
		TSharedRef<SQLKeyCatcher> NewCatcher = SNew(SQLKeyCatcher).OnKey_Lambda([this, Command](FKey Key)
		{
			if (Key != EKeys::Escape)
			{
				const FString Quake = QLConfig::QuakeKeyName(Key.GetFName().ToString());
				if (!QLConfig::EngineKeyName(Quake).IsEmpty())
				{
					QLConfig::SetBind(Quake, Command);
					QLConfig::SaveIfChanged();
				}
			}
			EndCatch();
		});
		Catcher = NewCatcher;
		Root->AddSlot()[ NewCatcher ];
		FSlateApplication::Get().SetKeyboardFocus(NewCatcher);
	}

	void EndCatch()
	{
		if (TSharedPtr<SWidget> Old = Catcher)
		{
			Catcher.Reset();
			Root->RemoveSlot(Old.ToSharedRef());
		}
		FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
	}
};

namespace
{
	TSharedPtr<SQLMenu> Menu;
	TWeakObjectPtr<APlayerController> MenuController;
	FString ConnectError;

	// a failed join comes back to the start level: say why in the main menu
	void OnNetworkFailure(UWorld*, UNetDriver*, ENetworkFailure::Type Type, const FString& Error)
	{
		QLDiag::Line(FString::Printf(TEXT("QLJOIN failed (%s): %s"), ENetworkFailure::ToString(Type), *Error));
		if (Error.Contains(TEXT("Invalid password")))
		{
			ConnectError = TEXT("Wrong password.");
		}
		else if (Error.Contains(TEXT("Server is full")))
		{
			ConnectError = TEXT("The server is full.");
		}
		else if (Type == ENetworkFailure::ConnectionTimeout || Type == ENetworkFailure::PendingConnectionFailure)
		{
			ConnectError = FString::Printf(TEXT("Could not connect to the server%s"), Error.IsEmpty() ? TEXT(".") : *FString::Printf(TEXT(": %s"), *Error));
		}
		else if (Type == ENetworkFailure::ConnectionLost)
		{
			ConnectError = TEXT("The connection to the server was lost.");
		}
	}
}

namespace QLMenu
{
	void SetServerMaps(const TArray<FString>& Maps)
	{
		GServerMaps = Maps;
		if (Menu.IsValid())
		{
			Menu->RefreshVoteTiles();
		}
	}

	bool IsOpen()
	{
		if (Menu.IsValid() && !MenuController.IsValid())
		{
			Menu.Reset(); // the map changed under the menu
		}
		return Menu.IsValid();
	}

	const FString& LastConnectError()
	{
		return ConnectError;
	}

	void OpenMenu(APlayerController* PC, bool bFrontEnd)
	{
		static bool bHooked = false;
		if (!bHooked && GEngine)
		{
			bHooked = true;
			GEngine->OnNetworkFailure().AddStatic(&OnNetworkFailure);
			// the menu lives in the viewport, which outlasts a map change ("map xy" typed in the main menu's console):
			// it goes with the old map
			FCoreUObjectDelegates::PreLoadMap.AddLambda([](const FString&) { Close(); });
		}
		if (IsOpen() || !PC || !GEngine || !GEngine->GameViewport || !FSlateApplication::IsInitialized())
		{
			return;
		}
		Menu = SNew(SQLMenu, PC, bFrontEnd);
		MenuController = PC;
		GEngine->GameViewport->AddViewportWidgetContent(Menu.ToSharedRef(), 1000);
		PC->FlushPressedKeys();
		PC->SetShowMouseCursor(true);
		FInputModeUIOnly Mode;
		Mode.SetWidgetToFocus(Menu);
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		PC->SetInputMode(Mode);
	}

	void Open(APlayerController* PC)
	{
		OpenMenu(PC, false);
	}

	void OpenFrontEnd(APlayerController* PC)
	{
		OpenMenu(PC, true);
	}

	void ClearConnectError()
	{
		ConnectError.Reset();
	}

	void Close()
	{
		if (!Menu.IsValid())
		{
			return;
		}
		if (GEngine && GEngine->GameViewport)
		{
			GEngine->GameViewport->RemoveViewportWidgetContent(Menu.ToSharedRef());
		}
		Menu.Reset();
		if (APlayerController* PC = MenuController.Get())
		{
			PC->SetShowMouseCursor(false);
			PC->SetInputMode(FInputModeGameOnly());
		}
		MenuController.Reset();
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().SetAllUserFocusToGameViewport();
		}
	}

	void Toggle(APlayerController* PC)
	{
		if (IsOpen())
		{
			Close();
		}
		else
		{
			Open(PC);
		}
	}
}

namespace
{
	// testmenu <-3 server starten | -2 server beitreten | -1 multiplayer | 0 main | 1 Spiel | 2 Video | 3 Tasten> [seconds]:
	// [seconds] later a screenshot with the menu ("shot showui"): opens the menu on that page (screenshots of the menu)
	FAutoConsoleCommandWithWorldAndArgs CmdTestMenu(TEXT("testmenu"), TEXT("Test: testmenu <0 main, 1 game, 2 video, 3 keys>"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
			QLMenu::Open(PC);
			if (Menu.IsValid())
			{
				Menu->ShowPage(Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0);
			}
			if (Args.Num() > 1)
			{
				// through the viewport's world: still works after a map change (a failed join comes back)
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
				{
					if (GEngine && GEngine->GameViewport)
					{
						GEngine->GameViewport->ConsoleCommand(TEXT("shot showui"));
					}
					return false;
				}), FCString::Atof(*Args[1]));
			}
		}));

	// testhost <map> <factory id>: what the main menu's Start Server page does (mode chosen there, then "Start Server")
	FAutoConsoleCommandWithWorldAndArgs CmdTestHost(TEXT("testhost"), TEXT("Test: testhost <map> <factory id> = the menu's Start Server page and its button"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
			QLMenu::Open(PC);
			if (Menu.IsValid() && Args.Num() > 1)
			{
				Menu->TestHost(Args[0], Args[1]);
			}
		}));
}
