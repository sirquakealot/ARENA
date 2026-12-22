#include "QLQuakeHud.h"

#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/FontFace.h"
#include "Engine/Texture2D.h"
#include "Fonts/CompositeFont.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "Rendering/SlateRenderer.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "QLCore.h"
#include "QLCvars.h"
#include "QLQuakeAssets.h"
#include "QLQuakeFS.h"
#include "QItems.h"
#include "QMoveTypes.h"

namespace
{
	TAutoConsoleVariable<FString> CVarHudFiles(TEXT("cg_hudFiles"), TEXT(""),
		TEXT("Quake Live HUD: the cfg that loads the .menu files (e.g. ui/r0berto2.cfg). Empty or none = the built-in HUD. A change loads the new HUD; loadhud reads the files again."));

	// Quake III menu constants (they come from ui/menudef.h too; these are the ones the drawing code needs)
	constexpr int32 WidescreenStretch = 0;
	constexpr int32 WidescreenLeft = 1;
	constexpr int32 WidescreenCenter = 2;
	constexpr int32 WidescreenRight = 3;
	constexpr int32 StyleFilled = 1;
	constexpr int32 StyleShader = 3;
	constexpr int32 BorderFull = 1;
	constexpr int32 AlignLeft = 0;
	constexpr int32 AlignCenter = 1;
	constexpr int32 AlignRight = 2;
	constexpr int32 TextBlink = 1;
	constexpr int32 TextPulse = 2;
	constexpr int32 TextShadowed = 3;
	constexpr int32 TextOutlined = 4;
	constexpr int32 TextOutlineShadowed = 5;
	constexpr int32 TextShadowedMore = 6;

	// ---------------------------------------------------------------------------------------------
	// Script text: comments, #include / #define, tokens

	struct FToken
	{
		FString Text;
		bool bString = false;
		int32 Line = 0;
	};

	FString ReadText(const FString& Path)
	{
		TArray<uint8> Bytes;
		if (!FQLQuakeFS::Get().ReadFile(Path, Bytes))
		{
			return FString();
		}
		// Latin-1 like Quake (HUD comments may hold umlauts)
		FString Text;
		Text.Reserve(Bytes.Num());
		for (const uint8 B : Bytes)
		{
			Text.AppendChar(static_cast<TCHAR>(B));
		}
		return Text;
	}

	FString StripComments(const FString& In)
	{
		FString Out;
		Out.Reserve(In.Len());
		bool bString = false;
		for (int32 I = 0; I < In.Len(); ++I)
		{
			const TCHAR C = In[I];
			if (bString)
			{
				Out.AppendChar(C);
				bString = C != TEXT('"') && C != TEXT('\n');
				continue;
			}
			if (C == TEXT('"'))
			{
				bString = true;
				Out.AppendChar(C);
				continue;
			}
			if (C == TEXT('/') && I + 1 < In.Len() && In[I + 1] == TEXT('/'))
			{
				while (I < In.Len() && In[I] != TEXT('\n'))
				{
					++I;
				}
				Out.AppendChar(TEXT('\n'));
				continue;
			}
			if (C == TEXT('/') && I + 1 < In.Len() && In[I + 1] == TEXT('*'))
			{
				I += 2;
				while (I + 1 < In.Len() && !(In[I] == TEXT('*') && In[I + 1] == TEXT('/')))
				{
					if (In[I] == TEXT('\n'))
					{
						Out.AppendChar(TEXT('\n'));
					}
					++I;
				}
				++I;
				continue;
			}
			Out.AppendChar(C);
		}
		return Out;
	}

	void TokenizeLine(const FString& Line, int32 LineNo, TArray<FToken>& Out)
	{
		int32 I = 0;
		while (I < Line.Len())
		{
			const TCHAR C = Line[I];
			if (FChar::IsWhitespace(C))
			{
				++I;
				continue;
			}
			if (C == TEXT('"'))
			{
				int32 J = I + 1;
				FString Text;
				while (J < Line.Len() && Line[J] != TEXT('"'))
				{
					Text.AppendChar(Line[J++]);
				}
				Out.Add(FToken{ Text, true, LineNo });
				I = J + 1;
				continue;
			}
			if (FCString::Strchr(TEXT("{}(),;"), C))
			{
				Out.Add(FToken{ FString::Chr(C), false, LineNo });
				++I;
				continue;
			}
			int32 J = I;
			while (J < Line.Len() && !FChar::IsWhitespace(Line[J]) && !FCString::Strchr(TEXT("{}(),;\""), Line[J]))
			{
				++J;
			}
			Out.Add(FToken{ Line.Mid(I, J - I), false, LineNo });
			I = J;
		}
	}

	struct FPreprocessor
	{
		TMap<FString, TArray<FToken>> Defines;
		TArray<FToken> Tokens;
		int32 LineCounter = 0;
		int32 Depth = 0;

		void Expand(const FToken& Token, int32 Level)
		{
			const TArray<FToken>* Macro = (!Token.bString && Level < 8) ? Defines.Find(Token.Text) : nullptr;
			if (!Macro)
			{
				Tokens.Add(Token);
				return;
			}
			for (FToken Part : *Macro)
			{
				Part.Line = Token.Line;
				Expand(Part, Level + 1);
			}
		}

		void Process(const FString& Text)
		{
			if (++Depth > 8)
			{
				--Depth;
				return;
			}
			TArray<FString> Lines;
			StripComments(Text).ParseIntoArray(Lines, TEXT("\n"), false);
			TArray<bool> Skip;
			for (const FString& Raw : Lines)
			{
				const FString Line = Raw.TrimStartAndEnd();
				const int32 LineNo = ++LineCounter;
				const bool bSkipping = Skip.Contains(true);
				if (Line.StartsWith(TEXT("#")))
				{
					TArray<FToken> Directive;
					TokenizeLine(Line.Mid(1), LineNo, Directive);
					if (Directive.Num() == 0)
					{
						continue;
					}
					const FString Command = Directive[0].Text.ToLower();
					if (Command == TEXT("ifdef") || Command == TEXT("ifndef"))
					{
						const bool bDefined = Directive.Num() > 1 && Defines.Contains(Directive[1].Text);
						Skip.Push(Command == TEXT("ifdef") ? !bDefined : bDefined);
					}
					else if (Command == TEXT("else") && Skip.Num() > 0)
					{
						Skip.Last() = !Skip.Last();
					}
					else if (Command == TEXT("endif") && Skip.Num() > 0)
					{
						Skip.Pop();
					}
					else if (bSkipping)
					{
						continue;
					}
					else if (Command == TEXT("define") && Directive.Num() > 1)
					{
						TArray<FToken> Body(Directive.GetData() + 2, Directive.Num() - 2);
						Defines.Add(Directive[1].Text, Body);
					}
					else if (Command == TEXT("undef") && Directive.Num() > 1)
					{
						Defines.Remove(Directive[1].Text);
					}
					else if (Command == TEXT("include") && Directive.Num() > 1)
					{
						const FString Included = ReadText(Directive[1].Text);
						if (Included.IsEmpty())
						{
							UE_LOG(LogQL, Warning, TEXT("Quake Live HUD: #include %s not found"), *Directive[1].Text);
						}
						Process(Included);
					}
					continue;
				}
				if (bSkipping)
				{
					continue;
				}
				TArray<FToken> LineTokens;
				TokenizeLine(Line, LineNo, LineTokens);
				for (const FToken& Token : LineTokens)
				{
					Expand(Token, 0);
				}
			}
			--Depth;
		}
	};

