// The loading screen while a map loads (cg_loadingScreen): black, the map's levelshot and "LOADING <map>". The engine's
// movie player shows it while the level loads (the game thread is blocked then); after that it stays over the
// viewport until the Quake map is built (AQLBspMap::IsLoaded), so the half-built world is never seen. Not in the
// server software and not without rendering.

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/NetConnection.h"
#include "Engine/PendingNetGame.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "MoviePlayer.h"
#include "QLBspMap.h"
#include "QLDiag.h"
#include "QLQuakeAssets.h"
#include "Styling/CoreStyle.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	TAutoConsoleVariable<int32> CVarLoadingScreen(TEXT("cg_loadingScreen"), 1,
		TEXT("1 = a loading screen while a map loads (black, the map's levelshot and name) instead of the half-built picture; 0 = none."));

	TStrongObjectPtr<UTexture2D> Shot;
	FSlateBrush ShotBrush;
	FSlateBrush BlackBrush;
	FString ShownMap;
	TSharedPtr<SWidget> InViewport; // after the level load: until the Quake map stands
	FTSTicker::FDelegateHandle Waiting;
	double ShownSince = 0.0;

	bool Wanted()
	{
		return CVarLoadingScreen.GetValueOnGameThread() != 0 && !QLDiag::IsServerMode() && !IsRunningDedicatedServer() && FApp::CanEverRender()
			&& GEngine && GEngine->GameViewport && !FApp::IsUnattended();
	}

	// "bsp=<map>" in a travel URL
	FString BspOf(const FString& Url)
	{
		const int32 At = Url.Find(TEXT("bsp="), ESearchCase::IgnoreCase);
		if (At == INDEX_NONE)
		{
			return FString();
		}
		FString Rest = Url.Mid(At + 4);
		int32 End = INDEX_NONE;
		if (Rest.FindChar(TEXT('?'), End))
		{
			Rest.LeftInline(End);
		}
		return Rest.TrimStartAndEnd().ToLower();
	}

	// the map that is about to load (the server's travel URL; a client may not know it yet)
	FString TargetMap()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			FString Map = BspOf(Context.TravelURL);
			if (Map.IsEmpty() && Context.PendingNetGame)
			{
				Map = BspOf(Context.PendingNetGame->URL.ToString());
			}
			if (!Map.IsEmpty())
			{
				return Map;
			}
		}
		return FString();
	}

	void SetShot(const FString& Map)
	{
		ShownMap = Map;
		Shot.Reset();
		ShotBrush = FSlateBrush();
		if (Map.IsEmpty())
		{
			return;
		}
		if (UTexture2D* Texture = FQLQuakeAssets::Get().LoadQuakeImage(TEXT("levelshots/") + Map, true, 0))
		{
			Shot.Reset(Texture);
			ShotBrush.SetResourceObject(Texture);
			ShotBrush.ImageSize = FVector2D(Texture->GetSizeX(), Texture->GetSizeY());
		}
	}

	TSharedRef<SWidget> MakeScreen()
	{
		BlackBrush = FSlateBrush();
		BlackBrush.TintColor = FSlateColor(FLinearColor::Black);
		const FString Title = ShownMap.IsEmpty() ? FString(TEXT("LOADING")) : FString::Printf(TEXT("LOADING %s"), *ShownMap.ToUpper());
		TSharedRef<SOverlay> Screen = SNew(SOverlay)
			+ SOverlay::Slot()[ SNew(SImage).Image(&BlackBrush) ];
		if (Shot.IsValid())
		{
			Screen->AddSlot()
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				.Padding(FMargin(0.f, 0.f, 0.f, 80.f))
				[
					SNew(SBox).WidthOverride(800.f).HeightOverride(600.f)
					[
						SNew(SScaleBox).Stretch(EStretch::ScaleToFit)[ SNew(SImage).Image(&ShotBrush) ]
					]
				];
		}
		Screen->AddSlot()
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Bottom)
			.Padding(FMargin(0.f, 0.f, 0.f, 60.f))
			[
				SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Bold", 34)).ColorAndOpacity(FLinearColor(0.95f, 0.85f, 0.6f)).Text(FText::FromString(Title))
			];
		return Screen;
	}

	void RemoveFromViewport()
	{
		if (InViewport.IsValid() && GEngine && GEngine->GameViewport)
		{
			GEngine->GameViewport->RemoveViewportWidgetContent(InViewport.ToSharedRef());
		}
		InViewport.Reset();
		if (Waiting.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(Waiting);
			Waiting.Reset();
		}
	}

	void OnPreLoadMap(const FString&)
	{
		RemoveFromViewport();
		if (!Wanted() || !IsMoviePlayerEnabled())
		{
			return;
		}
		SetShot(TargetMap());
		FLoadingScreenAttributes Attributes;
		Attributes.bAutoCompleteWhenLoadingCompletes = true;
		Attributes.MinimumLoadingScreenDisplayTime = 0.f;
		Attributes.WidgetLoadingScreen = MakeScreen();
		GetMoviePlayer()->SetupLoadingScreen(Attributes);
	}

	void OnPostLoadMap(UWorld* World)
	{
		RemoveFromViewport();
		if (!World || !Wanted())
		{
			return;
		}
		// the Quake map is built after the level: the screen stays until it stands (at most 30 s)
		bool bBuilding = false;
		FString Map;
		for (TActorIterator<AQLBspMap> It(World); It; ++It)
		{
			bBuilding |= !It->IsLoaded();
			Map = It->GetBspName();
		}
		if (!bBuilding)
		{
			return;
		}
		if (!Map.IsEmpty() && Map.ToLower() != ShownMap)
		{
			SetShot(Map.ToLower()); // a client learns the map only with the level
		}
		InViewport = MakeScreen();
		GEngine->GameViewport->AddViewportWidgetContent(InViewport.ToSharedRef(), 10000);
		ShownSince = FPlatformTime::Seconds();
		const TWeakObjectPtr<UWorld> WeakWorld(World);
		Waiting = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakWorld](float)
		{
			UWorld* W = WeakWorld.Get();
			bool bDone = !W || FPlatformTime::Seconds() - ShownSince > 30.0;
			if (!bDone)
			{
				bDone = true;
				for (TActorIterator<AQLBspMap> It(W); It; ++It)
				{
					bDone &= It->IsLoaded();
				}
			}
			if (bDone)
			{
				Waiting.Reset(); // returning false removes this ticker
				if (InViewport.IsValid() && GEngine && GEngine->GameViewport)
				{
					GEngine->GameViewport->RemoveViewportWidgetContent(InViewport.ToSharedRef());
				}
				InViewport.Reset();
				return false;
			}
			return true;
		}));
	}

	struct FInstall
	{
		FInstall()
		{
			FCoreDelegates::GetOnPostEngineInit().AddLambda([]()
			{
				FCoreUObjectDelegates::PreLoadMap.AddStatic(&OnPreLoadMap);
				FCoreUObjectDelegates::PostLoadMapWithWorld.AddStatic(&OnPostLoadMap);
			});
		}
	} Install;
}
