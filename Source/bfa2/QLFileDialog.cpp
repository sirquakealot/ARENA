#include "QLFileDialog.h"

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SWindow.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <shobjidl.h>
#include "Windows/HideWindowsPlatformTypes.h"

namespace
{
	HWND OwnerWindow()
	{
		if (GEngine && GEngine->GameViewport)
		{
			const TSharedPtr<SWindow> Window = GEngine->GameViewport->GetWindow();
			if (Window.IsValid() && Window->GetNativeWindow().IsValid())
			{
				return static_cast<HWND>(Window->GetNativeWindow()->GetOSWindowHandle());
			}
		}
		return nullptr;
	}

	// IFileOpenDialog: bFolders = pick folders; the chosen paths
	bool Run(const FString& Title, bool bFolders, bool bMulti, const FString& FilterName, const FString& FilterPattern, TArray<FString>& Out)
	{
		const HRESULT Init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		IFileOpenDialog* Dialog = nullptr;
		bool bOk = false;
		if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Dialog))))
		{
			DWORD Options = 0;
			Dialog->GetOptions(&Options);
			Options |= FOS_FORCEFILESYSTEM | (bFolders ? FOS_PICKFOLDERS : 0) | (bMulti ? FOS_ALLOWMULTISELECT : 0);
			Dialog->SetOptions(Options);
			Dialog->SetTitle(*Title);
			if (!bFolders)
			{
				COMDLG_FILTERSPEC Spec[2] = { { *FilterName, *FilterPattern }, { TEXT("All files"), TEXT("*.*") } };
				Dialog->SetFileTypes(2, Spec);
			}
			if (SUCCEEDED(Dialog->Show(OwnerWindow())))
			{
				IShellItemArray* Items = nullptr;
				if (SUCCEEDED(Dialog->GetResults(&Items)) && Items)
				{
					DWORD Count = 0;
					Items->GetCount(&Count);
					for (DWORD I = 0; I < Count; ++I)
					{
						IShellItem* Item = nullptr;
						PWSTR Path = nullptr;
						if (SUCCEEDED(Items->GetItemAt(I, &Item)) && SUCCEEDED(Item->GetDisplayName(SIGDN_FILESYSPATH, &Path)))
						{
							Out.Add(FString(Path).Replace(TEXT("\\"), TEXT("/")));
							CoTaskMemFree(Path);
						}
						if (Item)
						{
							Item->Release();
						}
					}
					Items->Release();
					bOk = Out.Num() > 0;
				}
			}
			Dialog->Release();
		}
		if (SUCCEEDED(Init))
		{
			CoUninitialize();
		}
		return bOk;
	}
}
#endif

namespace QLFileDialog
{
	bool PickFolder(const FString& Title, FString& OutFolder)
	{
#if PLATFORM_WINDOWS
		TArray<FString> Paths;
		if (Run(Title, true, false, FString(), FString(), Paths))
		{
			OutFolder = Paths[0];
			return true;
		}
#endif
		return false;
	}

	bool PickFiles(const FString& Title, const FString& FilterName, const FString& FilterPattern, TArray<FString>& OutFiles)
	{
#if PLATFORM_WINDOWS
		return Run(Title, false, true, FilterName, FilterPattern, OutFiles);
#else
		return false;
#endif
	}
}