	float ParseNumber(const FString& Text)
	{
		if (Text.StartsWith(TEXT("0x"), ESearchCase::IgnoreCase))
		{
			return static_cast<float>(FParse::HexNumber(*Text.Mid(2)));
		}
		return FCString::Atof(*Text);
	}

	bool IsNumber(const FString& Text)
	{
		return Text.StartsWith(TEXT("0x"), ESearchCase::IgnoreCase) || Text.IsNumeric();
	}

	// ---------------------------------------------------------------------------------------------
	// Menus and items

	struct FRange
	{
		float Low = 0.f;
		float High = 0.f;
		FLinearColor Color;
	};

	struct FWindow
	{
		FString Name;
		float X = 0.f, Y = 0.f, W = 0.f, H = 0.f;
		bool bVisible = true;
		int32 Style = 0;
		int32 Border = 0;
		float BorderSize = 1.f;
		FLinearColor ForeColor = FLinearColor::White;
		bool bForeSet = false;
		FLinearColor BackColor = FLinearColor(0.f, 0.f, 0.f, 0.f);
		bool bBackSet = false;
		FLinearColor BorderColor = FLinearColor(0.f, 0.f, 0.f, 0.f);
		FString Background;
		uint32 ShowFlags = 0;
		int32 Widescreen = -1;
		FString CvarTest;
		TArray<FString> ShowCvar;
		TArray<FString> HideCvar;
		bool bShowCvar = false;
		bool bHideCvar = false;
	};

	struct FItem : FWindow
	{
		int32 OwnerDraw = 0;
		FString Text;
		float TextScale = 0.55f;
		int32 TextStyle = 0;
		int32 Align = 0;          // textalign: text items around rect.x
		int32 OwnerAlign = 0;     // align (Quake Live): ownerdraw numbers and timers
		bool bOwnerAlign = false;
		float TextAlignX = 0.f;
		float TextAlignY = 0.f;
		int32 Font = 0;
		float Special = 0.f;
		TArray<FRange> Ranges;
	};

	struct FMenu : FWindow
	{
		TArray<FItem> Items;
	};

	struct FParser
	{
		const TArray<FToken>& T;
		int32 P = 0;

		explicit FParser(const TArray<FToken>& InTokens) : T(InTokens) {}

		bool AtEnd() const { return P >= T.Num(); }
		const FToken& Peek() const { static const FToken None; return AtEnd() ? None : T[P]; }
		FToken Next() { return AtEnd() ? FToken() : T[P++]; }
		bool IsSymbol(const TCHAR* S) const { return !AtEnd() && !T[P].bString && T[P].Text == S; }
		bool Accept(const TCHAR* S)
		{
			if (IsSymbol(S))
			{
				++P;
				return true;
			}
			return false;
		}
		float Number() { return ParseNumber(Next().Text); }
		int32 Int() { return FMath::RoundToInt32(Number()); }
		FLinearColor Color()
		{
			const float R = Number();
			const float G = Number();
			const float B = Number();
			const float A = Number();
			return FLinearColor(R, G, B, A);
		}
		// { "a" "b" } or { a; b }
		TArray<FString> List()
		{
			TArray<FString> Out;
			if (!Accept(TEXT("{")))
			{
				return Out;
			}
			while (!AtEnd() && !IsSymbol(TEXT("}")))
			{
				const FToken Token = Next();
				if (Token.bString || (Token.Text != TEXT(";") && Token.Text != TEXT(",")))
				{
					Out.Add(Token.Text);
				}
			}
			Accept(TEXT("}"));
			return Out;
		}
		void SkipBlock()
		{
			if (!Accept(TEXT("{")))
			{
				return;
			}
			int32 Level = 1;
			while (!AtEnd() && Level > 0)
			{
				const FToken Token = Next();
				if (!Token.bString)
				{
					Level += Token.Text == TEXT("{") ? 1 : (Token.Text == TEXT("}") ? -1 : 0);
				}
			}
		}
		// an unknown keyword: its arguments are the rest of its line (and a block that starts there)
		void SkipRest(int32 Line)
		{
			while (!AtEnd() && T[P].Line == Line && !IsSymbol(TEXT("}")))
			{
				if (IsSymbol(TEXT("{")))
				{
					SkipBlock();
					return;
				}
				++P;
			}
			if (IsSymbol(TEXT("{")))
			{
				SkipBlock();
			}
		}
	};

	bool ParseWindowKey(FParser& Ps, const FString& Key, FWindow& W)
	{
		if (Key == TEXT("name")) { W.Name = Ps.Next().Text; return true; }
		if (Key == TEXT("rect")) { W.X = Ps.Number(); W.Y = Ps.Number(); W.W = Ps.Number(); W.H = Ps.Number(); return true; }
		if (Key == TEXT("visible")) { W.bVisible = Ps.Number() != 0.f; return true; }
		if (Key == TEXT("style")) { W.Style = Ps.Int(); return true; }
		if (Key == TEXT("border")) { W.Border = Ps.Int(); return true; }
		if (Key == TEXT("bordersize")) { W.BorderSize = Ps.Number(); return true; }
		if (Key == TEXT("forecolor")) { W.ForeColor = Ps.Color(); W.bForeSet = true; return true; }
		if (Key == TEXT("backcolor")) { W.BackColor = Ps.Color(); W.bBackSet = true; return true; }
		if (Key == TEXT("bordercolor")) { W.BorderColor = Ps.Color(); return true; }
		if (Key == TEXT("background")) { W.Background = Ps.Next().Text; return true; }
		if (Key == TEXT("ownerdrawflag")) { W.ShowFlags |= static_cast<uint32>(Ps.Number()); return true; }
		if (Key == TEXT("widescreen")) { W.Widescreen = Ps.Int(); return true; }
		if (Key == TEXT("cvartest")) { W.CvarTest = Ps.Next().Text.ToLower(); return true; }
		if (Key == TEXT("showcvar")) { W.ShowCvar = Ps.List(); W.bShowCvar = true; return true; }
		if (Key == TEXT("hidecvar")) { W.HideCvar = Ps.List(); W.bHideCvar = true; return true; }
		return false;
	}

	void ParseItem(FParser& Ps, FItem& Item)
	{
		if (!Ps.Accept(TEXT("{")))
		{
			return;
		}
		while (!Ps.AtEnd() && !Ps.IsSymbol(TEXT("}")))
		{
			const FToken KeyToken = Ps.Next();
			const FString Key = KeyToken.Text.ToLower();
			if (ParseWindowKey(Ps, Key, Item)) { continue; }
			if (Key == TEXT("ownerdraw")) { Item.OwnerDraw = Ps.Int(); continue; }
			if (Key == TEXT("text")) { Item.Text = Ps.Next().Text; continue; }
			if (Key == TEXT("textscale")) { Item.TextScale = Ps.Number(); continue; }
			if (Key == TEXT("textstyle")) { Item.TextStyle = Ps.Int(); continue; }
			if (Key == TEXT("textalign")) { Item.Align = Ps.Int(); continue; }
			if (Key == TEXT("align")) { Item.OwnerAlign = Ps.Int(); Item.bOwnerAlign = true; continue; }
			if (Key == TEXT("textalignx")) { Item.TextAlignX = Ps.Number(); continue; }
			if (Key == TEXT("textaligny")) { Item.TextAlignY = Ps.Number(); continue; }
			if (Key == TEXT("font")) { Item.Font = Ps.Int(); continue; }
			if (Key == TEXT("special")) { Item.Special = Ps.Number(); continue; }
			if (Key == TEXT("addcolorrange"))
			{
				FRange Range;
				Range.Low = Ps.Number();
				Range.High = Ps.Number();
				Range.Color = Ps.Color();
				if (Item.Ranges.Num() < 10) // Quake Live keeps at most 10
				{
					Item.Ranges.Add(Range);
				}
				continue;
			}
			if (Key == TEXT("decoration") || Key == TEXT("notselectable") || Key == TEXT("wrapped") || Key == TEXT("autowrapped") || Key == TEXT("horizontalscroll"))
			{
				continue;
			}
			Ps.SkipRest(KeyToken.Line);
		}
		Ps.Accept(TEXT("}"));
	}

	void ParseMenu(FParser& Ps, FMenu& Menu)
	{
		if (!Ps.Accept(TEXT("{")))
		{
			return;
		}
		while (!Ps.AtEnd() && !Ps.IsSymbol(TEXT("}")))
		{
			const FToken KeyToken = Ps.Next();
			const FString Key = KeyToken.Text.ToLower();
			if (ParseWindowKey(Ps, Key, Menu)) { continue; }
			if (Key == TEXT("itemdef"))
			{
				ParseItem(Ps, Menu.Items.AddDefaulted_GetRef());
				continue;
			}
			if (Key == TEXT("popup") || Key == TEXT("outofboundsclick"))
			{
				continue;
			}
			Ps.SkipRest(KeyToken.Line);
		}
		Ps.Accept(TEXT("}"));
	}

	// read the font size of assetGlobalDef ("font fonts/font 24"); the rest is for menus
	void ParseGlobals(FParser& Ps)
	{
		Ps.SkipBlock();
	}

	// Latin-1 / quake color codes ^1..^7 are not used by these HUDs; names may carry them
	FString StripColors(const FString& In)
	{
		FString Out;
		for (int32 I = 0; I < In.Len(); ++I)
		{
			if (In[I] == TEXT('^') && I + 1 < In.Len())
			{
				++I;
				continue;
			}
			Out.AppendChar(In[I]);
		}
		return Out;
	}

	// The size of HUD text: Quake Live sizes its TrueType font so that the font's ascender is 48 virtual pixels at
	// textscale 1 (measured on the player's HUD: the digits of Handel Gothic are 0.667 em = 35.6 x textscale
	// high, and "300" at textscale 1.5 is 159 wide).
	constexpr float AscenderAtScale1 = 48.f;

	const TCHAR* const WeaponIcons[] = {
		nullptr, TEXT("icons/iconw_gauntlet"), TEXT("icons/iconw_machinegun"), TEXT("icons/iconw_shotgun"), TEXT("icons/iconw_grenade"),
		TEXT("icons/iconw_rocket"), TEXT("icons/iconw_lightning"), TEXT("icons/iconw_railgun"), TEXT("icons/iconw_plasma"),
	};
	const TCHAR* const PowerupIcons[] = {
		TEXT("icons/haste"), TEXT("icons/flight"), TEXT("icons/quad"), TEXT("icons/envirosuit"), TEXT("icons/regen"), TEXT("icons/invis"),
	};

	FLinearColor TeamColor(int32 Team)
	{
		return Team == 1 ? FLinearColor(1.f, 0.25f, 0.25f) : (Team == 2 ? FLinearColor(0.35f, 0.55f, 1.f) : FLinearColor::White);
	}
}

// -------------------------------------------------------------------------------------------------

struct FQLQuakeHud::FImpl
{
	bool bLoaded = false;
	FString LoadedFrom;
	FString LoadedSetting; // cg_hudFiles when it was loaded: a change loads the new HUD
	float ObitBottom = 0.f; // the lowest pixel row of the kill feed's area in the last frame (left half only), 0 = none
	TArray<FMenu> Menus;
	TMap<int32, TArray<FString>> OwnerDrawNames; // menudef.h: number -> CG_ names
	TMap<int32, FString> FlagNames;              // menudef.h: bit -> CG_SHOW_ name
	TSet<FString> UsedOwnerDraws;
	TSet<FString> Warned;
	UFont* Font = nullptr;
	float FontAscent = 0.8f;      // ascender / units per em of the font ('hhea')
	float FontLineEm = 1.2f;      // line height in ems

	FString HudFilesSetting() const
	{
		// only what the player set (Options -> Import Configs sets it for an imported HUD); nothing is looked up
		return CVarHudFiles.GetValueOnGameThread().TrimStartAndEnd();
	}

	void Load()
	{
		bLoaded = true;
		LoadedSetting = HudFilesSetting();
		Menus.Reset();
		OwnerDrawNames.Reset();
		FlagNames.Reset();
		UsedOwnerDraws.Reset();
		Warned.Reset();
		LoadedFrom = HudFilesSetting();
		if (LoadedFrom.IsEmpty() || LoadedFrom.Equals(TEXT("none"), ESearchCase::IgnoreCase))
		{
			UE_LOG(LogQL, Display, TEXT("Quake Live HUD: none (built-in HUD)"));
			LoadedFrom.Reset();
			return;
		}
		// the cfg: { loadMenu { "ui/a.menu" "ui/b.menu" } }
		FPreprocessor Cfg;
		Cfg.Process(ReadText(LoadedFrom));
		TArray<FString> MenuFiles;
		for (int32 I = 0; I < Cfg.Tokens.Num(); ++I)
		{
			if (!Cfg.Tokens[I].bString && Cfg.Tokens[I].Text.Equals(TEXT("loadMenu"), ESearchCase::IgnoreCase))
			{
				FParser Ps(Cfg.Tokens);
				Ps.P = I + 1;
				MenuFiles.Append(Ps.List());
			}
		}
		if (MenuFiles.Num() == 0)
		{
			UE_LOG(LogQL, Warning, TEXT("Quake Live HUD: %s not found or without loadMenu (built-in HUD)"), *LoadedFrom);
			LoadedFrom.Reset();
			return;
		}
		int32 Items = 0;
		for (const FString& MenuFile : MenuFiles)
		{
			FPreprocessor Pre;
			const FString Text = ReadText(MenuFile);
			if (Text.IsEmpty())
			{
				UE_LOG(LogQL, Warning, TEXT("Quake Live HUD: %s not found"), *MenuFile);
				continue;
			}
			Pre.Process(Text);
			// menudef.h: names of the ownerdraws and the ownerdraw flags
			for (const TPair<FString, TArray<FToken>>& Define : Pre.Defines)
			{
				if (!Define.Key.StartsWith(TEXT("CG_")) || Define.Value.Num() != 1 || !IsNumber(Define.Value[0].Text))
				{
					continue;
				}
				const int32 Value = static_cast<int32>(ParseNumber(Define.Value[0].Text));
				if (Define.Key.StartsWith(TEXT("CG_SHOW_")))
				{
					FlagNames.Add(Value, Define.Key);
				}
				else
				{
					OwnerDrawNames.FindOrAdd(Value).Add(Define.Key);
				}
			}
			FParser Ps(Pre.Tokens);
			Ps.Accept(TEXT("{"));
			while (!Ps.AtEnd())
			{
				const FToken Token = Ps.Next();
				const FString Key = Token.Text.ToLower();
				if (Key == TEXT("menudef"))
				{
					FMenu& Menu = Menus.AddDefaulted_GetRef();
					ParseMenu(Ps, Menu);
					Items += Menu.Items.Num();
				}
				else if (Key == TEXT("assetglobaldef"))
				{
					ParseGlobals(Ps);
				}
			}
		}
		for (const FMenu& Menu : Menus)
		{
			for (const FItem& Item : Menu.Items)
			{
				if (const TArray<FString>* Names = Item.OwnerDraw != 0 ? OwnerDrawNames.Find(Item.OwnerDraw) : nullptr)
				{
					UsedOwnerDraws.Append(*Names);
				}
			}
		}
		UE_LOG(LogQL, Display, TEXT("Quake Live HUD %s: %d menus, %d items from %s"), *LoadedFrom, Menus.Num(), Items, *FString::Join(MenuFiles, TEXT(", ")));
	}

	void EnsureFont()
	{
		if (Font)
		{
			return;
		}
		TArray<uint8> Bytes;
		for (const TCHAR* Path : { TEXT("fonts/handelgothic.ttf"), TEXT("fonts/notosans-regular.ttf") })
		{
			if (FQLQuakeFS::Get().ReadFile(Path, Bytes))
			{
				break;
			}
		}
		if (Bytes.Num() > 12)
		{
			// the vertical metrics from the font file ('hhea' ascender / descender, 'head' units per em)
			auto U16 = [&Bytes](int32 At) { return At + 1 < Bytes.Num() ? static_cast<int32>(Bytes[At]) << 8 | Bytes[At + 1] : 0; };
			auto S16 = [&U16](int32 At) { const int32 V = U16(At); return V >= 0x8000 ? V - 0x10000 : V; };
			auto U32 = [&U16](int32 At) { return static_cast<int32>((static_cast<uint32>(U16(At)) << 16) | static_cast<uint32>(U16(At + 2))); };
			const int32 NumTables = U16(4);
			int32 Ascender = 0, Descender = 0, UnitsPerEm = 0;
			for (int32 I = 0; I < NumTables; ++I)
			{
				const int32 Record = 12 + I * 16;
				const int32 Offset = U32(Record + 8);
				if (Bytes[Record] == 'h' && Bytes[Record + 1] == 'h' && Bytes[Record + 2] == 'e' && Bytes[Record + 3] == 'a')
				{
					Ascender = S16(Offset + 4);
					Descender = S16(Offset + 6);
				}
				else if (Bytes[Record] == 'h' && Bytes[Record + 1] == 'e' && Bytes[Record + 2] == 'a' && Bytes[Record + 3] == 'd')
				{
					UnitsPerEm = U16(Offset + 18);
				}
			}
			if (UnitsPerEm > 0 && Ascender - Descender > 0)
			{
				FontAscent = static_cast<float>(Ascender) / UnitsPerEm;
				FontLineEm = static_cast<float>(Ascender - Descender) / UnitsPerEm;
			}
			UFontFace* Face = NewObject<UFontFace>(GetTransientPackage(), NAME_None, RF_Transient);
			Face->LoadingPolicy = EFontLoadingPolicy::Inline;
			Face->FontFaceData = FFontFaceData::MakeFontFaceData(MoveTemp(Bytes));
			Face->AddToRoot();
			Font = NewObject<UFont>(GetTransientPackage(), NAME_None, RF_Transient);
			Font->FontCacheType = EFontCacheType::Runtime;
			Font->LegacyFontSize = 32;
			FTypefaceEntry& Entry = Font->GetMutableInternalCompositeFont().DefaultTypeface.Fonts.AddDefaulted_GetRef();
			Entry.Name = TEXT("Regular");
			Entry.Font = FFontData(Face);
			// characters Handel Gothic lacks (the infinity sign of infinite ammo) come from Noto Sans
			TArray<uint8> FallbackBytes;
			if (FQLQuakeFS::Get().ReadFile(TEXT("fonts/notosans-regular.ttf"), FallbackBytes))
			{
				UFontFace* Fallback = NewObject<UFontFace>(GetTransientPackage(), NAME_None, RF_Transient);
				Fallback->LoadingPolicy = EFontLoadingPolicy::Inline;
				Fallback->FontFaceData = FFontFaceData::MakeFontFaceData(MoveTemp(FallbackBytes));
				Fallback->AddToRoot();
				FTypefaceEntry& FallbackEntry = Font->GetMutableInternalCompositeFont().FallbackTypeface.Typeface.Fonts.AddDefaulted_GetRef();
				FallbackEntry.Name = TEXT("Regular");
				FallbackEntry.Font = FFontData(Fallback);
			}
			Font->AddToRoot();
		}
		else
		{
			Font = GEngine->GetLargeFont();
		}
	}

	// ---------------------------------------------------------------------------------------------
	// Drawing

	UCanvas* Canvas = nullptr;
	float S = 1.f;          // pixels per virtual pixel (height)
	float StretchX = 1.f;   // pixels per virtual pixel for stretched menus

	float ScreenX(int32 Wide, float X) const
	{
		switch (Wide)
		{
		case WidescreenLeft: return X * S;
		case WidescreenCenter: return (Canvas->ClipX - 640.f * S) * 0.5f + X * S;
		case WidescreenRight: return Canvas->ClipX - 640.f * S + X * S;
		default: return X * StretchX;
		}
	}
	float ScreenW(int32 Wide, float W) const { return Wide == WidescreenLeft || Wide == WidescreenCenter || Wide == WidescreenRight ? W * S : W * StretchX; }

	void Fill(float X, float Y, float W, float H, const FLinearColor& Color) const
	{
		if (Color.A <= 0.f || W <= 0.f || H <= 0.f)
		{
			return;
		}
		FCanvasTileItem Tile(FVector2D(X, Y), FVector2D(W, H), Color);
		Tile.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Tile);
	}

	bool Pic(const FString& Path, float X, float Y, float W, float H, const FLinearColor& Color, float U1 = 1.f) const
	{
		UTexture2D* Texture = Path.IsEmpty() ? nullptr : FQLQuakeAssets::Get().LoadQuakeImage(Path, true);
		if (!Texture || Color.A <= 0.f)
		{
			return Texture != nullptr;
		}
		FCanvasTileItem Tile(FVector2D(X, Y), Texture->GetResource(), FVector2D(W * U1, H), FVector2D(0.f, 0.f), FVector2D(U1, 1.f), Color);
		Tile.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Tile);
		return true;
	}

	// The font at the pixel size of a text scale: rasterized at that size (sharp at any size, not a small font
	// scaled up). Slate sizes fonts in points at 96 dpi.
	float EmPixels(float TextScale) const
	{
		return AscenderAtScale1 * TextScale * S / FMath::Max(FontAscent, 0.1f);
	}

	FSlateFontInfo FontAt(float TextScale) const
	{
		return FSlateFontInfo(Font, FMath::Max(EmPixels(TextScale) * 0.75f, 1.f));
	}

	float TextWidth(const FString& Text, float TextScale) const
	{
		if (Text.IsEmpty() || !FSlateApplication::IsInitialized())
		{
			return 0.f;
		}
		return static_cast<float>(FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, FontAt(TextScale)).X);
	}

	// Text with its baseline at Y; X is the anchor of the alignment (left edge, center or right edge)
	void Text(const FString& Str, float X, float Y, float TextScale, int32 Align, int32 Style, FLinearColor Color) const
	{
		if (Str.IsEmpty() || Color.A <= 0.f)
		{
			return;
		}
		const double Now = FPlatformTime::Seconds();
		if (Style == TextBlink)
		{
			Color.A *= FMath::FloorToInt64(Now * 1000.0 / 200.0) % 2 == 0 ? 1.f : 0.f;
		}
		else if (Style == TextPulse)
		{
			Color.A *= 0.5f + 0.5f * static_cast<float>(FMath::Sin(FMath::Fmod(Now * 1000.0 / 75.0, 2.0 * UE_DOUBLE_PI)));
		}
		if (Color.A <= 0.f)
		{
			return;
		}
		const FSlateFontInfo Info = FontAt(TextScale);
		const float Width = TextWidth(Str, TextScale);
		const float Left = Align == AlignCenter ? X - Width * 0.5f : (Align == AlignRight ? X - Width : X);
		// the line's top is the ascender above the baseline
		const float Top = Y - FontAscent * EmPixels(TextScale);
		auto Draw = [&](float DX, float DY, const FLinearColor& C)
		{
			FCanvasTextItem Item(FVector2D(FMath::RoundToFloat(Left + DX), FMath::RoundToFloat(Top + DY)), FText::FromString(Str), Info, C);
			Item.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(Item);
		};
		const FLinearColor Shadow(0.f, 0.f, 0.f, Color.A * 0.85f);
		const float One = FMath::Max(1.f, S);
		if (Style == TextShadowed || Style == TextOutlineShadowed)
		{
			Draw(One, One, Shadow);
		}
		if (Style == TextShadowedMore)
		{
			Draw(2.f * One, 2.f * One, Shadow);
		}
		if (Style == TextOutlined || Style == TextOutlineShadowed)
		{
			Draw(-One, 0.f, Shadow);
			Draw(One, 0.f, Shadow);
			Draw(0.f, -One, Shadow);
			Draw(0.f, One, Shadow);
		}
		Draw(0.f, 0.f, Color);
	}

	FString CvarValue(const FString& Name)
	{
		if (Name == TEXT("cg_gametype") || Name == TEXT("g_gametype"))
		{
			return FString::FromInt(QLCvars::GameType());
		}
		// looked up once per name (the HUD asks every frame)
		static TMap<FString, IConsoleVariable*> Known;
		IConsoleVariable*& Var = Known.FindOrAdd(Name);
		if (!Var)
		{
			Var = IConsoleManager::Get().FindConsoleVariable(*Name);
		}
		if (!Var)
		{
			// a HUD's own cvar (hud_drawTimer ...): created empty, the player can set it in the console
			Var = IConsoleManager::Get().RegisterConsoleVariable(*Name, TEXT(""), TEXT("Quake Live HUD cvar (cvarTest of the HUD file)"), ECVF_Default);
		}
		return Var ? Var->GetString() : FString();
	}

	bool CvarAllows(const FWindow& W)
	{
		if (W.CvarTest.IsEmpty() || (!W.bShowCvar && !W.bHideCvar))
		{
			return true;
		}
		const FString Value = CvarValue(W.CvarTest);
		auto Matches = [&Value](const TArray<FString>& List)
		{
			for (const FString& Entry : List)
			{
				if (Entry.Equals(Value, ESearchCase::IgnoreCase))
				{
					return true;
				}
			}
			return false;
		};
		if (W.bShowCvar && !Matches(W.ShowCvar))
		{
			return false;
		}
		return !(W.bHideCvar && Matches(W.HideCvar));
	}

	bool FlagHolds(const FString& Name, const FQLHudState& St)
	{
		const int32 GT = St.GameType;
		if (Name == TEXT("CG_SHOW_ANYTEAMGAME")) return St.bTeamGame;
		if (Name == TEXT("CG_SHOW_ANYNONTEAMGAME")) return !St.bTeamGame;
		if (Name == TEXT("CG_SHOW_CLAN_ARENA")) return GT == 4;
		if (Name == TEXT("CG_SHOW_CTF")) return GT == 5;
		if (Name == TEXT("CG_SHOW_ONEFLAG")) return GT == 6;
		if (Name == TEXT("CG_SHOW_OBELISK")) return GT == 7;
		if (Name == TEXT("CG_SHOW_HARVESTER")) return GT == 8;
		if (Name == TEXT("CG_SHOW_FREEZETAG")) return GT == 9;
		if (Name == TEXT("CG_SHOW_DOMINATION")) return GT == 10;
		if (Name == TEXT("CG_SHOW_ATTACKDEFEND") || Name == TEXT("CG_SHOW_AD")) return GT == 11;
		if (Name == TEXT("CG_SHOW_REDROVER") || Name == TEXT("CG_SHOW_RR")) return GT == 12;
		if (Name == TEXT("CG_SHOW_RACE")) return GT == 2;
		if (Name == TEXT("CG_SHOW_TOURNAMENT") || Name == TEXT("CG_SHOW_DUEL")) return GT == 1;
		if (Name == TEXT("CG_SHOW_FFA")) return GT == 0;
		if (Name == TEXT("CG_SHOW_TDM")) return GT == 3;
		if (Name == TEXT("CG_SHOW_HEALTHCRITICAL")) return St.Health < 25;
		if (Name == TEXT("CG_SHOW_HEALTHOK")) return St.Health >= 25;
		if (Name == TEXT("CG_SHOW_IF_PLYR_IS_ON_RED")) return St.Team == 1;
		if (Name == TEXT("CG_SHOW_IF_PLYR_IS_ON_BLUE")) return St.Team == 2;
		if (Name == TEXT("CG_SHOW_IF_RED_IS_FIRST_PLACE")) return St.RedScore >= St.BlueScore;
		if (Name == TEXT("CG_SHOW_IF_BLUE_IS_FIRST_PLACE")) return St.BlueScore > St.RedScore;
		if (Name == TEXT("CG_SHOW_IF_PLYR_IS_FIRST_PLACE")) return St.Rank == 1;
		if (Name == TEXT("CG_SHOW_IF_PLYR_IS_NOT_FIRST_PLACE")) return St.Rank != 1;
		if (Name == TEXT("CG_SHOW_PLAYERS_REMAINING")) return St.bRoundMode;
		// CTF flags, chat and notice areas, voice chat ...: not in this game yet
		if (!Warned.Contains(Name))
		{
			Warned.Add(Name);
			UE_LOG(LogQL, Display, TEXT("Quake Live HUD: ownerdrawflag %s is not supported (hidden)"), *Name);
		}
		return false;
	}

	bool Visible(const FWindow& W, const FQLHudState& St)
	{
		if (!W.bVisible || !CvarAllows(W))
		{
			return false;
		}
		for (int32 Bit = 0; Bit < 32; ++Bit)
		{
			const uint32 Mask = 1u << Bit;
			if (!(W.ShowFlags & Mask))
			{
				continue;
			}
			const FString* Name = FlagNames.Find(static_cast<int32>(Mask));
			if (!Name || !FlagHolds(*Name, St))
			{
				return false;
			}
		}
		return true;
	}

	void PaintWindow(const FWindow& W, float X, float Y, float Wd, float Ht)
	{
		if (W.Style == StyleFilled)
		{
			if (!W.Background.IsEmpty())
			{
				Pic(W.Background, X, Y, Wd, Ht, W.BackColor);
			}
			else
			{
				Fill(X, Y, Wd, Ht, W.BackColor);
			}
		}
		else if (W.Style == StyleShader && !W.Background.IsEmpty())
		{
			Pic(W.Background, X, Y, Wd, Ht, W.bForeSet ? W.ForeColor : FLinearColor::White);
		}
		if (W.Border == BorderFull && W.BorderColor.A > 0.f)
		{
			const float B = FMath::Max(1.f, W.BorderSize * S);
			Fill(X, Y, Wd, B, W.BorderColor);
			Fill(X, Y + Ht - B, Wd, B, W.BorderColor);
			Fill(X, Y + B, B, Ht - 2.f * B, W.BorderColor);
			Fill(X + Wd - B, Y + B, B, Ht - 2.f * B, W.BorderColor);
		}
	}

	const FString* OwnerDrawName(const FItem& Item) const
	{
		const TArray<FString>* Names = OwnerDrawNames.Find(Item.OwnerDraw);
		return Names && Names->Num() > 0 ? &(*Names)[0] : nullptr;
	}

	static bool Is(const TArray<FString>& Names, const TCHAR* Name)
	{
		return Names.Contains(Name);
	}

	// the number an ownerdraw shows (also for addColorRange); false if it shows no number
	bool Value(const TArray<FString>& N, const FQLHudState& St, float& Out) const
	{
		if (Is(N, TEXT("CG_PLAYER_HEALTH"))) { Out = static_cast<float>(St.Health); return true; }
		if (Is(N, TEXT("CG_PLAYER_ARMOR_VALUE"))) { Out = static_cast<float>(St.Armor); return true; }
		if (Is(N, TEXT("CG_PLAYER_AMMO_VALUE"))) { Out = static_cast<float>(St.Ammo); return true; }
		if (Is(N, TEXT("CG_PLAYER_SCORE"))) { Out = static_cast<float>(St.Score); return true; }
		if (Is(N, TEXT("CG_RED_SCORE"))) { Out = static_cast<float>(St.RedScore); return true; }
		if (Is(N, TEXT("CG_BLUE_SCORE"))) { Out = static_cast<float>(St.BlueScore); return true; }
		if (Is(N, TEXT("CG_RED_CLAN_PLYRS"))) { Out = static_cast<float>(St.RedAlive); return true; }
		if (Is(N, TEXT("CG_BLUE_CLAN_PLYRS"))) { Out = static_cast<float>(St.BlueAlive); return true; }
		if (Is(N, TEXT("CG_1ST_PLACE_SCORE"))) { Out = static_cast<float>(St.FirstScore); return true; }
		if (Is(N, TEXT("CG_2ND_PLACE_SCORE"))) { Out = static_cast<float>(St.SecondScore); return true; }
		if (Is(N, TEXT("CG_CAPFRAGLIMIT"))) { Out = static_cast<float>(St.FragLimit); return true; }
		if (Is(N, TEXT("CG_ROUND"))) { Out = static_cast<float>(St.Round); return true; }
		if (Is(N, TEXT("CG_TEAM_PLYR_COUNT"))) { Out = static_cast<float>(St.Team == 2 ? St.BlueAlive : St.RedAlive); return true; }
		if (Is(N, TEXT("CG_ENEMY_PLYR_COUNT"))) { Out = static_cast<float>(St.Team == 2 ? St.RedAlive : St.BlueAlive); return true; }
		return false;
	}

	void DrawItem(const FMenu& Menu, const FItem& Item, const FQLHudState& St)
	{
		const int32 Wide = Item.Widescreen >= 0 ? Item.Widescreen : (Menu.Widescreen >= 0 ? Menu.Widescreen : WidescreenStretch);
		// item rects are relative to their menu's rect
		const float VX = Menu.X + Item.X;
		const float VY = Menu.Y + Item.Y;
		const float X = ScreenX(Wide, VX);
		const float Y = VY * S;
		const float W = ScreenW(Wide, Item.W);
		const float H = Item.H * S;
		PaintWindow(Item, X, Y, W, H);

		if (Item.OwnerDraw == 0)
		{
			// text: baseline at rect.y + textaligny, the alignment around rect.x + textalignx
			Text(Item.Text, ScreenX(Wide, VX + Item.TextAlignX), (VY + Item.TextAlignY) * S, Item.TextScale, Item.Align, Item.TextStyle, Item.ForeColor);
			return;
		}
		const TArray<FString>* NamesPtr = OwnerDrawNames.Find(Item.OwnerDraw);
		if (!NamesPtr)
		{
			return;
		}
		const TArray<FString>& N = *NamesPtr;

		// where an ownerdraw's text goes (measured on the player's Quake Live HUD): with Quake Live's "align" the
		// text hangs from rect.y (its ascender there, the baseline 48 x textscale lower) and is aligned around
		// rect.x; without it (textalign is ignored) it starts at rect.x with its baseline on rect.y
		auto OwnerText = [&](const FString& Str, const FLinearColor& Color)
		{
			const float AnchorX = ScreenX(Wide, VX + Item.TextAlignX);
			if (Item.bOwnerAlign)
			{
				Text(Str, AnchorX, (VY + Item.TextAlignY + AscenderAtScale1 * Item.TextScale) * S, Item.TextScale, Item.OwnerAlign, Item.TextStyle, Color);
			}
			else
			{
				Text(Str, AnchorX, (VY + Item.TextAlignY) * S, Item.TextScale, AlignLeft, Item.TextStyle, Color);
			}
		};

		// numbers: the color of the first matching addColorRange
		float Number = 0.f;
		if (Value(N, St, Number))
		{
			FLinearColor Color = Item.ForeColor;
			for (const FRange& Range : Item.Ranges)
			{
				if (Number >= Range.Low && Number <= Range.High)
				{
					Color = Range.Color;
					break;
				}
			}
			FString Str = FString::FromInt(FMath::RoundToInt32(Number));
			if (Is(N, TEXT("CG_PLAYER_AMMO_VALUE")) && (St.Ammo < 0 || St.Weapon <= 1))
			{
				// infinite ammo: Quake Live's infinity sign; the gauntlet: nothing
				Str = St.Weapon > 1 ? FString(TEXT("∞")) : FString();
			}
			if (St.bSpectator && (Is(N, TEXT("CG_PLAYER_HEALTH")) || Is(N, TEXT("CG_PLAYER_ARMOR_VALUE")) || Is(N, TEXT("CG_PLAYER_AMMO_VALUE"))))
			{
				Str.Reset();
			}
			OwnerText(Str, Color);
			return;
		}

		const FLinearColor Tint = Item.bBackSet ? Item.BackColor : Item.ForeColor;
		if (Is(N, TEXT("CG_PLAYER_AMMO_ICON2D")) || Is(N, TEXT("CG_PLAYER_AMMO_ICON")) || Is(N, TEXT("CG_PLAYER_WEAPON_ICON2D")))
		{
			if (St.Weapon > 0 && St.Weapon < UE_ARRAY_COUNT(WeaponIcons) && !St.bSpectator)
			{
				Pic(WeaponIcons[St.Weapon], X, Y, W, H, Tint);
			}
			return;
		}
		if (Is(N, TEXT("CG_PLAYER_ITEM")))
		{
			const TCHAR* Icon = St.Holdable == QMove::Holdable::Teleporter ? TEXT("icons/teleporter") : (St.Holdable == QMove::Holdable::Medkit ? TEXT("icons/medkit") : nullptr);
			if (Icon)
			{
				Pic(Icon, X, Y, W, H, Tint);
			}
			return;
		}
		if (Is(N, TEXT("CG_AREA_POWERUP")))
		{
			// the active powerups with their seconds left, in a column (special = gap)
			float PY = Y;
			for (int32 Bit = 0; Bit < 6; ++Bit)
			{
				if (!(St.Powerups & (1u << Bit)))
				{
					continue;
				}
				Pic(PowerupIcons[Bit], X, PY, W, H, FLinearColor::White);
				// the seconds at most as tall as a row (the ascender is 48 x textscale), so the column never overlaps
				const float RowScale = (H / FMath::Max(S, 0.01f)) / 48.f;
				Text(FString::FromInt(FMath::CeilToInt32(St.PowerupSeconds[Bit])), X + W + 4.f * S, PY + H,
					FMath::Min(FMath::Max(Item.TextScale, 0.25f), RowScale), AlignLeft, TextShadowed, Item.ForeColor);
				PY += H + FMath::Max(Item.Special, 2.f) * S;
			}
			return;
		}
		if (Is(N, TEXT("CG_ROUNDTIMER")) || Is(N, TEXT("CG_LEVELTIMER")))
		{
			OwnerText(Is(N, TEXT("CG_ROUNDTIMER")) ? St.RoundTime : St.LevelTime, Item.ForeColor);
			return;
		}
		if (Is(N, TEXT("CG_OVERTIME")))
		{
			if (St.bOvertime || St.bSuddenDeath)
			{
				OwnerText(St.bSuddenDeath ? TEXT("SUDDEN DEATH") : TEXT("OVERTIME"), Item.ForeColor);
			}
			return;
		}
		if (Is(N, TEXT("CG_PLAYER_HEALTH_BAR_100")) || Is(N, TEXT("CG_PLAYER_HEALTH_BAR_200")) || Is(N, TEXT("CG_PLAYER_ARMOR_BAR_100")) || Is(N, TEXT("CG_PLAYER_ARMOR_BAR_200")))
		{
			const bool bHealth = Is(N, TEXT("CG_PLAYER_HEALTH_BAR_100")) || Is(N, TEXT("CG_PLAYER_HEALTH_BAR_200"));
			const bool b200 = Is(N, TEXT("CG_PLAYER_HEALTH_BAR_200")) || Is(N, TEXT("CG_PLAYER_ARMOR_BAR_200"));
			const float V = static_cast<float>(bHealth ? St.Health : St.Armor);
			const float Part = FMath::Clamp(b200 ? (V - 100.f) / 100.f : V / 100.f, 0.f, 1.f);
			if (Part > 0.f && !Pic(Item.Background, X, Y, W, H, Item.ForeColor, Part))
			{
				Fill(X, Y, W * Part, H, Item.ForeColor);
			}
			return;
		}
		if (Is(N, TEXT("CG_TEAM_COLORIZED")))
		{
			Fill(X, Y, W, H, TeamColor(St.Team) * FLinearColor(1.f, 1.f, 1.f, Item.ForeColor.A));
			return;
		}
		if (Is(N, TEXT("CG_GAME_TYPE_ICON")))
		{
			static const TCHAR* const Types[] = { TEXT("ffa"), TEXT("duel"), TEXT("race"), TEXT("tdm"), TEXT("ca"), TEXT("ctf"), TEXT("1f"), TEXT("har"), TEXT("har"), TEXT("ft"), TEXT("dom"), TEXT("ad"), TEXT("rr") };
			if (St.GameType >= 0 && St.GameType < UE_ARRAY_COUNT(Types))
			{
				Pic(FString::Printf(TEXT("ui/assets/hud/%s"), Types[St.GameType]), X, Y, W, H, Item.ForeColor);
			}
			return;
		}
		if (Is(N, TEXT("CG_RED_FLAGSTATUS")) || Is(N, TEXT("CG_BLUE_FLAGSTATUS")))
		{
			// CTF: the flag's icon at the base / carried by an enemy / dropped
			const bool bRed = Is(N, TEXT("CG_RED_FLAGSTATUS"));
			const int32 Flag = bRed ? St.RedFlag : St.BlueFlag;
			static const TCHAR* const States[] = { TEXT("at_base"), TEXT("stolen"), TEXT("dropped") };
			if (Flag >= 0 && Flag < UE_ARRAY_COUNT(States))
			{
				Pic(FString::Printf(TEXT("gfx/2d/flag_status/%s_flag_%s"), bRed ? TEXT("red") : TEXT("blue"), States[Flag]), X, Y, W, H, Item.ForeColor);
			}
			return;
		}
		if (Is(N, TEXT("CG_PLAYER_OBIT")))
		{
			DrawObits(Wide, VX + Item.TextAlignX, VY + Item.TextAlignY, Item, St);
			return;
		}
		// everything else (CTF flags, chat area, race times ...) is not in this game yet
		if (!Warned.Contains(N[0]))
		{
			Warned.Add(N[0]);
			UE_LOG(LogQL, Display, TEXT("Quake Live HUD: ownerdraw %s is not supported (left out)"), *N[0]);
		}
	}

	// the kill feed: "killer [weapon icon] victim" per line from the top of the rect down, a line per text
	// height (the rect is only the area), the icon as high as the capitals, fading out in the last half second of 5
	void DrawObits(int32 Wide, float VX, float VY, const FItem& Item, const FQLHudState& St)
	{
		const float LineH = AscenderAtScale1 * Item.TextScale * 1.25f;
		const int32 MaxLines = FMath::Max(1, FMath::FloorToInt32(FMath::Max(Item.H, LineH) / LineH));
		if (ScreenX(Wide, VX) < Canvas->ClipX * 0.5f)
		{
			ObitBottom = FMath::Max(ObitBottom, (VY + LineH * MaxLines) * S + 4.f);
		}
		int32 Line = 0;
		for (const FQLHudState::FObit& Obit : St.Obits)
		{
			if (Obit.Age > 5.0 || Line >= MaxLines)
			{
				continue;
			}
			const float Alpha = Item.ForeColor.A * FMath::Clamp(static_cast<float>((5.0 - Obit.Age) / 0.5), 0.f, 1.f);
			float X = ScreenX(Wide, VX);
			const float Baseline = (VY + AscenderAtScale1 * Item.TextScale + LineH * Line) * S;
			const float Gap = 4.f * S * Item.TextScale / 0.35f;
			if (!Obit.Killer.IsEmpty())
			{
				FLinearColor C = Obit.KillerTeam ? TeamColor(Obit.KillerTeam) : Item.ForeColor;
				C.A = Alpha;
				const FString Name = StripColors(Obit.Killer);
				Text(Name, X, Baseline, Item.TextScale, AlignLeft, Item.TextStyle, C);
				X += TextWidth(Name, Item.TextScale) + Gap;
			}
			if (Obit.Weapon > 0 && Obit.Weapon < UE_ARRAY_COUNT(WeaponIcons))
			{
				// about the height of the capitals, standing on the baseline
				const float Icon = AscenderAtScale1 * Item.TextScale * 0.85f * S;
				Pic(WeaponIcons[Obit.Weapon], X, Baseline - Icon, Icon, Icon, FLinearColor(1.f, 1.f, 1.f, Alpha));
				X += Icon + Gap;
			}
			else if (Obit.Killer.IsEmpty())
			{
				FLinearColor C = Item.ForeColor;
				C.A = Alpha;
				Text(TEXT("x"), X, Baseline, Item.TextScale, AlignLeft, Item.TextStyle, C);
				X += TextWidth(TEXT("x"), Item.TextScale) + Gap;
			}
			FLinearColor C = Obit.VictimTeam ? TeamColor(Obit.VictimTeam) : Item.ForeColor;
			C.A = Alpha;
			Text(StripColors(Obit.Victim), X, Baseline, Item.TextScale, AlignLeft, Item.TextStyle, C);
			++Line;
		}
	}

	// the built-in HUD's kill feed: where Quake Live's own hud.menu has it ("obit area", rect 190 18, textscale .22,
	// widescreen left), four lines, shadowed; false without Quake Live's font
	bool DrawBuiltInObits(UCanvas* InCanvas, const FQLHudState& St)
	{
		Canvas = InCanvas;
		EnsureFont();
		if (!Font || !Canvas)
		{
			return false;
		}
		S = Canvas->ClipY / 480.f;
		StretchX = Canvas->ClipX / 640.f;
		ObitBottom = 0.f;
		FItem Item;
		Item.TextScale = 0.22f;
		Item.TextStyle = TextShadowed;
		Item.H = AscenderAtScale1 * Item.TextScale * 1.25f * 4.f;
		DrawObits(WidescreenLeft, 190.f, 18.f, Item, St);
		return true;
	}

	void Draw(UCanvas* InCanvas, const FQLHudState& St)
	{
		Canvas = InCanvas;
		ObitBottom = 0.f;
		EnsureFont();
		if (!Font || !Canvas)
		{
			return;
		}
		S = Canvas->ClipY / 480.f;
		StretchX = Canvas->ClipX / 640.f;
		for (const FMenu& Menu : Menus)
		{
			if (!Visible(Menu, St))
			{
				continue;
			}
			const int32 Wide = Menu.Widescreen >= 0 ? Menu.Widescreen : WidescreenStretch;
			PaintWindow(Menu, ScreenX(Wide, Menu.X), Menu.Y * S, ScreenW(Wide, Menu.W), Menu.H * S);
			for (const FItem& Item : Menu.Items)
			{
				if (Visible(Item, St))
				{
					DrawItem(Menu, Item, St);
				}
			}
		}
	}
};

FQLQuakeHud& FQLQuakeHud::Get()
{
	static FQLQuakeHud Instance;
	return Instance;
}

FQLQuakeHud::FQLQuakeHud() : Impl(MakeUnique<FImpl>()) {}
FQLQuakeHud::~FQLQuakeHud() = default;

void FQLQuakeHud::EnsureLoaded()
{
	if (!Impl->bLoaded || Impl->LoadedSetting != Impl->HudFilesSetting())
	{
		Impl->Load();
	}
}

void FQLQuakeHud::Reload()
{
	Impl->bLoaded = false;
	EnsureLoaded();
}

bool FQLQuakeHud::IsActive()
{
	EnsureLoaded();
	return Impl->Menus.Num() > 0;
}

FString FQLQuakeHud::Describe()
{
	EnsureLoaded();
	if (Impl->Menus.Num() > 0)
	{
		return FString::Printf(TEXT("Quake Live HUD %s (%d menus)"), *Impl->LoadedFrom, Impl->Menus.Num());
	}
	const FString Wanted = Impl->HudFilesSetting();
	return Wanted.IsEmpty() || Wanted.Equals(TEXT("none"), ESearchCase::IgnoreCase) ? FString(TEXT("built-in HUD"))
		: FString::Printf(TEXT("built-in HUD, FILE NOT FOUND: %s"), *Wanted);
}

bool FQLQuakeHud::IsMissing()
{
	EnsureLoaded();
	const FString Wanted = Impl->HudFilesSetting();
	return Impl->Menus.Num() == 0 && !Wanted.IsEmpty() && !Wanted.Equals(TEXT("none"), ESearchCase::IgnoreCase);
}

bool FQLQuakeHud::Draws(const TCHAR* OwnerDrawName)
{
	EnsureLoaded();
	return Impl->UsedOwnerDraws.Contains(OwnerDrawName);
}

void FQLQuakeHud::Draw(UCanvas* Canvas, const FQLHudState& State)
{
	EnsureLoaded();
	Impl->Draw(Canvas, State);
}

bool FQLQuakeHud::DrawBuiltInObits(UCanvas* Canvas, const FQLHudState& State)
{
	return Impl->DrawBuiltInObits(Canvas, State);
}

float FQLQuakeHud::GetObitBottom() const
{
	return Impl->ObitBottom;
}

namespace
{
	FAutoConsoleCommand LoadHudCommand(TEXT("loadhud"), TEXT("Reads the Quake Live HUD of cg_hudFiles again."), FConsoleCommandDelegate::CreateLambda([]()
	{
		FQLQuakeHud::Get().Reload();
	}));
}
